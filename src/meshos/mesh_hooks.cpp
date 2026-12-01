// MeshNG repeater — mesh hooks.
//
// The parts of the node that sit on the packet path: guards, block lists, the
// packet log, the network graph, the finder and the observer.
//
// Upstream's MyMesh already implements forwarding policy, adverts, ACL, regions
// and telemetry; these overrides wrap *around* it, so MeshOS sees every packet
// and upstream decisions are still honoured.

#include "MyMesh.h"
#include "meshos/blocklist.h"
#include "meshos/guards.h"
#include "meshos/netgraph.h"
#include "meshos/finder.h"
#include "meshos/packetlog.h"
#include "meshos/net.h"
#include <helpers/AdvertDataHelpers.h>
#include "meshos/radio_access.h"

static const char* HD = "0123456789ABCDEF";

// ------------------------------------------------------------ Rx logging ----

void MeshOSMesh::logRxRaw(float snr, float rssi, const uint8_t raw[], int len) {
  if (len <= 4) return;

  // The coding rate is a property of the LoRa header the chip just demodulated,
  // NOT of MeshCore's first payload byte (that byte is route type + payload type
  // + version).  SX126x keeps it in RADIOLIB_SX126X_REG_LORA_RX_CODING_RATE, read
  // by readRxCodingRate() together with the header CRC flag.  Using
  // raw[0] & 0x07 produced "CR" values 5..12, i.e. mostly nonsense.
  bool crc_ok = true;
  int cr = meshng::readRxCodingRate(&crc_ok);

  cr_hist.add(cr, crc_ok);

  if (_cfg.net.observer) {
    _observer.publishPacket(time(nullptr), snr, (int)rssi, len, cr, raw, len);
  }
}

void MeshOSMesh::logRx(mesh::Packet* pkt, int len, float score) {
  if (!pkt) return;

  const uint8_t type = pkt->getPayloadType();
  const uint8_t hops = pkt->getPathHashCount();
  const uint8_t path_bytes = pkt->getPathByteLen();   // path_len is packed, not a byte count
  // The radio's SNR is captured by the dispatcher when the frame is received and
  // stored on the packet.  Reading radio_driver.getLastSNR() here returns 0 for
  // every packet that was not the most recent one, which is why direct neighbours
  // showed 0.0 dB.
  const float   snr  = pkt->getSNR();
  const int     rssi = (int)radio_driver.getLastRSSI();
  const bool    is_channel = (type == PAYLOAD_TYPE_GRP_TXT || type == PAYLOAD_TYPE_GRP_DATA);

  uint8_t flags = 0;
  uint8_t chan = 255;

  if (is_channel) {
    chan = pkt->payload_len >= 1 ? pkt->payload[0] : 0;
    flags = _blocks.checkChannelMessage(chan, pkt->path, path_bytes, pkt->getPathHashSize());
    _chan_count[chan]++;
    if (hops > 0) _entry_count[pkt->path[0]]++;
  }

  const uint32_t now_s = millis() / 1000;
  if (is_channel && flags == 0) {
    if (tail_guard.isDamagedCopy(chan, pkt->payload, pkt->payload_len, now_s)) {
      flags |= MESHOS_FLAG_DAMAGED;
      Serial.printf("TAIL: dropped a damaged copy (chan %02X, %u hops, %lu so far)\n",
                    chan, hops, (unsigned long)tail_guard.drops());
    } else {
      tail_guard.remember(chan, pkt->payload, pkt->payload_len, now_s);
    }
  } else if (!is_channel && _cfg.net.near_guard) {
    int d = near_guard.nearness(type, pkt->payload, pkt->payload_len, now_s);
    if (d <= MESHOS_NEAR_MAX_BITS) {
      flags |= MESHOS_FLAG_DAMAGED;
      Serial.printf("NEAR: dropped a damaged copy (type %u, %u bytes, %d bits off, %u hops, "
                    "%lu so far) [p=%02X%02X%02X%02X]\n", type, pkt->payload_len, d, hops,
                    (unsigned long)near_guard.drops(),
                    pkt->payload_len > 0 ? pkt->payload[0] : 0,
                    pkt->payload_len > 1 ? pkt->payload[1] : 0,
                    pkt->payload_len > 2 ? pkt->payload[2] : 0,
                    pkt->payload_len > 3 ? pkt->payload[3] : 0);
    } else {
      near_guard.remember(type, pkt->payload, pkt->payload_len, now_s);
    }
  }

  _type_count[type == PAYLOAD_TYPE_ADVERT ? 0
             : (type == PAYLOAD_TYPE_GRP_TXT || type == PAYLOAD_TYPE_GRP_DATA) ? 1
             : (type == PAYLOAD_TYPE_TXT_MSG) ? 2
             : (type == PAYLOAD_TYPE_ACK) ? 3 : 4]++;

  packet_log.add(0, type, pkt->isRouteFlood() ? 1 : 2, len, hops, snr, rssi, pkt->path,
                 path_bytes, pkt->getPathHashSize(), chan, flags);

  // signal card
  last_signal.valid = true;
  last_signal.ts = millis() / 1000;
  last_signal.snr = snr;
  last_signal.rssi = rssi;
  last_signal.hops = hops;
  last_signal.route = pkt->isRouteFlood() ? "flood" : "direct";
  last_signal.hop[0] = 0;
  if (path_bytes >= pkt->getPathHashSize()) {
    const uint8_t* last = pkt->path + path_bytes - pkt->getPathHashSize();
    for (int i = 0; i < pkt->getPathHashSize(); i++) {
      last_signal.hop[i * 2] = HD[last[i] >> 4];
      last_signal.hop[i * 2 + 1] = HD[last[i] & 15];
    }
    last_signal.hop[pkt->getPathHashSize() * 2] = 0;
  }

  if (hops > 0) {
    // `kind` labels the node at the *far* end of the path (h == n_hops-1 is the
    // hop heard directly, which addPath tags), i.e. the node that originated the
    // packet.  An advert's originator is the advertising node, which is always a
    // repeater here, so it stays kind 0 — tagging it 1 made direct neighbours
    // render as originators and stopped the page's prefix-merge (which requires
    // equal kind) from marking any path as verified.
    net_graph.addPath(pkt->path, hops, pkt->getPathHashSize(), 0, snr, uptimeSecs());
    // The hop we heard directly is the last path entry, not path[0].
    const uint8_t hs = pkt->getPathHashSize();
    ::finder.onPathHop(pkt->path + (hops - 1) * hs, hs, snr);
  }

  airtime.addRx((uint32_t)len * 8, uptimeSecs());
}

