// MeshNG packet filter — implementation.
// Ported from Dutch-MeshCore/MeshCore dmc-dev (examples/simple_repeater/
// Filter.cpp).  See filter.h for the check order and the reasoning.

#include "filter.h"

#include "../../MyMesh.h"

#include <Utils.h>

extern MeshOSMesh* meshos_mesh_instance;

MeshOSPacketFilter packet_filter;

// The Public channel's secret, a MeshCore constant (its hash is 0x11).
static const uint8_t PUBLIC_CHANNEL_SECRET[32] = {
  0x8B, 0x33, 0x87, 0xE9, 0xC5, 0xCD, 0xEA, 0x6A,
  0xC9, 0xE5, 0xED, 0xBA, 0xA1, 0x15, 0xCD, 0x72,
  0, 0, 0, 0, 0, 0, 0, 0,
  0, 0, 0, 0, 0, 0, 0, 0
};

MeshOSPacketFilter::MeshOSPacketFilter()
  : _rng_state(0xA5A5F00D), _airtime_estimate(nullptr) {
  memset(_sender_last, 0, sizeof(_sender_last));
  memset(_text_last, 0, sizeof(_text_last));
  initLimiters();
  initAdvert();
}

void MeshOSPacketFilter::initLimiters() {
  for (uint8_t i = 0; i < FILTER_TYPE_COUNT; i++) {
    _limiters[i].init(_prefs.payload_prefs[i].rate_limit,
                      _prefs.payload_prefs[i].rate_secs,
                      _prefs.soft_limit[i]);
  }
}

void MeshOSPacketFilter::initAdvert() {
  _advert.setWindowHours(_prefs.advert_hours);
}

void MeshOSPacketFilter::resetPrefs() {
  _prefs = FilterPrefs();
  memset(_sender_last, 0, sizeof(_sender_last));
  memset(_text_last, 0, sizeof(_text_last));
  _advert.clear();
  initAdvert();
  initLimiters();
}

uint8_t MeshOSPacketFilter::nextRandom() {
  // xorshift32: cheap, dependency-free.  State never allowed to reach 0.
  uint32_t x = _rng_state;
  x ^= x << 13;
  x ^= x >> 17;
  x ^= x << 5;
  _rng_state = x ? x : 0xA5A5F00D;
  return (uint8_t)(_rng_state >> 24);
}

void MeshOSPacketFilter::setRadioForAirtime(uint32_t (*estimate)(uint16_t len)) {
  _airtime_estimate = estimate;
}

bool MeshOSPacketFilter::drop(const Packet* packet) {
  // The airtime a drop saves is what the repeater would have billed for
  // relaying it; in dry-run it is what the drop *would* save.
  if (_airtime_estimate != nullptr) {
    FilterStat::recordAir(_cnt, _airtime_estimate(packet->getRawLength()));
  }
  return _prefs.dryrun;   // dry-run: counted, but still forwarded
}

// The 1-byte identity hash of the originator, where the payload carries one.
// ACK and TRACE have no identity and group traffic is encrypted, so those drops
// only show up in the totals.
bool MeshOSPacketFilter::srcHash(const Packet* packet, uint8_t* out) {
  switch (packet->getPayloadType()) {
    case 0x04:   // ADVERT — payload starts with the sender's public key
      if (packet->payload_len < 1) return false;
      *out = packet->payload[0];
      return true;
    case 0x00:   // REQ
    case 0x01:   // RESPONSE
    case 0x02:   // TXT_MSG
    case 0x07:   // ANON_REQ
    case 0x08:   // PATH — dest hash first, then src
      if (packet->payload_len < 2) return false;
      *out = packet->payload[1];
      return true;
    default:
      return false;
  }
}

