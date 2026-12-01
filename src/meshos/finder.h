// MeshNG repeater — neighbour finder (GET /api/finder).
//
// Shape (recovered from '"%s{"pub":"%s","id":"%s","known":%d,"hash":"%02X",
// "name":"%s","type":%d,"snr":%s,"their_snr":%s,"age":%ld,"seen":"%s"}'
// and '{"active":%s,"age":%lu,"names":%d,"n":['):
//
//   {"active":bool, "age":secs, "names":N, "n":[ {...}, ... ]}
//
//   pub       public key prefix, uppercase hex, as many bytes as are known
//   id        6-byte id (first 6 chars of pub), used by the UI as the node id
//   known     number of known key bytes (1..32)  — UI shows "…" when < 8
//   hash      1-byte path hash, "E3"
//   name      advertised name, "" when unknown
//   type      1 companion, 2 repeater, 3 room, 4 sensor
//   snr       SNR we heard it at (float) or null
//   their_snr SNR it heard us at (from a scan answer) or null
//   age       seconds since last heard, -1 = before this boot
//   seen      "advert" | "path" | "scan"
//
// Neighbours are filled from three sources (the page says so):
//   * the last hop of packets we receive
//   * their zero-hop adverts
//   * answers to `finder.start` (a discover request)

#pragma once

#include <Arduino.h>
#include "config.h"

// Same ceiling as MESHOS_GRAPH_MAX.  The Neighbours table must list exactly the
// nodes the graph counts as "heard directly"; a smaller table would silently drop
// rows that the graph still shows, so both limits move together.
#define MESHOS_FINDER_MAX 512
#define MESHOS_NAME_LEN   48
#define MESHOS_NAME_CACHE_MAX 96

struct MeshOSNeighbour {
  bool     used;
  uint8_t  pub[8];       // key prefix actually known
  uint8_t  pub_len;
  uint8_t  hash[3];      // routing hash as it appears on air (1..3 bytes)
  uint8_t  hash_len;     // how many bytes of hash[] are valid
  uint8_t  type;         // node type from the advert
  char     name[MESHOS_NAME_LEN];
  bool     have_snr;
  float    snr;
  bool     have_their_snr;
  float    their_snr;
  uint32_t last_s;
  uint8_t  seen;         // 0 advert, 1 path, 2 scan
};

class Finder {
public:
  void loadNames();      // /meshos_names.bin
  void saveNames();

  void clear();
  void onAdvert(const uint8_t* pub, int pub_len, const char* name, uint8_t type, float snr);
  void onPathHop(const uint8_t* hash, uint8_t hash_len, float snr);
  void onScanAnswer(const uint8_t* pub, int pub_len, const char* name, uint8_t type,
                    float snr, float their_snr);

  bool startScan(String& reply);     // rate-limited: "Err - wait %lu s between scans"
  void tick(uint32_t now_s);

  String toJson() const;
  int    knownCount() const;
  // Strongest neighbours first, for the OLED screen (entries may be null).
  void   topBySnr(MeshOSNeighbour** out, int n) const;
  uint32_t lastScanAgeSecs() const;

  // Called by the packet log so the UI can show names for entry repeaters.
  const char* nameForHash(uint8_t hash) const;

  void applyCachedName(MeshOSNeighbour* n);

private:
  MeshOSNeighbour _list[MESHOS_FINDER_MAX];
  // hash -> name, loaded from /meshos_names.bin.  A lookup table, not a
  // neighbour list: the device only ever names nodes it heard on air.
  // The cache keeps the public key so a name is only attached to the node it
  // actually belongs to: matching on the first hash byte alone is a 1-in-256
  // guess and showed one repeater's name on an unrelated record.
  struct NameCache {
    uint8_t  pub[PUB_KEY_SIZE];
    uint8_t  pub_len;          // 1..8 bytes known
    char     name[MESHOS_NAME_LEN];
  };
  NameCache _name_cache[MESHOS_NAME_CACHE_MAX];
  int _name_cache_count = 0;
  uint32_t _last_scan_s = 0;
  bool     _scan_active = false;
  uint32_t _scan_started_s = 0;
  int      _names_loaded = 0;
  bool     _dirty = false;

  MeshOSNeighbour* find(const uint8_t* pub, int pub_len);
  MeshOSNeighbour* findHash(uint8_t hash);
  MeshOSNeighbour* findHashExact(const uint8_t* hash, uint8_t len);
  MeshOSNeighbour* alloc();
};

extern Finder finder;
