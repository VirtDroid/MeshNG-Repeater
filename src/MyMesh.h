// MeshNG repeater — MeshOSMesh.
//
// The node object is upstream's repeater (examples/simple_repeater/MyMesh.h @
// MeshCore repeater-v1.17.1) *extended*, not copied: forwarding policy, adverts,
// ACL, regions, telemetry, the neighbour table and the whole CommonCLI come from
// the base class, and the MeshOS fork adds its layer on top — transports, web UI,
// HTTP API, block lists, guards, packet log, graph, finder, trace, OTA,
// observer, OLED screens.
//
// A MeshCore update therefore stays a drop-in replacement of the vendored tree.

#pragma once

#include <Arduino.h>

// Upstream repeater as a pinned submodule (see .gitmodules), unmodified.
#include "../upstream/examples/simple_repeater/MyMesh.h"
#include "meshos/web_page.h"

#include "meshos/config.h"
#include "meshos/blocklist.h"
#include "meshos/guards.h"
#include "meshos/netgraph.h"
#include "meshos/finder.h"
#include "meshos/trace.h"
#include "meshos/packetlog.h"
#include "meshos/web.h"
#include "meshos/net.h"
#include "meshos/observer.h"

#ifndef MESHOS_PACKET_LOG_FILE
  #define MESHOS_PACKET_LOG_FILE "/packet_log"
#endif

// MeshOS: the fork's node object.
class MeshOSMesh : public ::MyMesh {
public:
  MeshOSMesh(mesh::MainBoard& board, mesh::Radio& radio, mesh::MillisecondClock& ms,
             mesh::RNG& rng, mesh::RTCClock& rtc, mesh::MeshTables& tables);

  void bootInit(FILESYSTEM* fs);   // identity: load or generate
  void begin(FILESYSTEM* fs);
  void loop();

  // ---- overrides that add MeshOS behaviour ----
  // Block-list enforcement.  The stock firmware drops a blocked channel or entry
  // repeater *instead of retransmitting it* ("OK - channel %02X blocked (not
  // repeated)").  We used to only set a flag for the packet log, so nothing was
  // actually stopped — the button looked like it worked and did nothing.
  bool allowPacketForward(const mesh::Packet* packet) override;
  const char* getFirmwareVer() { return "MeshNG repeater " MESHOS_VERSION; }
  const char* getBuildDate()   { return MESHOS_BUILD_DATE; }
  void savePrefs();
  void handleCommand(uint32_t sender_timestamp, char* command, char* reply);

  void logRx(mesh::Packet* pkt, int len, float score);
  void logTx(mesh::Packet* pkt, int len);
  void logTxFail(mesh::Packet* pkt, int len);
  void logRxRaw(float snr, float rssi, const uint8_t raw[], int len);
  void onAdvertRecv(mesh::Packet* packet, const mesh::Identity& id, uint32_t timestamp,
                    const uint8_t* app_data, size_t app_data_len);
  // Control frames: a discovery answer lands here, and this is the only place it
  // can be handed to the Finder (upstream just calls putNeighbour()).
  void onControlDataRecv(mesh::Packet* packet) override;
  // Packet Filter CLI (`filter ...`); see cli_filter.cpp.
  bool cmdFilter(const char* arg, char* reply);
  // Packet Filter REST surface (src/meshos/filter_api.cpp).
  String apiFilter();
  String apiFilterAction(const String& action, const String& a1, const String& a2,
                         const String& a3, const String& a4);
  // ACL contacts bypass the packet filter.  Upstream keeps its ClientACL
  // private, and patching upstream is what we are getting away from, so this
  // layer loads its own copy from the same /s_contacts file (see begin()).
  ClientACL& aclRef() { return _acl; }
  ClientACL _acl;

  // ---- MeshOS entry points ----
  String runCliCommand(const char* cmd);

  String apiHello();
  String apiStatus();
  String apiPrefs();
  String apiChannels();
  String apiRegions();

  // ---- MeshOS state ----
  MeshOSConfig&   config()    { return _cfg; }
  MeshOSNetPrefs& netPrefs()  { return _cfg.net; }
  BlockList&      blocks()    { return _blocks; }
  MeshOSWeb&      web()       { return _web; }
  MeshOSNet&      net()       { return _net; }
  // The API and CLI must read the instance the mesh actually drives; a second
  // global MeshOSNet would report its own (empty) state — that is why the clock
  // showed "set" while the running instance had NTP synced.
  MeshOSNet&      netGlobal() { return _net; }
  MeshOSObserver& observer()  { return _observer; }
  NetGraph&       graph()     { return net_graph; }
  Finder&         finderSvc() { return ::finder; }
  TraceSession&   traceSvc()  { return trace_session; }
  PacketLog&      packetLog() { return ::packet_log; }