// ACL contacts (the nodes an admin explicitly trusts) are never filtered.
bool MeshOSPacketFilter::isPriorityContact(const Packet* packet) const {
  const uint8_t type = packet->getPayloadType();
  if (type != 0x00 && type != 0x01 && type != 0x02 && type != 0x07 && type != 0x08) return false;
  if (packet->payload_len < 2) return false;

  const uint8_t dst_hash = packet->payload[0];
  const uint8_t src_hash = packet->payload[1];

  if (!meshos_mesh_instance) return false;
  // acl is a public member of the upstream MyMesh; MeshOSMesh inherits it.
  ClientACL& acl = meshos_mesh_instance->aclRef();
  for (int i = 0; i < acl.getNumClients(); i++) {
    ClientInfo* client = acl.getClientByIdx(i);
    if (client == nullptr) continue;
    if (client->id.isHashMatch(&src_hash) || client->id.isHashMatch(&dst_hash)) return true;
  }
  return false;
}

bool MeshOSPacketFilter::allowPacketForward(const Packet* packet) {
  if (!_prefs.filter_enabled) return true;
  if (packet->isRouteDirect()) return true;      // direct is never filtered
  if (isPriorityContact(packet)) return true;

  const uint8_t type = packet->getPayloadType();
  uint8_t src = 0;
  const bool have_src = srcHash(packet, &src);

  // ---- path hash size -------------------------------------------------------
  if (packet->getPathHashSize() < _prefs.minimal_hash_bytes) {
    FilterStat::recordHash(_cnt, packet->getPathHashSize(), type);
    if (have_src) FilterStat::recordSrc(_cnt, src);
    return drop(packet);
  }

  // ---- blocked path prefixes (a rogue upstream repeater) --------------------
  const int path_slot = FilterPath::findMatch(packet->path, packet->getPathHashSize(),
                                              packet->getPathHashCount(),
                                              _prefs.path_block, FILTER_PATH_COUNT);
  if (path_slot >= 0) {
    FilterStat::recordPath(_cnt, path_slot);
    if (have_src) FilterStat::recordSrc(_cnt, src);
    return drop(packet);
  }

  if (type < FILTER_TYPE_COUNT) {
    // ---- hop limit ----------------------------------------------------------
    if (packet->getPathHashCount() >= _prefs.payload_prefs[type].hops_max) {
      FilterStat::recordHops(_cnt, type);
      if (have_src) FilterStat::recordSrc(_cnt, src);
      return drop(packet);
    }

    // ---- per-origin advert window (before the rate limiter) -----------------
    if (type == 0x04 && packet->payload_len >= ADVERT_KEY_LEN) {
      if (!_advert.allow(packet->payload, millis())) {
        FilterStat::recordAdvert(_cnt);
        if (have_src) FilterStat::recordSrc(_cnt, src);
        return drop(packet);
      }
    }

    // ---- per-type rate limiter ----------------------------------------------
    const uint32_t now = meshos_mesh_instance
        ? meshos_mesh_instance->getRTCClock()->getCurrentTime() : (millis() / 1000);
    if (!_limiters[type].allow(now, nextRandom())) {
      FilterStat::recordRate(_cnt, type);
      if (have_src) FilterStat::recordSrc(_cnt, src);
      return drop(packet);
    }
  }

  // ---- group text: channel block, then the decrypted checks ------------------
  if (type == 0x05) {
    // Too short to hold a channel hash plus a MAC: cannot be a group text.
    if (packet->payload_len <= PATH_HASH_SIZE + CIPHER_MAC_SIZE) {
      FilterStat::recordMalformed(_cnt, MALFORMED_SHORT);
      return drop(packet);
    }

    const uint8_t channel_hash = packet->payload[0];

    for (int i = 0; i < FILTER_CHANNEL_COUNT; i++) {
      const ChannelDetails& ch = _prefs.filter_channels[i];
      if (ch.name[0] == 0) continue;
      if (channel_hash == ch.hash) {
        FilterStat::recordChannel(_cnt, i);
        return drop(packet);
      }
    }

    // Content checks need the plaintext.  The malformed scan is Public-only;
    // age and the rules also cover the watch list.  Decrypt once and reuse.
    const bool want_malformed = _prefs.filter_malformed && channel_hash == FILTER_PUBLIC_HASH;
    const bool want_rules = hasContentRules();
    const uint8_t* secret = (want_rules || _prefs.age_mins > 0)
                            ? watchedSecret(channel_hash) : nullptr;

    if (want_malformed || secret != nullptr) {
      uint8_t data[MAX_PACKET_PAYLOAD + 1];
      const int len = mesh::Utils::MACThenDecrypt(secret != nullptr ? secret : PUBLIC_CHANNEL_SECRET,
                                                  data, &packet->payload[PATH_HASH_SIZE],
                                                  packet->payload_len - PATH_HASH_SIZE);
      const uint32_t now = meshos_mesh_instance
          ? meshos_mesh_instance->getRTCClock()->getCurrentTime() : 0;

      if (want_malformed) {
        uint8_t reason = 0;
        if (!validMessageContent(data, (uint8_t)len, &reason)) {
          FilterStat::recordMalformed(_cnt, reason);
          return drop(packet);
        }
      }

      // len < 4 covers a failed MAC (a 1-byte channel hash collision with a
      // channel we hold no key for): there is no timestamp to read.
      if (secret != nullptr && _prefs.age_mins > 0 && len >= 4) {
        uint32_t ts = 0;
        memcpy(&ts, &data[0], 4);
        if (MessageAge::outsideLimit(ts, now, _prefs.age_mins)) {
          FilterStat::recordAge(_cnt);
          return drop(packet);
        }
      }

      if (secret != nullptr && want_rules && len > 0) {
        FilterRules::GroupText gt;
        if (FilterRules::parseGroupText(data, len, &gt)) {
          const uint32_t now_ms = millis();
          const uint8_t roll = (uint8_t)(nextRandom() % 100);

          int slot = FilterRules::evaluate(
              _prefs.sender_rules, FILTER_RULE_COUNT, now_ms, roll, _sender_last,
              _cnt.sender_pass,
              [&](const SenderRule& r) { return FilterRules::matchName(r.name, gt.sender, gt.sender_len); });
          if (slot >= 0) {
            FilterStat::recordSender(_cnt, slot);
            return drop(packet);
          }

          slot = FilterRules::evaluate(
              _prefs.text_rules, FILTER_RULE_COUNT, now_ms, roll, _text_last,
              _cnt.text_pass,
              [&](const TextRule& r) { return FilterRules::matchText(r.text, gt.text, gt.text_len); });
          if (slot >= 0) {
            FilterStat::recordText(_cnt, slot);
            return drop(packet);
          }
        }
      }
    }
  }

  return true;
}

