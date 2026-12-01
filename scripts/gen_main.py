"""PlatformIO pre-build hook: generate src/main.cpp.

The entry point is the one file that cannot be overridden C++, so it is built
from upstream's own examples/simple_repeater/main.cpp plus a small patch
(patches/main.cpp.patch).  That way every upstream change to setup()/loop() -
new board hooks, serial-buffer fixes, power-saving paths - arrives here for
free, and the only lines this project stops inheriting are the ones the patch
touches.

The patch is applied with zero fuzz.  When upstream moves a line the patch
anchors on, that is a build failure with the failing hunk printed, not a
silently different firmware.

Output: src/main.cpp (generated, listed in .gitignore).
"""
import os
import shutil
import subprocess

Import("env")  # noqa: F821  (SCons)

proj = env.subst("$PROJECT_DIR")  # noqa: F821

upstream_file = os.path.join(proj, "upstream", "examples", "simple_repeater", "main.cpp")
patch_file = os.path.join(proj, "patches", "main.cpp.patch")
out_file = os.path.join(proj, "src", "main.cpp")
stage_root = os.path.join(proj, ".pio", "maingen")
stage_file = os.path.join(stage_root, "examples", "simple_repeater", "main.cpp")

if not os.path.isfile(upstream_file):
    raise SystemExit(
        "gen_main: upstream entry point not found at %s\n"
        "        run: git submodule update --init --recursive" % upstream_file
    )
if not os.path.isfile(patch_file):
    raise SystemExit("gen_main: missing %s" % patch_file)

# Stage a copy of upstream's file in the exact layout the patch expects, so the
# patch never points outside the project.
shutil.rmtree(stage_root, ignore_errors=True)
os.makedirs(os.path.dirname(stage_file), exist_ok=True)
shutil.copy2(upstream_file, stage_file)

with open(patch_file, "rb") as pf:
    result = subprocess.run(
        # --binary: the files are CRLF, and without it patch compares lines
        # after stripping the CR and every hunk fails on a matching file.
        ["patch", "-p1", "-F0", "--binary", "--no-backup-if-mismatch", "-s"],
        cwd=stage_root, stdin=pf, capture_output=True, text=True,
    )

if result.returncode != 0:
    raise SystemExit(
        "gen_main: patches/main.cpp.patch does not apply to the pinned upstream.\n"
        "          Upstream moved - review the diff, update the patch, then rebuild.\n"
        "          patch said: %s%s" % (result.stdout or "", result.stderr or "")
    )

shutil.copy2(stage_file, out_file)

# Report what the entry point now is, so a build log shows the inheritance:
# how many lines come from upstream and how many hunks this project imposes.
with open(out_file, encoding="utf-8", errors="replace") as f:
    body = f.read()
with open(patch_file, encoding="utf-8", errors="replace") as f:
    hunks = sum(1 for line in f if line.startswith("@@"))
print("[gen_main] src/main.cpp = upstream main.cpp + %d patch hunk(s) -> %d lines"
      % (hunks, body.count("\n") + 1))
