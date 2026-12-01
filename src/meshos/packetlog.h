// MeshNG repeater — packet log ring buffer.
//
// Backs GET /api/log?since=<seq>.  The firmware returns a monotonically
// increasing sequence number and only entries newer than `since`, so the page
// can poll every 1.5 s and prepend rows.  Field order in `e[]` (13 fields),
// recovered verbatim from the image's format strings:
//
//   "%s[%lu,%lu,%u,%u,%u,%u,%u,%d,%d,\"..."      ,%u,%u,%u]
//    0 seq  1 ts  2 dir(0=RX,1=TX,2=TX-FAIL)  3 type  4 route
//    5 len  6 hops  7 snr*4 (RX)  8 rssi (RX)  9 path hex
//   10 channel (255 = none)  11 flags (MeshOSPacketFlags)  12 hop hash size
//
//   types  : 0 REQ, 1 RESP, 2 TXT, 3 ACK, 4 ADVERT, 5 GRP_TXT, 6 GRP_DATA,
//            7 ANON_REQ, 8 PATH, 9 TRACE, 10 MULTI, 11 CTRL, 15 RAW
//   routes : 0 T-FLOOD, 1 FLOOD, 2 DIRECT, 3 T-DIRECT

#pragma once

#include <Arduino.h>

#define MESHOS_PLOG_SIZE 128

struct MeshOSLogEntry {
  uint32_t seq;
  uint32_t ts;
  uint8_t  dir;       // 0 RX, 1 TX, 2 TX fail
  uint8_t  type;
  uint8_t  route;
  uint16_t len;
  uint8_t  hops;
  int8_t   snr4;
  int8_t   rssi;
  uint8_t  chan;      // 255 = none
  uint8_t  flags;
  uint8_t  hash_size; // path hash size in bytes (1..3)
  uint8_t  path[24];  // path hashes, packed
  uint8_t  path_len;  // bytes
};

class PacketLog {
public:
  void add(uint8_t dir, uint8_t type, uint8_t route, uint16_t len, uint8_t hops,
           float snr, int rssi, const uint8_t* path, int path_len, int hash_size,
           uint8_t chan, uint8_t flags);

  // {"seq":N,"e":[[...],[...]]}
  String toJson(uint32_t since) const;

  uint32_t seq() const { return _seq; }
  uint8_t  lastType() const { return _last_type; }

private:
  MeshOSLogEntry _ring[MESHOS_PLOG_SIZE];
  int      _head = 0;     // next write slot
  uint32_t _seq = 0;
  uint8_t  _last_type = 0;
};

extern PacketLog packet_log;

// Airtime accounting backing the "Last 5 minutes" / "Last 24 hours" cards.
class AirTimeStats {
public:
  void addTx(uint32_t ms, uint32_t now_s);
  void addRx(uint32_t ms, uint32_t now_s);
  void toJson(String& o, uint32_t uptime_s);

  uint32_t tx_ms() const { return _tx_total; }
  uint32_t rx_ms() const { return _rx_total; }

private:
  struct Bucket { uint32_t second; uint32_t tx; uint32_t rx; };
  static const int N = 6;                     // 5 min, 30 min, 1 h, 6 h, 12 h, 24 h
  uint32_t _tx_total = 0, _rx_total = 0;
  uint32_t _win_tx[N] = {0}, _win_rx[N] = {0}, _win_start[N] = {0};
};

extern AirTimeStats airtime;

// Neighbour coding-rate histogram (packets heard, by the CR in the LoRa header).
struct CodingRateHist {
  uint32_t cr5 = 0, cr6 = 0, cr7 = 0, cr8 = 0, unk = 0, nocrc = 0;
  void add(int cr4_8, bool crc_ok);
  void toJson(String& o) const;
};

extern CodingRateHist cr_hist;

// Last received packet's signal quality, for the Signal card.
struct LastSignal {
  bool     valid = false;
  uint32_t ts = 0;
  float    snr = 0;
  int      rssi = 0;
  char     hop[12] = {0};      // last hop before us, hex
  uint8_t  hops = 0;
  const char* route = "flood";
};

extern LastSignal last_signal;

// Noise floor history (2 s period, 36 samples = 72 s), for the Noise card.
struct NoiseHistory {
  static const int N = 36;
  int16_t  hist[N] = {0};
  int      idx = 0;
  int16_t  now = 0;
  uint16_t period = 2;
  void     add(int16_t nf);
  void     toJson(String& o) const;
};

extern NoiseHistory noise_hist;