// ---- channels ---------------------------------------------------------------

bool MeshOSPacketFilter::getChannelHash(const char* name, uint8_t* hash_out, uint8_t* secret_out) {
  if (name == nullptr || hash_out == nullptr || secret_out == nullptr) return false;

  memset(secret_out, 0, 32);
  if (strcmp(name, "Public") == 0) {
    memcpy(secret_out, PUBLIC_CHANNEL_SECRET, 32);
  } else {
    // A #name channel's key is derived from its name, exactly as the apps do,
    // so any such channel can be watched.  Private channels sharing a secret
    // cannot be read and stay outside the content rules.
    mesh::Utils::sha256(secret_out, 16, (const uint8_t*)name, strlen(name));
  }
  mesh::Utils::sha256(hash_out, 1, secret_out, 16);
  return true;
}

bool MeshOSPacketFilter::addBlockedChannel(const char* name) {
  if (name == nullptr || name[0] == 0 || strlen(name) >= sizeof(ChannelDetails::name)) return false;

  uint8_t hash = 0, secret[32];
  if (!getChannelHash(name, &hash, secret)) return false;

  int free_slot = -1;
  for (int i = 0; i < FILTER_CHANNEL_COUNT; i++) {
    ChannelDetails& ch = _prefs.filter_channels[i];
    if (ch.name[0] == 0) { if (free_slot < 0) free_slot = i; continue; }
    if (strcmp(ch.name, name) == 0) return false;          // already blocked
  }
  if (free_slot < 0) return false;

  ChannelDetails& ch = _prefs.filter_channels[free_slot];
  memset(&ch, 0, sizeof(ch));
  strncpy(ch.name, name, sizeof(ch.name) - 1);
  ch.hash = hash;
  memcpy(ch.secret, secret, sizeof(ch.secret));
  return true;
}

