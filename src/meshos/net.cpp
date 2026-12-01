#include "net.h"
#include "../MyMesh.h"

// MeshOSNet is owned by MeshOSMesh.  Subsystems that are not members of that
// class (observer, web) reach it through this pointer, which main.cpp binds
// once the mesh object exists.  A second MeshOSNet instance here would report its
// own empty state — that is what made "clock" read "set" while NTP was synced.
MeshOSNet* g_mesh_net = nullptr;


static const char* NTP1 = "pool.ntp.org";
static const char* NTP2 = "time.google.com";

// WiFi disconnect reason -> the wording the fork's diagnostics use.
static const char* reasonName(uint8_t r) {
  switch (r) {
    case 200: return "beacon timeout";
    case 201: return "no AP found";
    case 202: return "auth failed";
    case 203: return "assoc failed";
    case 204: return "handshake timeout";
    case 205: return "connection failed";
    case 8:   return "deauthed";
    case 2:   return "auth expired";
    case 14:  return "MIC failure";
    case 3:   return "we closed";
    case 6:   return "no answer";
    default:  return "link lost";
  }
}

void MeshOSNet::begin(const char* ssid, const char* pwd, const char* admin_pass,
                      const char* node_id_hex) {
  strncpy(_ssid, ssid ? ssid : "", sizeof(_ssid) - 1);
  strncpy(_pwd, pwd ? pwd : "", sizeof(_pwd) - 1);
  strncpy(_admin_pass, admin_pass ? admin_pass : "", sizeof(_admin_pass) - 1);
  snprintf(_ap_ssid, sizeof(_ap_ssid), "MeshNG repeater %s", node_id_hex ? node_id_hex : "");
  _started_ms = millis();
  _last_join_ms = _started_ms;

  // The 2.4 GHz front end is either BLE or WiFi, never both: switching the
  // radio mode before the stack is initialised aborts tcpip, so the mode is set
  // first and only then the event handler is attached.
  WiFi.persistent(false);
  WiFi.mode(WIFI_STA);
  WiFi.setAutoReconnect(true);

  if (_ssid[0] == 0) {
    Serial.println("WiFi: no SSID stored (wired only)");
    _st.last_reason = "inactive";
    return;
  }


  WiFi.onEvent([this](WiFiEvent_t ev, WiFiEventInfo_t info) {
    if (ev == ARDUINO_EVENT_WIFI_STA_GOT_IP) {
      _st.ups++;
      if (_st.down_since_ms) {
        uint32_t d = (millis() - _st.down_since_ms) / 1000;
        if (d > _st.longest_down_s) _st.longest_down_s = d;
        _st.down_since_ms = 0;
      }
      Serial.printf("WiFi: up, %s\n", WiFi.localIP().toString().c_str());
    } else if (ev == ARDUINO_EVENT_WIFI_STA_DISCONNECTED) {
      if (!_st.down_since_ms) _st.down_since_ms = millis();
      _st.drops++;
      _st.last_reason = reasonName(info.wifi_sta_disconnected.reason);
      // A silent disconnect is undiagnosable in the field; log the first few.
      if (_st.drops <= 5) {
        Serial.printf("WiFi: disconnected (%u) - %s\n",
                      (unsigned)info.wifi_sta_disconnected.reason, _st.last_reason);
      }
    }
  });

  join();
}

// An SSID is a display name, not a key: "OpenWrt-2G" and "OpenWRT-2G" are the
// same network.  The ESP32 driver disagrees - it compares the SSID byte for byte
// and answers "no AP found" for any case mismatch, which is indistinguishable
// from being out of range.  Resolve the stored name against what the radio can
// actually hear and connect with the AP's own spelling.
bool MeshOSNet::resolveSsid(char* out, size_t max_len) {
  strncpy(out, _ssid, max_len - 1);
  out[max_len - 1] = 0;
  if (!_ssid[0]) return false;

  int n = WiFi.scanNetworks(false, false);
  bool found = false;
  for (int i = 0; i < n; i++) {
    if (WiFi.SSID(i).equalsIgnoreCase(_ssid)) {
      strncpy(out, WiFi.SSID(i).c_str(), max_len - 1);
      out[max_len - 1] = 0;
      found = true;
      break;
    }
  }
  WiFi.scanDelete();
  return found;
}

