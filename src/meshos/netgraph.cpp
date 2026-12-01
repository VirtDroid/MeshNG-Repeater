#include "netgraph.h"

NetGraph net_graph;

void NetGraph::clear() {
  memset(_nodes, 0, sizeof(_nodes));
  _evicted = 0;
  _full = false;
}

int NetGraph::count() const {
  int n = 0;
  for (int i = 0; i < MESHOS_GRAPH_MAX; i++) if (_nodes[i].used) n++;
  return n;
}

MeshOSGraphNode* NetGraph::findExact(int parent, const uint8_t* hash, int size) {
  for (int i = 1; i < MESHOS_GRAPH_MAX; i++) {
    MeshOSGraphNode& n = _nodes[i];
    if (!n.used) continue;
    if (n.parent != parent || n.size != size) continue;
    if (memcmp(n.hash, hash, size) == 0) return &n;
  }
  return nullptr;
}

int NetGraph::findOrAdd(int parent, const uint8_t* hash, int size, uint8_t kind, uint32_t now_s) {
  MeshOSGraphNode* n = findExact(parent, hash, size);
  if (n) return (int)(n - _nodes);

  // Same node, different hash width.  A shorter hash we already hold (1 byte from
  // a path) and a longer one (2 bytes from an advert) are ONE neighbour, so merge
  // both ways: otherwise the graph lists it twice ("E3" next to "E300") and the
  // "heard directly" count exceeds what the Neighbours table shows.  If the
  // newcomer is the longer hash it replaces the stored one, so the more precise
  // identity wins and the page's verified prefix-merge still has data to pair.
  for (int i = 1; i < MESHOS_GRAPH_MAX; i++) {
    MeshOSGraphNode& m = _nodes[i];
    if (!m.used || m.parent != parent || m.kind != kind) continue;
    const int common = m.size < size ? m.size : size;
    if (common < 1 || memcmp(m.hash, hash, common) != 0) continue;
    if (m.size > size) {            // already known more precisely: just count
      m.count++;
      m.last_s = now_s;
      return i;
    }
    if (m.size == size) continue;   // findExact would have caught this
    m.size = (uint8_t)size;         // newcomer is longer: upgrade in place
    memset(m.hash, 0, sizeof(m.hash));
    memcpy(m.hash, hash, size);
    m.count++;
    m.last_s = now_s;
    return i;
  }

  for (int i = 1; i < MESHOS_GRAPH_MAX; i++) {
    if (_nodes[i].used) continue;
    MeshOSGraphNode& m = _nodes[i];
    m.used = true;
    m.parent = (int16_t)parent;
    m.size = (uint8_t)size;
    m.kind = kind;
    m.count = 1;
    m.lsnr4 = 0; m.bsnr4 = 0;
    m.last_s = now_s;
    memset(m.hash, 0, sizeof(m.hash));
    memcpy(m.hash, hash, size);
    return i;
  }

  // Table full.  Evict the stalest DEEP node first: those are one-off path
  // fragments that come and go with traffic, while a direct neighbour (parent 0)
  // is what the Neighbours table and the "heard directly" count are about.  The
  // old rule took the oldest row of any depth, which threw away active neighbours
  // while keeping dead leaves - the graph then showed fewer direct nodes than the
  // table, and no amount of extra slots fixed it.
  int victim = -1;
  uint32_t oldest = 0xFFFFFFFF;
  for (int i = 1; i < MESHOS_GRAPH_MAX; i++) {
    if (!_nodes[i].used || _nodes[i].parent == 0) continue;
    if (_nodes[i].last_s < oldest) { oldest = _nodes[i].last_s; victim = i; }
  }
  if (victim < 0) {                       // only direct neighbours left: take the oldest
    for (int i = 1; i < MESHOS_GRAPH_MAX; i++) {
      if (!_nodes[i].used) continue;
      if (_nodes[i].last_s < oldest) { oldest = _nodes[i].last_s; victim = i; }
    }
  }
  _full = true;
  _evicted++;
  if (victim > 0) {
    memset(&_nodes[victim], 0, sizeof(MeshOSGraphNode));
    return findOrAdd(parent, hash, size, kind, now_s);
  }
  return 0;
}