bool MeshOSPacketFilter::removeBlockedChannel(const char* name) {
  if (name == nullptr || name[0] == 0) return false;
  for (int i = 0; i < FILTER_CHANNEL_COUNT; i++) {
    ChannelDetails& ch = _prefs.filter_channels[i];
    if (ch.name[0] != 0 && strcmp(ch.name, name) == 0) {
      memset(&ch, 0, sizeof(ch));
      return true;
    }
  }
  return false;
}

bool MeshOSPacketFilter::addWatchChannel(const char* name) {
  if (name == nullptr || name[0] == 0 || strlen(name) >= sizeof(ChannelDetails::name)) return false;
  if (strcmp(name, "Public") == 0) return false;           // always watched

  uint8_t hash = 0, secret[32];
  if (!getChannelHash(name, &hash, secret)) return false;

  int free_slot = -1;
  for (int i = 0; i < FILTER_WATCH_COUNT; i++) {
    ChannelDetails& ch = _prefs.watch_channels[i];
    if (ch.name[0] == 0) { if (free_slot < 0) free_slot = i; continue; }
    if (strcmp(ch.name, name) == 0) return false;
  }
  if (free_slot < 0) return false;

  ChannelDetails& ch = _prefs.watch_channels[free_slot];
  memset(&ch, 0, sizeof(ch));
  strncpy(ch.name, name, sizeof(ch.name) - 1);
  ch.hash = hash;
  memcpy(ch.secret, secret, sizeof(ch.secret));
  return true;
}

bool MeshOSPacketFilter::removeWatchChannel(const char* name) {
  if (name == nullptr || name[0] == 0) return false;
  for (int i = 0; i < FILTER_WATCH_COUNT; i++) {
    ChannelDetails& ch = _prefs.watch_channels[i];
    if (ch.name[0] != 0 && strcmp(ch.name, name) == 0) {
      memset(&ch, 0, sizeof(ch));
      return true;
    }
  }
  return false;
}

const char* MeshOSPacketFilter::blockedChannelName(int slot) const {
  if (slot < 0 || slot >= FILTER_CHANNEL_COUNT) return nullptr;
  return _prefs.filter_channels[slot].name;
}

const char* MeshOSPacketFilter::watchChannelName(int slot) const {
  if (slot < 0 || slot >= FILTER_WATCH_COUNT) return nullptr;
  return _prefs.watch_channels[slot].name;
}

// ---- rules ------------------------------------------------------------------

bool MeshOSPacketFilter::addPath(const char* hex, char* formatted) {
  return FilterPath::add(_prefs.path_block, FILTER_PATH_COUNT, hex, formatted);
}

bool MeshOSPacketFilter::removePath(const char* hex, char* formatted) {
  return FilterPath::remove(_prefs.path_block, FILTER_PATH_COUNT, hex, formatted);
}

bool MeshOSPacketFilter::addSenderRule(const char* name, uint16_t secs, uint8_t prob) {
  return FilterRules::addRule(_prefs.sender_rules, FILTER_RULE_COUNT, name, secs, prob);
}

bool MeshOSPacketFilter::removeSenderRule(const char* name) {
  int slot = FilterRules::removeRule(_prefs.sender_rules, FILTER_RULE_COUNT, name);
  if (slot >= 0) { _sender_last[slot] = 0; return true; }
  return false;
}

