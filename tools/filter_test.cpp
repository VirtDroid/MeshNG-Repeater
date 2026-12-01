// Host tests for the MeshNG packet filter policy modules.
//
// Covers the behaviours the reference firmware checks in its `native` gtest
// suites.  Every module here is header-only and takes `now` and a random roll
// as parameters, so no device is needed:
//
//   g++ -std=c++17 -O2 -I src/meshos/filter -o filtertest tools/filter_test.cpp && ./filtertest

#include <cstdio>
#include <cstring>
#include <cstdlib>

#include "AdvertLimiter.h"
#include "FilterStats.h"
#include "Limiter.h"
#include "MessageAge.h"
#include "MessageContent.h"
#include "PathBlock.h"
#include "SenderRules.h"

static int g_pass = 0, g_fail = 0;

#define CHECK(cond, what) do { \
  if (cond) { g_pass++; } else { g_fail++; std::printf("  FAIL  %s  (line %d)\n", what, __LINE__); } \
} while (0)

// ---------------------------------------------------------------- Limiter ----
static void test_limiter() {
  std::printf("Limiter\n");

  { Limiter l; l.init(0, 60, 0); for (int i = 0; i < 100; i++) CHECK(l.allow(1, 0), "limit 0 allows"); }

  {
    Limiter l; l.init(5, 60, 0);
    int allowed = 0;
    for (int i = 0; i < 10; i++) if (l.allow(100, 0)) allowed++;
    CHECK(allowed == 5, "hard cutoff allows exactly the limit");
  }

  {
    Limiter l; l.init(5, 60, 0);
    for (int i = 0; i < 5; i++) l.allow(100, 0);
    CHECK(!l.allow(100, 0), "6th in the window is dropped");
    CHECK(l.allow(200, 0), "a fresh window allows again");
  }

  {
    Limiter l; l.init(10, 60, 10);
    int allowed = 0;
    for (int i = 0; i < 20; i++) if (l.allow(5, 128)) allowed++;
    CHECK(allowed == 10, "soft == limit falls back to a hard cutoff");
  }

  {
    Limiter l; l.init(20, 60, 15);
    int allowed = 0;
    for (int i = 0; i < 15; i++) if (l.allow(9, 255)) allowed++;
    CHECK(allowed == 15, "everything below soft passes even on a worst roll");
  }

  {
    Limiter l; l.init(20, 60, 15);
    for (int i = 0; i < 20; i++) l.allow(9, 0);
    CHECK(!l.allow(9, 0), "past the hard limit is always dropped");
  }

  {
    // count 16..20 with limit 20, soft 15 -> threshold 256/5 * (20-count)
    Limiter l; l.init(20, 60, 15);
    for (int i = 0; i < 15; i++) l.allow(9, 0);
    const int expect[5] = { 204, 153, 102, 51, 0 };
    for (int k = 0; k < 5; k++) {
      const uint8_t roll = 100;
      CHECK(l.allow(9, roll) == (roll < expect[k]), "soft band ramps linearly down");
    }
  }
}

// ---------------------------------------------------------- AdvertLimiter ----
static void test_advert() {
  std::printf("AdvertLimiter\n");

  AdvertLimiter a;
  const uint8_t k1[4] = {1, 2, 3, 4};
  const uint8_t k2[4] = {9, 2, 3, 4};

  CHECK(a.allow(k1, 1000), "window off (0 h) always allows");

  a.setWindowHours(1);
  a.clear();
  CHECK(a.allow(k1, 1000), "first advert passes");
  CHECK(!a.allow(k1, 2000), "a repeat inside the window is dropped");
  CHECK(a.allow(k1, 1000 + 3600u * 1000u), "after the window it passes");
  CHECK(!a.allow(k1, 1000 + 3600u * 1000u + 5), "and a new window has started");

  a.clear();
  CHECK(a.allow(k1, 500), "source 1 passes");
  CHECK(a.allow(k2, 500), "source 2 passes independently");

  a.clear();
  a.allow(k1, 100);
  a.allow(k1, 500);                                  // dropped
  CHECK(a.allow(k1, 100 + 3600u * 1000u), "a drop does not slide the window");

  a.clear();
  const uint32_t near_wrap = 0xFFFFFFFFu - 1000;
  a.allow(k1, near_wrap);
  CHECK(!a.allow(k1, near_wrap + 500), "wrap: still inside the window");
  CHECK(a.allow(k1, near_wrap + 3600u * 1000u), "wrap: the window elapsed correctly");

  a.clear();
  uint8_t key[4] = {0, 0, 0, 0};
  for (int i = 0; i < ADVERT_CACHE_SIZE + 50; i++) {
    key[0] = (uint8_t)i; key[1] = (uint8_t)(i >> 8);
    a.allow(key, (uint32_t)i);
  }
  CHECK(a.getCount() == ADVERT_CACHE_SIZE, "cache saturates at its capacity");
}