void NetGraph::addPath(const uint8_t* path, int n_hops, int hash_size, uint8_t kind,
                       float snr, uint32_t now_s) {
  if (!path || n_hops <= 0 || hash_size < 1 || hash_size > 3) return;
  int parent = 0;
  for (int h = n_hops - 1; h >= 0; h--) {
    // walk from the hop nearest us back towards the originator, so `parent` is
    // always the node closer to this repeater
    const uint8_t* hop = path + h * hash_size;
    parent = findOrAdd(parent, hop, hash_size, h == n_hops - 1 ? kind : 0, now_s);
  }
  // Signal info belongs to the hop heard directly.  The loop above seeds the
  // tree from the *last* path entry (parent 0) and walks back to the first, so
  // the direct neighbour is path[h = n_hops - 1], not path[0].
  if (n_hops > 0 && parent >= 0) {
    const uint8_t* first = path + (n_hops - 1) * hash_size;
    for (int i = 1; i < MESHOS_GRAPH_MAX; i++) {
      MeshOSGraphNode& n = _nodes[i];
      if (!n.used || n.parent != 0 || n.size != hash_size) continue;
      if (memcmp(n.hash, first, hash_size) != 0) continue;
      int8_t s4 = (int8_t)lrintf(snr * 4.0f);
      n.lsnr4 = s4;
      if (s4 > n.bsnr4) n.bsnr4 = s4;
      n.count++;          // this packet passed through this neighbour
      n.direct++;
      n.last_s = now_s;
      break;
    }
  }
}

void NetGraph::addDirect(uint8_t hash, int hash_size, uint8_t kind, float snr, uint32_t now_s) {
  uint8_t h[3] = {hash, 0, 0};
  addDirect(h, hash_size, kind, snr, now_s);
}

// Full-hash form.  A node heard directly must be keyed with the same hash width
// the routing paths use, otherwise the advert makes one row (1 byte) and the
// path makes another (2 bytes) for the same neighbour, and the 'heard directly'
// count stops matching the Neighbours table.
void NetGraph::addDirect(const uint8_t* hash, int hash_size, uint8_t kind, float snr, uint32_t now_s) {
  if (!hash || hash_size < 1 || hash_size > 3) return;
  int idx = findOrAdd(0, hash, hash_size, kind, now_s);
  if (idx <= 0) return;
  MeshOSGraphNode& n = _nodes[idx];
  // One packet from this neighbour: bump both the packet counter (xN, what the
  // graph labels "packets") and the direct-reception counter the tick uses.
  // Bumping only one made direct exceed count and broke the invariant that a
  // node cannot have been heard directly more often than it was heard at all.
  n.count++;
  n.direct++;
  int8_t s4 = (int8_t)lrintf(snr * 4.0f);
  n.lsnr4 = s4;
  if (s4 > n.bsnr4) n.bsnr4 = s4;
  n.last_s = now_s;
}

String NetGraph::toJson(uint8_t self_first_byte) const {
  static const char* HEXDIG = "0123456789ABCDEF";
  String o;
  o.reserve(3072);
  char head[96];
  snprintf(head, sizeof(head), "{\"self\":\"%c%c\",\"full\":%d,\"evicted\":%lu,\"n\":[",
           HEXDIG[self_first_byte >> 4], HEXDIG[self_first_byte & 15], _full ? 1 : 0,
           (unsigned long)_evicted);
  o += head;

  // node 0 is always "us"
  o += "[0,\"";
  o += HEXDIG[self_first_byte >> 4];
  o += HEXDIG[self_first_byte & 15];
  o += "\",1,0,0,0,0,0,0]";   // parent,id,size,kind,count,lsnr4,bsnr4,age,direct

  uint32_t now_s = millis() / 1000;
  for (int i = 1; i < MESHOS_GRAPH_MAX; i++) {
    const MeshOSGraphNode& n = _nodes[i];
    if (!n.used) continue;
    o += ',';
    o += '[';
    o += String(n.parent);
    o += ",\"";
    for (int b = 0; b < n.size; b++) { o += HEXDIG[n.hash[b] >> 4]; o += HEXDIG[n.hash[b] & 15]; }
    o += '"';
    o += ',';
    o += String(n.size);
    o += ',';
    o += String(n.kind);
    o += ',';
    o += String((unsigned long)n.count);
    o += ',';
    o += String(n.lsnr4);
    o += ',';
    o += String(n.bsnr4);
    o += ',';
    o += String((unsigned long)(now_s > n.last_s ? now_s - n.last_s : 0));
    o += ',';
    // How many times this node was heard as the hop next to us.  The page turns
    // this into the "confirmed" tick; counting distinct hash widths (the old
    // rule) stopped working once the graph began merging those widths itself.
    o += String((unsigned long)n.direct);
    o += ']';
  }
  o += "]}";
  return o;
}