bool MeshOSPacketFilter::addTextRule(const char* text, uint16_t secs, uint8_t prob) {
  return FilterRules::addRule(_prefs.text_rules, FILTER_RULE_COUNT, text, secs, prob);
}

bool MeshOSPacketFilter::removeTextRule(const char* text) {
  int slot = FilterRules::removeRule(_prefs.text_rules, FILTER_RULE_COUNT, text);
  if (slot >= 0) { _text_last[slot] = 0; return true; }
  return false;
}

bool MeshOSPacketFilter::hasContentRules() const {
  return FilterRules::anyRule(_prefs.sender_rules, FILTER_RULE_COUNT) ||
         FilterRules::anyRule(_prefs.text_rules, FILTER_RULE_COUNT);
}

const uint8_t* MeshOSPacketFilter::watchedSecret(uint8_t channel_hash) const {
  if (channel_hash == FILTER_PUBLIC_HASH) return PUBLIC_CHANNEL_SECRET;
  for (int i = 0; i < FILTER_WATCH_COUNT; i++) {
    const ChannelDetails& ch = _prefs.watch_channels[i];
    if (ch.name[0] == 0) continue;
    if (ch.hash == channel_hash) return ch.secret;
  }
  return nullptr;
}

bool MeshOSPacketFilter::validMessageContent(const uint8_t* data, uint8_t len, uint8_t* reason) {
  const uint32_t now = meshos_mesh_instance
      ? meshos_mesh_instance->getRTCClock()->getCurrentTime() : 0;
  return MessageContent::validate(data, len, now, reason);
}

// ---- persistence ------------------------------------------------------------

void MeshOSPacketFilter::sanitize() {
  _prefs.filter_enabled = _prefs.filter_enabled ? 1 : 0;
  _prefs.dryrun         = _prefs.dryrun ? 1 : 0;
  _prefs.filter_malformed = _prefs.filter_malformed ? 1 : 0;

  if (_prefs.minimal_hash_bytes < 1) _prefs.minimal_hash_bytes = 1;
  if (_prefs.minimal_hash_bytes > 3) _prefs.minimal_hash_bytes = 3;
  if (_prefs.advert_hours > ADVERT_MAX_HOURS) _prefs.advert_hours = ADVERT_MAX_HOURS;
  if (_prefs.age_mins > FILTER_AGE_MAX_MINS) _prefs.age_mins = FILTER_AGE_MAX_MINS;

  for (uint8_t i = 0; i < FILTER_TYPE_COUNT; i++) {
    PayloadPrefs& p = _prefs.payload_prefs[i];
    if (p.hops_max > 64) p.hops_max = 64;
    if (p.rate_secs == 0) p.rate_secs = 60;
    if (p.rate_secs > 86400UL) p.rate_secs = 86400UL;
    if (p.rate_limit > 10000) p.rate_limit = 10000;
    // a soft limit at or above the hard limit is meaningless: turn it off
    if (_prefs.soft_limit[i] >= p.rate_limit) _prefs.soft_limit[i] = 0;
  }

  for (int i = 0; i < FILTER_PATH_COUNT; i++) {
    PathPrefix& p = _prefs.path_block[i];
    if (p.len > FILTER_PATH_MAX_LEN) { p.len = 0; memset(p.bytes, 0, sizeof(p.bytes)); }
  }

  for (int i = 0; i < FILTER_RULE_COUNT; i++) {
    if (_prefs.sender_rules[i].prob == 0) _prefs.sender_rules[i].prob = 100;
    if (_prefs.sender_rules[i].prob > 100) _prefs.sender_rules[i].prob = 100;
    if (_prefs.text_rules[i].prob == 0) _prefs.text_rules[i].prob = 100;
    if (_prefs.text_rules[i].prob > 100) _prefs.text_rules[i].prob = 100;
    _prefs.sender_rules[i].name[FILTER_SENDER_LEN - 1] = 0;
    _prefs.text_rules[i].text[FILTER_TEXT_LEN - 1] = 0;
  }

  // Channel keys are never trusted from disk: recompute them from the name.
  for (int i = 0; i < FILTER_CHANNEL_COUNT; i++) {
    ChannelDetails& ch = _prefs.filter_channels[i];
    ch.name[sizeof(ch.name) - 1] = 0;
    if (ch.name[0] == 0) continue;
    uint8_t hash = 0, secret[32];
    if (getChannelHash(ch.name, &hash, secret)) {
      ch.hash = hash;
      memcpy(ch.secret, secret, sizeof(ch.secret));
    } else {
      memset(&ch, 0, sizeof(ch));
    }
  }
  for (int i = 0; i < FILTER_WATCH_COUNT; i++) {
    ChannelDetails& ch = _prefs.watch_channels[i];
    ch.name[sizeof(ch.name) - 1] = 0;
    if (ch.name[0] == 0) continue;
    uint8_t hash = 0, secret[32];
    if (getChannelHash(ch.name, &hash, secret)) {
      ch.hash = hash;
      memcpy(ch.secret, secret, sizeof(ch.secret));
    } else {
      memset(&ch, 0, sizeof(ch));
    }
  }
}

