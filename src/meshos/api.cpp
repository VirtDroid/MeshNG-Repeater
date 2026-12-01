// MeshNG repeater — HTTP API payloads.
//
// Every format string here is the firmware's own (recovered from .rodata, and
// verified live against GET /api/… on the device).

#include "MyMesh.h"
#include "blocklist.h"
#include "finder.h"
#include "netgraph.h"
#include "net.h"
#include "guards.h"
#include "filter/filter.h"
#include "channelbook.h"
#include "packetlog.h"
#include <esp_heap_caps.h>
#include <esp_system.h>

static const char* HEXDIG = "0123456789ABCDEF";

static void putHex(String& o, const uint8_t* b, int n) {
  for (int i = 0; i < n; i++) { o += HEXDIG[b[i] >> 4]; o += HEXDIG[b[i] & 15]; }
}

// {"proto":"meshos-rpt/1","id":…,"pub":…,"name":…,"ver":…,"build":…,"board":…,
//  "hw":…,"uptime":…,"time":…,"clock":…,"transport":…,"page":…}
String MeshOSMesh::apiHello() {
  char b[512];
  snprintf(b, sizeof(b),
           "{\"proto\":\"meshos-rpt/1\",\"id\":\"%s\",\"pub\":\"%s\",\"name\":\"%s\","
           "\"ver\":\"%s\",\"ver_full\":\"%s\",\"build\":\"%s\",\"board\":\"%s\",\"hw\":\"%s\",\"uptime\":%lu,"
           "\"time\":%lu,\"clock\":\"%s\",\"transport\":\"%s\",\"page\":%u}",
           _id_hex, _pub_hex.c_str(), getNodePrefs()->node_name, MESHOS_VERSION,
           MESHNG_VERSION_FULL, MESHOS_BUILD_DATE,
           "Heltec V4", board.getManufacturerName() ? board.getManufacturerName() : "Heltec V4.3 OLED",
           (unsigned long)uptimeSecs(), (unsigned long)time(nullptr),
           net().clockSource(), _running_tr, (unsigned)strlen(MESHOS_PAGE));
  return String(b);
}

