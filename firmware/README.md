# Firmware images

Built from the commit they were added with. Names carry the version the node
reports on `ver`, so a listing answers "which build is this?" without flashing.

| File | Flash at | When |
| --- | --- | --- |
| `…-app.bin` | `0x10000` | Upgrading a working repeater. Settings, identity and WiFi are kept. |
| `…-merged.bin` | `0x0` | A blank or wiped board. Writes bootloader, partition table and app. |

```bash
esptool.cmd --port COM11 write_flash 0x10000 MeshNG-Repeater-HeltecV4-<version>-app.bin
esptool.cmd --port COM11 write_flash 0x0     MeshNG-Repeater-HeltecV4-<version>-merged.bin
```

Verify a file before flashing:

```bash
sha256sum -c SHA256SUMS
```

## Why only releases live here

Git keeps every blob in history forever, so each committed pair costs about
2.5 MB permanently. That is fine for releases and wasteful for intermediate
builds, which is why `scripts/release_bins.py` is run by hand when the version
in `version.txt` changes — not on every build.

Older versions are kept: they are small in number and useful when a device has
to go back. If the directory ever gets in the way, delete old files in a later
commit; history still holds them.
