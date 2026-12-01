// MeshNG repeater — path trace (GET /api/trace, CLI `trace`).
//
// Wire format is MeshCore's own TRACE payload (PAYLOAD_TYPE_TRACE 0x09); see
// Mesh.cpp:onRecvPacket() and companion_radio/MyMesh.cpp:onTraceRecv():
//
//   payload = tag(4) | auth_code(4) | flags(1) | path_hashes…
//   flags bits 0-1 = path hash size exponent (0..3 → 1,2,4,8 bytes per hop)
//   flags bit 2    = "return path wanted":
//                    0 → the trace stops at the last hop and that hop's SNR
//                        list comes back to us;
//                    1 → every hop keeps its slot on the way back, so the
//                        result walks the hops in reverse order
//   path_hashes = the hops to visit, path_sz bytes each; sendDirect() appends
//                 them to payload[] because for TRACE the "path" lives there.
//
// While relaying, each hop appends one SNR byte to pkt->path (NOT a hash).  When
// the frame reaches the last hop, Mesh::onRecvPacket() sees offset >= len and
// calls onTraceRecv() — the only place a result can ever be collected.
//
// Response shape (GET /api/trace):
//   {"pending":bool,"ok":bool,"sent":N,"rtt_ms":N,
//    "hops":[{"hash":"..","id":"..","name":"..","snr":F|null},…],
//    "final_snr":F|null}
//
// CLI grammar:
//   trace <hash>[,<hash>...]   each hop 2, 4 or 8 hex digits, all the same size

#pragma once

#include <Arduino.h>

#define MESHOS_TRACE_MAX_HOPS 8
// A trace that has not come back in this time is reported as lost.
#define MESHOS_TRACE_TIMEOUT_MS 30000

struct MeshOSTraceHop {
  uint8_t hash[4];
  uint8_t len;      // 1..4 bytes
  bool    have_snr;
  float   snr;
};

class TraceSession {
public:
  bool start(const char* arg, bool with_return_path, String& reply);

  // Called from MeshOSMesh::onTraceRecv() when the trace comes back.
  //   path_snrs   one SNR byte (quarter dB) per relayed hop
  //   path_hashes the hop hashes that were walked
  //   path_len    number of hash bytes in path_hashes
  void onTraceResult(uint32_t tag, uint32_t auth, uint8_t flags,
                     const uint8_t* path_snrs, const uint8_t* path_hashes,
                     uint8_t path_len, float final_snr);

  void pollRtt();
  bool pending() const { return _pending; }
  String toJson() const;

private:
  MeshOSTraceHop _hops[MESHOS_TRACE_MAX_HOPS];
  int      _n_hops = 0;
  int      _hop_size = 1;        // bytes per hop hash
  bool     _pending = false;
  bool     _ok = false;
  uint32_t _sent = 0;
  uint32_t _rtt_ms = 0;
  float    _final_snr = 0;
  bool     _have_final = false;
  bool     _timed_out = false;   // last trace got no answer
  uint32_t _tag = 0, _auth = 0, _started_ms = 0;
};

extern TraceSession trace_session;
