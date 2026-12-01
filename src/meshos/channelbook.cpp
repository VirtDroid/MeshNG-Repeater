// MeshNG repeater — channel name book (see channelbook.h).

#include "channelbook.h"
#include "blocklist.h"

#include <string.h>

MeshOSChannelBook channel_book;

static const char* CHAN_BOOK_FILE = "/chan_names.json";

// Trimmed label.  A leading '#' is optional and kept if present.  Rejects
// whitespace inside, quotes, commas and backslashes, so the JSON stays trivial.
bool MeshOSChannelBook::normalise(const char* in, char* out, size_t cap) {
  if (!in || !*in || cap < 3) return false;
  while (*in == ' ') in++;
  size_t len = strlen(in);
  while (len && in[len - 1] == ' ') len--;
  if (len == 0 || len >= cap) return false;

  // Spaces ARE allowed (labels read like "Мой канал"); only characters that would
  // break the JSON or the CLI's space-separated parsing are refused.
  size_t o = 0;
  for (size_t i = 0; i < len; i++) {
    const char c = in[i];
    if (c == '"' || c == '\\' || c == '[' || c == ']') return false;
    if (o + 1 >= cap) return false;
    out[o++] = c;
  }
  out[o] = 0;
  return true;
}

int MeshOSChannelBook::indexOfHash(uint8_t hash) const {
  for (int i = 0; i < _n; i++) if (_list[i].hash == hash) return i;
  return -1;
}

void MeshOSChannelBook::begin(fs::FS& fs) {
  if (!load(fs)) add("Public");
}

void MeshOSChannelBook::clear() {
  memset(_list, 0, sizeof(_list));
  _n = 0;
}

const char* MeshOSChannelBook::nameAt(int i) const {
  if (i < 0 || i >= _n) return "";
  return _list[i].name;
}

uint8_t MeshOSChannelBook::hashAt(int i) const {
  if (i < 0 || i >= _n) return 0;
  return _list[i].hash;
}

const char* MeshOSChannelBook::nameForHash(uint8_t hash) const {
  const int i = indexOfHash(hash);
  return i < 0 ? "" : _list[i].name;
}

int MeshOSChannelBook::findByName(const char* name, uint8_t* hash_out) const {
  if (!name || !*name) return -1;
  // exact match first (covers "Public" and free-form labels)
  for (int i = 0; i < _n; i++) {
    if (strcasecmp(_list[i].name, name) == 0) {
      if (hash_out) *hash_out = _list[i].hash;
      return i;
    }
  }
  // then with the '#' form
  char want[MESHOS_CHAN_NAME_LEN];
  if (normalise(name, want, sizeof(want))) {
    for (int i = 0; i < _n; i++) {
      if (strcasecmp(_list[i].name, want) == 0) {
        if (hash_out) *hash_out = _list[i].hash;
        return i;
      }
    }
  }
  return -1;
}

// ---- storing ----------------------------------------------------------------

bool MeshOSChannelBook::label(uint8_t hash, const char* text) {
  char norm[MESHOS_CHAN_NAME_LEN];
  if (!normalise(text, norm, sizeof(norm))) return false;

  const int existing = indexOfHash(hash);
  if (existing >= 0) {
    // re-label this hash in place
    strncpy(_list[existing].name, norm, MESHOS_CHAN_NAME_LEN - 1);
    _list[existing].name[MESHOS_CHAN_NAME_LEN - 1] = 0;
    _list[existing].derived = 0;
    return true;
  }

  // A label must be unique: if another hash already uses this text, take it over.
  const int clash = findByName(norm, nullptr);
  int slot;
  if (clash >= 0) {
    slot = clash;
  } else {
    if (_n >= MESHOS_CHAN_NAME_MAX) return false;
    slot = _n++;
  }
  _list[slot].hash = hash;
  _list[slot].derived = 0;
  strncpy(_list[slot].name, norm, MESHOS_CHAN_NAME_LEN - 1);
  _list[slot].name[MESHOS_CHAN_NAME_LEN - 1] = 0;
  return true;
}

bool MeshOSChannelBook::add(const char* name) {
  char norm[MESHOS_CHAN_NAME_LEN];
  if (!normalise(name, norm, sizeof(norm))) return false;

  // The built-in Public channel is not a hashtag: key constant, hash 0x11 —
  // NOT sha256("#public") which would be 0x66.
  const bool is_public = (strcasecmp(norm, "Public") == 0 || strcasecmp(norm, "#public") == 0);
  const uint8_t hash = is_public ? 0x11 : BlockList::channelHash(norm);
  if (is_public) strlcpy(norm, "Public", sizeof(norm));

  const int byHash = indexOfHash(hash);
  if (byHash >= 0) {
    // Two different names can land on the same byte; keep the existing entry
    // rather than silently repointing it.
    if (strcasecmp(_list[byHash].name, norm) == 0) return false;   // already known
    return true;                                                    // collision: accept, keep first
  }
  if (_n >= MESHOS_CHAN_NAME_MAX) return false;

  const int clash = findByName(norm, nullptr);
  const int slot = (clash >= 0) ? clash : _n++;
  _list[slot].hash = hash;
  _list[slot].derived = 1;
  strncpy(_list[slot].name, norm, MESHOS_CHAN_NAME_LEN - 1);
  _list[slot].name[MESHOS_CHAN_NAME_LEN - 1] = 0;
  return true;
}