void MeshOSMesh::logTx(mesh::Packet* pkt, int len) {
  if (!pkt) return;
  airtime.addTx((uint32_t)len * 8, uptimeSecs());
  packet_log.add(1, pkt->getPayloadType(), pkt->isRouteFlood() ? 1 : 2, len,
                 pkt->getPathHashCount(), 0, 0, pkt->path, pkt->getPathByteLen(),
                 pkt->getPathHashSize(), 255, 0);
}

void MeshOSMesh::logTxFail(mesh::Packet* pkt, int len) {
  if (!pkt) return;
  packet_log.add(2, pkt->getPayloadType(), pkt->isRouteFlood() ? 1 : 2, len, 0, 0, 0,
                 pkt->path, pkt->getPathByteLen(), pkt->getPathHashSize(), 255, 0);
}

// Control frames: discovery answers arrive here.  Upstream's MyMesh only stores
// them in its neighbour table via putNeighbour(); the Finder — which is what the
// Neighbours table and the page's "Scan now" read — was never told, so a scan
// produced answers that went nowhere.  Chain to the base handler first (it does
// the tag matching and range filtering), then feed the Finder.
void MeshOSMesh::onControlDataRecv(mesh::Packet* packet) {
  ::MyMesh::onControlDataRecv(packet);

  if (!packet || packet->payload_len < 6 + PUB_KEY_SIZE) return;
  // payload[0]: upper nibble = control type, lower nibble = node type.
  const uint8_t ctl = packet->payload[0] & 0xF0;
  const uint8_t node_type = packet->payload[0] & 0x0F;
  const uint8_t CTL_TYPE_NODE_DISCOVER_RESP = 0x90;
  if (ctl != CTL_TYPE_NODE_DISCOVER_RESP) return;
  if (node_type != ADV_TYPE_REPEATER) return;

  // payload[1] is the SNR the responder measured for us, scaled by 4 - this is
  // exactly what the "Heard us at" column shows, so it must be passed through.
  const float their_snr = (float)((int8_t)packet->payload[1]) / 4.0f;
  const uint8_t* pub = &packet->payload[6];
  ::finder.onScanAnswer(pub, PUB_KEY_SIZE, "", node_type, packet->getSNR(), their_snr);
  // The graph must learn the same neighbour: a scan answer is a direct reception
  // just like an advert, and without this the table listed nodes the graph did
  // not, so the two counts drifted apart.
  net_graph.addDirect(pub, 2, 0, packet->getSNR(), uptimeSecs());
}

// --------------------------------------------------------------- adverts ----

void MeshOSMesh::onAdvertRecv(mesh::Packet* packet, const mesh::Identity& id, uint32_t timestamp,
                              const uint8_t* app_data, size_t app_data_len) {
  ::MyMesh::onAdvertRecv(packet, id, timestamp, app_data, app_data_len);


  // app_data[0] is a FLAG BYTE, not the node type: the low nibble is the type,
  // 0x10 = lat/lon follow, 0x20/0x40 = feature words, 0x80 = a name follows.
  // Reading the name from app_data[1] therefore swallowed the 8 coordinate bytes
  // and produced the mojibake the Neighbours table showed.
  AdvertDataParser parser(app_data, (uint8_t)app_data_len);
  if (!parser.isValid()) return;

  uint8_t type = parser.getType();
  const char* name = parser.hasName() ? parser.getName() : "";
  float snr = packet ? packet->getSNR() : radio_driver.getLastSNR();

  // Neighbours lists repeaters only, and only those heard directly.  A companion
  // or room/sensor advert is not a routing neighbour, so it never enters the
  // table; a relayed advert (non-empty path) is not direct contact either.
  if (type != ADV_TYPE_REPEATER) return;
  if (packet && packet->getPathHashCount() != 0) return;

  ::finder.onAdvert(id.pub_key, PUB_KEY_SIZE, name, type, snr);

  // Key the direct node by the SAME 2-byte routing hash the paths use.  Keying it
  // on id.pub_key[0] with width 1 created a second row for every neighbour that
  // also appeared in a path, so "heard directly" counted it twice and never
  // matched the Neighbours table - and it broke as soon as the Path hash mode
  // made paths carry a different width.
  net_graph.addDirect(id.pub_key, 2, 0, snr, uptimeSecs());
}