// The big /api/status object.
String MeshOSMesh::apiStatus() {
  String o;
  o.reserve(2048);

  // heap: free / min / largest block
  uint32_t freeb = ESP.getFreeHeap();
  uint32_t minb  = ESP.getMinFreeHeap();
  uint32_t block = heap_caps_get_largest_free_block(MALLOC_CAP_8BIT);

  const MeshOSWifiStats& wst = net().stats();

  char head[1400];
  snprintf(head, sizeof(head),
           "{\"name\":\"%s\",\"id\":\"%s\",\"ver\":\"%s\",\"ver_full\":\"%s\",\"board\":\"%s\",\"hw\":\"%s\","
           "\"build\":\"%s\",\"build_num\":%d,\"role\":\"repeater\",\"uptime\":%lu,\"batt_mv\":%u,"
           "\"heap\":{\"free\":%u,\"min\":%u,\"block\":%u},\"time\":%lu,\"clock\":\"%s\","
           "\"setup\":%s,\"inherited\":%s,\"transport\":\"%s\",\"running\":\"%s\","
           "\"wifi\":{\"ssid\":\"%s\",\"up\":%s,\"ip\":\"%s\",\"rssi\":%d},"
           "\"eth\":{\"present\":%s,\"up\":%s,\"ip\":\"%s\"},"
           "\"ap\":{\"up\":%s,\"ip\":\"%s\"}",
           getNodePrefs()->node_name, _id_hex, MESHOS_VERSION, MESHNG_VERSION_FULL,
           "Heltec V4", "Heltec V4.3 OLED",
           MESHOS_BUILD_DATE, MESHOS_BUILD_NUM, (unsigned long)uptimeSecs(),
           (unsigned)board.getBattMilliVolts(), (unsigned)freeb, (unsigned)minb,
           (unsigned)block, (unsigned long)time(nullptr), net().clockSource(),
           _cfg.net.setup_done ? "true" : "false", _cfg.net.inherited ? "true" : "false",
           (_cfg.net.wifi_ssid[0] ? "wifi" : "local"), _running_tr,
           _cfg.net.wifi_ssid, net().wifiUp() ? "true" : "false", net().ip().c_str(),
           net().rssi(),
           net().ethPresent() ? "true" : "false", net().ethUp() ? "true" : "false", "",
           net().apUp() ? "true" : "false", net().apUp() ? net().ip().c_str() : "");
  o += head;

  // mqtt (observer) — MeshCoreTel provider
  char mq[512];
  snprintf(mq, sizeof(mq),
           ",\"mqtt\":{\"enabled\":%s,\"connected\":%s,\"paused\":%s,\"state\":\"%s\","
           "\"published\":%lu,\"dropped\":%lu,\"connects\":%lu,\"status_sent\":%lu,"
           "\"iata\":\"%s\",\"broker\":\"%s\",\"topic\":\"%s\"}",
           _cfg.net.observer ? "true" : "false",
           _observer.connected() ? "true" : "false",
           _observer.paused() ? "true" : "false",
           _observer.stateText(),
           (unsigned long)_observer.stats().published,
           (unsigned long)_observer.stats().dropped,
           (unsigned long)_observer.stats().connects,
           (unsigned long)_observer.stats().status_sent,
           _cfg.net.mqtt_iata, _cfg.net.mqtt_broker, _observer.topicPackets());
  o += mq;
  // packet filter: just enough for the Overview card
  {
    char fl[96];
    snprintf(fl, sizeof(fl), ",\"flt\":{\"on\":%s,\"dry\":%s}",
             packet_filter.enabled() ? "true" : "false",
             packet_filter.dryrun() ? "true" : "false");
    o += fl;
  }

  char rest[900];
  snprintf(rest, sizeof(rest),
           ",\"pub\":\"%s\",\"web\":%s,\"web_pwd_set\":%s,"
           "\"radio\":{\"freq\":%.3f,\"sf\":%d,\"bw\":%.1f,\"cr\":%d,\"tx\":%d},"
           "\"lat\":%.5f,\"lon\":%.5f,",
           _pub_hex.c_str(), _cfg.net.web ? "true" : "false",
           _cfg.net.web_pwd[0] ? "true" : "false",
           getNodePrefs()->freq, getNodePrefs()->sf, getNodePrefs()->bw, getNodePrefs()->cr, getNodePrefs()->tx_power_dbm,
           getNodePrefs()->node_lat, getNodePrefs()->node_lon);
  o += rest;

  airtime.toJson(o, uptimeSecs());

  char pk[192];
  snprintf(pk, sizeof(pk),
           ",\"pkts\":{\"tx_flood\":%lu,\"tx_direct\":%lu,\"rx_flood\":%lu,\"rx_direct\":%lu}",
           (unsigned long)txFlood(), (unsigned long)txDirect(),
           (unsigned long)rxFlood(), (unsigned long)rxDirect());
  o += pk;
  o += ',';

  cr_hist.toJson(o);

  char tail[192];
  snprintf(tail, sizeof(tail),
           ",\"tail\":{\"drops\":%lu,\"checked\":%lu,\"near\":%lu,\"near_checked\":%lu,"
           "\"near_on\":%d}",
           (unsigned long)tail_guard.drops(), (unsigned long)tail_guard.checked(),
           (unsigned long)near_guard.drops(), (unsigned long)near_guard.checked(),
           _cfg.net.near_guard ? 1 : 0);
  o += tail;

  o += ',';

  // sig
  char sig[192];
  if (last_signal.valid) {
    snprintf(sig, sizeof(sig),
             "\"sig\":{\"valid\":1,\"age\":%lu,\"snr\":%.2f,\"rssi\":%d,\"hop\":\"%s\","
             "\"hops\":%u,\"route\":\"%s\"}",
             (unsigned long)(millis() / 1000 - last_signal.ts), last_signal.snr,
             last_signal.rssi, last_signal.hop, last_signal.hops, last_signal.route);
  } else {
    snprintf(sig, sizeof(sig), "\"sig\":{\"valid\":0,\"age\":0,\"snr\":0.00,\"rssi\":0,"
                               "\"hop\":\"\",\"hops\":0,\"route\":\"flood\"}");
  }
  o += sig;
  o += ',';

  noise_hist.toJson(o);
  o += "}";
  return o;
}

