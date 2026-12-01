// MeshNG repeater — CLI: `filter ...` (packet filter).
//
// Grammar and reply wording follow Dutch-MeshCore/MeshCore dmc-dev so an
// operator coming from that firmware finds the same commands:
//
//   filter                                   summary
//   filter help                              subcommand list
//   filter on | off | reset
//   filter dryrun [on|off]
//   filter types                             type id table
//   filter count                             hop/rate drops per type
//   filter hops [<type> <max>]
//   filter rate [<type> <limit> <secs> [soft]]
//   filter channel [list|add|remove] [<name>]
//   filter hash [<1-3>]
//   filter malformed [on|off]
//   filter advert [<hours>|clear]
//   filter path [list|add|remove] [<hex>]
//   filter sender [list|add <name> [secs] [prob]|remove <name>]
//   filter text   [list|add <pattern> [secs] [prob]|remove <pattern>]
//   filter watch  [list|add|remove] [<#name>]
//   filter age [<minutes>|off]
//   filter stats [reason]
//
// Replies are kept short: over the air they travel in a small datagram.

#include "../MyMesh.h"
#include "filter/filter.h"

#include <cstdlib>
#include <cstring>

extern MeshOSMesh* meshos_mesh_instance;

namespace {

void replyf(char* reply, const char* fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(reply, 420, fmt, ap);
  va_end(ap);
}

const char* TYPE_NAME[FILTER_TYPE_COUNT] = {
  "REQ", "RESP", "TXT", "ACK", "ADV", "GRP_TXT",
  "GRP_DAT", "ANON", "PATH", "TRACE", "MULTI", "CTRL"
};

bool parseUlong(const char* s, unsigned long max, unsigned long* out) {
  if (!s || !*s) return false;
  for (const char* p = s; *p; p++) if (*p < '0' || *p > '9') return false;
  unsigned long v = strtoul(s, nullptr, 10);
  if (v > max) return false;
  *out = v;
  return true;
}

// Type id given as decimal 0..11 or as a name (REQ, GRP_TXT, ...).
bool parseType(const char* s, uint8_t* out) {
  if (!s || !*s) return false;
  unsigned long v;
  if (parseUlong(s, FILTER_TYPE_COUNT - 1, &v)) { *out = (uint8_t)v; return true; }
  for (uint8_t i = 0; i < FILTER_TYPE_COUNT; i++) {
    if (strcasecmp(s, TYPE_NAME[i]) == 0) { *out = i; return true; }
  }
  return false;
}

void persist(char* reply, bool ok) {
  if (!ok) { strlcpy(reply, "> Filter: could not save", 421); return; }
}

}  // namespace

