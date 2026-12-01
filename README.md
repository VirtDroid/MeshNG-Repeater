# MeshNG Repeater

Firmware for the **Heltec WiFi LoRa 32 V4** that turns the board into a MeshCore
repeater with a local web panel, an MQTT observer uplink and six OLED screens.

Built as a thin layer over [MeshCore](https://github.com/meshcore-dev/MeshCore):
upstream's repeater is inherited rather than copied, and the submodule under
`upstream/` is never edited. See [AGENTS.md](AGENTS.md) for how that constraint
is kept and how an upstream bump is done.

## What it adds

**Web panel** — status, console, channels, packet log, network graph, packet
filter, settings, admin. Plain HTML served from the device, works on a phone,
light and dark themes.

**HTTP API** — `/api/status`, `/api/prefs`, `/api/graph`, `/api/packets`,
`/api/finder`, `/api/regions`, `/api/cmd`; enough to drive Prometheus or a
script.

**CLI** — the same command set over USB serial, the web console and TCP; replies
in the format the official configurator at `config.meshcore.io` expects.

**MQTT observer** — publishes heard packets and a heartbeat to a MeshCoreTel
broker, with a JWT-free plain-TCP session, retry and drop accounting.

**Packet filter** — hop limits, rate limits, per-channel blocking, blocked path
prefixes, sender and text rules, malformed-frame rejection, with dry-run mode
and per-reason drop counters.

**Spam protection** - block channels or entry repieters, where spam activity is detected.

**OLED** — six full-screen pages: status, radio and link, network, neighbours,
regions and filter, system.

**Network graph** — the path tree as seen from this repeater, with direct-heard
and verified markers.

## Hardware

| | |
| --- | --- |
| Board | Heltec WiFi LoRa 32 V4 (ESP32-S3, 16 MB flash, 2 MB PSRAM) |
| Radio | SX1262 @ 868.731 MHz, SF7, BW 62.5 |
| Display | SSD1306 128×64 |
| Flashing | USB (COM port), merged image at offset `0x0` for a blank board |

## Building

Requires PlatformIO. The submodule must be present:

```bash
git clone --recursive https://github.com/VirtDroid/MeshNG-Repeater.git
cd MeshNG-Repeater
python -m platformio run -e heltec_v4_meshos_repeater
```

Output: `.pio/build/heltec_v4_meshos_repeater/firmware.bin` (application) and
`firmware-merged.bin` (whole layout, flash at `0x0`).

## Ready-made images

Images are attached to [GitHub Releases](https://github.com/VirtDroid/MeshNG-Repeater/releases),
tagged with the version the node reports. Nothing binary is committed here — git
would keep every build in history forever.

```
MeshNG-Repeater-HeltecV4-<version>-app.bin      -> 0x10000  upgrade, keeps settings
MeshNG-Repeater-HeltecV4-<version>-merged.bin   -> 0x0      blank board, whole layout
```

Checksums are in [`firmware/SHA256SUMS`](firmware/SHA256SUMS):

```bash
curl -sLO https://raw.githubusercontent.com/VirtDroid/MeshNG-Repeater/main/firmware/SHA256SUMS
sha256sum -c SHA256SUMS
```

Publish a build (creates or refreshes the release and rewrites the checksums):

```bash
python scripts/release_bins.py --upload
```

## Version

The node reports both halves:

```
v1.18.0-meshng-1.1.0-81dbae5
 ↑upstream ↑fork    ↑upstream commit
```

The upstream part is read from the submodule at build time, never typed by hand.

## Checks

```bash
python tools/check_upstream.py                          # fork vs upstream in sync
python tools/parity_test.py --host 192.168.1.214        # 76 checks on the device
python tools/mqtt_probe.py                              # broker / credentials
```

## License

Upstream MeshCore is MIT-licensed; see `upstream/license.txt`. This layer
follows the same terms.
