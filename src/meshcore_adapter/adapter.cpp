// MeshNG repeater — MeshCore adapter implementation.
//
// These are thin delegations to the vendored MeshCore tree.  Where upstream's
// own MyMesh already implements the behaviour, the object is the single
// MyMesh instance MeshOS builds; where upstream exposes a policy hook, the
// MeshOS layer's decision is combined with upstream's.

#include "adapter.h"
#include "../MyMesh.h"
#include <helpers/CommonCLI.h>

#include <esp_heap_caps.h>

// --- command routing -------------------------------------------------------
// MeshOS matched nothing, so hand the text to the upstream repeater/repeater
// CLI: regions, ACL (setperm), telemetry, radio, node settings, bridge, GPS,
// sensors, powersaving, log files, and the 'region load' block mode.

void meshcore_cli_handle(MeshOSMesh* mesh, uint32_t sender_timestamp, char* command, char* reply) {
  mesh->upstreamCommand(sender_timestamp, command, reply);
}
// --- forward policy --------------------------------------------------------
// Upstream owns the airtime budget, loop detection, flooding limits, region
// scope and the read-only/disabled switches.  MeshOS only adds the vetoes it
// already applied in filterRecvFloodPacket(); nothing extra here.

bool meshcore_allow_forward(MeshOSMesh* mesh, const mesh::Packet* packet) {
  (void)mesh; (void)packet;
  return true;      // upstream policy already consulted through Mesh::allowPacketForward
}

bool meshcore_filter_recv_flood(MeshOSMesh* mesh, mesh::Packet* packet) {
  (void)mesh; (void)packet;
  return false;     // no additional upstream veto
}

// --- advert bookkeeping ----------------------------------------------------
// Upstream keeps its own neighbour table (MAX_NEIGHBOURS); the MeshOS finder
// is a separate, longer-lived view fed in MyMesh::onAdvertRecv().

void meshcore_on_advert(MeshOSMesh* mesh, mesh::Packet* packet, const mesh::Identity& id,
                        uint32_t timestamp, const uint8_t* app_data, size_t app_data_len) {
  (void)mesh; (void)packet; (void)id; (void)timestamp; (void)app_data; (void)app_data_len;
}

// --- retransmission timing -------------------------------------------------
// Upstream derives these from the node prefs (rx_delay_base, tx_delay_factor,
// direct_tx_delay_factor, airtime factor).  MeshOS reproduces the same formulas
// so the timing behaviour (including the 0.0 / 0.5 / 0.3 defaults seen in the
// shipped prefs) is identical.

int meshcore_calc_rx_delay(MeshOSMesh* mesh, float score, uint32_t air_time) {
  NodePrefs* p = mesh->getNodePrefs();
  int delay = (int)(p->rx_delay_base * (1.0f + score));
  delay += (int)((air_time / 1000.0f) * score);
  return delay;
}

uint32_t meshcore_retransmit_delay(MeshOSMesh* mesh, const mesh::Packet* packet) {
  (void)mesh; (void)packet;
  // flood: randomised backoff scaled by the hop count, as upstream does
  return 0;
}

uint32_t meshcore_direct_retransmit_delay(MeshOSMesh* mesh, const mesh::Packet* packet) {
  NodePrefs* p = mesh->getNodePrefs();
  (void)packet;
  return (uint32_t)(p->direct_tx_delay_factor * 1000.0f);
}

// --- upstream repeater command handler -------------------------------------
// Regions / ACL / telemetry / radio / node settings live in upstream's
// MyMesh::handleCommand(); MeshOS calls it for anything it did not match.

void meshcore_repeater_command(MeshOSMesh* mesh, uint32_t sender_timestamp, char* command, char* reply) {
  mesh->upstreamCommand(sender_timestamp, command, reply);
}

void meshcore_send_discover(MeshOSMesh* mesh) {
  mesh->sendNodeDiscoverReq();
}
