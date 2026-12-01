#include "guards.h"

TailGuard  tail_guard;
NearGuard  near_guard;

namespace {

inline int popcount8(uint8_t b) {
  b = b - ((b >> 1) & 0x55);
  b = (b & 0x33) + ((b >> 2) & 0x33);
  return (b + (b >> 4)) & 0x0F;
}

int bitDistance(const uint8_t* a, const uint8_t* b, int n) {
  int d = 0;
  for (int i = 0; i < n; i++) d += popcount8(a[i] ^ b[i]);
  return d;
}

}  // namespace

// --------------------------------------------------------------- TAIL ------

void TailGuard::reset() {
  memset(_slot, 0, sizeof(_slot));
  _next = 0;
  _drops = _checked = 0;
}

void TailGuard::remember(uint8_t chan_hash, const uint8_t* body, int body_len, uint32_t now) {
  if (!body || body_len < 4) return;
  Slot& s = _slot[_next];
  _next = (_next + 1) % MESHOS_TAIL_SLOTS;
  s.chan = chan_hash;
  s.len  = (uint16_t)min(body_len, (int)sizeof(s.body));
  s.when = now;
  memcpy(s.body, body, s.len);
}

bool TailGuard::isDamagedCopy(uint8_t chan_hash, const uint8_t* body, int body_len, uint32_t now) {
  if (!body || body_len < 4) return false;
  int n = min(body_len, MESHOS_NEAR_SAMPLE);
  // Only a packet we can actually compare counts as "checked": the guard works by
  // comparing against an earlier copy heard on the SAME channel key, so with no
  // stored copy for this channel there is nothing to check.  Counting those as
  // checked inflated the counter on every packet (the shipped firmware reports 0
  // until it has learned a channel key).
  for (int i = 0; i < MESHOS_TAIL_SLOTS; i++) {
    const Slot& s = _slot[i];
    if (s.len == 0 || s.chan != chan_hash) continue;
    if (now - s.when > MESHOS_TAIL_WINDOW_S) continue;
    _checked++;
    int m = min((int)s.len, n);
    int d = bitDistance(s.body, body, m);
    // Same message, a handful of corrupted bits, and not identical (identical
    // bodies are the duplicate-replay path, handled by the mesh's own dedupe).
    if (d > 0 && d <= MESHOS_NEAR_MAX_BITS) {
      _drops++;
      return true;
    }
  }
  return false;
}

// --------------------------------------------------------------- NEAR ------

void NearGuard::reset() {
  memset(_slot, 0, sizeof(_slot));
  _next = 0;
  _drops = _checked = 0;
}

void NearGuard::remember(uint8_t type, const uint8_t* body, int body_len, uint32_t now) {
  if (!_on || !body || body_len < 4) return;
  Slot& s = _slot[_next];
  _next = (_next + 1) % MESHOS_NEAR_SLOTS;
  s.type = type;
  s.len  = (uint16_t)body_len;
  s.when = now;
  memcpy(s.body, body, min(body_len, MESHOS_NEAR_SAMPLE));
}

int NearGuard::nearness(uint8_t type, const uint8_t* body, int body_len, uint32_t now) {
  if (!_on) return 999;
  _checked++;
  if (!body || body_len < 4) return 999;
  int n = min(body_len, MESHOS_NEAR_SAMPLE);
  int best = 999;
  for (int i = 0; i < MESHOS_NEAR_SLOTS; i++) {
    const Slot& s = _slot[i];
    if (s.len == 0 || s.type != type) continue;
    if (now - s.when > MESHOS_NEAR_WINDOW_S) continue;
    // Compare against the bytes we actually stored.  Requiring an exact total-length
    // match as well made the guard fire almost never (11 of 103 checks on the stock
    // node, 0 of 85 here): a packet damaged in its header can differ in length from
    // the copy we kept, and that is precisely the case worth catching.
    int m = min((int)s.len, n);
    if (m < 4) continue;
    int d = bitDistance(s.body, body, m);
    // An identical body is a duplicate copy of the same packet heard over another
    // path (the mesh already de-duplicates it); only a body that is *close but not
    // equal* is a damaged copy.  Without this exclusion every repeated packet was
    // flagged damaged with "0 bits off".
    if (d == 0) continue;
    best = min(best, d);
  }
  return best;
}