// -------------------------------------------------------------- PathBlock ----
static void test_path() {
  std::printf("PathBlock\n");

  PathPrefix list[FILTER_PATH_COUNT];
  memset(list, 0, sizeof(list));
  char formatted[2 * FILTER_PATH_MAX_LEN + 1];

  CHECK(FilterPath::add(list, FILTER_PATH_COUNT, "a1b2", formatted), "add parses hex");
  CHECK(strcmp(formatted, "A1B2") == 0, "canonical form is upper case");
  CHECK(!FilterPath::add(list, FILTER_PATH_COUNT, "a1b2", formatted), "duplicate rejected");
  CHECK(!FilterPath::add(list, FILTER_PATH_COUNT, "zz", formatted), "bad hex rejected");
  CHECK(formatted[0] == 0, "formatted stays empty on a parse error");
  CHECK(!FilterPath::add(list, FILTER_PATH_COUNT, "a1b", formatted), "odd digit count rejected");
  CHECK(!FilterPath::add(list, FILTER_PATH_COUNT, "a1b2c3d4e5", formatted), "over 4 bytes rejected");

  {
    // 2-byte entries, A1B2 is the first entry
    const uint8_t path2[] = { 0xA1, 0xB2, 0x55, 0x00 };
    CHECK(FilterPath::findMatch(path2, 2, 2, list, FILTER_PATH_COUNT) == 0,
          "a 2-byte prefix matches a 2-byte path entry");
    // ... and it must NOT match when the same bytes straddle an entry boundary
    const uint8_t path2b[] = { 0x00, 0xA1, 0xB2, 0x55 };
    CHECK(FilterPath::findMatch(path2b, 2, 2, list, FILTER_PATH_COUNT) == -1,
          "a prefix only matches on an entry boundary");
    const uint8_t path1[] = { 0xA1, 0xB2, 0x00 };         // 1-byte entries
    CHECK(FilterPath::findMatch(path1, 1, 3, list, FILTER_PATH_COUNT) == -1,
          "a 2-byte prefix never matches 1-byte entries");
  }

  CHECK(FilterPath::remove(list, FILTER_PATH_COUNT, "A1B2", formatted), "remove works");

  memset(list, 0, sizeof(list));
  for (int i = 0; i < FILTER_PATH_COUNT; i++) {
    char hx[8]; std::snprintf(hx, sizeof(hx), "A1%02X", i);   // 4 hex digits
    CHECK(FilterPath::add(list, FILTER_PATH_COUNT, hx, formatted), "fill a slot");
  }
  CHECK(!FilterPath::add(list, FILTER_PATH_COUNT, "FFEE", formatted), "a full list rejects");
}

