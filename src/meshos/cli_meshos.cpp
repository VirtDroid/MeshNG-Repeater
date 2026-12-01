// MeshNG repeater — CLI: MeshOS node commands.
//
// Reply strings verbatim from the shipped image:
//   ver.meshos          "MeshNG repeater %s"
//   setup.done          "OK - setup complete"
//   setup.reset         "OK - the setup wizard will show when the page next loads"
//   set transport       "OK - transport wifi, reboot to apply" / "Err - transport is wifi|local"
//   set observer        "OK - MeshNG observer on: …" / "… off: …"
//   set guard.near      "OK - damaged-copy guard on/off"
//   set repeat.public   "OK - public channel %s" (+ " (Public only)" / " (none)" hints)
//   chan.hash           "#test -> D9"
//   heap                "free %u, min %u, largest block %u bytes"
//   finder.start        "OK - discovery request sent, nodes in range answer within a few seconds"
//   neighbours.clear    "OK - neighbours cleared; they return as they advertise or answer a scan"
//   graph.clear         "OK - network path tree cleared"
//   trace <hops>        "OK - trace sent along %d hop%s"

#include "../MyMesh.h"
#include "blocklist.h"
#include "finder.h"
#include "channelbook.h"
#include "netgraph.h"
#include "trace.h"
#include "net.h"

static void replyf(char* reply, const char* fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(reply, 511, fmt, ap);
  va_end(ap);
}

