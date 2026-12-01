#include "finder.h"
#include "../MyMesh.h"
extern MeshOSMesh* meshos_mesh_instance;
#include <SPIFFS.h>

#define MESHOS_NAMES_FILE "/meshos_names.bin"
// The cache carries a magic header so a file written by a build with a weaker
// name sanitiser is discarded on load instead of being shown again.
#define MESHOS_NAMES_MAGIC "MNS1"
#define MESHOS_NAMES_VER   3
#define MESHOS_SCAN_COOLDOWN_S 30
// How long the scan stays open for answers.  Replies trickle in over several
// seconds, so this must outlast the slowest responder; the page waits the same
// MESHOS_SCAN_WINDOW_S (see SCAN_MS in web_page.h) before publishing a count.
#define MESHOS_SCAN_WINDOW_S   15

Finder finder;

static const char* HEXDIG = "0123456789ABCDEF";

void Finder::clear() {
  memset(_list, 0, sizeof(_list));
  _scan_active = false;
}

MeshOSNeighbour* Finder::alloc() {
  for (int i = 0; i < MESHOS_FINDER_MAX; i++) {
    if (!_list[i].used) { memset(&_list[i], 0, sizeof(_list[i])); _list[i].used = true; return &_list[i]; }
  }
  // replace the stalest entry
  MeshOSNeighbour* oldest = &_list[0];
  for (int i = 1; i < MESHOS_FINDER_MAX; i++) {
    if (_list[i].last_s < oldest->last_s) oldest = &_list[i];
  }
  memset(oldest, 0, sizeof(*oldest));
  oldest->used = true;
  return oldest;
}

MeshOSNeighbour* Finder::find(const uint8_t* pub, int pub_len) {
  // Prefix matching is only sound when both sides are prefixes of the same key,
  // and a 1-byte hash from a path hop is a prefix of 1/256 of the keyspace.  An
  // advert carries the full public key, so it matches a path entry only when that
  // entry's single byte really is the key's first byte — which it always is,
  // because the hash *is* pub[0].  Longer known prefixes must agree on all bytes.
  for (int i = 0; i < MESHOS_FINDER_MAX; i++) {
    MeshOSNeighbour& n = _list[i];
    if (!n.used) continue;
    int m = min((int)n.pub_len, pub_len);
    if (m <= 0) continue;
    if (memcmp(n.pub, pub, m) != 0) continue;
    // Same first bytes.  A short entry is upgraded in place by the caller, so
    // return it; two full keys that share only a prefix are different nodes.
    if (n.pub_len >= PUB_KEY_SIZE && pub_len >= PUB_KEY_SIZE && m < PUB_KEY_SIZE) continue;
    return &n;
  }
  return nullptr;
}


// Exact match on the routing hash as seen on air: identical length and bytes.
// findHash() compares only hash[0], which merges different nodes sharing a first
// byte - with Path hash mode 0 (1-byte hashes) that would collapse the table.
// The routing hash is a prefix of the public key, so it can be used directly as a
// key prefix when looking a node up.
static const uint8_t* pub_of(const uint8_t* hash, uint8_t len) { (void)len; return hash; }

MeshOSNeighbour* Finder::findHashExact(const uint8_t* hash, uint8_t len) {
  for (int i = 0; i < MESHOS_FINDER_MAX; i++) {
    MeshOSNeighbour& n = _list[i];
    if (!n.used || n.hash_len != len) continue;
    if (memcmp(n.hash, hash, len) == 0) return &n;
  }
  return nullptr;
}

MeshOSNeighbour* Finder::findHash(uint8_t hash) {
  for (int i = 0; i < MESHOS_FINDER_MAX; i++) {
    if (_list[i].used && _list[i].hash_len && _list[i].hash[0] == hash) return &_list[i];
  }
  return nullptr;
}

