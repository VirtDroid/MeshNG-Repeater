#include "blocklist.h"
#include <SHA256.h>   // rweather/Crypto — already a MeshCore dependency

namespace {

int hexNib(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

void putHex(String& o, const uint8_t* b, int n) {
  static const char* H = "0123456789ABCDEF";
  for (int i = 0; i < n; i++) { o += H[b[i] >> 4]; o += H[b[i] & 15]; }
}

}  // namespace

// ------------------------------------------------------------- channels -----

uint8_t BlockList::channelHash(const char* tag) {
  // MeshCore hashtag channels: the channel *secret* is SHA-256("#tag") truncated
  // to 16 bytes (the 128-bit-key path in BaseChatMesh::setChannel), and the
  // channel hash is the first byte of SHA-256(secret).
  //
  // Verified against the live node (chan.hash oracle), 8/8:
  //   #test -> D9   #public -> 66   #abc -> 4E   #lora -> 61
  //   #russia -> 8D #a -> 25        #b -> F3     #meshcore -> EF
  char buf[48];
  const char* t = tag;
  if (*tag != '#') {
    snprintf(buf, sizeof(buf), "#%s", tag);
    t = buf;
  }
  SHA256 k0;
  k0.update((const uint8_t*)t, strlen(t));
  uint8_t secret[32];
  k0.finalize(secret, sizeof(secret));

  SHA256 k1;
  k1.update(secret, 16);            // 128-bit channel key
  uint8_t h[32];
  k1.finalize(h, sizeof(h));
  return h[0];
}

int BlockList::parseHash(const char* arg, uint8_t* out, int max_len) {
  if (!arg) return -1;
  while (*arg == ' ') arg++;
  if (!*arg) return -1;
  if (*arg == '#') {
    out[0] = channelHash(arg);
    return 1;
  }
  const char* p = arg;
  if (p[0] == '0' && (p[1] == 'x' || p[1] == 'X')) p += 2;
  int len = 0;
  while (p[len] && p[len] != ' ' && p[len] != ',' && p[len] != '>') len++;
  if (len == 0 || (len & 1) || len / 2 > max_len) return -1;
  for (int i = 0; i < len / 2; i++) {
    int hi = hexNib(p[i * 2]), lo = hexNib(p[i * 2 + 1]);
    if (hi < 0 || lo < 0) return -1;
    out[i] = (uint8_t)((hi << 4) | lo);
  }
  return len / 2;
}

int BlockList::parseRoute(const char* arg, MeshOSBlockedHop& a, MeshOSBlockedHop& b) {
  const char* sep = strchr(arg, '>');
  if (!sep) return 0;
  char left[16], right[16];
  size_t ln = (size_t)(sep - arg), rn = strlen(sep + 1);
  if (ln == 0 || rn == 0 || ln >= sizeof(left) || rn >= sizeof(right)) return -1;
  memcpy(left, arg, ln); left[ln] = 0;
  memcpy(right, sep + 1, rn); right[rn] = 0;
  int la = parseHash(left, a.id, 3);
  int lb = parseHash(right, b.id, 3);
  if (la < 1 || lb < 1) return -1;
  a.len = (uint8_t)la;
  b.len = (uint8_t)lb;
  return 1;
}

bool BlockList::blockChannel(const char* arg) {
  uint8_t h[3];
  int n = parseHash(arg, h, sizeof(h));
  if (n != 1) return false;                 // the list is one byte per channel
  if (isChannelBlocked(h[0])) return true;
  if (_chan_n >= MESHOS_MAX_BLOCKED_CHANS) return false;
  _chan[_chan_n++] = h[0];
  return true;
}

bool BlockList::unblockChannel(const char* arg) {
  uint8_t h[3];
  int n = parseHash(arg, h, sizeof(h));
  if (n != 1) return false;
  for (int i = 0; i < _chan_n; i++) {
    if (_chan[i] == h[0]) {
      memmove(&_chan[i], &_chan[i + 1], _chan_n - i - 1);
      _chan_n--;
      return true;
    }
  }
  return false;
}

bool BlockList::isChannelBlocked(uint8_t hash) const {
  for (int i = 0; i < _chan_n; i++) {
    if (_chan[i] == hash) return true;
  }
  return false;
}

// -------------------------------------------------------------- entries -----

bool BlockList::blockEntry(const char* arg) {
  if (!arg) return false;
  while (*arg == ' ') arg++;

  if (strchr(arg, '>')) {
    MeshOSBlockedRoute r;
    r.drops = 0;
    if (parseRoute(arg, r.a, r.b) < 0) return false;
    for (int i = 0; i < _route_n; i++) {
      if (_route[i].a.len == r.a.len && _route[i].b.len == r.b.len &&
          memcmp(_route[i].a.id, r.a.id, r.a.len) == 0 &&
          memcmp(_route[i].b.id, r.b.id, r.b.len) == 0) {
        return true;                        // already there
      }
    }
    if (_route_n >= MESHOS_ROUTE_MAX) return false;
    _route[_route_n++] = r;
    return true;
  }

  MeshOSBlockedHop h;
  int n = parseHash(arg, h.id, 3);
  if (n < 1) return false;
  h.len = (uint8_t)n;
  h.drops = 0;
  for (int i = 0; i < _entry_n; i++) {
    if (_entry[i].len == h.len && memcmp(_entry[i].id, h.id, h.len) == 0) return true;
  }
  if (_entry_n >= MESHOS_ENTRY_MAX) return false;
  _entry[_entry_n++] = h;
  return true;
}

bool BlockList::unblockEntry(const char* arg) {
  if (!arg) return false;
  while (*arg == ' ') arg++;

  if (strchr(arg, '>')) {
    MeshOSBlockedRoute r;
    if (parseRoute(arg, r.a, r.b) < 0) return false;
    for (int i = 0; i < _route_n; i++) {
      if (_route[i].a.len == r.a.len && _route[i].b.len == r.b.len &&
          memcmp(_route[i].a.id, r.a.id, r.a.len) == 0 &&
          memcmp(_route[i].b.id, r.b.id, r.b.len) == 0) {
        _route[i] = _route[--_route_n];
        return true;
      }
    }
    return false;
  }

  MeshOSBlockedHop h;
  int n = parseHash(arg, h.id, 3);
  if (n < 1) return false;
  h.len = (uint8_t)n;
  for (int i = 0; i < _entry_n; i++) {
    if (_entry[i].len == h.len && memcmp(_entry[i].id, h.id, h.len) == 0) {
      _entry[i] = _entry[--_entry_n];
      return true;
    }
  }
  return false;
}

bool BlockList::matchHop(const MeshOSBlockedHop& b, const uint8_t* hop, int hop_len) {
  // A shorter block matches a longer path hash on its first bytes — the UI says
  // "A path with 1-byte hashes only shows the first byte, so it is matched on that".
  if (b.len == 0 || b.len > hop_len) return false;
  return memcmp(b.id, hop, b.len) == 0;
}

uint8_t BlockList::checkChannelMessage(uint8_t channel_hash, const uint8_t* path,
                                       int path_len, int hop_len) {
  uint8_t flags = 0;
  if (isChannelBlocked(channel_hash)) flags |= MESHOS_FLAG_CHANNEL;

  if (!path || hop_len <= 0 || path_len <= 0) return flags;
  int n_hops = path_len / hop_len;

  // entry: the first hop
  for (int i = 0; i < _entry_n; i++) {
    if (matchHop(_entry[i], path, hop_len)) {
      flags |= MESHOS_FLAG_ENTRY;
      _entry[i].drops++;
      break;
    }
  }

  // route: any adjacent pair, so a made-up first hop cannot get round it
  for (int r = 0; r < _route_n; r++) {
    for (int h = 0; h + 1 < n_hops; h++) {
      if (matchHop(_route[r].a, path + h * hop_len, hop_len) &&
          matchHop(_route[r].b, path + (h + 1) * hop_len, hop_len)) {
        flags |= MESHOS_FLAG_ROUTE;
        _route[r].drops++;
        return flags;
      }
    }
  }
  return flags;
}

// ----------------------------------------------------------- persistence ----

// On-flash packing (see the shipped /meshos_net.json):
//   entry: 64 hex chars = 32 slots x 2 bytes  {len, id[0]}
//   route: 40 hex chars per entry            {lenA, idA0, lenB, idB0}
// The original only ever shows the first byte of each id in its file, which is
// enough for the 1-byte path hashes the UI works with; longer ids are
// zero-extended.  This reader/writer matches that exactly.

void BlockList::loadFrom(const MeshOSNetPrefs& n) {
  _chan_n = 0;
  int cn = n.blocked_n <= MESHOS_MAX_BLOCKED_CHANS ? n.blocked_n : 0;
  for (int i = 0; i < cn; i++) _chan[_chan_n++] = n.blocked[i];

  _entry_n = 0;
  int en = n.entry_n <= MESHOS_ENTRY_MAX ? n.entry_n : 0;
  for (int i = 0; i < en; i++) {
    MeshOSBlockedHop h;
    h.len = n.entry[i * 2];
    if (h.len < 1 || h.len > 3) continue;
    memset(h.id, 0, 3);
    h.id[0] = n.entry[i * 2 + 1];
    h.drops = 0;
    _entry[_entry_n++] = h;
  }

  _route_n = 0;
  int rn = n.route_n <= MESHOS_ROUTE_MAX ? n.route_n : 0;
  for (int i = 0; i < rn; i++) {
    MeshOSBlockedRoute r;
    r.a.len = n.route[i][0];
    r.b.len = n.route[i][1];
    if (r.a.len < 1 || r.a.len > 3 || r.b.len < 1 || r.b.len > 3) continue;
    memset(r.a.id, 0, 3); memset(r.b.id, 0, 3);
    r.a.id[0] = n.route[i][2];
    r.b.id[0] = n.route[i][3];
    r.drops = 0;
    _route[_route_n++] = r;
  }
}

void BlockList::saveTo(MeshOSNetPrefs& n) const {
  memset(n.blocked, 0, sizeof(n.blocked));
  n.blocked_n = _chan_n;
  memcpy(n.blocked, _chan, _chan_n);

  memset(n.entry, 0, sizeof(n.entry));
  n.entry_n = _entry_n;
  for (int i = 0; i < _entry_n; i++) {
    n.entry[i * 2]     = _entry[i].len;
    n.entry[i * 2 + 1] = _entry[i].id[0];
  }

  memset(n.route, 0, sizeof(n.route));
  n.route_n = _route_n;
  for (int i = 0; i < _route_n; i++) {
    n.route[i][0] = _route[i].a.len;
    n.route[i][1] = _route[i].b.len;
    n.route[i][2] = _route[i].a.id[0];
    n.route[i][3] = _route[i].b.id[0];
  }
}

void BlockList::clear() {
  _chan_n = _entry_n = _route_n = 0;
}

// ------------------------------------------------------------- formatting ---

void BlockList::formatChannels(String& out) const {
  // Stock format: "blocked: C1,33" on ONE line, comma separated (no newlines).
  if (_chan_n == 0) { out = "blocked: none"; return; }
  out = "blocked: ";
  for (int i = 0; i < _chan_n; i++) {
    if (i) out += ',';
    putHex(out, &_chan[i], 1);
  }
}

void BlockList::formatEntries(String& out) const {
  // Stock format: "blocked entries: A0 (12), 45>A1 (0)" — id, then how many
  // channel messages that rule has stopped, in brackets.
  if (_entry_n == 0 && _route_n == 0) { out = "blocked entries: none"; return; }
  out = "blocked entries: ";
  bool first = true;
  for (int i = 0; i < _entry_n; i++) {
    if (!first) out += ", ";
    first = false;
    putHex(out, _entry[i].id, _entry[i].len);
    char b[16];
    snprintf(b, sizeof(b), " (%lu)", (unsigned long)_entry[i].drops);
    out += b;
  }
  for (int i = 0; i < _route_n; i++) {
    if (!first) out += ", ";
    first = false;
    putHex(out, _route[i].a.id, _route[i].a.len);
    out += '>';
    putHex(out, _route[i].b.id, _route[i].b.len);
    char b[16];
    snprintf(b, sizeof(b), " (%lu)", (unsigned long)_route[i].drops);
    out += b;
  }
}
