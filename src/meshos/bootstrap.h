// MeshNG — bootstrap helpers for the entry point.
//
// These live here rather than in main.cpp because main.cpp is generated from
// upstream's file plus a small patch (see patches/main.cpp.patch).  Anything
// that would otherwise need its own hunk in that patch belongs here instead.

#pragma once

#include <Arduino.h>
#include <FS.h>
// FILESYSTEM is MeshCore's alias for the platform filesystem type; it is
// declared in this upstream header, not in the Arduino core.
#include <helpers/IdentityStore.h>

namespace meshng {

// Seed the system clock when the board reports an implausible time.
//
// After a power cycle this ESP32 does not return epoch 0: the RTC keeps
// counting from a bogus base and time() reads back as 2038 (2146512865).
// Nothing in upstream re-seeds it, and that date is in the future, so
// "time <epoch>" - the way the official configurator sets the clock - is
// rejected with "(ERR: clock cannot go backwards)" and the page shows the
// wrong date.  Reset to upstream's known-past seed whenever the value is
// implausible in either direction.
void seedClockIfBogus();

// Mount the filesystem, formatting only when the area is genuinely blank.
//
// Upstream calls SPIFFS.begin(true), which formats on ANY mount failure.  That
// is the one call that can turn a transient error into a wiped device: the
// format destroys the node identity (/prefs.json holds the private key), the
// network settings (/meshos_net.json holds transport, SSID and password) and
// the neighbour and channel caches.  The node then comes back as a brand new
// one, looking exactly like "the repeater forgot its WiFi".
//
// Mount read-only, retry once, and format only if the retry also fails - at
// which point the area really is uninitialised.
FILESYSTEM* mountFilesystem();

}  // namespace meshng
