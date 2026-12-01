// MeshNG repeater — network transports.
//
// Recovered behaviour (log strings from the shipped image):
//   "NET: first run - inherited WiFi '%s' from the companion prefs, transport %s"
//   "WiFi: joining %s" / "WiFi: no SSID stored (wired only)" / "WiFi: up, %s"
//   "NET: no WiFi after %lus - fallback AP '%s' %s (%s), web on http://%s/"
//     — the fallback AP opens after two minutes, is named
//       "MeshNG repeater <ID>" and uses the admin password when it is >= 8
//       characters, otherwise it is open.
//   "NET: up (%s%s%s) - CLI on tcp/%d%s"
//   "NET: clock set from NTP (%lu, was %lu)"   (pool.ntp.org, time.google.com)
//   "down %s in all, longest %s", "drops %u, failed attempts while down %u,
//    back up %u", and the reasons: link lost, we closed, no answer,
//    instant passed, MIC failure, phone closed, deauthed, no AP found,
//    beacon timeout, handshake timeout, auth expired, assoc failed,
//    auth failed, connection failed, inactive, never started.
//   Ethernet works in both BLE and WiFi mode (CH390 / RAK13800 add-on boards).

#pragma once

#include <Arduino.h>
#include <WiFi.h>
#include <time.h>

#define MESHOS_TCP_CLI_PORT  23
// How often a failed join is retried.  A missing network is not an error: the
// repeater keeps running on radio + USB serial and simply tries again later.
#define MESHOS_WIFI_RETRY_S  15

struct MeshOSWifiStats {
  uint32_t ups = 0;
  uint32_t drops = 0;
  uint32_t fails = 0;
  uint32_t down_s = 0;
  uint32_t longest_down_s = 0;
  uint32_t down_since_ms = 0;        // 0 = up
  const char* last_reason = "never started";
};

class MeshOSMesh;   // for the TCP CLI handler

class MeshOSNet {
public:
  void begin(const char* ssid, const char* pwd, const char* admin_pass, const char* node_id_hex);
  void loop(MeshOSMesh* mesh);

  bool wifiUp() const { return WiFi.status() == WL_CONNECTED; }
  bool apUp()   const { return _ap_on; }
  // Why the last join failed ("no AP found", "auth failed", ...) and how many
  // attempts have been made since boot - shown by "get wifi.status".
  const char* lastReason() const { return _st.last_reason ? _st.last_reason : ""; }
  uint32_t    fails()      const { return _st.fails; }

  // Drop the current link and rejoin on the next loop() using the stored SSID and
  // password.  Called when credentials change so they take effect immediately
  // instead of at the next reboot.
  void reconnectWifi(const char* ssid, const char* pwd);
  bool ethUp()  const { return _eth_up; }
  bool ethPresent() const { return false; }   // Heltec V4 has no RJ45

  String ip() const;
  int    rssi() const { return wifiUp() ? WiFi.RSSI() : 0; }
  const char* ssid() const { return _ssid; }
  const MeshOSWifiStats& stats() const { return _st; }

  bool clockSynced() const { return _ntp_ok; }
  const char* clockSource() const {
    if (_ntp_ok) return "ntp";
    return time(nullptr) > 1600000000 ? "set" : "unset";
  }
  void setFromApp(uint32_t epoch);     // never moves the clock backwards

  void reconnectNow();
  void dropForTest();

  // filled by MyMesh::begin()
  void setWebCallback(void (*cb)(WiFiClient&)) { _tcp_cb = cb; }

private:
  char _ssid[33] = {0};
  char _pwd[65] = {0};
  char _admin_pass[16] = {0};
  char _ap_ssid[40] = {0};
  bool _ap_on = false;
  bool _eth_up = false;
  uint32_t _started_ms = 0;
  bool _ntp_ok = false;
  uint32_t _last_ntp_ms = 0;
  uint32_t _sntp_asked_ms = 0;
  uint32_t _sntp_seen = 0;
  uint32_t _last_join_ms = 0;
  MeshOSWifiStats _st;
  WiFiServer* _tcp = nullptr;
  WiFiClient _cli_client;
  // Per-session CLI state.  These used to be function-static, which leaked
  // across sessions: once anyone signed in, every later connection was
  // treated as authenticated - no password prompt, full access.
  bool       _cli_authed = false;
  uint32_t   _cli_auth_started = 0;
  void (*_tcp_cb)(WiFiClient&) = nullptr;

  void join();
  // Matches the stored SSID against the scan results, case-insensitively, and
  // copies the AP's own spelling into out.  Returns false if not heard.
  bool resolveSsid(char* out, size_t max_len);
  void openAp();
  void tcpCliLoop(MeshOSMesh* mesh);
};

// Bound to the mesh-owned instance in main.cpp.
extern MeshOSNet* g_mesh_net;
// Alias used by subsystems that are not MeshOSMesh members.
#define mesh_net (*g_mesh_net)
