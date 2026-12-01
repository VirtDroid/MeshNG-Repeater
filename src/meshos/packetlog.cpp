#include "packetlog.h"

PacketLog     packet_log;
AirTimeStats  airtime;
CodingRateHist cr_hist;
LastSignal    last_signal;
NoiseHistory  noise_hist;

// --------------------------------------------------------------- log ring ---

void PacketLog::add(uint8_t dir, uint8_t type, uint8_t route, uint16_t len, uint8_t hops,
                    float snr, int rssi, const uint8_t* path, int path_len, int hash_size,
                    uint8_t chan, uint8_t flags) {
  MeshOSLogEntry& e = _ring[_head];
  _head = (_head + 1) % MESHOS_PLOG_SIZE;
  _seq++;
  _last_type = type;
  e.seq = _seq;
  e.ts = time(nullptr);
  e.dir = dir;
  e.type = type;
  e.route = route;
  e.len = len;
  e.hops = hops;
  e.snr4 = (int8_t)lrintf(snr * 4.0f);
  e.rssi = (int8_t)rssi;
  e.chan = chan;
  e.flags = flags;
  e.hash_size = (uint8_t)hash_size;
  e.path_len = (uint8_t)min(path_len, (int)sizeof(e.path));
  if (path && path_len > 0) memcpy(e.path, path, e.path_len);
  else e.path_len = 0;
}

String PacketLog::toJson(uint32_t since) const {
  static const char* HEXDIG = "0123456789ABCDEF";
  String o;
  o.reserve(4096);
  o += "{\"seq\":";
  o += String(_seq);
  o += ",\"e\":[";

  // Walk backwards from the newest until we hit `since`, then emit forwards.
  int first = -1, count = 0;
  for (int i = 1; i <= MESHOS_PLOG_SIZE; i++) {
    int idx = (_head - i + MESHOS_PLOG_SIZE * 2) % MESHOS_PLOG_SIZE;
    if (_ring[idx].seq == 0 || _ring[idx].seq <= since) break;
    first = idx;
    count++;
  }
  for (int k = 0; k < count; k++) {
    const MeshOSLogEntry& e = _ring[(first + k) % MESHOS_PLOG_SIZE];
    if (k) o += ',';
    char head[96];
    snprintf(head, sizeof(head), "[%lu,%lu,%u,%u,%u,%u,%u,%d,%d,\"",
             (unsigned long)e.seq, (unsigned long)e.ts, e.dir, e.type, e.route,
             e.len, e.hops, e.snr4, e.rssi);
    o += head;
    for (int p = 0; p < e.path_len; p++) { o += HEXDIG[e.path[p] >> 4]; o += HEXDIG[e.path[p] & 15]; }
    char tail[32];
    snprintf(tail, sizeof(tail), "\",%u,%u,%u]", e.chan, e.flags, e.hash_size);
    o += tail;
  }
  o += "]}";
  return o;
}

// ---------------------------------------------------------------- airtime ---

// Windows are cumulative buckets rolled over on the wall clock, so the numbers
// keep ticking while nothing happens (the UI shows "over the Xh recorded so
// far" for the first hours after a reboot).
void AirTimeStats::addTx(uint32_t ms, uint32_t now_s) {
  _tx_total += ms;
  static const uint32_t span[N] = {300, 1800, 3600, 21600, 43200, 86400};
  for (int i = 0; i < N; i++) {
    if (_win_start[i] == 0 || now_s - _win_start[i] > span[i]) {
      _win_start[i] = now_s;
      _win_tx[i] = _win_rx[i] = 0;
    }
    _win_tx[i] += ms;
  }
}

void AirTimeStats::addRx(uint32_t ms, uint32_t now_s) {
  _rx_total += ms;
  static const uint32_t span[N] = {300, 1800, 3600, 21600, 43200, 86400};
  for (int i = 0; i < N; i++) {
    if (_win_start[i] == 0 || now_s - _win_start[i] > span[i]) {
      _win_start[i] = now_s;
      _win_tx[i] = _win_rx[i] = 0;
    }
    _win_rx[i] += ms;
  }
}

void AirTimeStats::toJson(String& o, uint32_t uptime_s) {
  // index 0 = 5 min, index 5 = 24 h
  char b[256];
  snprintf(b, sizeof(b),
           "\"air\":{\"tx_ms\":%lu,\"rx_ms\":%lu,\"tx5\":%lu,\"rx5\":%lu,\"s5\":%lu,"
           "\"tx24\":%lu,\"rx24\":%lu,\"s24\":%lu}",
           (unsigned long)_tx_total, (unsigned long)_rx_total,
           (unsigned long)_win_tx[0], (unsigned long)_win_rx[0],
           (unsigned long)(_win_start[0] ? min<uint32_t>(300, uptime_s) : uptime_s),
           (unsigned long)_win_tx[5], (unsigned long)_win_rx[5],
           (unsigned long)(_win_start[5] ? min<uint32_t>(86400, uptime_s) : uptime_s));
  o += b;
}

// ------------------------------------------------------------ coding rate ---

void CodingRateHist::add(int cr, bool crc_ok) {
  if (!crc_ok) { nocrc++; return; }
  switch (cr) {
    case 5: cr5++; break;
    case 6: cr6++; break;
    case 7: cr7++; break;
    case 8: cr8++; break;
    default: unk++; break;
  }
}

void CodingRateHist::toJson(String& o) const {
  char b[192];
  snprintf(b, sizeof(b),
           "\"hdr\":{\"cr5\":%lu,\"cr6\":%lu,\"cr7\":%lu,\"cr8\":%lu,\"unk\":%lu,\"nocrc\":%lu}",
           (unsigned long)cr5, (unsigned long)cr6, (unsigned long)cr7,
           (unsigned long)cr8, (unsigned long)unk, (unsigned long)nocrc);
  o += b;
}

// ------------------------------------------------------------ noise floor ---

void NoiseHistory::add(int16_t nf) {
  now = nf;
  hist[idx] = nf;
  idx = (idx + 1) % N;
}

void NoiseHistory::toJson(String& o) const {
  char b[64];
  snprintf(b, sizeof(b), "\"noise\":{\"now\":%d,\"period\":%d,\"hist\":[", now, period);
  o += b;
  // oldest first, so the sparkline reads left to right
  for (int i = 0; i < N; i++) {
    int v = hist[(idx + i) % N];
    if (i) o += ',';
    o += String(v);
  }
  o += "]}";
}
