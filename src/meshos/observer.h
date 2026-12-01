// MeshNG repeater — MQTT observer uplink to meshcoretel.ru
//
// The previous implementation uploaded to a hardcoded meshcore.co.uk endpoint
// with ed25519-signed payloads.  That is gone: everything now follows the
// MeshCoreTel observer protocol, taken from
//   github.com/VBart/MeshCoreTel-firmware  src/helpers/mqtt/MQTTUplink.cpp
//
//   broker    mqtt://mqtt.meshcoretel.ru:1883   (plain TCP, no TLS)
//   user/pass meshcore / meshcore
//   device id the node's public key, uppercase hex (PUB_KEY_SIZE*2 chars)
//   client id mqtt_meshcoretel-<first 6 hex chars of the device id>
//
//   topics    meshcore/<IATA>/<device_id>/packets  {"origin":…,"type":"PACKET",…}
//             meshcore/<IATA>/<device_id>/status   retained; "online"/"offline"
//
//   LWT       the status topic, retained, qos 1, payload {"status":"offline",…}
//             so the site drops the node from the map when the link dies.
//
// All of iata / broker / user / pass are editable from the web panel
// (Settings › MQTT Observer) and persist in /meshos_net.json.
//
// Nothing here touches the LoRa path: publishPacket() only builds a JSON string
// and hands it to PubSubClient; the socket work happens in _client.loop() from
// the main loop.

#pragma once

#include <Arduino.h>
#include <PubSubClient.h>
#include <WiFiClient.h>

// Defaults for the MeshCoreTel provider.
#define MESHOS_MQTT_DEF_IATA    "MOW"
#define MESHOS_MQTT_DEF_BROKER  "mqtt://mqtt.meshcoretel.ru:1883"
#define MESHOS_MQTT_DEF_USER    "meshcore"
#define MESHOS_MQTT_DEF_PASS    "meshcore"

#define MESHOS_MQTT_IATA_LEN    8
#define MESHOS_MQTT_BROKER_LEN  96
#define MESHOS_MQTT_USER_LEN    32
#define MESHOS_MQTT_PASS_LEN    32

struct MeshOSMqttSettings {
  char iata[MESHOS_MQTT_IATA_LEN]     = MESHOS_MQTT_DEF_IATA;
  char broker[MESHOS_MQTT_BROKER_LEN] = MESHOS_MQTT_DEF_BROKER;
  char user[MESHOS_MQTT_USER_LEN]     = MESHOS_MQTT_DEF_USER;
  char pass[MESHOS_MQTT_PASS_LEN]     = MESHOS_MQTT_DEF_PASS;
};

struct MeshOSObserverStats {
  uint32_t published = 0;      // packets accepted for publish
  uint32_t dropped = 0;        // not connected / buffer full / no clock
  uint32_t connects = 0;       // successful MQTT connects
  uint32_t status_sent = 0;    // status messages published
};

class MeshOSObserver {
public:
  void begin(bool enabled, const char* id_hex);
  void loop();
  void enable(bool on);

  bool enabled() const { return _enabled; }
  bool connected() { return _client.connected(); }
  bool paused() const { return _paused; }
  const MeshOSObserverStats& stats() const { return _st; }

  // Settings, edited from the web panel.  Caller saves them, then applySettings().
  MeshOSMqttSettings& settings() { return _cfg; }
  void applySettings();
  const char* topicPackets() const { return _topic_packets; }
  const char* topicStatus() const { return _topic_status; }

  // Called for every heard packet when enabled.
  void publishPacket(uint32_t t, float snr, int rssi, uint16_t len, int cr,
                     const uint8_t* raw, int raw_len);

  // One-line state for the dashboard card and the CLI.
  const char* stateText();

private:
  void rebuildIdentity();
  void connectIfNeeded();
  void publishStatus(bool online);
  bool buildPacketJson(char* buf, size_t n, const uint8_t* raw, int raw_len,
                       bool is_tx, float snr, int rssi);

  WiFiClient _tcp;
  PubSubClient _client{_tcp};
  MeshOSMqttSettings _cfg;

  bool _enabled = false;
  bool _paused = false;
  bool _ever_connected = false;
  bool _needs_reconnect = false;

  char _id[16] = {0};           // short node id, for logs only
  char _device_id[80] = {0};    // full public key, uppercase hex
  char _client_id[48] = {0};
  char _topic_packets[128] = {0};
  char _topic_status[128] = {0};
  char _lwt_payload[320] = {0}; // retained "offline" status

  uint32_t _last_try = 0;
  uint32_t _last_status = 0;
  uint32_t _connected_at = 0;

  MeshOSObserverStats _st;
};

extern MeshOSObserver mesh_observer;