bool MeshOSMesh::cmdMeshOS(uint32_t ts, const char* command, char* reply) {
  // ---- packet filter ----
  // One memcmp in the shared dispatcher, exactly like the reference firmware,
  // so it behaves the same over serial and over the air.
  if (!strncmp(command, "filter", 6) && (command[6] == ' ' || command[6] == 0)) {
    return cmdFilter(command + 6, reply);
  }

  // ---- version ----
  if (!strcmp(command, "ver.meshos")) {
    replyf(reply, "MeshNG repeater %s", MESHOS_VERSION);
    return true;
  }
  if (!strcmp(command, "ver")) {
    // Upstream shape: "v1.18.0-<hash> (Build: <date>)".  The official configurator
    // at config.meshcore.io parses \d+.\d+.\d+ out of this and gates every field
    // on it (path.hash.mode needs 1.14, flood.max.unscoped needs 1.16), so claiming
    // an upstream version is what makes the full settings page appear.  The real
    // build date/time is appended unchanged so the running image stays traceable.
    replyf(reply, "v" MESHOS_UPSTREAM_VERSION " (Build: %s)", MESHOS_BUILD_DATE);
    return true;
  }

  // ---- setup wizard ----
  if (!strcmp(command, "setup.done")) {
    _cfg.net.setup_done = true;
    _cfg.net.configured = true;
    _cfg.saveNet();
    replyf(reply, "OK - setup complete");
    return true;
  }
  if (!strcmp(command, "setup.reset")) {
    _cfg.net.setup_done = false;
    _cfg.net.configured = false;
    _cfg.saveNet();
    replyf(reply, "OK - the setup wizard will show when the page next loads");
    return true;
  }

  // ---- transport ----
  // There is no transport switch any more: WiFi is on exactly when a network
  // name is stored.  `set transport wifi` is kept as an alias so old scripts and
  // the web panel keep working; `set transport local|off` clears the network.
  if (!strncmp(command, "set transport ", 14)) {
    const char* v = command + 14;
    while (*v == ' ') v++;
    if (!strcmp(v, "wifi")) {
      if (!_cfg.net.wifi_ssid[0]) {
        replyf(reply, "Err - set wifi.ssid first (WiFi is on whenever a network is set)");
        return true;
      }
      if (!_cfg.saveNet()) {
        replyf(reply, "Err - NOT saved: flash write failed (storage full? see net.status)");
        return true;
      }
      replyf(reply, "OK - transport wifi, reboot to apply");
      return true;
    }
    if (!strcmp(v, "local") || !strcmp(v, "off")) {
      _cfg.net.wifi_ssid[0] = 0;
      _cfg.net.wifi_pwd[0] = 0;
      if (!_cfg.saveNet()) {
        replyf(reply, "Err - NOT saved: flash write failed");
        return true;
      }
      replyf(reply, "OK - wifi cleared, radio + USB serial only, reboot to apply");
      return true;
    }
    replyf(reply, "Err - transport is wifi|local (a stored SSID is what turns WiFi on)");
    return true;
  }

  // ---- observer ----
  if (!strncmp(command, "set observer ", 13)) {
    const char* v = command + 13;
    // Parse the word, never assign inside the condition: "(on = false)" evaluates
    // to false, so the "off" branch could never satisfy the || and every
    // "set observer off" was rejected as bad syntax.
    bool on;
    if (!strcmp(v, "on")) on = true;
    else if (!strcmp(v, "off")) on = false;
    else { replyf(reply, "Err - on|off"); return true; }
    _cfg.net.observer = on;
    _cfg.saveNet();
    _observer.enable(on);
    replyf(reply, on
      ? "OK - MeshNG observer on: heard packets and a heartbeat are uploaded when the repeater has a network"
      : "OK - MeshNG observer off: the repeater will not contact the observer server");
    return true;
  }
  if (!strcmp(command, "get observer")) {
    replyf(reply, "> %s", _cfg.net.observer ? "on" : "off");
    return true;
  }

  // ---- MQTT observer provider (MeshCoreTel) ----
  //   mqtt.iata <IATA>      mqtt.broker <mqtt://host:port>
  //   mqtt.user <name>      mqtt.pass <secret>
  if (!strncmp(command, "mqtt.iata ", 10)) {
    const char* v = command + 10;
    if (!*v || strlen(v) >= MESHOS_MQTT_IATA_LEN) { replyf(reply, "Err - IATA is 1-%d chars", MESHOS_MQTT_IATA_LEN - 1); return true; }
    strncpy(_cfg.net.mqtt_iata, v, sizeof(_cfg.net.mqtt_iata) - 1);
    _cfg.saveNet(); _observer.applySettings();
    replyf(reply, "OK - IATA %s", _cfg.net.mqtt_iata);
    return true;
  }
  if (!strncmp(command, "mqtt.broker ", 12)) {
    const char* v = command + 12;
    if (!*v || strlen(v) >= MESHOS_MQTT_BROKER_LEN) { replyf(reply, "Err - broker uri too long"); return true; }
    strncpy(_cfg.net.mqtt_broker, v, sizeof(_cfg.net.mqtt_broker) - 1);
    _cfg.saveNet(); _observer.applySettings();
    replyf(reply, "OK - broker %s", _cfg.net.mqtt_broker);
    return true;
  }
  if (!strncmp(command, "mqtt.user ", 10)) {
    const char* v = command + 10;
    strncpy(_cfg.net.mqtt_user, v, sizeof(_cfg.net.mqtt_user) - 1);
    _cfg.saveNet(); _observer.applySettings();
    replyf(reply, "OK - mqtt user %s", _cfg.net.mqtt_user[0] ? _cfg.net.mqtt_user : "(anonymous)");
    return true;
  }
  if (!strncmp(command, "mqtt.pass ", 10)) {
    const char* v = command + 10;
    strncpy(_cfg.net.mqtt_pass, v, sizeof(_cfg.net.mqtt_pass) - 1);
    _cfg.saveNet(); _observer.applySettings();
    replyf(reply, "OK - mqtt password %s", _cfg.net.mqtt_pass[0] ? "set" : "cleared");
    return true;
  }
  if (!strcmp(command, "mqtt.status")) {
    replyf(reply, "> %s | %s | %s | published %lu, dropped %lu, connects %lu",
           _observer.stateText(), _cfg.net.mqtt_iata, _observer.topicPackets(),
           (unsigned long)_observer.stats().published,
           (unsigned long)_observer.stats().dropped,
           (unsigned long)_observer.stats().connects);
    return true;
  }

  // ---- damaged-copy guard ----
  if (!strncmp(command, "set guard.near ", 15)) {
    const char* v = command + 15;
    if (!strcmp(v, "on")) {
      _cfg.net.near_guard = true; near_guard.enabled(true); _cfg.saveNet();
      replyf(reply, "OK - damaged-copy guard on: a flood within a few bits of one heard moments ago is not repeated");
    } else if (!strcmp(v, "off")) {
      _cfg.net.near_guard = false; near_guard.enabled(false); _cfg.saveNet();
      replyf(reply, "OK - damaged-copy guard off");
    } else {
      replyf(reply, "Err - on|off");
    }
    return true;
  }
  if (!strcmp(command, "get guard.near")) {
    replyf(reply, "> %s (dropped %lu of %lu checked)", _cfg.net.near_guard ? "on" : "off",
            (unsigned long)near_guard.drops(), (unsigned long)near_guard.checked());
    return true;
  }

  // ---- public channel ----
  // The stock firmware implements this switch through the channel block-list, not
  // through a separate flag: turning it off blocks channel 0x11 (the built-in
  // Public channel) and turning it on unblocks it.  The web page reads the
  // checkbox state straight off /api/channels ["blocked"], so a standalone flag
  // left the box stuck and blocked nothing — the bug reported on the device.
  if (!strncmp(command, "set repeat.public ", 18)) {
    const char* v = command + 18;
    if (strcmp(v, "on") && strcmp(v, "off")) { replyf(reply, "Err - on|off"); return true; }
    bool on = !strcmp(v, "on");
    char hex[8];
    snprintf(hex, sizeof(hex), "%02X", MESHOS_PUBLIC_CHANNEL_HASH);
    bool ok = on ? _blocks.unblockChannel(hex) : _blocks.blockChannel(hex);
    if (!ok) { replyf(reply, "Err - block list full"); return true; }
    _blocks.saveTo(_cfg.net);
    _cfg.saveNet();
    replyf(reply, "OK - public channel %s", on ? "repeated" : "NOT repeated");
    return true;
  }
  if (!strcmp(command, "get repeat.public")) {
    replyf(reply, "> %s", _blocks.isChannelBlocked(MESHOS_PUBLIC_CHANNEL_HASH) ? "off" : "on");
    return true;
  }

  // ---- channel hash helper ----
  // ---- channel name book ----
  // Hashes are all the air carries; a name is recoverable only for hashtag
  // channels, so the operator declares them once here.
  if (!strcmp(command, "chan.names")) {
    if (!channel_book.count()) { replyf(reply, "> none known"); return true; }
    int n = snprintf(reply, 420, ">");
    for (int i = 0; i < channel_book.count() && n < 400; i++) {
      uint8_t h = 0;
      channel_book.findByName(channel_book.nameAt(i), &h);
      n += snprintf(reply + n, 420 - n, " %s=%02X", channel_book.nameAt(i), h);
    }
    return true;
  }
  // Pin a label to a hash shown on the Channels page. This is the path for
  // channels whose name cannot be derived (a private shared secret).
  if (!strncmp(command, "chan.label ", 11)) {
    const char* v = command + 11;
    while (*v == ' ') v++;
    // chan.label <HH> <text>
    const char* sp = strchr(v, ' ');
    if (!sp) { replyf(reply, "Err - chan.label <HH> <name>"); return true; }
    char hx[4] = {0};
    size_t hl = (size_t)(sp - v);
    if (hl < 1 || hl > 2) { replyf(reply, "Err - hash must be 1-2 hex digits"); return true; }
    memcpy(hx, v, hl);
    char* end = nullptr;
    unsigned long hv = strtoul(hx, &end, 16);
    if (!end || *end || hv > 255) { replyf(reply, "Err - bad hash '%s'", hx); return true; }
    const char* text = sp + 1;
    while (*text == ' ') text++;
    if (!*text) { replyf(reply, "Err - chan.label <HH> <name>"); return true; }
    if (!channel_book.label((uint8_t)hv, text)) { replyf(reply, "Err - name rejected or list full"); return true; }
    channel_book.save(SPIFFS);
    replyf(reply, "OK - %02lX labelled %s", hv, text);
    return true;
  }
  if (!strncmp(command, "chan.name.add ", 14)) {
    const char* v = command + 14;
    while (*v == ' ') v++;
    if (!channel_book.add(v)) { replyf(reply, "Err - already known or list full (max %d)", MESHOS_CHAN_NAME_MAX); return true; }
    channel_book.save(SPIFFS);
    replyf(reply, "OK - %s named", v);
    return true;
  }
  if (!strncmp(command, "chan.name.del ", 14)) {
    const char* v = command + 14;
    while (*v == ' ') v++;
    if (!channel_book.remove(v)) { replyf(reply, "Err - not in the book"); return true; }
    channel_book.save(SPIFFS);
    replyf(reply, "OK - %s removed", v);
    return true;
  }

  if (!strncmp(command, "chan.hash ", 10)) {
    const char* v = command + 10;
    while (*v == ' ') v++;
    if (!*v) { replyf(reply, "Err - give a #hashtag or a hex hash"); return true; }
    uint8_t h = BlockList::channelHash(v);
    replyf(reply, "%s -> %02X", v, h);
    return true;
  }

  // ---- memory ----
  if (!strcmp(command, "heap")) {
    replyf(reply, "free %u, min %u, largest block %u bytes",
           (unsigned)ESP.getFreeHeap(), (unsigned)ESP.getMinFreeHeap(),
           (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_8BIT));
    return true;
  }

  // ---- network tools ----
  if (!strcmp(command, "finder.start")) {
    String s;
    ::finder.startScan(s);
    strncpy(reply, s.c_str(), 511);
    return true;
  }
  if (!strcmp(command, "neighbours.clear") || !strcmp(command, "neighbors.clear")) {
    // upstream's neighbour table is private; MeshOS clears its own finder view
    // and the next adverts/scans refill both.
    ::finder.clear();
    replyf(reply, "OK - neighbours cleared; they return as they advertise or answer a scan");
    return true;
  }
  if (!strcmp(command, "region load")) {
    // "region load" is an *interactive* bulk-import mode in upstream: it sets
    // region_load_active, and MyMesh::handleCommand then treats every later
    // command as a region-tree line until a blank line arrives.  A blank line
    // cannot be sent through /api/cmd, so issuing it here would wedge the CLI
    // for good (every reply becomes empty).  Reload from flash instead, which is
    // what callers actually want after editing the region file.
    char tree[512];
    regionExportFlat(tree, sizeof(tree));
    replyf(reply, "OK - %s from flash", tree[0] ? "regions reloaded" : "no regions");
    return true;
  }
  if (!strcmp(command, "get regions")) {
    // The vendor's own format for this command is "> <index>:<name>:<flags>"
    // ("0:*:hf" for the untouched root: flood allowed, home), not the "region"
    // command's indented tree.  Same builder as tools/SPEC.md describes.
    char tree[512];
    regionExportFlat(tree, sizeof(tree));
    replyf(reply, "> %s", tree);
    return true;
  }
  if (!strcmp(command, "graph.clear")) {
    net_graph.clear();
    replyf(reply, "OK - network path tree cleared");
    return true;
  }
  if (!strncmp(command, "trace", 5) && (command[5] == ' ' || command[5] == 0)) {
    String s;
    trace_session.start(command + 5, true, s);
    strncpy(reply, s.c_str(), 511);
    reply[511] = 0;
    return true;
  }
  if (!strcmp(command, "clear chanstats")) {
    memset(_chan_count, 0, sizeof(_chan_count));
    memset(_type_count, 0, sizeof(_type_count));
    replyf(reply, "OK - stats cleared");
    return true;
  }

  return false;
}
