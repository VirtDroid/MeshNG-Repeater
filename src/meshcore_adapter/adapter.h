// MeshNG repeater — MeshCore adapter.
//
// The fork reuses upstream simple_repeater logic without copying it: this
// header declares the handful of upstream behaviours MyMesh calls into, and
// src/meshcore_adapter/adapter.cpp binds them to the vendored MeshCore tree.
//
// Keeping the boundary explicit means a MeshCore update is a drop-in
// replacement of src/MeshCore-upstream/, not a merge conflict in MyMesh.cpp.

#pragma once

#include <Arduino.h>
#include <Mesh.h>

class MeshOSMesh;

// Upstream repeater behaviour, exposed with a MeshOS entry point.
void meshcore_cli_handle(MeshOSMesh* mesh, uint32_t sender_timestamp, char* command, char* reply);

bool meshcore_allow_forward(MeshOSMesh* mesh, const mesh::Packet* packet);
bool meshcore_filter_recv_flood(MeshOSMesh* mesh, mesh::Packet* packet);
void meshcore_on_advert(MeshOSMesh* mesh, mesh::Packet* packet, const mesh::Identity& id,
                        uint32_t timestamp, const uint8_t* app_data, size_t app_data_len);

int  meshcore_calc_rx_delay(MeshOSMesh* mesh, float score, uint32_t air_time);
uint32_t meshcore_retransmit_delay(MeshOSMesh* mesh, const mesh::Packet* packet);
uint32_t meshcore_direct_retransmit_delay(MeshOSMesh* mesh, const mesh::Packet* packet);

// The upstream repeater's own command handler (regions, ACL, telemetry, radio,
// node settings) — reached after the MeshOS commands declined the input.
void meshcore_repeater_command(MeshOSMesh* mesh, uint32_t sender_timestamp, char* command, char* reply);

// Upstream repeater helpers MeshOS reuses.
void meshcore_send_discover(MeshOSMesh* mesh);       // sendNodeDiscoverReq()
