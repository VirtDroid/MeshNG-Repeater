// MeshNG repeater — configuration persistence.
//
// File formats recovered from the shipped image (see config.h).

#include "config.h"

#include <string.h>

// ------------------------------------------------------------ net prefs ----

// Factory state, matching a freshly flashed node's /meshos_net.json:
// no WiFi configured (radio + USB serial), web on, observer off, guard on, public channel on.
void MeshOSNetPrefs::defaults() {
  memset(this, 0, sizeof(*this));
  transport   = 0;                 // legacy, unused
  web         = true;
  near_guard  = true;
  strncpy(mqtt_iata,   MESHOS_MQTT_DEF_IATA,   sizeof(mqtt_iata) - 1);
  strncpy(mqtt_broker, MESHOS_MQTT_DEF_BROKER, sizeof(mqtt_broker) - 1);
  strncpy(mqtt_user,   MESHOS_MQTT_DEF_USER,   sizeof(mqtt_user) - 1);
  strncpy(mqtt_pass,   MESHOS_MQTT_DEF_PASS,   sizeof(mqtt_pass) - 1);

}

// ---------------------------------------------------------------- helpers ---

namespace {

bool readFile(const char* name, String& out) {
  File f = SPIFFS.open(name, "r");
  if (!f) return false;
  out.reserve(f.size() + 1);
  while (f.available()) out += (char)f.read();
  f.close();
  return true;
}

// The files are machine-written and keys are unique, so a plain search is
// adequate — the original firmware does the same on a memory-constrained device.
const char* findKey(const String& s, const char* key, int from = 0) {
  String pat = String(key) + ":";
  int i = s.indexOf(pat, from);
  return i < 0 ? nullptr : s.c_str() + i + pat.length();
}

bool readStr(const char* p, char* dst, size_t max_len) {
  if (!p) return false;
  while (*p == ' ' || *p == ':') p++;
  const char* a;
  const char* b;
  if (*p == '"') {
    a = p + 1;
    b = strchr(a, '"');
    if (!b) return false;
  } else {
    a = p;
    b = a;
    while (*b && *b != ',' && *b != '}') b++;
    while (b > a && b[-1] == ' ') b--;
  }
  size_t n = (size_t)(b - a);
  if (n >= max_len) n = max_len - 1;
  memcpy(dst, a, n);
  dst[n] = 0;
  return true;
}

long readLong(const String& s, const char* key, long dflt, int from = 0) {
  char buf[32];
  if (!readStr(findKey(s, key, from), buf, sizeof(buf))) return dflt;
  return atol(buf);
}

bool readBool(const String& s, const char* key, bool dflt, int from = 0) {
  char buf[8];
  if (!readStr(findKey(s, key, from), buf, sizeof(buf))) return dflt;
  return buf[0] == 't' || buf[0] == '1';
}

void appendEsc(String& o, const char* s, size_t max_len) {
  for (size_t i = 0; i < max_len && s[i]; i++) {
    char c = s[i];
    if (c == '"' || c == '\\') o += '\\';
    o += c;
  }
}

void appendHex(String& o, const uint8_t* b, size_t n) {
  static const char* H = "0123456789abcdef";
  for (size_t i = 0; i < n; i++) { o += H[b[i] >> 4]; o += H[b[i] & 15]; }
}

int nib(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

bool hexToBytes(const char* s, size_t s_len, uint8_t* out, size_t n) {
  if (s_len < n * 2) return false;
  for (size_t i = 0; i < n; i++) {
    int hi = nib(s[i * 2]), lo = nib(s[i * 2 + 1]);
    if (hi < 0 || lo < 0) return false;
    out[i] = (uint8_t)((hi << 4) | lo);
  }
  return true;
}

}  // namespace

// ------------------------------------------------------------- net prefs ----

bool MeshOSConfig::loadNet() {
  net.defaults();
  String s;
  if (!readFile(MESHOS_NET_FILE, s)) {
    Serial.printf("NET: no %s yet, using defaults\n", MESHOS_NET_FILE);
    return false;
  }
  net.transport   = (uint8_t)readLong(s, "transport", 0);   // legacy, ignored
  readStr(findKey(s, "wifi_ssid"), net.wifi_ssid, sizeof(net.wifi_ssid));
  readStr(findKey(s, "wifi_pwd"),  net.wifi_pwd,  sizeof(net.wifi_pwd));
  net.web         = readBool(s, "web", true);
  readStr(findKey(s, "web_pwd"), net.web_pwd, sizeof(net.web_pwd));
  net.configured  = readBool(s, "configured", false);
  net.observer    = readBool(s, "observer", false);
  readStr(findKey(s, "mqtt_iata"),   net.mqtt_iata,   sizeof(net.mqtt_iata));
  readStr(findKey(s, "mqtt_broker"), net.mqtt_broker, sizeof(net.mqtt_broker));
  // Only overwrite the defaults when the file actually carries a value: a blank
  // "mqtt_user":"" (what saveNet writes for an untouched config) used to wipe the
  // built-in credentials, so the broker answered rc=5 "not authorised".
  {
    char v[80];
    if (readStr(findKey(s, "mqtt_user"), v, sizeof(v)) && v[0])
      strncpy(net.mqtt_user, v, sizeof(net.mqtt_user) - 1);
    if (readStr(findKey(s, "mqtt_pass"), v, sizeof(v)) && v[0])
      strncpy(net.mqtt_pass, v, sizeof(net.mqtt_pass) - 1);
  }
  // an empty file (first boot) leaves the defaults from defaults() untouched
  if (!net.mqtt_broker[0]) strncpy(net.mqtt_broker, MESHOS_MQTT_DEF_BROKER, sizeof(net.mqtt_broker) - 1);
  if (!net.mqtt_iata[0])   strncpy(net.mqtt_iata,   MESHOS_MQTT_DEF_IATA,   sizeof(net.mqtt_iata) - 1);
  net.near_guard  = readBool(s, "near_guard", true);
  net.setup_done  = readBool(s, "setup_done", false);
  net.inherited   = readBool(s, "inherited", false);

  char buf[200];
  net.blocked_n = (uint8_t)readLong(s, "blocked_n", 0);
  if (readStr(findKey(s, "blocked"), buf, sizeof(buf))) {
    hexToBytes(buf, strlen(buf), net.blocked, MESHOS_MAX_BLOCKED_CHANS);
  }
  net.entry_n = (uint8_t)readLong(s, "entry_n", 0);
  if (readStr(findKey(s, "entry"), buf, sizeof(buf))) {
    hexToBytes(buf, strlen(buf), net.entry, MESHOS_MAX_BLOCKED_ENTRY);
  }
  net.route_n = (uint8_t)readLong(s, "route_n", 0);
  char rbuf[160];
  if (readStr(findKey(s, "route"), rbuf, sizeof(rbuf))) {
    hexToBytes(rbuf, strlen(rbuf), (uint8_t*)net.route, sizeof(net.route));
  }
  return true;
}

bool MeshOSConfig::saveNet() {
  String o = "{";
  // `transport` is deliberately not written: WiFi is implied by a stored SSID.
  o += ",wifi_ssid:\"";  appendEsc(o, net.wifi_ssid, sizeof(net.wifi_ssid)); o += '"';
  o += ",wifi_pwd:\"";   appendEsc(o, net.wifi_pwd,  sizeof(net.wifi_pwd));  o += '"';
  o += ",web:";          o += net.web ? "1" : "0";
  o += ",blocked_n:";    o += String((int)net.blocked_n);
  o += ",blocked:\"";    appendHex(o, net.blocked, MESHOS_MAX_BLOCKED_CHANS); o += '"';
  o += ",web_pwd:\"";    appendEsc(o, net.web_pwd, sizeof(net.web_pwd)); o += '"';
  o += ",configured:";   o += net.configured ? "1" : "0";
  o += ",observer:";     o += net.observer ? "1" : "0";
  o += ",mqtt_iata:\"";   appendEsc(o, net.mqtt_iata,   sizeof(net.mqtt_iata));   o += '"';
  o += ",mqtt_broker:\""; appendEsc(o, net.mqtt_broker, sizeof(net.mqtt_broker)); o += '"';
  o += ",mqtt_user:\"";   appendEsc(o, net.mqtt_user,   sizeof(net.mqtt_user));   o += '"';
  o += ",mqtt_pass:\"";   appendEsc(o, net.mqtt_pass,   sizeof(net.mqtt_pass));   o += '"';
  o += ",near_guard:";   o += net.near_guard ? "1" : "0";
  o += ",setup_done:";   o += net.setup_done ? "1" : "0";
  o += ",inherited:";    o += net.inherited ? "1" : "0";
  o += ",entry_n:";      o += String((int)net.entry_n);
  o += ",entry:\"";      appendHex(o, net.entry, MESHOS_MAX_BLOCKED_ENTRY); o += '"';
  o += ",route_n:";      o += String((int)net.route_n);
  o += ",route:\"";      appendHex(o, (const uint8_t*)net.route, sizeof(net.route)); o += '"';
  o += "}";

  File f = SPIFFS.open(MESHOS_NET_FILE, "w");
  if (!f) return false;
  size_t n = f.print(o);
  f.close();
  return n == o.length();
}

void MeshOSConfig::resetNet() {
  net.defaults();
  SPIFFS.remove(MESHOS_NET_FILE);
}

// ------------------------------------------------------------ node prefs ----

// Upstream NodePrefs serializes itself into /prefs.json (CommonCLI::loadPrefs /
// savePrefs); the fork keeps that file name and layout.  These are the
// factory defaults observed in /prefs.json on a freshly flashed node.

void MeshOSConfig::defaults() {
  NodePrefs& n = node;
  strcpy(n.node_name, "MeshNG repeater");
  strcpy(n.password, "password");
  n.guest_password[0] = 0;
  n.owner_info[0] = 0;
  n.node_lat = 0; n.node_lon = 0;
  n.freq = 869.618f;
  n.bw = 62.5f;
  n.sf = 8;
  n.cr = 8;
  n.tx_power_dbm = 10;
  n.airtime_factor = 1.0f;
  n.rx_delay_base = 0;
  n.tx_delay_factor = 0.5f;
  n.direct_tx_delay_factor = 0.3f;
  n.advert_interval = 15;           // stored as minutes / 2  => 30 min
  n.flood_advert_interval = 47;     // hours
  n.flood_max = 64;
  n.flood_max_unscoped = 64;
  n.flood_max_advert = 8;
  n.loop_detect = LOOP_DETECT_OFF;
  n.path_hash_mode = 0;
  n.rx_boosted_gain = 1;
  n.radio_fem_rxgain = 1;
  n.radio_fem_txgain = 0;
  n.cad_enabled = 0;
  n.multi_acks = 0;
  n.agc_reset_interval = 0;
  n.interference_threshold = 0;
  n.adc_multiplier = 0;
  n.bridge_enabled = 1;
  n.bridge_delay = 500;
  n.bridge_pkt_src = 0;
  n.bridge_baud = 115200;
  n.bridge_channel = 1;
  strcpy(n.bridge_secret, "LVSITANOS");
  net.defaults();
}

bool MeshOSConfig::load() {
  defaults();
  // /prefs.json itself is loaded by CommonCLI before this call.
  return loadNet();
}

bool MeshOSConfig::savePrefs() {
  // /prefs.json is written through MyMesh::savePrefs() -> upstreamCli().savePrefs();
  // MeshOS only persists its own file here.
  return saveNet();
}
