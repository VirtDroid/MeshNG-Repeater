// MeshNG repeater — CLI: block lists.
//
// Reply strings are verbatim from the shipped image.

#include "../MyMesh.h"
#include "blocklist.h"
#include "finder.h"

static int hexValue(const char* s, int len) {
  int v = 0;
  for (int i = 0; i < len; i++) {
    char c = s[i];
    int d;
    if (c >= '0' && c <= '9') d = c - '0';
    else if (c >= 'a' && c <= 'f') d = c - 'a' + 10;
    else if (c >= 'A' && c <= 'F') d = c - 'A' + 10;
    else return -1;
    v = (v << 4) | d;
  }
  return v;
}

bool MeshOSMesh::cmdBlockLists(uint32_t ts, const char* command, char* reply) {
  String r;

  // ---- channels ----
  if (!strncmp(command, "block.channel ", 14)) {
    const char* arg = command + 14;
    if (_blocks.blockChannel(arg)) {
      char b[96];
      uint8_t h = strchr(arg, '#') ? BlockList::channelHash(arg) : (uint8_t)hexValue(arg + (arg[0] == '0' ? 2 : 0), 2);
      snprintf(b, sizeof(b), "OK - channel %02X blocked (not repeated)", h);
      r = b;
      _blocks.saveTo(_cfg.net);
      _cfg.saveNet();
    } else {
      char b[96];
      snprintf(b, sizeof(b), "Err - block list full (%d)", MESHOS_MAX_BLOCKED_CHANS);
      // bad argument vs full list
      uint8_t tmp[3];
      r = (strlen(arg) == 0) ? "Err - give a hex hash (00-FF) or a #hashtag" : b;
    }
  } else if (!strncmp(command, "unblock.channel ", 16)) {
    const char* arg = command + 16;
    if (_blocks.unblockChannel(arg)) {
      uint8_t h = strchr(arg, '#') ? BlockList::channelHash(arg) : (uint8_t)hexValue(arg + (arg[0] == '0' ? 2 : 0), 2);
      char b[96];
      snprintf(b, sizeof(b), "OK - channel %02X unblocked", h);
      r = b;
      _blocks.saveTo(_cfg.net);
      _cfg.saveNet();
    } else {
      uint8_t h = strchr(arg, '#') ? BlockList::channelHash(arg) : (uint8_t)hexValue(arg + (arg[0] == '0' ? 2 : 0), 2);
      char b[96];
      snprintf(b, sizeof(b), "Err - channel %02X was not blocked", h);
      r = b;
    }
  } else if (!strcmp(command, "get blocked")) {
    _blocks.formatChannels(r);
  }

  // ---- entries and routes ----
  else if (!strncmp(command, "block.entry ", 12)) {
    const char* arg = command + 12;
    if (_blocks.blockEntry(arg)) {
      if (strchr(arg, '>')) {
        // "OK - channel messages that went %s then %s are not repeated%s%s%s"
        char a[16] = {0}, b[16] = {0};
        sscanf(arg, "%15[^>]>%15s", a, b);
        char o[160];
        snprintf(o, sizeof(o), "OK - channel messages that went %s then %s are not repeated",
                 a, b);
        r = o;
      } else {
        char o[128];
        snprintf(o, sizeof(o), "OK - channel messages entering via %s are not repeated", arg);
        r = o;
      }
      _blocks.saveTo(_cfg.net);
      _cfg.saveNet();
    } else {
      char o[96];
      if (strchr(arg, '>'))
        snprintf(o, sizeof(o), "Err - route block list full (%d)", MESHOS_MAX_ROUTE_ENTRIES);
      else
        snprintf(o, sizeof(o), "Err - entry block list full (%d)", MESHOS_MAX_BLOCKED_ENTRY);
      r = o;
    }
  } else if (!strncmp(command, "unblock.entry ", 14)) {
    const char* arg = command + 14;
    if (_blocks.unblockEntry(arg)) {
      if (strchr(arg, '>')) {
        char o[128];
        snprintf(o, sizeof(o), "OK - route %s unblocked", arg);
        r = o;
      } else {
        char o[128];
        snprintf(o, sizeof(o), "OK - entry %s unblocked", arg);
        r = o;
      }
      _blocks.saveTo(_cfg.net);
      _cfg.saveNet();
    } else {
      if (strchr(arg, '>')) {
        char o[128]; snprintf(o, sizeof(o), "Err - route %s was not blocked", arg); r = o;
      } else {
        char o[128]; snprintf(o, sizeof(o), "Err - entry %s was not blocked", arg); r = o;
      }
    }
  } else if (!strcmp(command, "get blocked.entry")) {
    _blocks.formatEntries(r);
  }

  else return false;

  strncpy(reply, r.c_str(), 511);
  reply[511] = 0;
  return true;
}
