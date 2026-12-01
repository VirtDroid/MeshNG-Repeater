// MeshNG packet filter — the "forward or not" gate for flood packets.
//
// Ported from Dutch-MeshCore/MeshCore dmc-dev.  It hooks the repeater's
// allowPacketForward(), i.e. it decides whether a packet already received,
// de-duplicated and region-checked gets retransmitted — not whether it is
// displayed.  Not forwarding costs no airtime, which is the whole point.
//
// Check order (cheap first, decrypt last):
//   1. filter off            -> PASS
//   2. direct route          -> PASS (never filtered)
//   3. ACL contact           -> PASS (priority)
//   4. path hash size        -> DROP  (recordHash)
//   5. blocked path prefix   -> DROP  (recordPath)
//   6. hop limit for type    -> DROP  (recordHops)
//   7. per-origin advert window (before the rate limiter: a chatty node must
//      not eat the type's budget and take legitimate adverts down with it)
//   8. per-type rate limiter (hard cutoff or soft ramp)
//   9. GRP_TXT: short, blocked channel, then the decrypted checks
//      (malformed / age / sender / text rules)
//  10. PASS
//
// Persistence is a raw dump of FilterPrefs to /filter_prefs.  New fields are
// only ever appended, and load() defaults any field the file did not cover —
// see FilterStat::fieldLoaded().

#pragma once

#include <Arduino.h>
#include <FS.h>

#include "AdvertLimiter.h"
#include "FilterStats.h"
#include "Limiter.h"
#include "MessageAge.h"
#include "MessageContent.h"
#include "PathBlock.h"
#include "SenderRules.h"

namespace mesh {
class Packet;
class GroupChannel;
}

#define FILTER_PREFS_FILE "/filter_prefs"

// The Public channel's secret is a MeshCore constant; its hash happens to be 0x11.
#define FILTER_PUBLIC_HASH 0x11

// Upstream hard limits the filter must respect.
#define FILTER_TYPE_COUNT MESHOS_FILTER_TYPE_COUNT

struct ChannelDetails {
  uint8_t hash;                 // channel_hash[0]
  uint8_t secret[32];           // derived from the name
  char    name[32];

  ChannelDetails() : hash(0) { memset(secret, 0, sizeof(secret)); name[0] = 0; }
};

struct FilterPrefs {
  uint8_t     filter_enabled = false;
  PayloadPrefs payload_prefs[FILTER_TYPE_COUNT] = {
    {8, 5, 60},   // 00 REQ
    {8, 5, 60},   // 01 RESPONSE
    {8, 20, 60},  // 02 TXT_MSG
    {8, 5, 60},   // 03 ACK
    {8, 10, 60},  // 04 ADVERT
    {32, 20, 60}, // 05 GRP_TXT  (relays group traffic by design)
    {8, 5, 60},   // 06 GRP_DATA
    {8, 5, 60},   // 07 ANON_REQ
    {8, 5, 60},   // 08 PATH
    {8, 5, 60},   // 09 TRACE
    {8, 5, 60},   // 10 MULTIPART
    {8, 5, 60},   // 11 CONTROL
  };
  ChannelDetails filter_channels[FILTER_CHANNEL_COUNT];
  uint8_t minimal_hash_bytes = 1;
  uint8_t filter_malformed   = false;

  // --- appended over time; load() defaults whatever an older file lacked -----
  uint16_t soft_limit[FILTER_TYPE_COUNT] = {};
  uint16_t advert_hours = 0;                        // 0 = per-origin window off
  uint8_t  dryrun       = false;
  PathPrefix   path_block[FILTER_PATH_COUNT]   = {};
  SenderRule   sender_rules[FILTER_RULE_COUNT] = {};
  TextRule     text_rules[FILTER_RULE_COUNT]   = {};
  ChannelDetails watch_channels[FILTER_WATCH_COUNT];
  uint16_t age_mins = 0;                            // 0 = off
};

class MeshOSPacketFilter {
public:
  using Packet = mesh::Packet;
  using GroupChannel = mesh::GroupChannel;

  MeshOSPacketFilter();

  // ---- main entry point -----------------------------------------------------
  // True = forward, false = drop.  Returns true immediately when disabled.
  bool allowPacketForward(const Packet* packet);

  // ---- settings -------------------------------------------------------------
  FilterPrefs& prefs() { return _prefs; }
  const FilterPrefs& prefs() const { return _prefs; }
  bool enabled() const { return _prefs.filter_enabled != 0; }
  bool dryrun() const { return _prefs.dryrun != 0; }
  void setEnabled(bool on) { _prefs.filter_enabled = on ? 1 : 0; }
  void setDryrun(bool on) { _prefs.dryrun = on ? 1 : 0; }
  void resetPrefs();
  void resetStats() { _cnt.reset(); }
  const Counters& counters() const { return _cnt; }
  Counters& counters() { return _cnt; }

  // Must be called after ANY change to payload_prefs or soft_limit.  A path
  // that replaces _prefs but skips this leaves the limiters enforcing the old
  // (or all-zero = "no limit") values — a bug the upstream fork hit too.
  void initLimiters();
  void initAdvert();

  // ---- persistence ----------------------------------------------------------
  bool load(fs::FS& fs);
  bool save(fs::FS& fs) const;

  // ---- channel helpers ------------------------------------------------------
  static bool getChannelHash(const char* name, uint8_t* hash_out, uint8_t* secret_out);
  bool addBlockedChannel(const char* name);
  bool removeBlockedChannel(const char* name);
  bool addWatchChannel(const char* name);
  bool removeWatchChannel(const char* name);
  const char* blockedChannelName(int slot) const;
  const char* watchChannelName(int slot) const;

  // ---- rule helpers ---------------------------------------------------------
  bool addPath(const char* hex, char* formatted);
  bool removePath(const char* hex, char* formatted);
  bool addSenderRule(const char* name, uint16_t secs, uint8_t prob);
  bool removeSenderRule(const char* name);
  bool addTextRule(const char* text, uint16_t secs, uint8_t prob);
  bool removeTextRule(const char* text);
  bool hasContentRules() const;
  const uint8_t* watchedSecret(uint8_t channel_hash) const;
  bool validMessageContent(const uint8_t* data, uint8_t len, uint8_t* reason);

  // ---- stats ----------------------------------------------------------------
  // Estimated airtime the filter saved (or would save, in dry-run), seconds.
  uint32_t savedAirtimeSecs() const { return _cnt.air_ms / 1000; }
  // Total drops across every reason, for the OLED status screen.
  uint32_t drops() const { return _cnt.total(); }
  int advertCacheCount() const { return _advert.getCount(); }
  void setRadioForAirtime(uint32_t (*estimate)(uint16_t len));

private:
  FilterPrefs _prefs;
  Limiter     _limiters[FILTER_TYPE_COUNT];
  AdvertLimiter _advert;
  uint32_t    _sender_last[FILTER_RULE_COUNT];
  uint32_t    _text_last[FILTER_RULE_COUNT];
  Counters    _cnt;
  uint32_t    _rng_state;
  uint32_t    (*_airtime_estimate)(uint16_t len);   // null = airtime stat off

  // Every drop funnels through here so dry-run and the airtime estimate apply
  // to every reason alike.  Returns the forwarding verdict.
  bool drop(const Packet* packet);
  uint8_t nextRandom();
  static bool srcHash(const Packet* packet, uint8_t* out);
  bool isPriorityContact(const Packet* packet) const;
  void sanitize();
};

extern MeshOSPacketFilter packet_filter;
