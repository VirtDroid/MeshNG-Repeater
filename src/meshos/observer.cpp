// MeshNG repeater — MQTT observer uplink (MeshCoreTel protocol).
//
// See observer.h for the contract.  Everything here mirrors
// VBart/MeshCoreTel-firmware src/helpers/mqtt/MQTTUplink.cpp:
//   topic   meshcore/<IATA>/<DEVICE_ID>/packets  and  …/status
//   status  retained, qos 1, republished every 5 minutes and on connect
//   LWT     the same status topic with {"status":"offline",…}
//   packet  {"origin","origin_id","timestamp","type":"PACKET","direction",
//            "time","date","len","packet_type","route","payload_len","raw",
//            "SNR","RSSI","hash"}   (values are strings, as the site expects)

#include "observer.h"
#include "../MyMesh.h"
#include "net.h"
#include "config.h"

MeshOSObserver mesh_observer;

namespace {

// Uppercase hex, no separators — the site keys nodes by this string.
void toHexUpper(char* dst, const uint8_t* src, int n) {
  static const char* H = "0123456789ABCDEF";
  for (int i = 0; i < n; i++) {
    dst[i * 2]     = H[src[i] >> 4];
    dst[i * 2 + 1] = H[src[i] & 15];
  }
  dst[n * 2] = 0;
}

// ISO-8601 UTC, e.g. 2026-11-22T01:30:00Z
void isoTimestamp(uint32_t epoch, char* dst, size_t n) {
  time_t t = (time_t)epoch;
  struct tm tm;
  gmtime_r(&t, &tm);
  strftime(dst, n, "%Y-%m-%dT%H:%M:%SZ", &tm);
}

void timeAndDate(uint32_t epoch, char* tbuf, size_t tn, char* dbuf, size_t dn) {
  time_t t = (time_t)epoch;
  struct tm tm;
  gmtime_r(&t, &tm);
  strftime(tbuf, tn, "%H:%M:%S", &tm);
  strftime(dbuf, dn, "%d/%m/%Y", &tm);
}

// Minimal JSON string escaping: quotes, backslashes and control chars.
void escJson(const char* in, char* out, size_t n) {
  size_t o = 0;
  for (const char* p = in; *p && o + 7 < n; p++) {
    unsigned char c = (unsigned char)*p;
    if (c == '"' || c == '\\') { out[o++] = '\\'; out[o++] = (char)c; }
    else if (c < 0x20)         { o += snprintf(out + o, n - o, "\\u%04x", c); }
    else                       { out[o++] = (char)c; }
  }
  out[o] = 0;
}

// "mqtt://host:port" or "host:port" -> host + port.  Anything else (tls://,
// wss://) falls back to the default plain broker, because only TCP is built in.
bool parseBroker(const char* url, char* host, size_t hn, uint16_t* port) {
  const char* p = url;
  if (!strncmp(p, "mqtt://", 7)) p += 7;
  else if (strchr(p, ':') && strncmp(p, "mqtts://", 8) && strncmp(p, "tls://", 6)) { /* host:port */ }
  else return false;

  const char* colon = strchr(p, ':');
  size_t len = colon ? (size_t)(colon - p) : strlen(p);
  if (len == 0 || len >= hn) return false;
  memcpy(host, p, len);
  host[len] = 0;
  *port = colon ? (uint16_t)atoi(colon + 1) : 1883;
  return *port != 0;
}

}  // namespace

void MeshOSObserver::begin(bool enabled, const char* id_hex) {
  strncpy(_id, id_hex ? id_hex : "", sizeof(_id) - 1);
  _enabled = enabled;
  _client.setBufferSize(1024);      // packets JSON is larger than the 256 default
  _client.setKeepAlive(30);
  rebuildIdentity();
  Serial.printf("[MQTT] observer %s -> %s\n", _enabled ? "ON" : "OFF - not uploading",
                _cfg.broker);
}

