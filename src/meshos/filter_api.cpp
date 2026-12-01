// MeshNG repeater — REST surface for the Packet Filter page.
//
//   GET  /api/filter          settings + counters in one object
//   POST /api/filter          one action, e.g. action=on|off|hops&type=5&val=32
//
// The reference firmware only exposes `filter ...` over the CLI; everything the
// dashboard needs is already in Counters, so this just serialises it.

#include "filter_api.h"

#include "../MyMesh.h"
#include "filter/filter.h"

extern MeshOSMesh* meshos_mesh_instance;

namespace {

const char* TYPE_NAME[FILTER_TYPE_COUNT] = {
  "REQ", "RESP", "TXT", "ACK", "ADV", "GRP_TXT",
  "GRP_DAT", "ANON", "PATH", "TRACE", "MULTI", "CTRL"
};

void jsonStr(String& o, const char* s) {
  o += '"';
  for (const char* p = s; p && *p; p++) {
    const unsigned char c = (unsigned char)*p;
    if (c == '"' || c == '\\') { o += '\\'; o += (char)c; }
    else if (c < 0x20) { char b[8]; snprintf(b, sizeof(b), "\\u%04x", c); o += b; }
    else o += (char)c;
  }
  o += '"';
}

void num(String& o, unsigned long v) { o += String(v); }

}  // namespace

String MeshOSMesh::apiFilter() {
  MeshOSPacketFilter& f = packet_filter;
  const FilterPrefs& p = f.prefs();
  const Counters& c = f.counters();

  String o;
  o.reserve(4096);
  o += "{\"enabled\":";
  o += f.enabled() ? "true" : "false";
  o += ",\"dryrun\":";
  o += f.dryrun() ? "true" : "false";
  o += ",\"malformed\":";
  o += p.filter_malformed ? "true" : "false";
  o += ",\"hash\":";
  o += String((int)p.minimal_hash_bytes);
  o += ",\"advert_hours\":";
  o += String((int)p.advert_hours);
  o += ",\"age_mins\":";
  o += String((int)p.age_mins);
  o += ",\"air_secs\":";
  num(o, f.savedAirtimeSecs());
  o += ",\"total\":";
  num(o, c.total());

  // ---- per-type table -------------------------------------------------------
  o += ",\"types\":[";
  for (uint8_t i = 0; i < FILTER_TYPE_COUNT; i++) {
    if (i) o += ',';
    o += "{\"id\":";
    o += String((int)i);
    o += ",\"name\":";
    jsonStr(o, TYPE_NAME[i]);
    o += ",\"hops\":";
    o += String((int)p.payload_prefs[i].hops_max);
    o += ",\"limit\":";
    num(o, p.payload_prefs[i].rate_limit);
    o += ",\"secs\":";
    num(o, p.payload_prefs[i].rate_secs);
    o += ",\"soft\":";
    num(o, p.soft_limit[i]);
    o += ",\"drops_hops\":";
    num(o, c.hops[i]);
    o += ",\"drops_rate\":";
    num(o, c.rate[i]);
    o += '}';
  }
  o += ']';

  // ---- drop totals by reason ------------------------------------------------
  uint32_t dh = 0, dr = 0;
  for (uint8_t i = 0; i < FILTER_TYPE_COUNT; i++) { dh += c.hops[i]; dr += c.rate[i]; }
  o += ",\"reasons\":{\"hops\":";
  num(o, dh);
  o += ",\"rate\":";
  num(o, dr);
  o += ",\"channel\":";
  num(o, c.channel);
  o += ",\"hash\":";
  num(o, c.hash);
  o += ",\"malformed\":";
  num(o, c.malformed);
  o += ",\"advert\":";
  num(o, c.advert);
  o += ",\"path\":";
  num(o, c.path);
  o += ",\"sender\":";
  num(o, c.sender);
  o += ",\"text\":";
  num(o, c.text);
  o += ",\"age\":";
  num(o, c.age);
  o += '}';

  // ---- malformed breakdown ---------------------------------------------------
  o += ",\"malformed_reason\":[";
  for (int i = 0; i < MALFORMED_REASON_COUNT; i++) {
    if (i) o += ',';
    num(o, c.malformed_reason[i]);
  }
  o += ']';

  // ---- blocked channels ------------------------------------------------------
  o += ",\"channels\":[";
  {
    bool first = true;
    for (int i = 0; i < FILTER_CHANNEL_COUNT; i++) {
      const char* nm = f.blockedChannelName(i);
      if (!nm || !*nm) continue;
      if (!first) o += ',';
      first = false;
      o += "{\"name\":";
      jsonStr(o, nm);
      o += ",\"drops\":";
      num(o, c.channel_slot[i]);
      o += '}';
    }
  }
  o += ']';

  // ---- watched channels ------------------------------------------------------
  o += ",\"watch\":[";
  {
    bool first = true;
    for (int i = 0; i < FILTER_WATCH_COUNT; i++) {
      const char* nm = f.watchChannelName(i);
      if (!nm || !*nm) continue;
      if (!first) o += ',';
      first = false;
      jsonStr(o, nm);
    }
  }
  o += ']';

  // ---- blocked path prefixes -------------------------------------------------
  o += ",\"paths\":[";
  {
    bool first = true;
    for (int i = 0; i < FILTER_PATH_COUNT; i++) {
      const PathPrefix& pp = p.path_block[i];
      if (pp.len == 0) continue;
      if (!first) o += ',';
      first = false;
      char one[2 * FILTER_PATH_MAX_LEN + 1];
      FilterPath::format(one, sizeof(one), pp);
      o += "{\"hex\":";
      jsonStr(o, one);
      o += ",\"drops\":";
      num(o, c.path_slot[i]);
      o += '}';
    }
  }
  o += ']';

  // ---- sender / text rules ---------------------------------------------------
  o += ",\"senders\":[";
  {
    bool first = true;
    for (int i = 0; i < FILTER_RULE_COUNT; i++) {
      const SenderRule& r = p.sender_rules[i];
      if (!r.name[0]) continue;
      if (!first) o += ',';
      first = false;
      o += "{\"pat\":";
      jsonStr(o, r.name);
      o += ",\"secs\":";
      num(o, r.secs);
      o += ",\"prob\":";
      num(o, r.prob);
      o += ",\"drops\":";
      num(o, c.sender_slot[i]);
      o += ",\"passes\":";
      num(o, c.sender_pass[i]);
      o += '}';
    }
  }
  o += "],\"texts\":[";
  {
    bool first = true;
    for (int i = 0; i < FILTER_RULE_COUNT; i++) {
      const TextRule& r = p.text_rules[i];
      if (!r.text[0]) continue;
      if (!first) o += ',';
      first = false;
      o += "{\"pat\":";
      jsonStr(o, r.text);
      o += ",\"secs\":";
      num(o, r.secs);
      o += ",\"prob\":";
      num(o, r.prob);
      o += ",\"drops\":";
      num(o, c.text_slot[i]);
      o += ",\"passes\":";
      num(o, c.text_pass[i]);
      o += '}';
    }
  }
  o += ']';

  // ---- top sources -----------------------------------------------------------
  {
    uint8_t idx[FILTER_TOP_COUNT] = {0};
    uint16_t val[FILTER_TOP_COUNT] = {0};
    for (int s = 0; s < FILTER_SRC_COUNT; s++) {
      const uint16_t v = c.src[s];
      if (!v) continue;
      for (int k = 0; k < FILTER_TOP_COUNT; k++) {
        if (v > val[k]) {
          for (int m = FILTER_TOP_COUNT - 1; m > k; m--) { val[m] = val[m - 1]; idx[m] = idx[m - 1]; }
          val[k] = v; idx[k] = (uint8_t)s;
          break;
        }
      }
    }
    o += ",\"top\":[";
    bool first = true;
    for (int k = 0; k < FILTER_TOP_COUNT; k++) {
      if (!val[k]) break;
      if (!first) o += ',';
      first = false;
      char hx[4];
      snprintf(hx, sizeof(hx), "%02X", idx[k]);
      o += "{\"h\":";
      jsonStr(o, hx);
      o += ",\"n\":";
      num(o, val[k]);
      o += '}';
    }
    o += ']';
  }

  o += '}';
  return o;
}

