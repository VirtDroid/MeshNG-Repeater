// MeshNG repeater — channel name book.
//
// The wire format carries a ONE-BYTE channel hash and nothing else, so a page
// can only identify a channel by that byte.  Two ways to attach a name to it:
//
//  1. Derive it.  For a hashtag channel the hash IS a function of the name:
//       secret = SHA-256("#name")[0..16]
//       hash   = SHA-256(secret)[0]
//     (see BlockList::channelHash).  So declaring "#msk" also pins hash 8B.
//     The built-in Public channel is the exception: it is not a hashtag, its
//     key is a MeshCore constant and its hash is 0x11.
//
//  2. Label it.  For any other channel — a private one with a shared secret,
//     or a hashtag whose text the operator does not know — the hash cannot be
//     inverted (one byte has 256 values for unlimited names).  The operator can
//     name the hash they already see on the Channels page instead.
//
// Both cases live in the same table: an entry is {hash, label, derived}.  A
// label is a display name, never proof of identity.
//
// Persisted as JSON in /chan_names.json, e.g.
//   {"names":[["11","Public",1],["8B","#msk",1],["C1","Мой канал",0]]}

#pragma once

#include <Arduino.h>
#include <FS.h>

#define MESHOS_CHAN_NAME_MAX   16                       // labels remembered
#define MESHOS_CHAN_NAME_LEN   28                       // incl. NUL

class MeshOSChannelBook {
public:
  void begin(fs::FS& fs);
  bool load(fs::FS& fs);
  bool save(fs::FS& fs) const;

  // Derives the hash from a hashtag name and stores it.  A leading '#' is
  // optional.  False when the list is full or the name is already known.
  bool add(const char* name);

  // Pins `label` to an existing channel hash (0-255).  This is the path for
  // channels whose name cannot be derived.  Replaces any label already on that
  // hash.  False on an empty/oversized label or a full list.
  bool label(uint8_t hash, const char* text);

  // Removes by label ("#name", "name" or a free-form label) or by hash.
  bool remove(const char* name);
  bool removeHash(uint8_t hash);

  int  count() const { return _n; }
  const char* nameAt(int i) const;
  uint8_t hashAt(int i) const;

  // Label for an incoming channel hash, or "" when unknown.
  const char* nameForHash(uint8_t hash) const;

  // Index of a label, plus the hash it is pinned to; -1 when absent.
  int findByName(const char* name, uint8_t* hash_out) const;

  void clear();

private:
  struct Entry {
    uint8_t hash;
    uint8_t derived;                      // 1 = hash came from the name
    char    name[MESHOS_CHAN_NAME_LEN];
  };
  Entry _list[MESHOS_CHAN_NAME_MAX];
  int   _n = 0;

  static bool normalise(const char* in, char* out, size_t cap);
  int  indexOfHash(uint8_t hash) const;
};

extern MeshOSChannelBook channel_book;