// ------------------------------------------------------------ MessageAge ----
static void test_age() {
  std::printf("MessageAge\n");

  const uint32_t clock_unset = 1700000000u;
  const uint32_t now = 1795000000u;

  CHECK(!MessageAge::clockSet(clock_unset), "a clock below the threshold is not set");
  CHECK(MessageAge::clockSet(now), "a clock above it is set");

  CHECK(MessageAge::implausible(0, now), "a zero stamp is implausible");
  // a zero stamp is rejected regardless of the clock; with the clock unset a
  // *non-zero* stamp is not judged at all
  CHECK(MessageAge::implausible(0, clock_unset), "a zero stamp is garbage even with no clock");
  CHECK(!MessageAge::implausible(clock_unset - 99999u, clock_unset),
        "no verdict on a real stamp while the clock is unset");
  CHECK(!MessageAge::implausible(now, now), "a current stamp is fine");
  CHECK(MessageAge::implausible(now - 8u * 24u * 3600u, now), "a week in the past is implausible");
  CHECK(MessageAge::implausible(now + 8u * 24u * 3600u, now), "a week ahead is implausible");

  CHECK(!MessageAge::outsideLimit(now, now, 0), "limit 0 is off");
  CHECK(!MessageAge::outsideLimit(now - 99999u, now, 0), "off drops nothing whatever the age");
  CHECK(!MessageAge::outsideLimit(now, clock_unset, 60), "no age verdict while the clock is unset");
  CHECK(MessageAge::outsideLimit(now - 3601u, now, 60), "older than 60 min is outside");
  CHECK(!MessageAge::outsideLimit(now - 3599u, now, 60), "younger than 60 min is inside");
  CHECK(MessageAge::outsideLimit(now + 3601u, now, 60), "the future side is checked too");

  uint16_t mins = 0;
  CHECK(MessageAge::parseMins("60", &mins) && mins == 60, "parse minutes");
  CHECK(MessageAge::parseMins("off", &mins) && mins == 0, "parse off");
  CHECK(!MessageAge::parseMins("10081", &mins), "over the maximum rejected");
  CHECK(!MessageAge::parseMins("-5", &mins), "negative rejected");
  CHECK(!MessageAge::parseMins("abc", &mins), "non-numeric rejected");
}

// -------------------------------------------------------- MessageContent ----
static void test_content() {
  std::printf("MessageContent\n");

  CHECK(!MessageContent::isValidUTF8((const uint8_t*)"", 0), "empty is invalid");
  CHECK(MessageContent::isValidUTF8((const uint8_t*)"hello", 5), "ASCII is valid");
  const uint8_t cyr[] = {0xD0,0x9F,0xD1,0x80,0xD0,0xB8,0xD0,0xB2,0xD0,0xB5,0xD1,0x82};
  CHECK(MessageContent::isValidUTF8(cyr, sizeof(cyr)), "Cyrillic UTF-8 is valid");
  const uint8_t cont[] = {0x80};
  CHECK(!MessageContent::isValidUTF8(cont, 1), "a stray continuation byte is invalid");
  const uint8_t overlong[] = {0xC0, 0xAF};            // overlong '/'
  CHECK(!MessageContent::isValidUTF8(overlong, 2), "overlong forms are rejected");
  const uint8_t surrogate[] = {0xED, 0xA0, 0x80};     // U+D800
  CHECK(!MessageContent::isValidUTF8(surrogate, 3), "surrogates are rejected");
  const uint8_t nonchar[] = {0xEF, 0xB7, 0x90};       // U+FDD0
  CHECK(!MessageContent::isValidUTF8(nonchar, 3), "non-characters are rejected");

  // validate(): timestamp, then the body
  const uint32_t now = 1795000000u;
  uint8_t reason = 0;
  uint8_t buf[64];

  CHECK(!MessageContent::validate(buf, 3, now, &reason) && reason == MALFORMED_SHORT,
        "a short plaintext is MALFORMED_SHORT");

  memset(buf, 0, sizeof(buf));
  CHECK(!MessageContent::validate(buf, 10, now, &reason) && reason == MALFORMED_TIMESTAMP,
        "a zero timestamp is MALFORMED_TIMESTAMP");

  // valid: timestamp, flags 0 (plain), body
  memset(buf, 0, sizeof(buf));
  memcpy(buf, &now, 4);
  buf[4] = 0;
  const char* body = "Bob: hi";
  memcpy(buf + 5, body, strlen(body));
  CHECK(MessageContent::validate(buf, (uint8_t)(5 + strlen(body)), now, &reason),
        "a well-formed plaintext validates");

  // empty body
  buf[5] = 0;
  CHECK(!MessageContent::validate(buf, 6, now, &reason) && reason == MALFORMED_EMPTY,
        "an empty body is MALFORMED_EMPTY");

  // invalid UTF-8 body
  buf[5] = (uint8_t)0xFF;
  buf[6] = 0;
  CHECK(!MessageContent::validate(buf, 7, now, &reason) && reason == MALFORMED_UTF8,
        "a broken body is MALFORMED_UTF8");
}