// One action per request.  Values arrive as strings, so a typo is a clear
// "rejected" instead of a silently-clamped number.
String MeshOSMesh::apiFilterAction(const String& action, const String& a1,
                                   const String& a2, const String& a3,
                                   const String& a4) {
  MeshOSPacketFilter& f = packet_filter;
  FilterPrefs& p = f.prefs();
  const char* s1 = a1.c_str();
  const char* s2 = a2.c_str();
  const char* s3 = a3.c_str();

  auto ok = [&](bool saved) -> String {
    return saved ? "{\"ok\":true}" : "{\"ok\":false,\"err\":\"could not save\"}";
  };

  if (action == "on" || action == "off") {
    f.setEnabled(action == "on");
    return ok(f.save(SPIFFS));
  }
  if (action == "dryrun") {
    f.setDryrun(a1 == "1" || a1 == "on");
    return ok(f.save(SPIFFS));
  }
  if (action == "malformed") {
    p.filter_malformed = (a1 == "1" || a1 == "on") ? 1 : 0;
    return ok(f.save(SPIFFS));
  }
  if (action == "hash") {
    long v = atol(s1);
    if (v < 1 || v > 3) return "{\"ok\":false,\"err\":\"hash range is 1-3\"}";
    p.minimal_hash_bytes = (uint8_t)v;
    return ok(f.save(SPIFFS));
  }
  if (action == "advert") {
    long v = atol(s1);
    if (v < 0 || v > ADVERT_MAX_HOURS) return "{\"ok\":false,\"err\":\"advert range is 0-720 h\"}";
    p.advert_hours = (uint16_t)v;
    f.initAdvert();
    return ok(f.save(SPIFFS));
  }
  if (action == "age") {
    uint16_t mins = 0;
    if (!MessageAge::parseMins(s1, &mins)) return "{\"ok\":false,\"err\":\"age range is 0-10080 or off\"}";
    p.age_mins = mins;
    return ok(f.save(SPIFFS));
  }
  if (action == "hops") {
    long t = atol(s1), v = atol(s2);
    if (t < 0 || t >= FILTER_TYPE_COUNT) return "{\"ok\":false,\"err\":\"unknown type\"}";
    if (v < 0 || v > 64) return "{\"ok\":false,\"err\":\"hops range is 0-64\"}";
    p.payload_prefs[t].hops_max = (uint8_t)v;
    f.initLimiters();
    return ok(f.save(SPIFFS));
  }
  if (action == "rate") {
    // a1=type, a2=limit, a3=secs, a4=soft (soft is optional; 0 = hard cutoff)
    const long t = atol(s1), limit = atol(s2), secs = atol(s3), soft = atol(a4.c_str());
    if (t < 0 || t >= FILTER_TYPE_COUNT) return "{\"ok\":false,\"err\":\"unknown type\"}";
    if (limit < 0 || limit > 10000) return "{\"ok\":false,\"err\":\"limit 0-10000\"}";
    if (secs < 0 || secs > 86400) return "{\"ok\":false,\"err\":\"secs 0-86400\"}";
    if (soft < 0 || soft > 10000) return "{\"ok\":false,\"err\":\"soft 0-10000\"}";
    p.payload_prefs[t].rate_limit = (uint16_t)limit;
    p.payload_prefs[t].rate_secs  = (uint32_t)(secs ? secs : 60);
    // a soft limit at or above the hard one is meaningless: off
    p.soft_limit[t] = (uint16_t)((soft >= limit) ? 0 : soft);
    f.initLimiters();
    return ok(f.save(SPIFFS));
  }
  if (action == "reset") {
    f.resetPrefs();
    return ok(f.save(SPIFFS));
  }
  if (action == "clearcounters") {
    f.resetStats();
    return "{\"ok\":true}";
  }
  if (action == "channel_add") {
    return f.addBlockedChannel(s1) && f.save(SPIFFS)
      ? "{\"ok\":true}" : "{\"ok\":false,\"err\":\"already blocked or list full\"}";
  }
  if (action == "channel_del") {
    return f.removeBlockedChannel(s1) && f.save(SPIFFS)
      ? "{\"ok\":true}" : "{\"ok\":false,\"err\":\"not blocked\"}";
  }
  if (action == "watch_add") {
    return f.addWatchChannel(s1) && f.save(SPIFFS)
      ? "{\"ok\":true}" : "{\"ok\":false,\"err\":\"already watched or list full\"}";
  }
  if (action == "watch_del") {
    return f.removeWatchChannel(s1) && f.save(SPIFFS)
      ? "{\"ok\":true}" : "{\"ok\":false,\"err\":\"not watched\"}";
  }
  if (action == "path_add" || action == "path_del") {
    char formatted[2 * FILTER_PATH_MAX_LEN + 1];
    bool done = action == "path_add" ? f.addPath(s1, formatted) : f.removePath(s1, formatted);
    if (!done) {
      if (!formatted[0]) return "{\"ok\":false,\"err\":\"bad hex, 2-8 digits\"}";
      return "{\"ok\":false,\"err\":\"already present or list full\"}";
    }
    return ok(f.save(SPIFFS));
  }
  if (action == "sender_add" || action == "sender_del") {
    uint16_t secs = 0; uint8_t prob = 100;
    if (action == "sender_add" && !FilterRules::parseArgs(
          *s2 ? s2 : nullptr, *s3 ? s3 : nullptr, &secs, &prob))
      return "{\"ok\":false,\"err\":\"secs 0-65535, prob 1-100\"}";
    bool done = action == "sender_add" ? f.addSenderRule(s1, secs, prob) : f.removeSenderRule(s1);
    return done ? ok(f.save(SPIFFS)) : "{\"ok\":false,\"err\":\"rule rejected\"}";
  }
  if (action == "text_add" || action == "text_del") {
    uint16_t secs = 0; uint8_t prob = 100;
    if (action == "text_add" && !FilterRules::parseArgs(
          *s2 ? s2 : nullptr, *s3 ? s3 : nullptr, &secs, &prob))
      return "{\"ok\":false,\"err\":\"secs 0-65535, prob 1-100\"}";
    bool done = action == "text_add" ? f.addTextRule(s1, secs, prob) : f.removeTextRule(s1);
    return done ? ok(f.save(SPIFFS)) : "{\"ok\":false,\"err\":\"rule rejected\"}";
  }

  return "{\"ok\":false,\"err\":\"unknown action\"}";
}
