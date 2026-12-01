r"""
Stamp every build with a fresh version and timestamp.

Two versions are recorded side by side, the way the upstream project's own
downstream forks do it:

  MESHNG_VERSION        our release, from version.txt          (e.g. "1.1.0")
  MESHNG_UPSTREAM_BASE  the MeshCore tag the submodule sits on  (e.g. "1.18.0")
  MESHNG_UPSTREAM_SHA   that tag's commit, 7 chars              (e.g. "81dbae5")

and one combined string, which is what the node reports:

  v1.18.0-meshng-1.1.0-81dbae5

Both halves are visible, so a firmware can no longer claim an upstream base it
was not built from.  The official configurator at config.meshcore.io parses the
first \d+.\d+.\d+ it finds and gates its settings fields on it, so the upstream
part must come first - it does.

Everything is read from the submodule at build time rather than hardcoded, so
bumping upstream/.gitmodules is the only step needed to change the base.

Also defines:
  MESHOS_BUILD_DATE  - real build timestamp, "Nov 22 2026 09:14:37"
  MESHOS_BUILD_NUM   - build counter kept in build_number.txt
"""
import datetime
import os
import re
import subprocess

Import("env")  # noqa: F821  (SCons)

proj = env.subst("$PROJECT_DIR")  # noqa: F821
ver_file = os.path.join(proj, "version.txt")
num_file = os.path.join(proj, "build_number.txt")
upstream_dir = os.path.join(proj, "upstream")


def read_local_version():
    try:
        with open(ver_file, encoding="utf-8") as f:
            return f.read().strip() or "0.0.0"
    except FileNotFoundError:
        return "0.0.0"


def bump_build_number():
    n = 0
    try:
        with open(num_file, encoding="utf-8") as f:
            n = int(f.read().strip() or "0")
    except (FileNotFoundError, ValueError):
        n = 0
    n += 1
    with open(num_file, "w", encoding="utf-8") as f:
        f.write(str(n))
    return n


def _git(args):
    try:
        out = subprocess.run(["git", "-C", upstream_dir] + args, capture_output=True,
                             text=True, timeout=15)
        return out.stdout.strip() if out.returncode == 0 else ""
    except Exception:
        return ""


def read_upstream():
    """Upstream base as (version, short_sha), taken from the pinned submodule."""
    tag = _git(["describe", "--tags", "--exact-match"])
    sha = _git(["rev-parse", "--short=7", "HEAD"])

    version = ""
    if tag:
        # repeater-v1.18.0 -> 1.18.0 (companion-/room-server- prefixes also seen)
        m = re.search(r"v(\d+\.\d+\.\d+)", tag)
        if m:
            version = m.group(1)

    if not version:
        # Submodule not initialised or detached without a tag: fall back to the
        # version the submodule records in .gitmodules is not available here, so
        # use the checked-out header, which carries it.
        hdr = os.path.join(upstream_dir, "examples", "simple_repeater", "MyMesh.h")
        try:
            with open(hdr, encoding="utf-8") as f:
                m = re.search(r'FIRMWARE_VERSION\s+"v?(\d+\.\d+\.\d+)', f.read())
                if m:
                    version = m.group(1)
        except FileNotFoundError:
            pass

    return version or "0.0.0", sha or "nogit"


version = read_local_version()
build_num = bump_build_number()

upstream_base, upstream_sha = read_upstream()
full_version = f"{upstream_base}-meshng-{version}-{upstream_sha}"

now = datetime.datetime.now()
stamp = now.strftime("%b %d %Y %H:%M:%S")
# Compact forms for the small screens: the OLED fits 21 characters per line, so
# the full string needs two rows and the build date has to lose the year.
version_full = f"v{full_version}"
build_short = now.strftime("%d.%m %H:%M")

env.Append(CPPDEFINES=[  # noqa: F821
    ("MESHOS_VERSION", env.StringifyMacro(version)),                    # noqa: F821
    ("MESHOS_UPSTREAM_VERSION", env.StringifyMacro(full_version)),      # noqa: F821
    ("MESHNG_UPSTREAM_BASE", env.StringifyMacro(upstream_base)),        # noqa: F821
    ("MESHNG_VERSION_FULL", env.StringifyMacro(version_full)),          # noqa: F821
    ("MESHNG_BUILD_SHORT", env.StringifyMacro(build_short)),            # noqa: F821
    ("MESHOS_BUILD_DATE", env.StringifyMacro(stamp)),                   # noqa: F821
    ("MESHOS_BUILD_NUM", build_num),
])

# One machine-readable record of what this build is.  scripts/release_bins.py
# reads it, so the version is computed in exactly one place.
import json
info_path = os.path.join(proj, ".pio", "buildstamp.json")
os.makedirs(os.path.dirname(info_path), exist_ok=True)
with open(info_path, "w", encoding="utf-8") as f:
    json.dump({
        "version": version,
        "upstream_base": upstream_base,
        "upstream_sha": upstream_sha,
        "version_full": version_full,
        "build_num": build_num,
        "build_stamp": stamp,
    }, f, indent=2)

print(f"[buildstamp] MeshNG {version} on MeshCore {upstream_base}-{upstream_sha} "
      f"build #{build_num}  {stamp}")
