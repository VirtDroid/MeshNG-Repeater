// MeshNG repeater — MeshOS-owned persistent configuration.
//
// Recovered from the shipped image: the SPIFFS volume (partition "spiffs",
// 0xC90000) holds two files that this module owns entirely:
//
//   /prefs.json       {name, pass, guest, owner, adv_int, f_adv_int, lat, lon,
//                      radio:{freq,bw,sf,cr,cad,int_thr,rxgain,fem_rxgain,
//                             fem_txgain,tx,af,rxdelay,f_txdelay,d_txdelay,
//                             agc_int,hash_mode,multi_ack},
//                      bridge:{en,delay,src,baud,ch,secret},
//                      gps:{en,int,adv_loc},
//                      repeat:{disable,f_max,f_max_uns,f_max_adv,loop},
//                      room:{rd_only}, power:{adc_mult,pwr_sav_en}}
//   /meshos_net.json  {transport,wifi_ssid,wifi_pwd,web,blocked_n,blocked,
//                      web_pwd,configured,observer,mqtt_*,near_guard,
//                      setup_done,inherited,entry_n,entry,
//                      route_n,route}
//
// Both are written with the upstream MeshCore "JSON-ish" serializer style
// (unquoted keys, decimal numbers, `true/false`), which is what
// helpers/ConfigSerializer.h already does — so we reuse MeshCore's
// ConfigSerializer for /prefs.json (NodePrefs) and keep MeshOS-only fields in
// /meshos_net.json written by hand.
//
// The upstream NodePrefs struct is serialized by CommonCLI / ConfigSerializer;
// this module adds the fields the fork needs and keeps the two files in sync.

#pragma once

#include <Arduino.h>
#include "observer.h"
#include <SPIFFS.h>
#include <helpers/ConfigSerializer.h>
#include <helpers/CommonCLI.h>     // NodePrefs

#define MESHOS_NET_FILE   "/meshos_net.json"
#define MESHOS_PREFS_FILE "/prefs.json"

// There is no "transport" switch.  WiFi is optional and is switched on purely by
// having a network name stored: an empty wifi_ssid means "no network", which is a
// perfectly normal state - the repeater then works on radio + USB serial alone.
// The old `transport` field is still read from /meshos_net.json for backwards
// compatibility but is ignored (see loadNet); MeshCoreTel-firmware works the same
// way and never had a transport setting.

// Block-list capacities, read back from the file size written by the firmware
// (64 hex chars per list = 32 one-byte channel hashes).
#define MESHOS_MAX_BLOCKED_CHANS  32
// Hash of MeshCore's built-in Public channel (zero-length key): 0x11.
// NOT 0x66 — that is the "#public" *hashtag* channel, a different channel.
#define MESHOS_PUBLIC_CHANNEL_HASH 0x11
#define MESHOS_MAX_BLOCKED_ENTRY  32
#define MESHOS_MAX_ROUTE_LEN      4    // "45>A1" plus padding, per entry
#define MESHOS_MAX_ROUTE_ENTRIES  16

struct MeshOSNetPrefs {
  uint8_t  transport;              // legacy: parsed from old files, ignored
  char     wifi_ssid[33];
  char     wifi_pwd[65];
  bool     web;                    // web UI enabled
  char     web_pwd[33];            // dedicated web password, empty = use admin pass
  bool     configured;             // onboarding QR dismissed / setup finished
  bool     observer;               // upload heard packets to the MQTT observer
  // MQTT observer settings (Settings > MQTT Observer).  Defaults target
  // the MeshCoreTel provider; all four are editable and persisted.
  char     mqtt_iata[MESHOS_MQTT_IATA_LEN];
  char     mqtt_broker[MESHOS_MQTT_BROKER_LEN];
  char     mqtt_user[MESHOS_MQTT_USER_LEN];
  char     mqtt_pass[MESHOS_MQTT_PASS_LEN];
  bool     near_guard;             // key-less damaged-copy guard
  bool     setup_done;             // wizard completed
  bool     inherited;              // WiFi came from the companion firmware
  // Repeat the public channel at all.  The stock firmware keeps this apart from
  // The public-channel switch: turning it off makes the repeater drop public-channel
  // floods entirely, which is the usual cure for a noisy #public channel.

  uint8_t  blocked_n;
  uint8_t  blocked[MESHOS_MAX_BLOCKED_CHANS];
  uint8_t  entry_n;
  uint8_t  entry[MESHOS_MAX_BLOCKED_ENTRY];   // 1..3-byte repeater ids
  uint8_t  route_n;
  uint8_t  route[MESHOS_MAX_ROUTE_ENTRIES][MESHOS_MAX_ROUTE_LEN];

  void defaults();
  bool load();

  // /prefs.json is owned by upstream NodePrefs; MeshOS keeps its own file.
  bool loadNet();
};

class MeshOSConfig {
public:
  NodePrefs   node;      // upstream node prefs (name/radio/repeat/loop/...)
  MeshOSNetPrefs net;

  void defaults();      // factory defaults (see config.cpp)
  bool load();          // sets defaults, then loads /meshos_net.json
  bool loadNet();
  bool savePrefs();
  bool saveNet();
  void resetNet();

  // convenience
  // "wifi" once a network is configured, otherwise "local" (radio + USB only).
  const char* transportName() const { return net.wifi_ssid[0] ? "wifi" : "local"; }
};
