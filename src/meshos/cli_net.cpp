// MeshNG repeater — CLI: network / storage / clock.
//
// Verbatim replies from the shipped image:
//   get net / net.status  "transport=%s ssid=%s meshos=%s web=%s web.pwd=%s pin=%s id=%s"
//                          (+ " ip=%s" when there is a link)
//   get transport         "> wifi" / "> ble"
//   get wifi.ssid         "> <ssid>"
//   get web               "> on" / "> off"
//   fs.status             "> flash fs used %lu of %lu KB (%d%%)"
//   fs.cleanup            "OK - removed %d leftover file(s) from the chat firmware, %lu KB freed"
//   net.reset             "OK - network prefs cleared, reboot to apply"
//   set wifi.ssid/pwd      "" (silent) ; "OK - ssid cleared (wired only)" when emptied
//   set web on|off        "OK - web panel on" / "OK - web panel off, port 80 released"
//   web.password.*        "OK - web password set" / "…changed, sign in again" / "…clear"
//   get ip                "> %s (%s)"
//   clock                 "%02d:%02d - %d/%d/%d UTC"
//   __time <epoch>        "OK - clock set (was %lu)" / "OK - clock kept (device ahead by %lu s)"
//   start ota             "Started: http://%s/update"

#include "../MyMesh.h"
#include "net.h"

static void replyf(char* reply, const char* fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(reply, 511, fmt, ap);
  va_end(ap);
}

// /meshos_names.bin and the chat firmware's leftovers live in SPIFFS.
static void scanLeftovers(int& files, uint32_t& bytes) {
  files = 0; bytes = 0;
  static const char* LEFT[] = {"/messages.bin", "/messages.tmp", "/messages_v7.tmp",
                               "/messages_v6.bak", "/messages_old.bak", "/wallpaper.png",
                               "/wallpaper.jpg", "/hm.log", "/tiles", "/images", "/rx",
                               "/packet_log", "/com_prefs", "/fw_ota.bin", "/firmware.bin"};
  for (auto n : LEFT) {
    if (!SPIFFS.exists(n)) continue;
    File f = SPIFFS.open(n, "r");
    if (!f) continue;
    files++;
    bytes += f.size();
    f.close();
  }
}