bool MeshOSChannelBook::removeHash(uint8_t hash) {
  const int idx = indexOfHash(hash);
  if (idx < 0) return false;
  for (int i = idx; i + 1 < _n; i++) _list[i] = _list[i + 1];
  _n--;
  memset(&_list[_n], 0, sizeof(_list[_n]));
  return true;
}

bool MeshOSChannelBook::remove(const char* name) {
  const int idx = findByName(name, nullptr);
  if (idx < 0) return false;
  for (int i = idx; i + 1 < _n; i++) _list[i] = _list[i + 1];
  _n--;
  memset(&_list[_n], 0, sizeof(_list[_n]));
  return true;
}

// ---- persistence ------------------------------------------------------------
// {"names":[["11","Public",1],["C1","label",0]]} — hash, label, derived flag.

bool MeshOSChannelBook::load(fs::FS& fsw) {
  File f = fsw.open(CHAN_BOOK_FILE, "r");
  if (!f) return false;

  String body;
  body.reserve(768);
  while (f.available()) body += (char)f.read();
  f.close();

  clear();

  // Old format was {"names":["#test","Public"]} — a bare list of hashtag names.
  // Migrate it by deriving each hash, so an upgrade does not lose the labels.
  if (body.indexOf('[') >= 0 && body.indexOf('[[') < 0 && body.indexOf("[\"") < 0) {
    int i = body.indexOf('[');
    if (i >= 0) {
      i++;
      while (i < (int)body.length()) {
        const int a = body.indexOf('"', i);
        if (a < 0) break;
        const int b = body.indexOf('"', a + 1);
        if (b < 0) break;
        String item = body.substring(a + 1, b);
        if (item.length() >= 2) add(item.c_str());   // add() derives the hash
        i = b + 1;
      }
    }
    return _n > 0;
  }

  // Current format: each entry is ["HH","label",d].
  int i = 0;
  while (i < (int)body.length() && _n < MESHOS_CHAN_NAME_MAX) {
    const int open = body.indexOf('[', i);
    if (open < 0) break;
    const int close = body.indexOf(']', open);
    if (close < 0) break;
    String entry = body.substring(open + 1, close);
    i = close + 1;

    const int q1 = entry.indexOf('"');
    const int q2 = entry.indexOf('"', q1 + 1);
    if (q1 < 0 || q2 < 0) continue;
    const String hexHash = entry.substring(q1 + 1, q2);

    const int q3 = entry.indexOf('"', q2 + 1);
    const int q4 = entry.indexOf('"', q3 + 1);
    if (q3 < 0 || q4 < 0) continue;
    const String labelText = entry.substring(q3 + 1, q4);

    if (labelText.length() < 2) continue;
    const uint8_t hash = (uint8_t)strtoul(hexHash.c_str(), nullptr, 16);

    // Restore the pin exactly: the label may be free-form, so the derived flag
    // from the file decides whether it can be recomputed.
    if (_n < MESHOS_CHAN_NAME_MAX) {
      char norm[MESHOS_CHAN_NAME_LEN];
      if (!normalise(labelText.c_str(), norm, sizeof(norm))) continue;
      const int clash = findByName(norm, nullptr);
      const int slot = (clash >= 0) ? clash : _n++;
      _list[slot].hash = hash;
      _list[slot].derived = 0;      // loaded labels are pinned, not recomputed
      strncpy(_list[slot].name, norm, MESHOS_CHAN_NAME_LEN - 1);
      _list[slot].name[MESHOS_CHAN_NAME_LEN - 1] = 0;
    }
  }
  return _n > 0;
}

bool MeshOSChannelBook::save(fs::FS& fsw) const {
  File f = fsw.open(CHAN_BOOK_FILE, "w", true);
  if (!f) return false;

  String o;
  o.reserve(768);
  o += "{\"names\":[";
  for (int i = 0; i < _n; i++) {
    if (i) o += ',';
    char hex[4];
    snprintf(hex, sizeof(hex), "%02X", _list[i].hash);
    o += "[\"";
    o += hex;
    o += "\",\"";
    o += _list[i].name;
    o += "\",";
    o += _list[i].derived ? '1' : '0';
    o += ']';
  }
  o += "]}";

  const size_t wrote = f.write((const uint8_t*)o.c_str(), o.length());
  f.close();
  return wrote == o.length();
}