bool MeshOSMesh::cmdFilter(const char* arg, char* reply) {
  fs::FS* fsw = &SPIFFS;
  MeshOSPacketFilter& f = packet_filter;
  FilterPrefs& p = f.prefs();

  const char* a = arg ? arg : "";
  while (*a == ' ') a++;

  // ---- filter (no argument): summary ----------------------------------------
  if (!*a) {
    const Counters& c = f.counters();
    replyf(reply, "> Filter %s%s: Hops %lu | Rate %lu | Chan %lu | Hash %lu | Bad %lu | Snd %lu | Age %lu | Air %lus",
           f.enabled() ? "on" : "off", f.dryrun() ? " (dry-run)" : "",
           (unsigned long)([&]{ uint32_t t=0; for(int i=0;i<FILTER_TYPE_COUNT;i++) t+=c.hops[i]; return t; }()),
           (unsigned long)([&]{ uint32_t t=0; for(int i=0;i<FILTER_TYPE_COUNT;i++) t+=c.rate[i]; return t; }()),
           (unsigned long)c.channel, (unsigned long)c.hash, (unsigned long)c.malformed,
           (unsigned long)(c.sender + c.text), (unsigned long)c.age,
           (unsigned long)f.savedAirtimeSecs());
    return true;
  }

  char sub[24] = {0};
  const char* rest = nullptr;
  {
    const char* sp = strchr(a, ' ');
    size_t n = sp ? (size_t)(sp - a) : strlen(a);
    if (n >= sizeof(sub)) n = sizeof(sub) - 1;
    memcpy(sub, a, n);
    sub[n] = 0;
    rest = sp ? sp + 1 : nullptr;
    if (rest) while (*rest == ' ') rest++;
  }

  // ---- help -----------------------------------------------------------------
  if (!strcmp(sub, "help")) {
    strlcpy(reply, "> filter on|off|reset|dryrun|types|count|hops|rate|channel|hash|malformed|advert|path|sender|text|watch|age|stats",
            421);
    return true;
  }

  // ---- on / off / reset -----------------------------------------------------
  if (!strcmp(sub, "on") || !strcmp(sub, "off")) {
    f.setEnabled(!strcmp(sub, "on"));
    bool ok = f.save(*fsw);
    persist(reply, ok);
    if (ok) replyf(reply, "> Filter: %s", f.enabled() ? "on" : "off");
    return true;
  }
  if (!strcmp(sub, "reset")) {
    f.resetPrefs();
    bool ok = f.save(*fsw);
    if (ok) strlcpy(reply, "> Filter: defaults restored", 421);
    else strlcpy(reply, "> Filter: reset in RAM, save failed", 421);
    return true;
  }

  // ---- dryrun ---------------------------------------------------------------
  if (!strcmp(sub, "dryrun")) {
    if (!rest || !*rest) { replyf(reply, "> Filter dryrun: %s", f.dryrun() ? "on" : "off"); return true; }
    if (!strcmp(rest, "on")) f.setDryrun(true);
    else if (!strcmp(rest, "off")) f.setDryrun(false);
    else { strlcpy(reply, "> Filter: syntax error 'dryrun'", 421); return true; }
    bool ok = f.save(*fsw);
    if (ok) replyf(reply, "> Filter dryrun: %s", f.dryrun() ? "on" : "off");
    else strlcpy(reply, "> Filter: could not save", 421);
    return true;
  }

  // ---- types ----------------------------------------------------------------
  if (!strcmp(sub, "types")) {
    replyf(reply, "> %02X REQ %02X RESP %02X TXT %02X ACK %02X ADV %02X GRP %02X ANON %02X PATH %02X TRACE %02X MULTI",
           0, 1, 2, 3, 4, 5, 7, 8, 9, 10);
    return true;
  }

  // ---- count ----------------------------------------------------------------
  if (!strcmp(sub, "count")) {
    const Counters& c = f.counters();
    int n = snprintf(reply, 421, "> [TYPE hops/rate]");
    for (uint8_t i = 0; i < FILTER_TYPE_COUNT && n < 400; i++) {
      if (!c.hops[i] && !c.rate[i]) continue;
      n += snprintf(reply + n, 421 - n, " %s %lu/%lu", TYPE_NAME[i],
                    (unsigned long)c.hops[i], (unsigned long)c.rate[i]);
    }
    return true;
  }

  // ---- hops -----------------------------------------------------------------
  if (!strcmp(sub, "hops")) {
    if (!rest || !*rest) {
      int n = snprintf(reply, 421, "> hops");
      for (uint8_t i = 0; i < FILTER_TYPE_COUNT && n < 380; i++)
        n += snprintf(reply + n, 421 - n, " %s:%u", TYPE_NAME[i], p.payload_prefs[i].hops_max);
      return true;
    }
    char tbuf[16] = {0};
    const char* sp = strchr(rest, ' ');
    size_t tn = sp ? (size_t)(sp - rest) : strlen(rest);
    if (tn >= sizeof(tbuf)) { strlcpy(reply, "> Filter: syntax error", 421); return true; }
    memcpy(tbuf, rest, tn);
    uint8_t type;
    if (!parseType(tbuf, &type)) { strlcpy(reply, "> Filter: unknown type", 421); return true; }
    unsigned long v;
    if (!sp || !parseUlong(sp + 1, 64, &v)) { strlcpy(reply, "> Filter: hops range is 0-64", 421); return true; }
    p.payload_prefs[type].hops_max = (uint8_t)v;
    f.initLimiters();
    bool ok = f.save(*fsw);
    if (ok) replyf(reply, "> Filter: %s hops max %lu", TYPE_NAME[type], v);
    else strlcpy(reply, "> Filter: could not save", 421);
    return true;
  }

  // ---- rate -----------------------------------------------------------------
  if (!strcmp(sub, "rate")) {
    if (!rest || !*rest) {
      int n = snprintf(reply, 421, "> rate");
      for (uint8_t i = 0; i < FILTER_TYPE_COUNT && n < 360; i++)
        n += snprintf(reply + n, 421 - n, " %s:%u/%lu", TYPE_NAME[i],
                      p.payload_prefs[i].rate_limit, (unsigned long)p.payload_prefs[i].rate_secs);
      return true;
    }
    // rate <type> <limit> <secs> [soft]
    char tbuf[16] = {0};
    const char* p1 = strchr(rest, ' ');
    size_t tn = p1 ? (size_t)(p1 - rest) : strlen(rest);
    if (tn >= sizeof(tbuf)) { strlcpy(reply, "> Filter: syntax error", 421); return true; }
    memcpy(tbuf, rest, tn);
    uint8_t type;
    if (!parseType(tbuf, &type)) { strlcpy(reply, "> Filter: unknown type", 421); return true; }

    const char* p2 = p1 ? p1 + 1 : nullptr;
    const char* p3 = p2 ? strchr(p2, ' ') : nullptr;
    char lbuf[12] = {0}, sbuf[12] = {0}, fbuf[12] = {0};
    if (!p2 || !p3) { strlcpy(reply, "> Filter: rate <type> <limit> <secs> [soft]", 421); return true; }
    size_t ln = (size_t)(p3 - p2);
    if (ln >= sizeof(lbuf)) { strlcpy(reply, "> Filter: syntax error", 421); return true; }
    memcpy(lbuf, p2, ln);
    const char* p4 = strchr(p3 + 1, ' ');
    size_t sn = p4 ? (size_t)(p4 - (p3 + 1)) : strlen(p3 + 1);
    if (sn >= sizeof(sbuf)) { strlcpy(reply, "> Filter: syntax error", 421); return true; }
    memcpy(sbuf, p3 + 1, sn);
    if (p4) strlcpy(fbuf, p4 + 1, sizeof(fbuf));

    unsigned long limit = 0, secs = 0, soft = 0;
    if (!parseUlong(lbuf, 10000, &limit)) { strlcpy(reply, "> Filter: limit 0-10000", 421); return true; }
    if (!parseUlong(sbuf, 86400, &secs)) { strlcpy(reply, "> Filter: secs 0-86400", 421); return true; }
    if (fbuf[0] && !parseUlong(fbuf, 10000, &soft)) { strlcpy(reply, "> Filter: soft 0-10000", 421); return true; }
    if (soft >= limit) soft = 0;   // a soft limit at or above the hard one is off

    p.payload_prefs[type].rate_limit = (uint16_t)limit;
    p.payload_prefs[type].rate_secs = (uint32_t)(secs ? secs : 60);
    p.soft_limit[type] = (uint16_t)soft;
    f.initLimiters();
    bool ok = f.save(*fsw);
    if (ok) replyf(reply, "> Filter: %s rate %lu/%lu%s", TYPE_NAME[type], limit,
                   (unsigned long)p.payload_prefs[type].rate_secs, soft ? " soft" : "");
    else strlcpy(reply, "> Filter: could not save", 421);
    return true;
  }

  // ---- channel --------------------------------------------------------------
  if (!strcmp(sub, "channel")) {
    if (!rest || !*rest || !strcmp(rest, "list")) {
      int n = snprintf(reply, 421, "> chan:");
      bool any = false;
      for (int i = 0; i < FILTER_CHANNEL_COUNT && n < 400; i++) {
        const char* nm = f.blockedChannelName(i);
        if (!nm || !*nm) continue;
        any = true;
        n += snprintf(reply + n, 421 - n, " %s", nm);
      }
      if (!any) strlcpy(reply, "> chan: none", 421);
      return true;
    }
    const char* cmd = rest;
    const char* nm = strchr(rest, ' ');
    if (!nm || !*(nm + 1)) { strlcpy(reply, "> filter channel [list|add|remove] <name>", 421); return true; }
    char name[28] = {0};
    strlcpy(name, nm + 1, sizeof(name));

    bool ok_change;
    if (!strncmp(cmd, "add", 3)) ok_change = f.addBlockedChannel(name);
    else if (!strncmp(cmd, "remove", 6)) ok_change = f.removeBlockedChannel(name);
    else { strlcpy(reply, "> filter channel [list|add|remove] <name>", 421); return true; }

    if (!ok_change) { replyf(reply, "> Filter: Failed %s %s", strncmp(cmd, "add", 3) ? "remove" : "add", name); return true; }
    if (!f.save(*fsw)) { strlcpy(reply, "> Filter: could not save", 421); return true; }
    replyf(reply, "> Filter: %s %s", strncmp(cmd, "add", 3) ? "unblocked" : "blocked", name);
    return true;
  }

  // ---- hash -----------------------------------------------------------------
  if (!strcmp(sub, "hash")) {
    if (!rest || !*rest) { replyf(reply, "> Filter hash min: %u", p.minimal_hash_bytes); return true; }
    unsigned long v;
    if (!parseUlong(rest, 3, &v) || v < 1) { strlcpy(reply, "> Filter: hash range is 1-3", 421); return true; }
    p.minimal_hash_bytes = (uint8_t)v;
    bool ok = f.save(*fsw);
    if (ok) replyf(reply, "> Filter hash min: %lu", v);
    else strlcpy(reply, "> Filter: could not save", 421);
    return true;
  }

  // ---- malformed ------------------------------------------------------------
  if (!strcmp(sub, "malformed")) {
    if (!rest || !*rest) { replyf(reply, "> Filter malformed scan: %s", p.filter_malformed ? "on" : "off"); return true; }
    if (!strcmp(rest, "on")) p.filter_malformed = 1;
    else if (!strcmp(rest, "off")) p.filter_malformed = 0;
    else { strlcpy(reply, "> Filter: syntax error 'malformed'", 421); return true; }
    bool ok = f.save(*fsw);
    if (ok) replyf(reply, "> Filter malformed scan: %s", p.filter_malformed ? "on" : "off");
    else strlcpy(reply, "> Filter: could not save", 421);
    return true;
  }

  // ---- advert ---------------------------------------------------------------
  if (!strcmp(sub, "advert")) {
    if (!rest || !*rest) { replyf(reply, "> Filter advert window: %u h", p.advert_hours); return true; }
    unsigned long hours = 0;
    if (!strcmp(rest, "clear")) hours = 0;
    else if (!parseUlong(rest, ADVERT_MAX_HOURS, &hours)) {
      replyf(reply, "> Filter: advert range is 0-%u", ADVERT_MAX_HOURS);
      return true;
    }
    p.advert_hours = (uint16_t)hours;
    f.initAdvert();
    bool ok = f.save(*fsw);
    if (ok) replyf(reply, "> Filter advert window: %lu h", hours);
    else strlcpy(reply, "> Filter: could not save", 421);
    return true;
  }

  // ---- path -----------------------------------------------------------------
  if (!strcmp(sub, "path")) {
    char formatted[2 * FILTER_PATH_MAX_LEN + 1];
    if (!rest || !*rest || !strcmp(rest, "list")) {
      int n = snprintf(reply, 421, "> path:");
      bool any = false;
      for (int i = 0; i < FILTER_PATH_COUNT && n < 400; i++) {
        const PathPrefix& pp = p.path_block[i];
        if (pp.len == 0) continue;
        any = true;
        char one[2 * FILTER_PATH_MAX_LEN + 1];
        FilterPath::format(one, sizeof(one), pp);
        n += snprintf(reply + n, 421 - n, " %s", one);
      }
      if (!any) strlcpy(reply, "> path: none", 421);
      return true;
    }
    const char* hex = strchr(rest, ' ');
    if (!hex || !*(hex + 1)) { strlcpy(reply, "> filter path [list|add|remove] <hex 2-8>", 421); return true; }
    bool adding = !strncmp(rest, "add", 3);
    bool removing = !strncmp(rest, "remove", 6);
    if (!adding && !removing) { strlcpy(reply, "> filter path [list|add|remove] <hex>", 421); return true; }

    bool ok_change = adding ? f.addPath(hex + 1, formatted) : f.removePath(hex + 1, formatted);
    if (!ok_change) {
      if (!formatted[0]) replyf(reply, "> Filter: error bad hex '%s'", hex + 1);
      else replyf(reply, "> Filter: Failed %s %s", adding ? "add" : "remove", formatted);
      return true;
    }
    if (!f.save(*fsw)) { strlcpy(reply, "> Filter: could not save", 421); return true; }
    replyf(reply, "> Filter: path %s %s", adding ? "blocked" : "unblocked", formatted);
    return true;
  }

  // ---- sender / text --------------------------------------------------------
  if (!strcmp(sub, "sender") || !strcmp(sub, "text")) {
    const bool is_sender = !strcmp(sub, "sender");
    SenderRule* sr = p.sender_rules;
    TextRule*  tr = p.text_rules;
    const int  count = FILTER_RULE_COUNT;

    if (!rest || !*rest || !strcmp(rest, "list")) {
      int n = snprintf(reply, 421, "> %s:", is_sender ? "sender" : "text");
      bool any = false;
      for (int i = 0; i < count && n < 390; i++) {
        const char* pat = is_sender ? sr[i].name : tr[i].text;
        if (!pat[0]) continue;
        any = true;
        uint16_t secs = is_sender ? sr[i].secs : tr[i].secs;
        uint8_t prob = is_sender ? sr[i].prob : tr[i].prob;
        n += snprintf(reply + n, 421 - n, " %s(%u/%u)", pat, secs, prob);
      }
      if (!any) strlcpy(reply, is_sender ? "> sender: none" : "> text: none", 421);
      return true;
    }

    const char* p1 = strchr(rest, ' ');
    if (!p1) { strlcpy(reply, "> filter sender|text [list|add|remove] ...", 421); return true; }
    const char* pat = p1 + 1;
    char pattern[FILTER_TEXT_LEN] = {0};
    {
      const char* sp = strchr(pat, ' ');
      size_t n = sp ? (size_t)(sp - pat) : strlen(pat);
      size_t max = is_sender ? FILTER_SENDER_LEN - 1 : FILTER_TEXT_LEN - 1;
      if (n > max) { replyf(reply, "> Filter: error pattern too long (max %u)", (unsigned)max); return true; }
      memcpy(pattern, pat, n);
      pattern[n] = 0;
    }

    if (!strncmp(rest, "remove", 6)) {
      bool ok_change = is_sender ? f.removeSenderRule(pattern) : f.removeTextRule(pattern);
      if (!ok_change) { replyf(reply, "> Filter: Failed remove %s", pattern); return true; }
      if (!f.save(*fsw)) { strlcpy(reply, "> Filter: could not save", 421); return true; }
      replyf(reply, "> Filter: %s rule removed %s", is_sender ? "sender" : "text", pattern);
      return true;
    }

    if (!strncmp(rest, "add", 3)) {
      // optional [secs] [prob]
      const char* after = strchr(pat, ' ');
      char sbuf[12] = {0}, bbuf[12] = {0};
      if (after && *(after + 1)) {
        const char* q = after + 1;
        const char* qsp = strchr(q, ' ');
        size_t qn = qsp ? (size_t)(qsp - q) : strlen(q);
        if (qn >= sizeof(sbuf)) { strlcpy(reply, "> Filter: syntax error", 421); return true; }
        memcpy(sbuf, q, qn);
        if (qsp) strlcpy(bbuf, qsp + 1, sizeof(bbuf));
      }
      uint16_t secs = 0;
      uint8_t prob = 100;
      if (!FilterRules::parseArgs(sbuf[0] ? sbuf : nullptr, bbuf[0] ? bbuf : nullptr, &secs, &prob)) {
        strlcpy(reply, "> Filter: error secs 0-65535, prob 1-100", 421);
        return true;
      }
      bool ok_change = is_sender ? f.addSenderRule(pattern, secs, prob)
                                 : f.addTextRule(pattern, secs, prob);
      if (!ok_change) { replyf(reply, "> Filter: Failed add %s", pattern); return true; }
      if (!f.save(*fsw)) { strlcpy(reply, "> Filter: could not save", 421); return true; }
      replyf(reply, "> Filter: %s rule %s (%u/%u)", is_sender ? "sender" : "text", pattern, secs, prob);
      return true;
    }

    strlcpy(reply, "> filter sender|text [list|add|remove] ...", 421);
    return true;
  }

  // ---- watch ----------------------------------------------------------------
  if (!strcmp(sub, "watch")) {
    if (!rest || !*rest || !strcmp(rest, "list")) {
      int n = snprintf(reply, 421, "> watch: Public");
      for (int i = 0; i < FILTER_WATCH_COUNT && n < 400; i++) {
        const char* nm = f.watchChannelName(i);
        if (!nm || !*nm) continue;
        n += snprintf(reply + n, 421 - n, " %s", nm);
      }
      return true;
    }
    const char* p1 = strchr(rest, ' ');
    if (!p1 || !*(p1 + 1)) { strlcpy(reply, "> filter watch [list|add|remove] <#name>", 421); return true; }
    char name[28] = {0};
    strlcpy(name, p1 + 1, sizeof(name));

    bool adding = !strncmp(rest, "add", 3);
    bool removing = !strncmp(rest, "remove", 6);
    if (!adding && !removing) { strlcpy(reply, "> filter watch [list|add|remove] <#name>", 421); return true; }

    bool ok_change = adding ? f.addWatchChannel(name) : f.removeWatchChannel(name);
    if (!ok_change) { replyf(reply, "> Filter: Failed %s %s", adding ? "add" : "remove", name); return true; }
    if (!f.save(*fsw)) { strlcpy(reply, "> Filter: could not save", 421); return true; }
    replyf(reply, "> Filter: watch %s %s", adding ? "added" : "removed", name);
    return true;
  }

  // ---- age ------------------------------------------------------------------
  if (!strcmp(sub, "age")) {
    if (!rest || !*rest) { replyf(reply, "> Filter age: %u min", p.age_mins); return true; }
    uint16_t mins;
    if (!MessageAge::parseMins(rest, &mins)) {
      strlcpy(reply, "> Filter: age range is 0-10080 min or off", 421);
      return true;
    }
    p.age_mins = mins;
    bool ok = f.save(*fsw);
    if (ok) replyf(reply, "> Filter age: %u min", mins);
    else strlcpy(reply, "> Filter: could not save", 421);
    return true;
  }

  // ---- stats ----------------------------------------------------------------
  if (!strcmp(sub, "stats")) {
    const Counters& c = f.counters();
    const char* topic = rest && *rest ? rest : "";

    if (!*topic) {
      replyf(reply, "> total %lu | air %lus | top: see filter stats <topic>",
             (unsigned long)c.total(), (unsigned long)f.savedAirtimeSecs());
      return true;
    }
    if (!strcmp(topic, "hops")) {
      int n = snprintf(reply, 421, "> [TYPE:DROPS(MAX)]");
      for (uint8_t i = 0; i < FILTER_TYPE_COUNT && n < 400; i++) {
        if (!c.hops[i]) continue;
        n += snprintf(reply + n, 421 - n, " %s:%lu(%u)", TYPE_NAME[i],
                      (unsigned long)c.hops[i], p.payload_prefs[i].hops_max);
      }
      return true;
    }
    if (!strcmp(topic, "rate")) {
      int n = snprintf(reply, 421, "> [TYPE:DROPS(LIMIT)]");
      for (uint8_t i = 0; i < FILTER_TYPE_COUNT && n < 400; i++) {
        if (!c.rate[i]) continue;
        n += snprintf(reply + n, 421 - n, " %s:%lu(%u)", TYPE_NAME[i],
                      (unsigned long)c.rate[i], p.payload_prefs[i].rate_limit);
      }
      return true;
    }
    if (!strcmp(topic, "channel")) {
      int n = snprintf(reply, 421, "> [CHANNEL:DROPS]");
      for (int i = 0; i < FILTER_CHANNEL_COUNT && n < 400; i++) {
        if (!c.channel_slot[i]) continue;
        n += snprintf(reply + n, 421 - n, " %s:%lu", f.blockedChannelName(i),
                      (unsigned long)c.channel_slot[i]);
      }
      if (n == (int)strlen("> [CHANNEL:DROPS]")) replyf(reply, "> channel drops: %lu", (unsigned long)c.channel);
      return true;
    }
    if (!strcmp(topic, "hash")) {
      replyf(reply, "> hash %lu (1B %lu, 2B %lu, 4B %lu, 8B %lu)", (unsigned long)c.hash,
             (unsigned long)c.hash_size[0], (unsigned long)c.hash_size[1],
             (unsigned long)c.hash_size[2], (unsigned long)c.hash_size[3]);
      return true;
    }
    if (!strcmp(topic, "malformed")) {
      static const char* R[] = {"short", "stamp", "empty", "utf8"};
      replyf(reply, "> bad %lu (short %lu, stamp %lu, empty %lu, utf8 %lu)",
             (unsigned long)c.malformed,
             (unsigned long)c.malformed_reason[0], (unsigned long)c.malformed_reason[1],
             (unsigned long)c.malformed_reason[2], (unsigned long)c.malformed_reason[3]);
      (void)R;
      return true;
    }
    if (!strcmp(topic, "advert")) { replyf(reply, "> advert window drops: %lu (cache %d/%d)",
                                           (unsigned long)c.advert, f.advertCacheCount(), ADVERT_CACHE_SIZE); return true; }
    if (!strcmp(topic, "path")) {
      int n = snprintf(reply, 421, "> path %lu", (unsigned long)c.path);
      for (int i = 0; i < FILTER_PATH_COUNT && n < 400; i++) {
        if (!c.path_slot[i]) continue;
        char one[2 * FILTER_PATH_MAX_LEN + 1];
        FilterPath::format(one, sizeof(one), p.path_block[i]);
        n += snprintf(reply + n, 421 - n, " %s:%lu", one[0] ? one : "?", (unsigned long)c.path_slot[i]);
      }
      return true;
    }
    if (!strcmp(topic, "air")) {
      replyf(reply, "> airtime saved: %lu s (%lu ms)", (unsigned long)f.savedAirtimeSecs(),
             (unsigned long)c.air_ms);
      return true;
    }
    if (!strcmp(topic, "sender") || !strcmp(topic, "text")) {
      const bool s2 = !strcmp(topic, "sender");
      int n = snprintf(reply, 421, "> %s %lu:", s2 ? "sender" : "text",
                       (unsigned long)(s2 ? c.sender : c.text));
      for (int i = 0; i < FILTER_RULE_COUNT && n < 390; i++) {
        uint32_t drops = s2 ? c.sender_slot[i] : c.text_slot[i];
        if (!drops) continue;
        const char* pat = s2 ? p.sender_rules[i].name : p.text_rules[i].text;
        n += snprintf(reply + n, 421 - n, " %s:%lu", pat[0] ? pat : "?", (unsigned long)drops);
      }
      return true;
    }
    if (!strcmp(topic, "age")) { replyf(reply, "> age drops: %lu (limit %u min)",
                                        (unsigned long)c.age, p.age_mins); return true; }
    if (!strcmp(topic, "top")) {
      // The eight busiest 1-byte source hashes.
      uint8_t idx[FILTER_TOP_COUNT] = {0};
      uint16_t val[FILTER_TOP_COUNT] = {0};
      for (int s = 0; s < FILTER_SRC_COUNT; s++) {
        uint16_t v = c.src[s];
        if (!v) continue;
        for (int k = 0; k < FILTER_TOP_COUNT; k++) {
          if (v > val[k]) {
            for (int m = FILTER_TOP_COUNT - 1; m > k; m--) { val[m] = val[m-1]; idx[m] = idx[m-1]; }
            val[k] = v; idx[k] = (uint8_t)s;
            break;
          }
        }
      }
      int n = snprintf(reply, 421, "> top src:");
      for (int k = 0; k < FILTER_TOP_COUNT && n < 400; k++) {
        if (!val[k]) break;
        n += snprintf(reply + n, 421 - n, " %02X:%u", idx[k], val[k]);
      }
      if (n == (int)strlen("> top src:")) strlcpy(reply, "> top src: none", 421);
      return true;
    }

    strlcpy(reply, "> filter stats [hops|rate|channel|hash|malformed|top|advert|path|air|sender|text|age]", 421);
    return true;
  }

  replyf(reply, "> Filter: syntax error '%s'", sub);
  return true;
}