void MeshOSObserver::applySettings() {
  // Called from the CLI/web handler, i.e. on the request path.  Do NOT call
  // _client.disconnect() here: PubSubClient::disconnect() blocks waiting for
  // the server to acknowledge, which froze the web server for two minutes.
  // Just flag the session so loop() tears it down and reconnects itself.
  // The CLI updates MeshOSConfig::_cfg.net, while the observer owns its own copy
  // in _cfg.  Push the new values across before rebuilding the derived strings,
  // otherwise the topic keeps the old IATA until the next reboot.
  if (meshos_mesh_instance) {
    memcpy(_cfg.iata,   meshos_mesh_instance->config().net.mqtt_iata,   sizeof(_cfg.iata));
    memcpy(_cfg.broker, meshos_mesh_instance->config().net.mqtt_broker, sizeof(_cfg.broker));
    memcpy(_cfg.user,   meshos_mesh_instance->config().net.mqtt_user,   sizeof(_cfg.user));
    memcpy(_cfg.pass,   meshos_mesh_instance->config().net.mqtt_pass,   sizeof(_cfg.pass));
    _cfg.iata[sizeof(_cfg.iata)-1] = 0;
    _cfg.broker[sizeof(_cfg.broker)-1] = 0;
    _cfg.user[sizeof(_cfg.user)-1] = 0;
    _cfg.pass[sizeof(_cfg.pass)-1] = 0;
  }
  rebuildIdentity();
  _needs_reconnect = true;
  _paused = false;
  _last_try = 0;
  Serial.printf("[MQTT] settings applied: %s iata=%s topic=%s\n",
                _cfg.broker, _cfg.iata, _topic_packets);
}

void MeshOSObserver::rebuildIdentity() {
  // Device id is the public key in uppercase hex; everything the site shows is
  // keyed off it.
  const uint8_t* pub = meshos_mesh_instance ? meshos_mesh_instance->selfPubKey() : nullptr;
  if (pub) {
    toHexUpper(_device_id, pub, PUB_KEY_SIZE);
  } else {
    strncpy(_device_id, _id, sizeof(_device_id) - 1);
  }
  snprintf(_client_id, sizeof(_client_id), "mqtt_meshcoretel-%.6s", _device_id);

  snprintf(_topic_packets, sizeof(_topic_packets), "meshcore/%s/%s/packets",
           _cfg.iata, _device_id);
  snprintf(_topic_status, sizeof(_topic_status), "meshcore/%s/%s/status",
           _cfg.iata, _device_id);

  // Retained offline payload used as the last will.
  snprintf(_lwt_payload, sizeof(_lwt_payload),
           "{\"status\":\"offline\",\"origin_id\":\"%s\"}", _device_id);
}

void MeshOSObserver::enable(bool on) {
  _enabled = on;
  if (!on) {
    if (_client.connected()) {
      publishStatus(false);
      _client.loop();
      _client.disconnect();
    }
    Serial.println("[MQTT] observer OFF - not uploading");
  } else {
    _last_try = 0;                 // reconnect on the next loop
    Serial.printf("[MQTT] observer ON -> %s\n", _cfg.broker);
  }
}

