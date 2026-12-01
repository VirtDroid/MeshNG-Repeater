#!/usr/bin/env python3
"""Copy the built images into firmware/ with the version in the filename.

Run it after a build when the firmware is worth keeping:

    python scripts/release_bins.py

It produces, for the build that just finished:

    firmware/MeshNG-Repeater-HeltecV4-<version>-app.bin      flash at 0x10000
    firmware/MeshNG-Repeater-HeltecV4-<version>-merged.bin   flash at 0x0
    firmware/SHA256SUMS                                      verify a download

Both files are named after the version the firmware reports, so a directory
listing answers "which build is this?" without opening anything, and two
versions can sit side by side.

Committing these adds roughly 2.5 MB to the repository *forever* (git keeps
every blob in history).  That is affordable for releases - a handful a year -
and wasteful for every intermediate build, so commit firmware/ only when the
version in version.txt changes.
"""
import hashlib
import io
import json
import os
import shutil
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
BUILD = os.path.join(ROOT, ".pio", "build", "heltec_v4_meshos_repeater")
INFO = os.path.join(ROOT, ".pio", "buildstamp.json")
OUT = os.path.join(ROOT, "firmware")

IMAGES = (
    ("firmware.bin", "app", "flash at 0x10000 (upgrade, keeps settings)"),
    ("firmware-merged.bin", "merged", "flash at 0x0 (blank board, whole layout)"),
)


def sha256(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def main():
    if not os.path.isfile(INFO):
        sys.exit("release_bins: no .pio/buildstamp.json - run a build first")
    info = json.load(io.open(INFO, encoding="utf-8"))
    version = info["version_full"]

    os.makedirs(OUT, exist_ok=True)
    lines = []
    written = []

    for src_name, suffix, note in IMAGES:
        src = os.path.join(BUILD, src_name)
        if not os.path.isfile(src):
            print(f"release_bins: {src_name} missing - skipped")
            continue
        dst_name = f"MeshNG-Repeater-HeltecV4-{version}-{suffix}.bin"
        dst = os.path.join(OUT, dst_name)
        shutil.copy2(src, dst)
        digest = sha256(dst)
        size = os.path.getsize(dst)
        lines.append(f"{digest}  {dst_name}")
        written.append((dst_name, size, note, digest[:16]))

    if not written:
        sys.exit("release_bins: nothing to copy")

    with io.open(os.path.join(OUT, "SHA256SUMS"), "w", encoding="utf-8", newline="\n") as f:
        f.write("\n".join(lines) + "\n")

    print(f"firmware/ <- build #{info['build_num']} {info['build_stamp']}")
    for name, size, note, digest in written:
        print(f"  {name}")
        print(f"      {size/1048576:.2f} MB  sha256 {digest}...  {note}")
    print("\ncommit these only when the version changes; they live in git history forever.")


if __name__ == "__main__":
    main()