// Advert and scan-answer names are arbitrary octets.  Captures from the live mesh
// show two kinds of contamination: an 8-byte lat/lon block ahead of the label, and
// random tail bytes after it ("KHIMKI-MKAD-LIGA\x91(\xae\xf8\xfa+I").  A name is the
// longest run of *valid UTF-8* (ASCII, or a well-formed multi-byte sequence); the
// first byte that does not continue a valid sequence ends it.
static void sanitiseName(char* dst, const char* src, size_t cap) {
  if (!src || !*src || cap == 0) return;

  const unsigned char* p = (const unsigned char*)src;
  size_t len = strlen(src);

  // Walk the buffer, tracking the longest valid UTF-8 run.  A continuation byte
  // or a bad lead byte breaks the run, which is what trims the coordinate block
  // in front and the random bytes behind.
  size_t best_start = 0, best_len = 0;
  size_t run_start = 0, run_len = 0;
  size_t i = 0;
  while (i < len) {
    unsigned char c = p[i];
    size_t need = 0;
    if (c < 0x80)                    need = 1;
    else if ((c & 0xE0) == 0xC0)    need = 2;
    else if ((c & 0xF0) == 0xE0)    need = 3;
    else if ((c & 0xF8) == 0xF0)    need = 4;
    else                            need = 0;   // 0x80..0xBF or 0xF8..0xFF: invalid lead

    bool ok = need > 0 && i + need <= len;
    for (size_t k = 1; ok && k < need; k++) {
      if ((p[i + k] & 0xC0) != 0x80) ok = false;
    }
    // control characters are never part of a label
    if (ok && p[i] < 0x20) ok = false;
    if (ok && p[i] == 0x7f) ok = false;

    if (ok) {
      if (run_len == 0) run_start = i;
      run_len += need;
      i += need;
      if (run_len > best_len) { best_len = run_len; best_start = run_start; }
    } else {
      run_len = 0;
      i++;
    }
  }

  if (best_len < 3) return;                 // nothing name-like; leave as it was
  size_t n = best_len < cap - 1 ? best_len : cap - 1;
  // a truncation must not leave half a multi-byte character behind: back up over
  // continuation bytes until the last byte is a complete lead of its sequence
  if (n < best_len) {
    while (n > 0 && (((unsigned char)src[best_start + n] & 0xC0) == 0x80)) n--;
  }
  memcpy(dst, src + best_start, n);
  dst[n] = 0;
  while (n > 0 && (dst[n - 1] == ' ' || dst[n - 1] == '\t')) dst[--n] = 0;
}

void Finder::onAdvert(const uint8_t* pub, int pub_len, const char* name, uint8_t type, float snr) {
  MeshOSNeighbour* n = find(pub, pub_len);
  if (!n) n = alloc();
  int copy = min(pub_len, 8);
  memcpy(n->pub, pub, copy);
  n->pub_len = (uint8_t)max((int)n->pub_len, copy);
  n->hash_len = (uint8_t)min(copy, 3);
  memcpy(n->hash, pub, n->hash_len);
  n->type = type;
  if (name && *name) {
    char clean[MESHOS_NAME_LEN];
    clean[0] = 0;
    sanitiseName(clean, name, sizeof(clean));
    if (clean[0]) {
      strncpy(n->name, clean, MESHOS_NAME_LEN - 1);
      n->name[MESHOS_NAME_LEN - 1] = 0;
      _dirty = true;
    }
  }
  if (snr != 0) { n->have_snr = true; n->snr = snr; }
  n->seen = 0;                       // advert
  n->last_s = millis() / 1000;
}

// A node learned from the air inherits whatever name the cache already holds for
// its hash, exactly as the shipped firmware does.
void Finder::applyCachedName(MeshOSNeighbour* n) {
  if (!n || n->name[0] || n->pub_len < 2) return;   // a 1-byte hash is too weak
  for (int i = 0; i < _name_cache_count; i++) {
    const NameCache& c = _name_cache[i];
    if (c.pub_len < 2 || !c.name[0]) continue;
    int m = min((int)c.pub_len, (int)n->pub_len);
    if (m < 2) continue;
    if (memcmp(c.pub, n->pub, m) != 0) continue;
    strncpy(n->name, c.name, MESHOS_NAME_LEN - 1);
    n->name[MESHOS_NAME_LEN - 1] = 0;
    // The cache holds the full key the advert carried, so restore it too: a row
    // that shows a name but only knows 2 bytes is inconsistent, and the table
    // would then disagree with the graph about how much of the node is known.
    if ((int)c.pub_len > (int)n->pub_len) {
      memcpy(n->pub, c.pub, c.pub_len);
      n->pub_len = c.pub_len;
    }
    return;
  }
}