// {"name":…,"lat":…,"lon":…,"owner":…,"guest":…,"freq":…,"bw":…,"sf":…,"cr":…,"tx":…,
//  "rxgain":…,"repeat":…,"adv_int":…,"fadv_int":…,"fmax":…,"fmax_uns":…,"fmax_adv":…,
//  "loop":…,"hash_mode":…,"af":…,"rxdelay":…,"txdelay":…,"dtxdelay":…,"int_thresh":…,
//  "cad":…,"agc":…,"multi_acks":…,"adc_mult":…,"transport":…,"ssid":…,"observer":…,
//  "hw":…,"fem_rx_ctl":…,"fem_rx":…,"fem_tx_ctl":…,"fem_tx":…,
//  "web":…,"repeat_public":…}
String MeshOSMesh::apiPrefs() {
  char b[1600];
  snprintf(b, sizeof(b),
           "{\"name\":\"%s\",\"lat\":%.6f,\"lon\":%.6f,\"owner\":\"%s\",\"guest\":\"%s\","
           "\"freq\":%.4f,\"bw\":%.2f,\"sf\":%d,\"cr\":%d,\"tx\":%d,\"rxgain\":%d,\"repeat\":%d,"
           "\"adv_int\":%d,\"fadv_int\":%d,\"fmax\":%d,\"fmax_uns\":%d,\"fmax_adv\":%d,"
           "\"loop\":%d,\"hash_mode\":%d,\"af\":%.3f,\"dutycycle\":%d,\"allow_read_only\":%d,"
           "\"rxdelay\":%.3f,\"txdelay\":%.3f,"
           "\"dtxdelay\":%.3f,\"int_thresh\":%d,\"cad\":%d,\"agc\":%d,\"multi_acks\":%d,"
           "\"adc_mult\":%.4f,\"transport\":\"%s\",\"ssid\":\"%s\",\"observer\":%d,"
           "\"hw\":\"%s\",\"fem_rx_ctl\":%s,\"fem_rx\":%d,"
           "\"fem_tx_ctl\":%s,\"fem_tx\":%d,\"web\":%d,\"repeat_public\":%d,"
           "\"mqtt_iata\":\"%s\",\"mqtt_broker\":\"%s\",\"mqtt_user\":\"%s\",\"mqtt_pass\":\"%s\"}",
           getNodePrefs()->node_name, getNodePrefs()->node_lat, getNodePrefs()->node_lon, getNodePrefs()->owner_info,
           getNodePrefs()->guest_password, getNodePrefs()->freq, getNodePrefs()->bw, getNodePrefs()->sf, getNodePrefs()->cr,
           getNodePrefs()->tx_power_dbm, getNodePrefs()->rx_boosted_gain, !getNodePrefs()->disable_fwd,
           getNodePrefs()->advert_interval * 2, getNodePrefs()->flood_advert_interval, getNodePrefs()->flood_max,
           getNodePrefs()->flood_max_unscoped, getNodePrefs()->flood_max_advert, getNodePrefs()->loop_detect,
           getNodePrefs()->path_hash_mode, getNodePrefs()->airtime_factor,
           // "dutycycle" is the setting that replaced "af" upstream (v1.15):
           // af = 1 -> 50 %, af = 2 -> 33 %, af = 9 -> 10 %, so invert the relation.
           (int)lroundf(100.0f / (1.0f + (float)getNodePrefs()->airtime_factor)),
           getNodePrefs()->allow_read_only ? 1 : 0,
           getNodePrefs()->rx_delay_base,
           getNodePrefs()->tx_delay_factor, getNodePrefs()->direct_tx_delay_factor,
           getNodePrefs()->interference_threshold, getNodePrefs()->cad_enabled, getNodePrefs()->agc_reset_interval,
           getNodePrefs()->multi_acks, getNodePrefs()->adc_multiplier, (_cfg.net.wifi_ssid[0] ? "wifi" : "local"),
           _cfg.net.wifi_ssid, _cfg.net.observer ? 1 : 0,
           "Heltec V4.3 OLED",
           "true", getNodePrefs()->radio_fem_rxgain,
           "false", getNodePrefs()->radio_fem_txgain,
           _cfg.net.web ? 1 : 0,
           // Derived from the block list, exactly like the stock node: the Public
           // channel is "not repeated" iff 0x11 sits in the blocked set.
           _blocks.isChannelBlocked(MESHOS_PUBLIC_CHANNEL_HASH) ? 0 : 1,
           // MQTT observer settings, so the panel can pre-fill the section.
           _cfg.net.mqtt_iata, _cfg.net.mqtt_broker, _cfg.net.mqtt_user, _cfg.net.mqtt_pass);
  return String(b);
}