void MeshOSNet::join() {
  // SSID is safe to print; the password never goes to the log, only its length,
  // which is what tells a saved-but-empty password apart from a wrong one.
  char real[33];
  if (resolveSsid(real, sizeof(real))) {
    if (strcmp(real, _ssid) != 0) {
      Serial.printf("WiFi: SSID \"%s\" matched \"%s\" (case differs)\n", _ssid, real);
    }
    // Keep the resolved spelling so a later reconnect skips the scan.
    strncpy(_ssid, real, sizeof(_ssid) - 1);
    _ssid[sizeof(_ssid) - 1] = 0;
  } else {
    Serial.printf("WiFi: SSID \"%s\" not visible, joining anyway\n", _ssid);
  }

  Serial.printf("WiFi: joining %s (pwd len %u)\n", _ssid, (unsigned)strlen(_pwd));
  WiFi.begin(_ssid, _pwd);
  _last_join_ms = millis();
}

void MeshOSNet::reconnectWifi(const char* ssid, const char* pwd) {
  // Apply changed credentials without a restart.  The caller has already written
  // the caller passes them in.  Copying into the live buffers and clearing the
  // attempt timestamp is enough: loop() issues the next join within a second, and
  // join() resolves the SSID against the scan (case-insensitive).
  strncpy(_ssid, ssid ? ssid : "", sizeof(_ssid) - 1);
  _ssid[sizeof(_ssid) - 1] = 0;
  strncpy(_pwd, pwd ? pwd : "", sizeof(_pwd) - 1);
  _pwd[sizeof(_pwd) - 1] = 0;
  _last_join_ms = 0;
  _st.last_reason = _ssid[0] ? "rejoining" : "inactive";

  if (_ssid[0] == 0) {
    // Turning WiFi off: release the radio so the front end is free.
    WiFi.disconnect(true, true);
    WiFi.mode(WIFI_OFF);
    _ap_on = false;
  }
}

void MeshOSNet::openAp() {
  if (_ap_on || _ssid[0] == 0) return;
  _ap_on = true;
  WiFi.mode(WIFI_AP_STA);
  const char* pass = strlen(_admin_pass) >= 8 ? _admin_pass : nullptr;
  WiFi.softAP(_ap_ssid, pass);
  Serial.printf("NET: no WiFi after %lus - fallback AP '%s' %s (%s), web on http://%s/\n",
                (unsigned long)((millis() - _started_ms) / 1000), _ap_ssid,
                pass ? "WPA2, admin password" : "open", _st.last_reason,
                WiFi.softAPIP().toString().c_str());
}

void MeshOSNet::loop(MeshOSMesh* mesh) {
  uint32_t now = millis();

  // No fallback access point, by design.  If the stored network cannot be joined
  // the repeater keeps working on radio + USB serial; silently starting an AP
  // would advertise an SSID nobody asked for and steal airtime from LoRa.  The
  // reason is reported through get wifi.status instead.
  //
  // Retry every MESHOS_WIFI_RETRY_S while down (autoReconnect handles the fast
  // case).  Fifteen seconds matches MeshCoreTel-firmware and is short enough that
  // a router reboot is invisible, long enough not to hammer the front end.
  if (_ssid[0] && !wifiUp() && now - _last_join_ms > MESHOS_WIFI_RETRY_S * 1000UL) {
    _st.fails++;
    join();
  }

  // TCP CLI on port 23, password-protected with the web password
  if (wifiUp()) {
    if (!_tcp) {
      _tcp = new WiFiServer(MESHOS_TCP_CLI_PORT);
      _tcp->begin();
      _tcp->setNoDelay(true);
      Serial.printf("NET: up (%s) - CLI on tcp/%d%s\n", WiFi.localIP().toString().c_str(),
                    MESHOS_TCP_CLI_PORT, mesh->web().running() ? ", web on :80" : "");
    }
    tcpCliLoop(mesh);
  }

  // NTP: keep asking until a fresh answer arrives, then refresh hourly.
  // configTime() only starts a background SNTP task — it does not block and it
  // silently fails if DNS or the link is not ready yet, so a single call per hour
  // left the clock at 1970 forever.
  //
  // The clock can also be *stale but plausible*: the RTC or the last NVS write
  // holds whatever time the board last knew, so "time() > 1.6e9" is not proof of
  // a sync.  We therefore track whether SNTP itself answered since boot.
  if (wifiUp()) {
    if (!_ntp_ok && now - _last_ntp_ms > 15000UL) {
      _last_ntp_ms = now;
      _sntp_asked_ms = now;
      configTime(0, 0, NTP1, NTP2);
    } else if (_ntp_ok && now - _last_ntp_ms > 3600000UL) {
      _last_ntp_ms = now;
      _sntp_asked_ms = now;
      configTime(0, 0, NTP1, NTP2);
    }

    time_t t = time(nullptr);
    // "fresh" means the value changed after we asked, not merely that it looks
    // like a real date.
    if (!_ntp_ok && t > 1600000000 && _sntp_asked_ms &&
        now - _sntp_asked_ms < 60000UL && (time_t)_sntp_seen != t) {
      _sntp_seen = (uint32_t)t;
      _ntp_ok = true;
      Serial.printf("NET: clock set from NTP (%lu)\n", (unsigned long)t);
    } else if (_ntp_ok) {
      _sntp_seen = (uint32_t)t;
    }
  }
}