bool MeshOSMesh::cmdNetwork(uint32_t ts, const char* command, char* reply) {
  // ---- net ----
  if (!strcmp(command, "get net") || !strcmp(command, "net.status")) {
    char line[320];
    snprintf(line, sizeof(line),
             "net=%s ssid=%s meshos=%s web=%s web.pwd=%s pin=%s id=%s",
             _cfg.net.wifi_ssid[0] ? "wifi" : "local",
             _cfg.net.wifi_ssid[0] ? _cfg.net.wifi_ssid : "-",
             _cfg.net.observer ? "on" : "off", _cfg.net.web ? "on" : "off",
             _cfg.net.web_pwd[0] ? "web" : "admin", "default", _id_hex);
    String s = line;
    if (net().wifiUp()) { s += " ip="; s += net().ip(); }
    strncpy(reply, s.c_str(), 511);
    reply[511] = 0;
    return true;
  }
  if (!strcmp(command, "get transport")) {
    // Kept for old scripts: there is no switch, "wifi" simply means a network is
    // stored, "local" means radio + USB serial only.
    replyf(reply, "> %s", _cfg.net.wifi_ssid[0] ? "wifi" : "local");
    return true;
  }
  if (!strcmp(command, "get wifi.status")) {
    // One word a caller can branch on, then the detail.  "unconfigured" is a
    // normal resting state, not a failure: with no network name the repeater
    // runs on radio + USB serial alone.
    const char* status;
    if (!_cfg.net.wifi_ssid[0])                 status = "unconfigured";
    else if (net().wifiUp())                    status = "connected";
    else                                        status = "disconnected";

    char line[320];
    snprintf(line, sizeof(line), "> %s", status);
    if (_cfg.net.wifi_ssid[0]) {
      char tail[200];
      snprintf(tail, sizeof(tail), " ssid=%s", _cfg.net.wifi_ssid);
      strncat(line, tail, sizeof(line) - strlen(line) - 1);
      if (net().wifiUp()) {
        snprintf(tail, sizeof(tail), " ip=%s rssi=%d dBm",
                 net().ip().c_str(), (int)WiFi.RSSI());
        strncat(line, tail, sizeof(line) - strlen(line) - 1);
      } else {
        snprintf(tail, sizeof(tail), " reason=%s fails=%lu",
                 net().lastReason(), (unsigned long)net().fails());
        strncat(line, tail, sizeof(line) - strlen(line) - 1);
      }
    } else {
      strncat(line, " (no network set: radio + USB serial only)",
              sizeof(line) - strlen(line) - 1);
    }
    replyf(reply, "%s", line);
    return true;
  }
  if (!strcmp(command, "get wifi.ssid")) {
    replyf(reply, "> %s", _cfg.net.wifi_ssid);
    return true;
  }
  if (!strcmp(command, "get web")) {
    replyf(reply, "> %s", _cfg.net.web ? "on" : "off");
    return true;
  }
  if (!strcmp(command, "eth.status")) {
    // upstream: "ETH: <ip>:<port>" when an Ethernet link is up, otherwise
    // "ETH: not connected".  Heltec V4 has no RJ45, so this always reports the
    // second form — but the command must exist, as the docs list it for repeater
    // firmware.
    if (net().ethUp()) replyf(reply, "ETH: %s:%d", net().ip().c_str(), MESHOS_TCP_CLI_PORT);
    else               replyf(reply, "ETH: not connected");
    return true;
  }
  if (!strcmp(command, "get ip")) {
    if (net().wifiUp()) replyf(reply, "> %s (%s)", net().ip().c_str(), "wifi");
    else replyf(reply, "> - (no network link: transport %s)", _running_tr);
    return true;
  }

  if (!strncmp(command, "set wifi.ssid", 13)) {
    const char* v = command + 13;
    while (*v == ' ') v++;
    strncpy(_cfg.net.wifi_ssid, v, sizeof(_cfg.net.wifi_ssid) - 1);
    _cfg.net.wifi_ssid[sizeof(_cfg.net.wifi_ssid) - 1] = 0;
    if (!_cfg.saveNet()) { replyf(reply, "Err - NOT saved: flash write failed"); return true; }
    // Take effect now: an empty name switches WiFi off, a name (re)joins.  No
    // reboot, no transport switch - the stored SSID is the only control there is.
    net().reconnectWifi(_cfg.net.wifi_ssid, _cfg.net.wifi_pwd);
    if (!*v) replyf(reply, "OK - wifi off, radio + USB serial only");
    else replyf(reply, "OK - joining %s", v);
    return true;
  }
  if (!strncmp(command, "set wifi.pwd", 12)) {
    const char* v = command + 12;
    while (*v == ' ') v++;
    strncpy(_cfg.net.wifi_pwd, v, sizeof(_cfg.net.wifi_pwd) - 1);
    _cfg.net.wifi_pwd[sizeof(_cfg.net.wifi_pwd) - 1] = 0;
    if (!_cfg.saveNet()) { replyf(reply, "Err - NOT saved: flash write failed"); return true; }
    net().reconnectWifi(_cfg.net.wifi_ssid, _cfg.net.wifi_pwd);   // rejoin now, no reboot
    replyf(reply, "OK - password saved, rejoining");
    return true;
  }
  if (!strncmp(command, "set web", 7)) {
    const char* v = command + 7;
    while (*v == ' ') v++;
    if (strcmp(v, "on") && strcmp(v, "off")) { replyf(reply, "Err - on|off"); return true; }
    const bool on = !strcmp(v, "on");
    _cfg.net.web = on;
    if (!_cfg.saveNet()) { replyf(reply, "Err - NOT saved: flash write failed"); return true; }
    // Applies immediately: tickMeshOS() starts or stops the server on the next
    // loop, so there is nothing to wait for and no reboot to schedule.
    if (on) replyf(reply, "OK - web panel on");
    else    replyf(reply, "OK - web panel off, port 80 released");
    return true;
  }

  if (!strcmp(command, "net.reset")) {
    _cfg.resetNet();
    replyf(reply, "OK - network prefs cleared, reboot to apply");
    return true;
  }

  // ---- web password ----
  if (!strncmp(command, "web.password.change ", 21)) {
    char cur[40] = {0}, nw[40] = {0};
    if (sscanf(command + 21, "%39s %39s", cur, nw) < 2) {
      replyf(reply, "Err - usage: web.password.change <current> <new>");
      return true;
    }
    const char* active = _cfg.net.web_pwd[0] ? _cfg.net.web_pwd : getNodePrefs()->password;
    if (strcmp(cur, active)) { replyf(reply, "Err - current password is wrong"); return true; }
    if (strlen(nw) < 4 || strlen(nw) > 32 || strchr(nw, ' ')) {
      replyf(reply, "Err - new password: 4-32 characters, no spaces");
      return true;
    }
    strncpy(_cfg.net.web_pwd, nw, sizeof(_cfg.net.web_pwd) - 1);
    _cfg.saveNet();
    replyf(reply, "OK - web password changed, sign in again");
    return true;
  }
  if (!strncmp(command, "set web.password ", 18)) {
    const char* v = command + 18;
    if (strlen(v) < 4 || strlen(v) > 32 || strchr(v, ' ')) {
      replyf(reply, "Err - password: 4-32 characters, no spaces");
      return true;
    }
    strncpy(_cfg.net.web_pwd, v, sizeof(_cfg.net.web_pwd) - 1);
    _cfg.saveNet();
    replyf(reply, "OK - web password set");
    return true;
  }
  if (!strcmp(command, "web.password.clear")) {
    _cfg.net.web_pwd[0] = 0;
    _cfg.saveNet();
    replyf(reply, "OK - web login uses the repeater admin password again");
    return true;
  }

  // ---- storage ----
  if (!strcmp(command, "fs.status")) {
    size_t total = SPIFFS.totalBytes(), used = SPIFFS.usedBytes();
    uint32_t tkb = total / 1024, ukb = used / 1024;
    replyf(reply, "> flash fs used %lu of %lu KB (%d%%)", (unsigned long)ukb,
           (unsigned long)tkb, (int)(tkb ? (ukb * 100) / tkb : 0));
    return true;
  }
  if (!strcmp(command, "fs.cleanup")) {
    int files = 0; uint32_t bytes = 0;
    scanLeftovers(files, bytes);
    static const char* LEFT[] = {"/messages.bin", "/messages.tmp", "/messages_v7.tmp",
                                "/messages_v6.bak", "/messages_old.bak", "/wallpaper.png",
                                "/wallpaper.jpg", "/hm.log", "/tiles", "/images", "/rx",
                                "/packet_log", "/com_prefs", "/fw_ota.bin", "/firmware.bin"};
    for (auto n : LEFT) SPIFFS.remove(n);
    replyf(reply, "OK - removed %d leftover file(s) from the chat firmware, %lu KB freed",
           files, (unsigned long)(bytes / 1024));
    return true;
  }

  // ---- clock ----
  if (!strcmp(command, "clock")) {
    time_t now = time(nullptr);
    struct tm tm;
    gmtime_r(&now, &tm);
    replyf(reply, "%02d:%02d - %d/%d/%d UTC", tm.tm_hour, tm.tm_min, tm.tm_mday,
           tm.tm_mon + 1, tm.tm_year + 1900);
    return true;
  }
  if (!strncmp(command, "__time ", 7)) {
    uint32_t v = (uint32_t)strtoul(command + 7, nullptr, 10);
    time_t was = time(nullptr);
    if (v < 1600000000u) { replyf(reply, "Err - implausible time %lu", (unsigned long)v); return true; }
    if ((int32_t)(v - (uint32_t)was) > 0) {
      struct timeval tv = { (time_t)v, 0 };
      settimeofday(&tv, nullptr);
      replyf(reply, "OK - clock set (was %lu)", (unsigned long)was);
    } else if (net().clockSynced()) {
      replyf(reply, "OK - clock kept (NTP-synced, phone %+ld s)", (long)(v - (uint32_t)was));
    } else {
      replyf(reply, "OK - clock kept (device ahead by %lu s)", (unsigned long)(was - v));
    }
    return true;
  }

  if (!strcmp(command, "start ota")) {
    // legacy OTA page, reachable while WiFi is up
    String ip = net().ip();
    replyf(reply, "Started: http://%s/update", ip.length() ? ip.c_str() : "192.168.4.1");
    return true;
  }

  return false;
}
