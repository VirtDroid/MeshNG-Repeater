// MeshNG packet filter — settings, counters and the counting helpers.
//
// Ported from Dutch-MeshCore/MeshCore dmc-dev (examples/simple_repeater/
// FilterStats.h).  The policy modules (Limiter, AdvertLimiter, PathBlock,
// SenderRules, MessageAge, MessageContent) are header-only and depend on
// nothing but stdint/string, so the same code runs on the device and in a host
// test.  This file adds the bits those modules need (PAYLOAD_TYPE_COUNT and the
// MalformedReason enum) without pulling in the rest of MeshCore.
//
// Like the original, every record*() bumps its total unconditionally and its
// breakdown only when the bucket index is in range, so an unexpected value can
// never lose a drop.

#pragma once

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "PathBlock.h"
#include "SenderRules.h"

// Payload types 0x00..0x0B; see PAYLOAD_TYPE_* in the mesh library.
static const uint8_t MESHOS_FILTER_TYPE_COUNT = 0x0C;

#define FILTER_CHANNEL_COUNT    16   // blocked channels
#define FILTER_HASH_SIZE_COUNT  4    // (path_len >> 6) + 1
#define FILTER_SRC_COUNT        256  // one bucket per possible 1-byte identity
#define FILTER_TOP_COUNT        8    // offenders listed on the dashboard

// Why MessageContent::validate() rejected a public-channel text.
enum MalformedReason {
  MALFORMED_SHORT = 0,      // too short to hold a timestamp and a type
  MALFORMED_TIMESTAMP = 1,  // zero, or outside the accepted window
  MALFORMED_EMPTY = 2,      // plain text with an empty body
  MALFORMED_UTF8 = 3,       // body is not valid UTF-8
  MALFORMED_REASON_COUNT = 4
};

struct PayloadPrefs {
  uint8_t  hops_max;
  uint16_t rate_limit;
  uint32_t rate_secs;
};

struct Counters {
  uint32_t hops[MESHOS_FILTER_TYPE_COUNT]   = {};
  uint32_t rate[MESHOS_FILTER_TYPE_COUNT]   = {};
  uint32_t channel   = 0;
  uint32_t hash      = 0;
  uint32_t malformed = 0;

  // breakdowns
  uint32_t hash_size[FILTER_HASH_SIZE_COUNT] = {};
  uint32_t hash_type[MESHOS_FILTER_TYPE_COUNT] = {};
  uint32_t channel_slot[FILTER_CHANNEL_COUNT] = {};
  uint32_t malformed_reason[MALFORMED_REASON_COUNT] = {};
  uint16_t src[FILTER_SRC_COUNT] = {};    // drops per 1-byte source hash

  uint32_t advert = 0;                    // per-origin advert window
  uint32_t path   = 0;                    // path-prefix block list
  uint32_t path_slot[FILTER_PATH_COUNT] = {};
  uint32_t air_ms = 0;                    // TX airtime not spent relaying drops

  uint32_t sender = 0;
  uint32_t text   = 0;
  uint32_t sender_slot[FILTER_RULE_COUNT] = {};
  uint32_t text_slot[FILTER_RULE_COUNT]   = {};
  uint32_t sender_pass[FILTER_RULE_COUNT] = {};   // within-budget throttle passes
  uint32_t text_pass[FILTER_RULE_COUNT]   = {};

  uint32_t age = 0;                       // group texts dropped by `age`

  void reset() { *this = Counters(); }

  // Total drops across every reason, for the dashboard headline.
  uint32_t total() const {
    uint32_t t = channel + hash + malformed + advert + path + sender + text + age;
    for (int i = 0; i < MESHOS_FILTER_TYPE_COUNT; i++) t += hops[i] + rate[i];
    return t;
  }
};

namespace FilterStat {

  // Counters saturate rather than wrap: a repeater under attack is exactly when
  // the numbers matter, and a wrapped total reads as "barely anything happened".
  inline void bump(uint32_t& c) { if (c < 0xFFFFFFFFu) c++; }
  inline void bump(uint16_t& c) { if (c < 0xFFFFu) c++; }

  inline void recordHops(Counters& c, uint8_t type) {
    if (type < MESHOS_FILTER_TYPE_COUNT) bump(c.hops[type]);
  }

  inline void recordRate(Counters& c, uint8_t type) {
    if (type < MESHOS_FILTER_TYPE_COUNT) bump(c.rate[type]);
  }

  inline void recordHash(Counters& c, uint8_t hash_size, uint8_t type) {
    bump(c.hash);
    if (hash_size >= 1 && hash_size <= FILTER_HASH_SIZE_COUNT) bump(c.hash_size[hash_size - 1]);
    if (type < MESHOS_FILTER_TYPE_COUNT) bump(c.hash_type[type]);
  }

  inline void recordChannel(Counters& c, int slot) {
    bump(c.channel);
    if (slot >= 0 && slot < FILTER_CHANNEL_COUNT) bump(c.channel_slot[slot]);
  }

  inline void recordMalformed(Counters& c, uint8_t reason) {
    bump(c.malformed);
    if (reason < MALFORMED_REASON_COUNT) bump(c.malformed_reason[reason]);
  }

  inline void recordSrc(Counters& c, uint8_t src_hash) { bump(c.src[src_hash]); }
  inline void recordAdvert(Counters& c) { bump(c.advert); }

  inline void recordPath(Counters& c, int slot) {
    bump(c.path);
    if (slot >= 0 && slot < FILTER_PATH_COUNT) bump(c.path_slot[slot]);
  }

  inline void recordSender(Counters& c, int slot) {
    bump(c.sender);
    if (slot >= 0 && slot < FILTER_RULE_COUNT) bump(c.sender_slot[slot]);
  }

  inline void recordText(Counters& c, int slot) {
    bump(c.text);
    if (slot >= 0 && slot < FILTER_RULE_COUNT) bump(c.text_slot[slot]);
  }

  inline void recordAge(Counters& c) { bump(c.age); }

  inline void recordAir(Counters& c, uint32_t est_ms) {
    c.air_ms = (c.air_ms > 0xFFFFFFFFu - est_ms) ? 0xFFFFFFFFu : c.air_ms + est_ms;
  }

  // True when a raw prefs read of `got` bytes covered the whole field at
  // `offset`; fields appended after the file was written keep their defaults.
  inline bool fieldLoaded(size_t got, size_t offset, size_t size) {
    return got >= offset + size;
  }
}