// The TCP CLI keeps a single session: it prints "Password: ", accepts the web
// password, then runs commands line by line, answering "  -> OK" / "  -> ...".
void MeshOSNet::tcpCliLoop(MeshOSMesh* mesh) {
  if (!_cli_client || !_cli_client.connected()) {
    _cli_authed = false;              // a dropped session does not stay signed in
    _cli_auth_started = 0;
    if (_tcp->hasClient()) {
      WiFiClient c = _tcp->available();
      if (c) {
        _cli_client = c;
        _cli_client.setTimeout(120);
        _cli_authed = false;          // every connection authenticates again
        _cli_auth_started = 0;
        _cli_client.println("MeshNG repeater CLI");
        _cli_client.print("Password: ");
      }
    }
    return;
  }

  if (!_cli_client.available()) return;
  String line = _cli_client.readStringUntil('\n');
  line.trim();
  if (!_cli_authed) {
    if (line.length() == 0) return;
    if (_cli_auth_started == 0) _cli_auth_started = millis();
    if (millis() - _cli_auth_started > 30000) {
      _cli_client.println("  -> Err - sign-in timed out");
      _cli_client.stop();
      _cli_authed = false;
      _cli_auth_started = 0;
      return;
    }
    bool ok = mesh->web().checkLogin("admin", line);
    if (!ok) {
      Serial.println("TCP CLI: wrong password");
      _cli_client.println("  -> Err - wrong password");
    } else {
      Serial.println("TCP CLI: signed in");
      _cli_client.println("  -> OK - signed in");
      _cli_authed = true;
    }
    _cli_auth_started = 0;
    return;
  }

  String reply = mesh->runCliCommand(line.c_str());
  _cli_client.println(reply.length() ? ("  -> " + reply) : String("  -> OK"));
  if (line == "reboot") { delay(300); ESP.restart(); }
}

String MeshOSNet::ip() const {
  if (wifiUp()) return WiFi.localIP().toString();
  if (_ap_on) return WiFi.softAPIP().toString();
  return "";
}

void MeshOSNet::setFromApp(uint32_t epoch) {
  time_t was = time(nullptr);
  if (epoch > (uint32_t)was + 5) {
    struct timeval tv = { (time_t)epoch, 0 };
    settimeofday(&tv, nullptr);
    Serial.printf("APP: clock set from the app (%lu, was %lu)\n",
                  (unsigned long)epoch, (unsigned long)was);
    _ntp_ok = true;
  }
}

void MeshOSNet::reconnectNow() {
  _last_join_ms = 0;
  _st.fails++;
  join();
}

void MeshOSNet::dropForTest() {
  // the CLI replies first, then the link drops and the loop reconnects
  WiFi.disconnect();
  _last_join_ms = millis() - 25000;   // next loop() retries in ~5 s
}