// {"public":%d,"types":[%lu,%lu,%lu,%lu,%lu],"blocked":[…],"chans":[[hash,count]…],
//  "tail_drops":…,"tail_checked":…,"entry_blocked":[["A0",n,"name"]…],
//  "route_blocked":[…],"entries":[[hash,count,"name"]…]}
String MeshOSMesh::apiChannels() {
  String o;
  o.reserve(2048);

  // The stock firmware reports 0x11 here — the hash of MeshCore's built-in
  // Public channel (zero-length key), NOT of the "#public" hashtag channel
  // (which is 0x66).  The page compares this against every histogram entry
  // (h === j.public) to label one bar "Public channel", so a wrong value
  // silently labels nothing.
  uint8_t pub = MESHOS_PUBLIC_CHANNEL_HASH;
  char b[192];
  snprintf(b, sizeof(b),
           "{\"public\":%d,\"types\":[%lu,%lu,%lu,%lu,%lu],\"blocked\":[",
           pub, (unsigned long)_type_count[0], (unsigned long)_type_count[1],
           (unsigned long)_type_count[2], (unsigned long)_type_count[3],
           (unsigned long)_type_count[4]);
  o += b;

  const uint8_t* bl = _blocks.channels();
  for (int i = 0; i < _blocks.channelCount(); i++) {
    if (i) o += ',';
    o += String((int)bl[i]);
  }
  o += "],\"chans\":[";

  // Histogram, most used first: the page scales every bar against the first
  // entry, so an unsorted list made bars run past the row width.
  {
    uint8_t order[256];
    char c0[56];
    int n = 0;
    for (int h = 0; h < 256; h++) if (_chan_count[h]) order[n++] = (uint8_t)h;
    // insertion sort by count desc, hash asc for ties (n <= 256, runs rarely)
    for (int i = 1; i < n; i++) {
      uint8_t k = order[i];
      int j = i - 1;
      while (j >= 0 && (_chan_count[order[j]] < _chan_count[k] ||
                        (_chan_count[order[j]] == _chan_count[k] && order[j] > k))) {
        order[j + 1] = order[j];
        j--;
      }
      order[j + 1] = k;
    }
    for (int i = 0; i < n; i++) {
      if (i) o += ',';
      if (order[i] == pub) {
        // The built-in Public channel always has a name, unless the operator
        // has labelled it something else.
        const char* pl = channel_book.nameForHash(pub);
        snprintf(c0, sizeof(c0), "[%d,%lu,\"%s\"]", order[i],
                 (unsigned long)_chan_count[order[i]], (pl && *pl) ? pl : "Public");
        o += c0;
        continue;
      }
      // Channel hash alone cannot be identified; a known name from the
      // channel book is appended as a third element when there is one.
      const char* nm = channel_book.nameForHash((uint8_t)order[i]);
      if (nm && *nm) {
        snprintf(c0, sizeof(c0), "[%d,%lu,\"%s\"]", order[i],
                 (unsigned long)_chan_count[order[i]], nm);
      } else {
        snprintf(c0, sizeof(c0), "[%d,%lu]", order[i], (unsigned long)_chan_count[order[i]]);
      }
      o += c0;
    }
  }
  o += "],\"tail_drops\":";
  o += String((unsigned long)tail_guard.drops());
  o += ",\"tail_checked\":";
  o += String((unsigned long)tail_guard.checked());
  o += ",\"entry_blocked\":[";
  bool first = true;
  for (int i = 0; i < _blocks.entryCount(); i++) {
    const MeshOSBlockedHop* e = &_blocks.entries()[i];
    if (!first) o += ',';
    first = false;
    o += "[\"";
    putHex(o, e->id, e->len);
    o += "\",0,\"\"]";
  }
  o += "],\"route_blocked\":[";
  first = true;
  for (int i = 0; i < _blocks.routeCount(); i++) {
    const MeshOSBlockedRoute* r = &_blocks.routes()[i];
    if (!first) o += ',';
    first = false;
    o += "[\"";
    putHex(o, r->a.id, r->a.len);
    o += '>';
    putHex(o, r->b.id, r->b.len);
    o += "\",0,\"\"]";
  }
  o += "],\"entries\":[";
  // Most used entry repeater first, same reason as "chans" above.
  {
    uint8_t order[256];
    int n = 0;
    for (int h = 0; h < 256; h++) if (_entry_count[h]) order[n++] = (uint8_t)h;
    for (int i = 1; i < n; i++) {
      uint8_t k = order[i];
      int j = i - 1;
      while (j >= 0 && (_entry_count[order[j]] < _entry_count[k] ||
                        (_entry_count[order[j]] == _entry_count[k] && order[j] > k))) {
        order[j + 1] = order[j];
        j--;
      }
      order[j + 1] = k;
    }
    for (int i = 0; i < n; i++) {
      if (i) o += ',';
      int h = order[i];
      uint32_t c = _entry_count[h];
      char e[96];
      const char* nm = ::finder.nameForHash((uint8_t)h);
      snprintf(e, sizeof(e), "[%d,%lu,\"%s\"]", h, (unsigned long)c, nm);
      o += e;
    }
  }
  o += "]}";
  return o;
}