bool MeshOSPacketFilter::load(fs::FS& fsw) {
  File f = fsw.open(FILTER_PREFS_FILE, "r");
  if (!f) {
    // No file yet: keep the defaults, but the limiters must still be primed.
    initLimiters();
    initAdvert();
    return false;
  }

  FilterPrefs tmp = FilterPrefs();          // defaults for anything not covered
  size_t got = f.read((uint8_t*)&tmp, sizeof(tmp));
  f.close();

  if (!FilterStat::fieldLoaded(got, offsetof(FilterPrefs, soft_limit), sizeof(tmp.soft_limit)))
    memset(tmp.soft_limit, 0, sizeof(tmp.soft_limit));
  if (!FilterStat::fieldLoaded(got, offsetof(FilterPrefs, advert_hours), sizeof(tmp.advert_hours)))
    tmp.advert_hours = 0;
  if (!FilterStat::fieldLoaded(got, offsetof(FilterPrefs, dryrun), sizeof(tmp.dryrun)))
    tmp.dryrun = 0;
  if (!FilterStat::fieldLoaded(got, offsetof(FilterPrefs, path_block), sizeof(tmp.path_block)))
    memset(tmp.path_block, 0, sizeof(tmp.path_block));
  if (!FilterStat::fieldLoaded(got, offsetof(FilterPrefs, sender_rules), sizeof(tmp.sender_rules)))
    memset(tmp.sender_rules, 0, sizeof(tmp.sender_rules));
  if (!FilterStat::fieldLoaded(got, offsetof(FilterPrefs, text_rules), sizeof(tmp.text_rules)))
    memset(tmp.text_rules, 0, sizeof(tmp.text_rules));
  if (!FilterStat::fieldLoaded(got, offsetof(FilterPrefs, watch_channels), sizeof(tmp.watch_channels)))
    memset(tmp.watch_channels, 0, sizeof(tmp.watch_channels));
  if (!FilterStat::fieldLoaded(got, offsetof(FilterPrefs, age_mins), sizeof(tmp.age_mins)))
    tmp.age_mins = 0;

  _prefs = tmp;
  sanitize();
  initAdvert();
  initLimiters();     // mandatory: every path that replaces _prefs ends here
  return true;
}

bool MeshOSPacketFilter::save(fs::FS& fsw) const {
  // ESP32: open with the truncate flag so a shorter write never leaves a tail.
  File f = fsw.open(FILTER_PREFS_FILE, "w", true);
  if (!f) return false;
  size_t wrote = f.write((const uint8_t*)&_prefs, sizeof(_prefs));
  f.close();
  return wrote == sizeof(_prefs);
}
