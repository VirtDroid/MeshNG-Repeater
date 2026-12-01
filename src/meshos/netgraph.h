// MeshNG repeater — learned network path tree (GET /api/graph).
//
// The firmware returns a flat node array; each node is
//     [parent, id, size(bytes), kind, count, lsnr*4, bsnr*4, age]
// (recovered from '"%s[%u,\"%s\",%u,%u,%u,%d,%d,%lu]"' and the UI's
//  a[0]=parent a[1]=id a[2]=size a[3]=kind a[4]=count a[5]/4=lsnr a[6]/4=bsnr a[7]=age).
//
//   parent : index of the node this one came in through; 0 = heard directly
//   id     : path hash of the node, uppercase hex, 1/2/3-byte hashes mix freely
//   size   : hash size in bytes
//   kind   : 0 = repeater, 1 = originator
//   count  : how many packets were seen on this path
//   lsnr   : SNR we heard it at (×4)
//   bsnr   : best SNR we heard it at (×4)
//   age    : seconds since last heard
//
// The UI then canonicalises siblings: "a shorter hash that is a prefix of a
// longer sibling (same parent, same kind) is the same node" -> verified tick.
// Top level: {"self":"0B","full":bool,"evicted":N,"n":[...]}

#pragma once

#include <Arduino.h>

// Must match MESHOS_FINDER_MAX.  With 192 slots the graph was permanently full
// under normal traffic (349 evictions in minutes) and dropped direct neighbours
// that the Neighbours table still listed, so the two counts diverged.
#define MESHOS_GRAPH_MAX 512

struct MeshOSGraphNode {
  int16_t  parent;
  uint8_t  size;          // hash size in bytes
  uint8_t  kind;          // 0 repeater, 1 originator
  uint8_t  hash[4];
  uint32_t count;
  int8_t   lsnr4;
  int8_t   bsnr4;
  uint32_t last_s;        // uptime seconds when last heard
  uint32_t direct;        // receptions of this node as a 0-hop neighbour
  bool     used;
};

class NetGraph {
public:
  void clear();
  // Record a path: `path` holds n_hops hops of hash_size bytes each.  hop[0] is
  // the repeater the packet entered through; hop[n-1] is the one before us.
  void     addPath(const uint8_t* path, int n_hops, int hash_size, uint8_t kind,
                   float snr, uint32_t now_s);
  void     addDirect(uint8_t hash, int hash_size, uint8_t kind, float snr, uint32_t now_s);
  void     addDirect(const uint8_t* hash, int hash_size, uint8_t kind, float snr, uint32_t now_s);

  // {"self":"..","full":..,"evicted":..,"n":[...]}
  String   toJson(uint8_t self_first_byte) const;

  uint32_t evicted() const { return _evicted; }
  bool     full() const { return _full; }
  int      count() const;

private:
  MeshOSGraphNode _nodes[MESHOS_GRAPH_MAX];
  uint32_t _evicted = 0;
  bool     _full = false;
  uint8_t  _evicted_count = 0;   // one-off paths forgotten

  int      findOrAdd(int parent, const uint8_t* hash, int size, uint8_t kind, uint32_t now_s);
  MeshOSGraphNode* findExact(int parent, const uint8_t* hash, int size) ;
};

extern NetGraph net_graph;
