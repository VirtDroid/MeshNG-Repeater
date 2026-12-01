// MeshNG repeater — damaged-copy guards.
//
// Two independent guards, both visible in /api/status as
//   "tail":{"drops":N,"checked":N,"near":N,"near_checked":N,"near_on":0|1}
// and in the CLI as `get guard.near` / `set guard.near on|off`.
//
// TAIL guard (key-less, channel-aware)
//   A channel message is authenticated with a MAC over its payload.  When a
//   repeater forwards a burst of copies, a damaged copy of a message that
//   already went through us reaches its MAC check with a few bit errors, fails
//   it, and — being a "new" packet hash — would otherwise be flooded again.
//   TAIL therefore remembers, per channel key, a short hash of messages that
//   were relayed recently and drops a later copy whose MAC fails but whose body
//   is close to one already relayed.
//   Log line: "TAIL: dropped a damaged copy (chan %02X, %u hops, %lu so far)"
//
// NEAR guard (fully key-less)
//   Same idea without any channel key: an encrypted flood whose first bytes sit
//   within a few bits of a flood heard moments ago is considered a damaged copy
//   and is not repeated.  Counts as `near` / `near_checked`.
//   Log line: "NEAR: dropped a damaged copy (type %u, %u bytes, %d bits off,
//             %u hops, %lu so far)"

#pragma once

#include <Arduino.h>

#define MESHOS_TAIL_SLOTS     16      // recent channel messages remembered
#define MESHOS_TAIL_WINDOW_S  30      // seconds
#define MESHOS_NEAR_SLOTS     96      // enough history that a busy mesh does not evict it
#define MESHOS_NEAR_WINDOW_S  60
#define MESHOS_NEAR_MAX_BITS  8       // "within a few bits" — see log text
#define MESHOS_NEAR_SAMPLE    12      // bytes compared

class TailGuard {
public:
  void reset();
  // Remember a channel message we are about to relay: key = (channel hash, payload prefix)
  void remember(uint8_t chan_hash, const uint8_t* body, int body_len, uint32_t now);
  // True if this body is a damaged copy of something we relayed recently.
  bool isDamagedCopy(uint8_t chan_hash, const uint8_t* body, int body_len, uint32_t now);

  uint32_t drops() const { return _drops; }
  // Distinct channel keys the guard currently holds a copy for — matches the stock
  // node, whose "tail_checked" sits at a small constant (4 with ten channels seen)
  // and does not climb with traffic the way near_checked does.
  uint32_t checked() const {
    bool seen[256] = {false};
    uint32_t n = 0;
    for (int i = 0; i < MESHOS_TAIL_SLOTS; i++) {
      if (_slot[i].len == 0 || seen[_slot[i].chan]) continue;
      seen[_slot[i].chan] = true;
      n++;
    }
    return n;
  }

private:
  struct Slot {
    uint8_t  chan;
    uint16_t len;
    uint32_t when;
    uint8_t  body[MESHOS_NEAR_SAMPLE * 2];
  } _slot[MESHOS_TAIL_SLOTS];
  int      _next = 0;
  uint32_t _drops = 0, _checked = 0;
};

class NearGuard {
public:
  void reset();
  void enabled(bool on) { _on = on; }
  bool enabled() const { return _on; }
  // Returns the number of differing bits (<= MESHOS_NEAR_MAX_BITS means damaged).
  int nearness(uint8_t type, const uint8_t* body, int body_len, uint32_t now);
  void remember(uint8_t type, const uint8_t* body, int body_len, uint32_t now);

  uint32_t drops() const { return _drops; }
  uint32_t checked() const { return _checked; }

private:
  struct Slot {
    uint8_t  type;
    uint16_t len;
    uint32_t when;
    uint8_t  body[MESHOS_NEAR_SAMPLE];
  } _slot[MESHOS_NEAR_SLOTS];
  int      _next = 0;
  bool     _on = true;
  uint32_t _drops = 0, _checked = 0;
};

extern TailGuard tail_guard;
extern NearGuard near_guard;
