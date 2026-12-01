# Firmware images

The images themselves live in [GitHub Releases](../../releases), not in this
repository. Git keeps every blob in history forever, so a committed pair would
cost about 2.5 MB permanently per build, while release assets are stored outside
the repository and are neither size- nor bandwidth-billed.

This directory holds only their checksums.

## Get an image

Each release is tagged with the version the node reports:

<https://github.com/VirtDroid/MeshNG-Repeater/releases>

| Asset | Flash at | When |
| --- | --- | --- |
| `MeshNG-Repeater-HeltecV4-<version>-app.bin` | `0x10000` | Upgrading a working repeater. Settings, identity and WiFi are kept. |
| `MeshNG-Repeater-HeltecV4-<version>-merged.bin` | `0x0` | A blank or wiped board. Writes bootloader, partition table and application. |

```bash
esptool --baud 921600 --port COM11 write_flash 0x10000 MeshNG-Repeater-HeltecV4-<version>-app.bin
esptool --baud 921600 --port COM11 write_flash 0x0     MeshNG-Repeater-HeltecV4-<version>-merged.bin
```

Flashing `-merged` at `0x0` does not wipe settings: the image ends before the
SPIFFS partition that holds them.

## Verify a download

```bash
curl -sLO https://raw.githubusercontent.com/VirtDroid/MeshNG-Repeater/main/firmware/SHA256SUMS
sha256sum -c SHA256SUMS
```

## Publish a new build

```bash
python -m platformio run -e heltec_v4_meshos_repeater   # build
python scripts/release_bins.py --upload                 # release + assets + SHA256SUMS
```

The script rewrites `SHA256SUMS` here and attaches both images to the release
for the current version, creating the release on first use and replacing assets
if it already exists. Then commit `firmware/SHA256SUMS` — it is the only tracked
file that changes.
