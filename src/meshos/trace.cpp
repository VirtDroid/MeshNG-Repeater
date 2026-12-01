#include "trace.h"
#include "finder.h"
#include "../MyMesh.h"
#include <esp_random.h>

extern MeshOSMesh* meshos_mesh_instance;

TraceSession trace_session;

static int hexNib(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

bool TraceSession::start(const char* arg, bool with_return_path, String& reply) {
  if (!arg) arg = "";
  while (*arg == ' ') arg++;

  if (!*arg) {
    reply = "Err - usage: trace <hash>[,<hash>...]";
    return false;
  }

  _n_hops = 0;
  memset(_hops, 0, sizeof(_hops));

  const char* p = arg;
  int size = -1;
  while (*p) {
    const char* e = p;
    while (*e && *e != ',' && *e != ' ') e++;
    int len = (int)(e - p);
    if (len == 0) { reply = "Err - usage: trace <hash>[,<hash>...]"; return false; }
    if (len != 2 && len != 4 && len != 8) {
      reply = "Err - each hop is 2, 4 or 8 hex digits";
      return false;
    }
    int bytes = len / 2;
    if (size < 0) size = bytes;
    else if (bytes != size) { reply = "Err - all hops must be the same size"; return false; }
    if (_n_hops >= MESHOS_TRACE_MAX_HOPS) { reply = "Err - too many hops"; return false; }

    MeshOSTraceHop& h = _hops[_n_hops];
    h.len = (uint8_t)bytes;
    for (int i = 0; i < bytes; i++) {
      int hi = hexNib(p[i * 2]), lo = hexNib(p[i * 2 + 1]);
      if (hi < 0 || lo < 0) { reply = "Err - each hop is 2, 4 or 8 hex digits"; return false; }
      h.hash[i] = (uint8_t)((hi << 4) | lo);
    }
    _n_hops++;

    p = e;
    while (*p == ' ') p++;
    if (*p == ',') { p++; while (*p == ' ') p++; }
  }

  if (_n_hops == 0) { reply = "Err - usage: trace <hash>[,<hash>...]"; return false; }
  // The hop list lives in payload[], whose useful room is 255 - 9 (tag, auth,
  // flags) bytes; with a return path every hop keeps a slot both ways.
  int need = _n_hops * size * (with_return_path ? 2 : 1);
  if (need + 9 > 255) { reply = "Err - path too long"; return false; }

  _hop_size = size;
  _tag = esp_random();
  _auth = esp_random();
  _started_ms = millis();
  _ok = false;
  _timed_out = false;
  _have_final = false;
  _rtt_ms = 0;

  if (!meshos_mesh_instance ||
      !meshos_mesh_instance->sendTraceRequest(_hops, _n_hops, size, with_return_path, _tag, _auth)) {
    {
      char d[96];
      snprintf(d, sizeof(d), "Err - packet pool empty (free=%d out=%d)",
               meshos_mesh_instance ? meshos_mesh_instance->freePacketCount() : -1,
               meshos_mesh_instance ? meshos_mesh_instance->outboundPacketCount() : -1);
      reply = d;
    }
    return false;
  }

  _pending = true;
  _sent++;
  char b[64];
  snprintf(b, sizeof(b), "OK - trace sent along %d hop%s", _n_hops, _n_hops == 1 ? "" : "s");
  reply = b;
  return true;
}

// Reached through MeshOSMesh::onTraceRecv() — see Mesh.cpp:onRecvPacket().
// path_hashes/path_len are what came back in the payload; path_snrs holds one
// byte per relayed hop, in the order the hops reported them.
void TraceSession::onTraceResult(uint32_t tag, uint32_t auth, uint8_t flags,
                                 const uint8_t* path_snrs, const uint8_t* path_hashes,
                                 uint8_t path_len, float final_snr) {
  if (!_pending || tag != _tag || auth != _auth) return;

  // path_len is the number of SNR bytes in pkt->path (one per relayed hop), NOT
  // a byte count of the hop hashes.  With 2-byte hop hashes a 2-hop trace comes
  // back with path_len = 2, so dividing by the hash size — as the companion
  // radio example does — silently halves the hop count.
  const int n_hop_snrs = path_len;                 // one SNR byte per hop
  const bool came_back = (flags & 0x04) != 0;

  // The hop list we sent is the ground truth for names and order; the returned
  // hashes confirm which hops actually relayed.
  for (int i = 0; i < n_hop_snrs && i < _n_hops; i++) {
    _hops[i].have_snr = true;
    _hops[i].snr = (float)((int8_t)path_snrs[i]) / 4.0f;
  }

  _ok = true;
  _pending = false;
  _timed_out = false;
  _rtt_ms = millis() - _started_ms;

  // final_snr is the SNR at which the last hop heard its predecessor, i.e. the
  // link that closes the path.  Only meaningful when the answer came back.
  if (came_back || n_hop_snrs > 0) {
    _have_final = true;
    _final_snr = final_snr;
  }
}

void TraceSession::pollRtt() {
  if (_pending && millis() - _started_ms > MESHOS_TRACE_TIMEOUT_MS) {
    _pending = false;
    _timed_out = true;
    _ok = false;
  }
}

static const char* HEXDIG = "0123456789ABCDEF";

String TraceSession::toJson() const {
  String o;
  o.reserve(1024);
  char b[128];
  snprintf(b, sizeof(b), "{\"pending\":%s,\"ok\":%s,\"sent\":%lu,\"rtt_ms\":%lu,\"hops\":[",
           _pending ? "true" : "false", _ok ? "true" : "false",
           (unsigned long)_sent, (unsigned long)_rtt_ms);
  o += b;

  for (int i = 0; i < _n_hops; i++) {
    const MeshOSTraceHop& h = _hops[i];
    if (i) o += ',';
    o += "{\"hash\":\"";
    for (int k = 0; k < h.len; k++) { o += HEXDIG[h.hash[k] >> 4]; o += HEXDIG[h.hash[k] & 15]; }
    o += "\",\"id\":\"";
    const char* nm = finder.nameForHash(h.hash[0]);
    for (int k = 0; k < h.len && k < 3; k++) { o += HEXDIG[h.hash[k] >> 4]; o += HEXDIG[h.hash[k] & 15]; }
    o += "\",\"name\":\"";
    o += nm;
    o += "\",\"snr\":";
    if (h.have_snr) { char f[16]; snprintf(f, sizeof(f), "%.2f", h.snr); o += f; }
    else o += "null";
    o += '}';
  }
  o += "],\"final_snr\":";
  if (_have_final) { char f[16]; snprintf(f, sizeof(f), "%.2f", _final_snr); o += f; }
  else o += "null";
  o += '}';
  return o;
}