// {"count":%d,"default":"%s","home":"%s","root_flood":%s,"tree":"%s"}
String MeshOSMesh::apiRegions() {
  // The CLI's own dump is one line per region, indented by two spaces per level:
  //     *^ F
  //      europe F
  //       uk^ F
  //   The page splits the tree on '|' and derives depth from the leading spaces,
  //   so the newlines must survive: dropping them (the old bug) glued the whole
  //   tree into "*FruFeuropeF..." and no hierarchy was ever drawn.
  char tree[1600];
  tree[0] = 0;
  regionExportTree(tree, sizeof(tree) - 4);

  // Count the region lines (the root is not a region) and find the home one,
  // which the CLI marks with '^'.
  int count = 0;
  String home = "*";
  for (const char* p = tree; *p; ) {
    const char* eol = strchr(p, '\n');
    int len = eol ? (int)(eol - p) : (int)strlen(p);
    if (len > 0) {
      const char* line = p;
      int indent = 0;
      while (indent < len && line[indent] == ' ') indent++;
      if (indent > 0) {
        count++;
        if (strchr(line, '^')) {
          int nl = 0;
          const char* nm = line + indent;
          while (nl < len - indent && nm[nl] != ' ' && nm[nl] != '^') nl++;
          home = String(nm).substring(0, nl);
        }
      }
    }
    if (!eol) break;
    p = eol + 1;
  }

  // "default" is reported by the CLI as " default scope is <name>".
  String def;
  {
    char d[256] = {0};
    regionDefaultName(d, sizeof(d));
    def = d;
  }
  bool root_flood = true;
  {
    char d[64] = {0};
    regionRootFlood(d, sizeof(d));
    if (d[0] == 'n') root_flood = false;    // "no" from the helper
  }

  String o = "{\"count\":" + String(count) +
             ",\"default\":\"" + def +
             "\",\"home\":\"" + home +
             "\",\"root_flood\":" + (root_flood ? "true" : "false") +
             ",\"tree\":\"";

  // One '|' after each region line; indentation and names are kept verbatim.
  for (const char* p = tree; *p; ) {
    const char* eol = strchr(p, '\n');
    int len = eol ? (int)(eol - p) : (int)strlen(p);
    for (int i = 0; i < len; i++) {
      unsigned char u = (unsigned char)p[i];
      if (u == '"')       o += "\\\"";
      else if (u == '\\') o += "\\\\";
      else if (u < 0x20)  o += ' ';
      else                o += (char)u;
    }
    o += '|';
    if (!eol) break;
    p = eol + 1;
  }
  o += "\"}";
  return o;
}

