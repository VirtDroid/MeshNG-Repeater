// MeshNG — bootstrap helpers.  See bootstrap.h for why these exist.

#include "meshos/bootstrap.h"

#include <SPIFFS.h>
#include <sys/time.h>
#include <time.h>

namespace meshng {

void seedClockIfBogus() {
  time_t now = time(nullptr);
  Serial.printf("RTC: bootstrap time=%ld\n", (long)now);

  // Anything before Nov 2023 (never set) or after Jan 2027 (garbage) is bogus:
  // a repeater with no network time source cannot legitimately know either.
  if (now < 1700000000 || now > 1800000000) {
    struct timeval tv;
    tv.tv_sec = 1715770351;               // 15 May 2024, 20:50 UTC (upstream's seed)
    tv.tv_usec = 0;
    settimeofday(&tv, NULL);
    Serial.printf("RTC: seeded -> %ld\n", (long)time(nullptr));
  }
}

FILESYSTEM* mountFilesystem() {
  if (!SPIFFS.begin(false)) {
    Serial.println("FS: mount failed, retrying once");
    delay(200);
    if (!SPIFFS.begin(false)) {
      Serial.println("FS: mount failed again, FORMATTING (identity will be lost)");
      SPIFFS.begin(true);
    }
  }
  return &SPIFFS;
}

}  // namespace meshng