// ------------------------------------------------------------- SenderRules ---
static void test_rules() {
  std::printf("SenderRules\n");

  // name matching
  CHECK(FilterRules::matchName("Bob", "Bob", 3), "exact name matches");
  CHECK(!FilterRules::matchName("Bob", "Bobby", 5), "an exact name does not prefix-match");
  CHECK(FilterRules::matchName("Bot*", "Botzilla", 8), "a '*' suffix is a prefix match");
  CHECK(FilterRules::matchName("*", "anything", 8), "a lone '*' matches everything");
  CHECK(!FilterRules::matchName("bob", "Bob", 3), "sender matching is case-sensitive");

  // text matching
  CHECK(FilterRules::matchText("BEACON", "xxBEACONxx", 10), "text is a substring match");
  CHECK(FilterRules::matchText("^BEACON", "BEACON here", 11), "'^' anchors at the start");
  CHECK(!FilterRules::matchText("^BEACON", "xBEACON", 7), "'^' does not match in the middle");

  // evaluate(): step-aside semantics
  SenderRule rules[FILTER_RULE_COUNT];
  memset(rules, 0, sizeof(rules));
  uint32_t last[FILTER_RULE_COUNT];
  uint32_t passes[FILTER_RULE_COUNT];
  memset(last, 0, sizeof(last));
  memset(passes, 0, sizeof(passes));

  FilterRules::addRule(rules, FILTER_RULE_COUNT, "Bot*", 0, 100);
  FilterRules::addRule(rules, FILTER_RULE_COUNT, "*", 0, 100);

  auto matchBot = [](const SenderRule& r) { return FilterRules::matchName(r.name, "Bot1", 4); };
  CHECK(FilterRules::evaluate(rules, FILTER_RULE_COUNT, 1000, 0, last, passes, matchBot) == 0,
        "the first matching rule decides");

  // a failed roll steps aside and the next rule decides
  memset(rules, 0, sizeof(rules));
  memset(last, 0, sizeof(last));
  FilterRules::addRule(rules, FILTER_RULE_COUNT, "Bot*", 0, 50);
  FilterRules::addRule(rules, FILTER_RULE_COUNT, "*", 0, 100);
  CHECK(FilterRules::evaluate(rules, FILTER_RULE_COUNT, 1000, 90, last, passes, matchBot) == 1,
        "a failed probability roll steps aside to the next rule");
  CHECK(FilterRules::evaluate(rules, FILTER_RULE_COUNT, 1000, 10, last, passes, matchBot) == 0,
        "a successful roll lets the first rule decide");

  // throttle: one pass per window, and a drop does not slide it
  memset(rules, 0, sizeof(rules));
  memset(last, 0, sizeof(last));
  memset(passes, 0, sizeof(passes));
  FilterRules::addRule(rules, FILTER_RULE_COUNT, "Bob", 60, 100);
  auto matchBob = [](const SenderRule& r) { return FilterRules::matchName(r.name, "Bob", 3); };

  CHECK(FilterRules::evaluate(rules, FILTER_RULE_COUNT, 1000, 0, last, passes, matchBob) == -1,
        "first message inside the throttle window passes");
  CHECK(FilterRules::evaluate(rules, FILTER_RULE_COUNT, 2000, 0, last, passes, matchBob) == 0,
        "a second message in the window is dropped");
  CHECK(FilterRules::evaluate(rules, FILTER_RULE_COUNT, 1000 + 60000, 0, last, passes, matchBob) == -1,
        "after the window a message passes again");
  CHECK(passes[0] == 2, "passes are counted");

  // now_ms == 0 must not store 0 (which would mean "never") 
  memset(last, 0, sizeof(last));
  FilterRules::evaluate(rules, FILTER_RULE_COUNT, 0, 0, last, passes, matchBob);
  CHECK(last[0] == 1, "a zero clock is stored as 1, not 0");

  // add / remove
  memset(rules, 0, sizeof(rules));
  CHECK(FilterRules::addRule(rules, FILTER_RULE_COUNT, "Alice", 0, 100), "add a rule");
  CHECK(!FilterRules::addRule(rules, FILTER_RULE_COUNT, "Alice", 0, 100), "duplicate rejected");
  CHECK(!FilterRules::addRule(rules, FILTER_RULE_COUNT, "", 0, 100), "empty pattern rejected");
  CHECK(FilterRules::removeRule(rules, FILTER_RULE_COUNT, "Alice") == 0, "remove returns the slot");
  CHECK(FilterRules::removeRule(rules, FILTER_RULE_COUNT, "Alice") == -1, "removing twice fails");
  CHECK(!FilterRules::anyRule(rules, FILTER_RULE_COUNT), "no rules left");

  // argument parsing
  uint16_t secs; uint8_t prob;
  CHECK(FilterRules::parseArgs(nullptr, nullptr, &secs, &prob) && secs == 0 && prob == 100,
        "defaults are block / 100%");
  CHECK(FilterRules::parseArgs("60", "50", &secs, &prob) && secs == 60 && prob == 50,
        "explicit secs and prob");
  CHECK(!FilterRules::parseArgs("99999", nullptr, &secs, &prob), "secs out of range rejected");
  CHECK(!FilterRules::parseArgs(nullptr, "0", &secs, &prob), "0% rejected (that is a disabled rule)");
  CHECK(!FilterRules::parseArgs(nullptr, "101", &secs, &prob), "over 100% rejected");
}