void Finder::onPathHop(const uint8_t* hash, uint8_t hash_len, float snr) {
  // The last hop of a received path is the node whose transmission actually
  // reached us, so it is a direct neighbour - the same node the graph counts.
  // We only know its routing hash here; an advert later fills in name and role.
  if (!hash || hash_len < 1 || hash_len > 3) return;
  MeshOSNeighbour* n = findHashExact(hash, hash_len);
  // A narrower hash may still be the same node we already know by a longer one:
  // 'E3' seen in a 1-byte path is 'E300' from an advert.  Match on the known key
  // prefix instead of adding a second row for it.
  if (!n) n = find(pub_of(hash, hash_len), hash_len);
  if (!n) {
    n = alloc();
    n->hash_len = hash_len;
    memcpy(n->hash, hash, hash_len);
    memcpy(n->pub, hash, hash_len);
    n->pub_len = hash_len;
    n->type = ADV_TYPE_REPEATER;    // only repeaters relay, so only they appear here
    n->seen = 1;                    // path
  }
  applyCachedName(n);
  if (!n->have_snr || snr != 0) { n->have_snr = true; n->snr = snr; }
  n->last_s = millis() / 1000;
}

void Finder::onScanAnswer(const uint8_t* pub, int pub_len, const char* name, uint8_t type,
                          float snr, float their_snr) {
  MeshOSNeighbour* n = find(pub, pub_len);
  if (!n) n = alloc();
  int copy = min(pub_len, 8);
  memcpy(n->pub, pub, copy);
  n->pub_len = (uint8_t)max((int)n->pub_len, copy);
  n->hash_len = (uint8_t)min(copy, 3);
  memcpy(n->hash, pub, n->hash_len);
  n->type = type;
  if (name && *name) {
    char clean[MESHOS_NAME_LEN];
    clean[0] = 0;
    sanitiseName(clean, name, sizeof(clean));
    if (clean[0]) {
      strncpy(n->name, clean, MESHOS_NAME_LEN - 1);
      n->name[MESHOS_NAME_LEN - 1] = 0;
      _dirty = true;
    }
  }
  if (snr != 0) { n->have_snr = true; n->snr = snr; }
  n->have_their_snr = true;
  n->their_snr = their_snr;
  n->seen = 2;                      // scan
  n->last_s = millis() / 1000;
  // Do NOT clear _scan_active here.  Answers arrive one by one over several
  // seconds; the first reply used to close the window, so the page published
  // "2 nodes answered" while more replies were still coming in.  The window is
  // owned by tick(), which closes it after MESHOS_SCAN_WINDOW_S.
}

bool Finder::startScan(String& reply) {
  uint32_t now = millis() / 1000;
  if (_last_scan_s && now - _last_scan_s < MESHOS_SCAN_COOLDOWN_S) {
    char b[64];
    snprintf(b, sizeof(b), "Err - wait %lu s between scans",
             (unsigned long)(MESHOS_SCAN_COOLDOWN_S - (now - _last_scan_s)));
    reply = b;
    return false;
  }
  if (!meshos_mesh_instance || !meshos_mesh_instance->sendDiscover()) {
    reply = "Err - packet pool empty";
    return false;
  }
  _last_scan_s = now;
  _scan_started_s = now;
  _scan_active = true;
  reply = "OK - discovery request sent, nodes in range answer within a few seconds";
  return true;
}

void Finder::tick(uint32_t now_s) {
  if (_scan_active && now_s - _scan_started_s > MESHOS_SCAN_WINDOW_S) _scan_active = false;
}

int Finder::knownCount() const {
  int n = 0;
  for (int i = 0; i < MESHOS_FINDER_MAX; i++) if (_list[i].used) n++;
  return n;
}

// Strongest neighbours for the OLED screen.  Selection by insertion into a tiny
// sorted array: the list can hold 512 entries and sorting a copy would cost more
// RAM than the panel has to spare.
void Finder::topBySnr(MeshOSNeighbour** out, int n) const {
  for (int i = 0; i < n; i++) out[i] = nullptr;
  for (int i = 0; i < MESHOS_FINDER_MAX; i++) {
    MeshOSNeighbour* c = const_cast<MeshOSNeighbour*>(&_list[i]);
    if (!c->used || !c->have_snr) continue;
    for (int k = 0; k < n; k++) {
      if (out[k] == nullptr) { out[k] = c; break; }
      if (c->snr > out[k]->snr) {
        for (int m = n - 1; m > k; m--) out[m] = out[m - 1];
        out[k] = c;
        break;
      }
    }
  }
}