void MeshOSObserver::connectIfNeeded() {
  if (!_enabled || _client.connected()) return;

  // Only try every 10 s, and never before the clock is set: the packet payload
  // carries a timestamp and the site drops messages dated 1970.
  uint32_t now = millis();
  if (_last_try && now - _last_try < 10000) return;
  _last_try = now;

  // No WiFi yet: normal at boot.  Not a data-loss event — just wait.
  if (!mesh_net.wifiUp()) { _paused = true; return; }
  // The link is back.  Clearing the flag here matters: it used to be set while
  // WiFi was still joining and never reset, so the panel kept saying "no network"
  // — and dropped every packet as if there were no link — long after the network
  // was up and the broker was reachable.
  _paused = false;

  char host[64];
  uint16_t port = 1883;
  if (!parseBroker(_cfg.broker, host, sizeof(host), &port)) {
    strncpy(host, "mqtt.meshcoretel.ru", sizeof(host) - 1);
    host[sizeof(host) - 1] = 0;
    port = 1883;
  }

  _client.setServer(host, port);
  _client.setCallback(nullptr);

  Serial.printf("[MQTT] connecting %s:%u as %s\n", host, port, _client_id);
  bool ok = _client.connect(_client_id, _cfg.user, _cfg.pass,
                            _topic_status, 1, true, _lwt_payload);
  if (ok) {
    _paused = false;
    _ever_connected = true;
    _connected_at = now;
    _st.connects++;
    Serial.printf("[MQTT] connected as %s -> %s\n", _client_id, _cfg.broker);
    publishStatus(true);
  } else {
    Serial.printf("[MQTT] connect failed rc=%d\n", _client.state());
  }
}

void MeshOSObserver::publishStatus(bool online) {
  if (!_client.connected()) return;

  uint32_t now_epoch = (uint32_t)time(nullptr);
  char ts[32];
  isoTimestamp(now_epoch, ts, sizeof(ts));

  char model[48];
  escJson("Heltec V4", model, sizeof(model));
  const char* nm = meshos_mesh_instance->getNodePrefs()->node_name;
  char origin[80];
  escJson((nm && nm[0]) ? nm : _device_id, origin, sizeof(origin));

  char radio[48];
  snprintf(radio, sizeof(radio), "%.6f,%.1f,%u,%u",
           (double)meshos_mesh_instance->getNodePrefs()->freq,
           (double)meshos_mesh_instance->getNodePrefs()->bw,
           meshos_mesh_instance->getNodePrefs()->sf, meshos_mesh_instance->getNodePrefs()->cr);

  char buf[512];
  snprintf(buf, sizeof(buf),
           "{\"status\":\"%s\",\"timestamp\":\"%s\",\"origin\":\"%s\",\"origin_id\":\"%s\","
           "\"model\":\"%s\",\"firmware_version\":\"%s\",\"radio\":\"%s\","
           "\"client_version\":\"%s\",\"stats\":{\"battery_mv\":%d,\"uptime_secs\":%lu,"
           "\"errors\":%u,\"queue_len\":%u,\"noise_floor\":%d,"
           "\"tx_air_secs\":%lu,\"rx_air_secs\":%lu,\"recv_errors\":%lu}}",
           online ? "online" : "offline", ts, origin, _device_id, model,
           MESHOS_VERSION " (MeshNG)", radio, "meshng-observer",
           (int)board.getBattMilliVolts(), (unsigned long)(millis() / 1000),
           (unsigned)meshos_mesh_instance->errFlagsNow(),
           (unsigned)meshos_mesh_instance->getOutboundTotal(),
           (int)radio_driver.getNoiseFloor(),
           (unsigned long)(airtime.tx_ms() / 1000),
           (unsigned long)(airtime.rx_ms() / 1000),
           (unsigned long)meshos_mesh_instance->rxErrors());

  bool ok = _client.publish(_topic_status, buf, true);
  if (ok) _st.status_sent++;
  _last_status = millis();
}

void MeshOSObserver::loop() {
  if (!_enabled) return;

  // Settings changed: drop the old session from the loop context, where a
  // blocking teardown cannot stall an HTTP request.
  if (_needs_reconnect) {
    _needs_reconnect = false;
    if (_client.connected()) _client.disconnect();
    _ever_connected = false;
  }

  connectIfNeeded();
  if (_client.connected()) {
    _client.loop();
    // Heartbeat: MeshCoreTel expects the retained status to stay fresh.
    if (millis() - _last_status > 300000UL) publishStatus(true);
  }
}