// ------------------------------------------------------------ parseGroupText --
static void test_group_text() {
  std::printf("parseGroupText\n");

  uint8_t buf[64];
  const uint32_t ts = 0x11223344;
  memcpy(buf, &ts, 4);
  buf[4] = 0;                                     // txt_type 0 = plain
  const char* body = "Bob: hello world";
  memcpy(buf + 5, body, strlen(body));
  const int len = 5 + (int)strlen(body);

  FilterRules::GroupText gt;
  CHECK(FilterRules::parseGroupText(buf, len, &gt), "splits a plain group text");
  CHECK(gt.sender_len == 3 && memcmp(gt.sender, "Bob", 3) == 0, "sender is before ': '");
  CHECK(gt.text_len == 11 && memcmp(gt.text, "hello world", 11) == 0, "text follows ': '");

  buf[4] = (1 << 2);                              // not plain text
  CHECK(!FilterRules::parseGroupText(buf, len, &gt), "a non-plain type is rejected");

  buf[4] = 0;
  const char* noColon = "just text";
  memcpy(buf + 5, noColon, strlen(noColon));
  CHECK(!FilterRules::parseGroupText(buf, 5 + (int)strlen(noColon), &gt),
        "a body without ': ' is rejected");
}

// ---------------------------------------------------------------- Counters ---
static void test_counters() {
  std::printf("Counters\n");

  Counters c;
  FilterStat::recordHops(c, 5);
  FilterStat::recordHops(c, 5);
  FilterStat::recordRate(c, 2);
  FilterStat::recordChannel(c, 3);
  FilterStat::recordMalformed(c, MALFORMED_UTF8);
  FilterStat::recordSrc(c, 0xAB);
  FilterStat::recordPath(c, 1);
  FilterStat::recordSender(c, 0);
  FilterStat::recordText(c, 2);
  FilterStat::recordAge(c);

  CHECK(c.hops[5] == 2, "hops counted per type");
  CHECK(c.rate[2] == 1, "rate counted per type");
  CHECK(c.channel == 1 && c.channel_slot[3] == 1, "channel drop and its slot");
  CHECK(c.malformed == 1 && c.malformed_reason[MALFORMED_UTF8] == 1, "malformed reason breakdown");
  CHECK(c.src[0xAB] == 1, "per-source bucket");
  CHECK(c.path == 1 && c.path_slot[1] == 1, "path drop and its slot");
  CHECK(c.total() == 9, "total adds every reason");

  // saturation, not wrap
  Counters s;
  s.malformed = 0xFFFFFFFFu;
  FilterStat::recordMalformed(s, MALFORMED_SHORT);
  CHECK(s.malformed == 0xFFFFFFFFu, "counters saturate instead of wrapping");

  // out-of-range type must not lose the drop from the total
  Counters o;
  FilterStat::recordHash(o, 9, 200);
  CHECK(o.hash == 1, "an out-of-range breakdown still counts the total");

  // fieldLoaded
  CHECK(FilterStat::fieldLoaded(100, 40, 10), "field covered by the read");
  CHECK(!FilterStat::fieldLoaded(45, 40, 10), "field not covered");
  CHECK(FilterStat::fieldLoaded(50, 40, 10), "field exactly covered");
}

int main() {
  std::printf("MeshNG packet filter - host tests\n\n");
  test_limiter();
  test_advert();
  test_path();
  test_age();
  test_content();
  test_rules();
  test_group_text();
  test_counters();

  std::printf("\n%d passed, %d failed\n", g_pass, g_fail);
  return g_fail ? 1 : 0;
}