uint32_t Finder::lastScanAgeSecs() const {
  if (!_last_scan_s) return 0;
  uint32_t now = millis() / 1000;
  return now > _last_scan_s ? now - _last_scan_s : 0;
}

const char* Finder::nameForHash(uint8_t hash) const {
  for (int i = 0; i < MESHOS_FINDER_MAX; i++) {
    if (_list[i].used && _list[i].hash_len && _list[i].hash[0] == hash && _list[i].name[0]) return _list[i].name;
  }
  return "";
}

// Advert names arrive as raw bytes from the air and are not guaranteed to be
// valid UTF-8; JSON.parse in the page rejects the whole document when they are
// not escaped, so every byte outside printable ASCII becomes a \u00XX escape.
static void putJsonStr(String& o, const char* s) {
  char esc[8];
  for (; s && *s; s++) {
    unsigned char c = (unsigned char)*s;
    if (c == '"')                         { o += F("\\\""); }
    else if (c == '\\')                   { o += F("\\\\"); }
    else if (c == 0x0a)                   { o += F("\\n"); }
    else if (c == 0x0d)                   { o += F("\\r"); }
    else if (c == 0x09)                   { o += F("\\t"); }
    else if (c < 0x20 || c > 0x7e)        { snprintf(esc, sizeof(esc), "\\u%04x", c); o += esc; }
    else                                  { o += (char)c; }
  }
}

String Finder::toJson() const {
  String o;
  o.reserve(2048);
  uint32_t now = millis() / 1000;
  char b[96];
  snprintf(b, sizeof(b), "{\"active\":%s,\"age\":%lu,\"names\":%d,\"n\":[",
           _scan_active ? "true" : "false",
           (unsigned long)(_last_scan_s ? now - _last_scan_s : 0), _names_loaded);
  o += b;

  static const char* SEEN[] = {"advert", "path", "scan"};
  bool first = true;
  for (int i = 0; i < MESHOS_FINDER_MAX; i++) {
    const MeshOSNeighbour& n = _list[i];
    if (!n.used) continue;
    if (!first) o += ',';
    first = false;

    o += "{\"pub\":\"";
    for (int k = 0; k < n.pub_len; k++) { o += HEXDIG[n.pub[k] >> 4]; o += HEXDIG[n.pub[k] & 15]; }
    o += "\",\"id\":\"";
    // id = the 2-byte routing hash, exactly as the graph shows it, so the same
    // node reads the same in both places (a 6-hex id here looked like a
    // different node than the 4-hex id on the graph).
    int idlen = min((int)n.hash_len, 2);
    if (idlen < 2) idlen = min((int)n.pub_len, 2);
    for (int k = 0; k < idlen; k++) { o += HEXDIG[n.pub[k] >> 4]; o += HEXDIG[n.pub[k] & 15]; }
    o += "\",\"known\":";
    o += String((int)n.pub_len);
    o += ",\"hash\":\"";
    for (int k = 0; k < n.hash_len; k++) { o += HEXDIG[n.hash[k] >> 4]; o += HEXDIG[n.hash[k] & 15]; }
    o += "\",\"name\":\"";
    putJsonStr(o, n.name);
    o += "\",\"type\":";
    o += String((int)n.type);
    o += ",\"snr\":";
    {
      // The shipped firmware always emits a number here and reserves `null` for
      // their_snr, so an unmeasured neighbour reads "0.00", never null.
      char f[16];
      snprintf(f, sizeof(f), "%.2f", n.have_snr ? n.snr : 0.0f);
      o += f;
    }
    o += ",\"their_snr\":";
    if (n.have_their_snr) {
      char f[16]; snprintf(f, sizeof(f), "%.2f", n.their_snr); o += f;
    } else o += "null";
    o += ",\"age\":";
    o += String((long)(n.last_s ? (now > n.last_s ? now - n.last_s : 0) : -1));
    o += ",\"seen\":\"";
    o += SEEN[n.seen <= 2 ? n.seen : 0];
    o += "\"}";
  }
  o += "]}";
  return o;
}

// ------------------------------------------------------------- names cache ---
// /meshos_names.bin: sequence of [hash:1][len:1][name bytes] records.  The exact
// record packing of the original was inferred from the on-flash data (repeated
// name runs between SPIFFS page headers); this writer is compatible in spirit
// and self-describing, and a foreign file is skipped rather than misread.