bool MeshOSObserver::buildPacketJson(char* buf, size_t n, const uint8_t* raw,
                                     int raw_len, bool is_tx, float snr,
                                     int rssi) {
  // The site wants upper-case hex of the full frame.
  if (raw_len <= 0 || raw_len > 255) return false;
  char hex[520];
  toHexUpper(hex, raw, raw_len);

  // Packet hash: first MAX_HASH_SIZE bytes of SHA-256 over the frame, same as
  // Packet::calculatePacketHash upstream.
  uint8_t h[MAX_HASH_SIZE];
  MeshOSMesh::packetHashOf(raw, raw_len, h);
  char hh[MAX_HASH_SIZE * 2 + 1];
  toHexUpper(hh, h, MAX_HASH_SIZE);

  uint32_t now_epoch = (uint32_t)time(nullptr);
  char ts[32], tstr[16], dstr[16];
  isoTimestamp(now_epoch, ts, sizeof(ts));
  timeAndDate(now_epoch, tstr, sizeof(tstr), dstr, sizeof(dstr));

  const char* nm = meshos_mesh_instance->getNodePrefs()->node_name;
  char origin[80];
  escJson((nm && nm[0]) ? nm : _device_id, origin, sizeof(origin));

  // Frame layout, exactly as Packet::readFrom() upstream:
  //   header | [4 transport codes if route 0/3] | path_len byte | path | payload
  // The path_len byte packs hash count (bits 0-5) and hash size (bits 6-7).
  const uint8_t type   = (raw[0] >> 2) & 0x0F;
  const uint8_t route  = raw[0] & 0x03;
  const bool    direct = (route == ROUTE_TYPE_DIRECT || route == ROUTE_TYPE_TRANSPORT_DIRECT);
  int off = 1;
  if (route == ROUTE_TYPE_TRANSPORT_FLOOD || route == ROUTE_TYPE_TRANSPORT_DIRECT) off += 4;
  uint8_t hops = 0, hash_sz = 1, payload_len = 0;
  if (off < raw_len) {
    const uint8_t pl = raw[off++];
    hops    = pl & 0x3F;
    hash_sz = ((pl >> 6) & 0x03) + 1;
    off += hops * hash_sz;
  }
  if (off < raw_len) payload_len = (uint8_t)(raw_len - off);

  int len = snprintf(buf, n,
                     "{\"origin\":\"%s\",\"origin_id\":\"%s\",\"timestamp\":\"%s\","
                     "\"type\":\"PACKET\",\"direction\":\"%s\",\"time\":\"%s\","
                     "\"date\":\"%s\",\"len\":\"%d\",\"packet_type\":\"%u\","
                     "\"route\":\"%s\",\"payload_len\":\"%u\",\"raw\":\"%s\","
                     "\"SNR\":\"%.1f\",\"RSSI\":\"%d\",\"hash\":\"%s\"}",
                     origin, _device_id, ts, is_tx ? "tx" : "rx", tstr, dstr,
                     raw_len, type, direct ? "D" : "F", payload_len, hex,
                     snr, rssi, hh);
  return len > 0 && (size_t)len < n;
}

void MeshOSObserver::publishPacket(uint32_t t, float snr, int rssi, uint16_t len,
                                   int cr, const uint8_t* raw, int raw_len) {
  (void)t; (void)len; (void)cr;
  if (!_enabled) return;
  if (!_client.connected()) { _st.dropped++; return; }
  if (time(nullptr) < 1600000000u) { _st.dropped++; return; }   // clock not set

  static char buf[1100];
  if (!buildPacketJson(buf, sizeof(buf), raw, raw_len, false, snr, rssi)) {
    _st.dropped++;
    return;
  }
  if (_client.publish(_topic_packets, buf, false)) _st.published++;
  else _st.dropped++;
}

const char* MeshOSObserver::stateText() {
  if (!_enabled) return "off";
  if (_client.connected()) return "online";
  if (_paused) return "no network";
  if (_ever_connected) return "reconnecting";
  return "connecting";
}
