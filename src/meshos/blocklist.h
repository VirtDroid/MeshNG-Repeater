// MeshNG repeater — channel / entry / route block lists.
//
// Behaviour recovered from the shipped image's CLI strings and UI text:
//
//   block.channel   <hex|#tag>   -> "OK - channel %02X blocked (not repeated)"
//   unblock.channel <hex|#tag>
//   get blocked                  -> "blocked: none" / "blocked:" + lines
//   block.entry     <id|a>b>
//   unblock.entry   <id|a>b>
//   get blocked.entry
//   chan.hash       <#tag|hex>   "#test -> D9"
//
//   * entry = the repeater a channel message got onto the mesh through, i.e. the
//     FIRST hop of its path.  Blocking it drops all channel messages from
//     everyone behind that repeater (the UI warns about that explicitly).
//   * route = "45>A1", two repeaters in a row, matched ANYWHERE in the path, so a
//     made-up first hop in front of 45 does not get round it.
//   * only channel messages (GRP_TXT / GRP_DATA) are affected; DMs, acks and
//     adverts still pass.
//   * channel hashes are one byte in the block list even when the packet log
//     shows 2- or 3-byte path hashes.

#pragma once

#include <Arduino.h>
#include "config.h"

// Flag bits reported per packet in /api/log (13th field) and used by the UI to
// label a not-repeated row.
enum MeshOSPacketFlags {
  MESHOS_FLAG_ENTRY   = 1,   // came in through a blocked entry repeater
  MESHOS_FLAG_CHANNEL = 2,   // blocked channel
  MESHOS_FLAG_ROUTE   = 4,   // came along a blocked route
  MESHOS_FLAG_DAMAGED = 8,   // damaged copy (TAIL / NEAR guard)
};

#define MESHOS_ENTRY_MAX 32
#define MESHOS_ROUTE_MAX 16

struct MeshOSBlockedHop {
  uint8_t len;        // 1..3
  uint8_t id[3];
  uint32_t drops;     // channel messages this rule has stopped, shown as "A0 (12)"
};

struct MeshOSBlockedRoute {
  MeshOSBlockedHop a, b;
  uint32_t drops;     // channel messages this route has stopped, shown as "45>A1 (7)"
};

class BlockList {
public:
  void loadFrom(const MeshOSNetPrefs& n);
  void saveTo(MeshOSNetPrefs& n) const;
  void clear();

  // ---- channels ----
  bool blockChannel(const char* arg);
  bool unblockChannel(const char* arg);
  bool isChannelBlocked(uint8_t hash) const;
  int  channelCount() const { return _chan_n; }
  const uint8_t* channels() const { return _chan; }

  // ---- entries and routes ----
  bool blockEntry(const char* arg);      // "A0", "A07E" or "45>A1"
  bool unblockEntry(const char* arg);
  int  entryCount() const { return _entry_n; }
  int  routeCount() const { return _route_n; }
  const MeshOSBlockedHop* entries() const { return _entry; }
  const MeshOSBlockedRoute* routes() const { return _route; }

  // Returns a bitmask of MeshOSPacketFlags for a channel message, and counts a
  // drop on the block-list rule that matched so "get blocked.entry" can show it.
  uint8_t checkChannelMessage(uint8_t channel_hash, const uint8_t* path,
                              int path_len, int hop_len);

  static uint8_t channelHash(const char* tag);
  void formatChannels(String& out) const;
  void formatEntries(String& out) const;

private:
  uint8_t _chan_n = 0;
  uint8_t _chan[MESHOS_MAX_BLOCKED_CHANS] = {0};
  uint8_t _entry_n = 0;
  MeshOSBlockedHop _entry[MESHOS_ENTRY_MAX];
  uint8_t _route_n = 0;
  MeshOSBlockedRoute _route[MESHOS_ROUTE_MAX];

  static int parseHash(const char* arg, uint8_t* out, int max_len);
  static int parseRoute(const char* arg, MeshOSBlockedHop& a, MeshOSBlockedHop& b);
  static bool matchHop(const MeshOSBlockedHop& b, const uint8_t* hop, int hop_len);
};