void Finder::loadNames() {
  File f = SPIFFS.open(MESHOS_NAMES_FILE, "r");
  if (!f) return;
  char magic[5] = {0};
  if (f.read((uint8_t*)magic, 4) != 4 || memcmp(magic, MESHOS_NAMES_MAGIC, 4) != 0 ||
      f.read() != MESHOS_NAMES_VER) {
    // Older or foreign cache: discard it rather than display whatever is in it.
    f.close();
    SPIFFS.remove(MESHOS_NAMES_FILE);
    Serial.println("NAMES: cache format changed, discarded");
    return;
  }

  // The cache is a name lookup keyed by hash, NOT a neighbour list.  The shipped
  // firmware loads it and still reports zero named records until an advert
  // arrives, so entries here only ever enrich a neighbour learned from the air.
  _name_cache_count = 0;

  while (f.available() >= 2 && _name_cache_count < MESHOS_NAME_CACHE_MAX) {
    // record: 0x02 <known:1> <pub:8 zero-padded> <name..NUL>
    if (f.read() != 0x02) break;
    uint8_t known = f.read();
    if (known < 1 || known > 8) break;
    uint8_t pub[8];
    if (f.read(pub, 8) != 8) break;
    char name[MESHOS_NAME_LEN];
    int len = 0;
    while (len < (int)sizeof(name) - 1) {
      int ch = f.read();
      if (ch <= 0) break;
      name[len++] = (char)ch;
    }
    name[len] = 0;

    // Records written by the vendor firmware can carry a stale lat/lon block in
    // front of the label; keep only the well-formed UTF-8 run.
    char clean[MESHOS_NAME_LEN];
    clean[0] = 0;
    sanitiseName(clean, name, sizeof(clean));
    if (!clean[0]) continue;

    NameCache& c = _name_cache[_name_cache_count++];
    memset(&c, 0, sizeof(c));
    c.pub_len = known;
    memcpy(c.pub, pub, known > 8 ? 8 : known);
    strncpy(c.name, clean, MESHOS_NAME_LEN - 1);
    c.name[MESHOS_NAME_LEN - 1] = 0;

    // If the neighbour is already known from the air, attach the name now —
    // but only on a match of at least two key bytes.
    if (known >= 2) {
      for (int k = 0; k < MESHOS_FINDER_MAX; k++) {
        MeshOSNeighbour& n = _list[k];
        if (!n.used || n.name[0] || n.pub_len < 2) continue;
        int m = min((int)known, (int)n.pub_len);
        if (m < 2 || memcmp(c.pub, n.pub, m) != 0) continue;
        strncpy(n.name, c.name, MESHOS_NAME_LEN - 1);
        n.name[MESHOS_NAME_LEN - 1] = 0;
        break;
      }
    }
  }
  f.close();

  _names_loaded = _name_cache_count;
  Serial.printf("NAMES: %d neighbour names loaded\n", _name_cache_count);
}

void Finder::saveNames() {
  if (!_dirty) return;
  File f = SPIFFS.open(MESHOS_NAMES_FILE, "w");
  if (!f) return;
  // A magic header versions the format.  Names written by a build whose sanitiser
  // was weaker are then rejected on load instead of being shown again.
  f.write((const uint8_t*)MESHOS_NAMES_MAGIC, 4);
  f.write((uint8_t)MESHOS_NAMES_VER);
  int saved = 0;
  for (int i = 0; i < MESHOS_FINDER_MAX; i++) {
    const MeshOSNeighbour& n = _list[i];
    if (!n.used || !n.name[0] || n.pub_len < 1) continue;
    // 0x02 <known:1> <pub:8 zero-padded> <name..NUL>, matching loadNames()
    uint8_t rec[10];
    rec[0] = 0x02;
    rec[1] = n.pub_len;
    memset(&rec[2], 0, 8);
    memcpy(&rec[2], n.pub, n.pub_len > 8 ? 8 : n.pub_len);
    f.write(rec, sizeof(rec));
    f.write((const uint8_t*)n.name, strlen(n.name));
    f.write((uint8_t)0);
    saved++;
  }
  f.close();
  _dirty = false;
  _names_loaded = saved;
  Serial.printf("NAMES: %d neighbour names saved\n", saved);
}