  NodePrefs*  prefs() { return getNodePrefs(); }
  FILESYSTEM* fsPtr() { return _fs_ptr; }
  void        upstreamCommand(uint32_t ts, char* command, char* reply);   // upstream repeater CLI

  // upstream state MeshOS exposes read-only for the API
  uint32_t rxErrors() const;
  // Small accessors the MQTT observer needs for its status payload.
  uint32_t getOutboundTotal() { return _mgr->getOutboundTotal(); }
  int freePacketCount() const { return _mgr->getFreeCount(); }
  int outboundPacketCount() const { return _mgr->getOutboundTotal(); }
  uint16_t errFlagsNow() const;   // Dispatcher::_err_flags, protected there
  int      regionCount();
  // True when the "*" root region allows plain (unscoped) floods.
  bool     unscopedFloodAllowed();
  // Name of the region flagged as home ("*" when unset), for the OLED screen.
  void     homeRegionName(char* out, int max_len);
  bool     regionDefaultSet();
  int      regionExportTree(char* dest, int max_len);
  int      regionDefaultName(char* dest, int max_len);   // "" when unset
  int      regionRootFlood(char* dest, int max_len);     // "yes"/"no"
  int      regionExportFlat(char* dest, int max_len);   // "get regions" form
  const char* adminPassword() { return getNodePrefs()->password; }
  const char* idHex() const { return _id_hex; }
  uint8_t     idFirstByte() const { return self_id.pub_key[0]; }
  // Public key + the upstream packet-hash formula, for the MQTT observer.
  const uint8_t* selfPubKey() const { return self_id.pub_key; }
  // "MeshNG Repeater <XXXXXX>" for a node that has never been configured.
  const char* autoNodeName();
  static void packetHashOf(const uint8_t* raw, int raw_len, uint8_t* out);
  void        publicKeyHex(String& out) const;

  bool sendDiscover();
  bool sendTraceRequest(const void* hops, int n_hops, int hop_size, bool with_return,
                        uint32_t tag, uint32_t auth);
  // Mesh's hook: the only place a trace answer can be collected.  Without this
  // override every TRACE result was silently dropped.
  void onTraceRecv(mesh::Packet* packet, uint32_t tag, uint32_t auth_code,
                   uint8_t flags, const uint8_t* path_snrs,
                   const uint8_t* path_hashes, uint8_t path_len) override;
  void signWithNodeKey(const uint8_t* msg, size_t len, uint8_t* sig) const;
  void startTransport();

  uint32_t uptimeSecs() const;
  uint32_t txFlood()  const { return getNumSentFlood(); }
  uint32_t txDirect() const { return getNumSentDirect(); }
  uint32_t rxFlood()  const { return getNumRecvFlood(); }
  uint32_t rxDirect() const { return getNumRecvDirect(); }
  uint32_t chanCount(uint8_t h) const { return _chan_count[h]; }
  uint32_t typeCount(int i) const { return (i >= 0 && i < 5) ? _type_count[i] : 0; }
  const uint32_t* entryCounts() const { return _entry_count; }

  uint32_t _chan_count[256] = {0};
  uint32_t _entry_count[256] = {0};
  uint32_t _type_count[5] = {0};

private:
  MeshOSConfig   _cfg;
  BlockList      _blocks;
  MeshOSWeb      _web;
  MeshOSNet      _net;
  MeshOSObserver _observer;

  char     _id_hex[9] = {0};
  String   _pub_hex;
  const char* _running_tr = "local";
  uint32_t _next_noise_s = 0;

  FILESYSTEM* _fs_ptr = nullptr;
  uint32_t _boot_ms = 0, _last_ms = 0, _up_ms = 0;

  bool cmdMeshOS(uint32_t ts, const char* command, char* reply);
  bool cmdBlockLists(uint32_t ts, const char* command, char* reply);
  bool cmdNetwork(uint32_t ts, const char* command, char* reply);
  bool cmdDiagnostics(uint32_t ts, const char* command, char* reply);

  void tickMeshOS();
};

extern MeshOSMesh* meshos_mesh_instance;
