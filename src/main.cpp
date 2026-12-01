// MeshNG repeater — entry point.
//
// Follows upstream examples/simple_repeater/main.cpp exactly: board, radio, RNG
// seed, SPIFFS mount, identity, sensors, then the mesh.  The MeshOS layer adds
// transport selection and the OLED screens on top.

#include <Arduino.h>
#include <Mesh.h>
#include <SPIFFS.h>
#include <sys/time.h>
#include <time.h>

#include "MyMesh.h"
#include "meshos/ui_task.h"
#include "meshcore_adapter/adapter.h"

extern MeshOSUITask meshos_ui;

StdRNG fast_rng;
SimpleMeshTables tables;

MeshOSMesh the_mesh(board, radio_driver, *new ArduinoMillis(), fast_rng, rtc_clock, tables);

void halt() {
  while (1) ;
}

static char command[220];
static int  cmd_len = 0;

// Serial CLI: same command set as the web console and the TCP CLI.
// Replies use the upstream wire format ("  -> text\r\n") with no prompt: the
// official configurator at config.meshcore.io waits for exactly that marker and
// would otherwise report "Cannot connect" without reading a single value.
static void drainSerialCli() {
  while (Serial.available()) {
    char c = (char)Serial.read();
    if (c == '\r' || c == '\n') {
      if (cmd_len > 0) {
        command[cmd_len] = 0;
        Serial.println();
        String reply = the_mesh.runCliCommand(command);
        if (reply.length()) {
          Serial.print("  -> ");
          Serial.println(reply);
        }
        cmd_len = 0;
      }
    } else if (c >= 32 && cmd_len < (int)sizeof(command) - 1) {
      command[cmd_len++] = c;
      Serial.print(c);
    }
  }
}

void setup() {
  Serial.begin(115200);
  delay(1000);
  Serial.printf("\nMeshNG repeater %s (Build: %s)\n", MESHOS_VERSION, MESHOS_BUILD_DATE);

  // Seed the clock before anything reads it.  On this board the system clock
  // reads back as 2038 (2146512865) after a power cycle, not as epoch 0: the
  // ESP32 RTC keeps counting from a bogus base and nothing re-seeds it.  That
  // date is in the future, so "time <epoch>" - how the official configurator
  // sets the clock - is rejected with "(ERR: clock cannot go backwards)" and the
  // configurator shows the wrong date.  Reset to upstream's known-past seed
  // whenever the clock is implausible in either direction.
  {
    time_t now = time(nullptr);
    Serial.printf("RTC: bootstrap time=%ld\n", (long)now);
    // Anything before Nov 2023 (unset) or after Jan 2027 (garbage) is bogus:
    // a repeater with no network time source cannot legitimately know either.
    if (now < 1700000000 || now > 1800000000) {
      struct timeval tv;
      tv.tv_sec = 1715770351;               // 15 May 2024, 20:50 UTC (upstream's seed)
      tv.tv_usec = 0;
      settimeofday(&tv, NULL);
      Serial.printf("RTC: seeded -> %ld\n", (long)time(nullptr));
    }
  }

  board.begin();

  if (display.begin()) {
    Serial.println("UI: display up");
    display.startFrame();
    display.setCursor(0, 0);
    display.print("Starting...");
    display.endFrame();
  } else {
    Serial.println("UI: display init failed");
  }

  if (!radio_init()) {
    Serial.println("Radio init failed!");
    halt();
  }

  fast_rng.begin(radio_driver.getRngSeed());

  // Never format on a failed mount: this call is the only thing standing between
  // a transient mount error and a wiped SPIFFS.  Formatting destroys the node
  // identity (/prefs.json holds the private key), the network settings
  // (/meshos_net.json holds transport, SSID and password) and the neighbour and
  // channel caches - the device then comes back as a brand new node on BLE,
  // looking exactly like "the repeater forgot its WiFi".  Mount read-only, and
  // only format when the area is genuinely uninitialised.
  if (!SPIFFS.begin(false)) {
    Serial.println("FS: mount failed, retrying once");
    delay(200);
    if (!SPIFFS.begin(false)) {
      Serial.println("FS: mount failed again, FORMATTING (identity will be lost)");
      SPIFFS.begin(true);
    }
  }
  FILESYSTEM* fs = &SPIFFS;

  the_mesh.bootInit(fs);              // load or generate the identity
  sensors.begin();

  // Bind the shared pointer before begin(): the observer and the web page use it.
  g_mesh_net = &the_mesh.net();
  the_mesh.begin(fs);

  meshos_ui.begin(&the_mesh);

  command[0] = 0;
  // No prompt: the configurator parses replies by the "  -> " marker only.
}

void loop() {
  the_mesh.loop();
  drainSerialCli();
  meshos_ui.loop();
  delay(1);
}
