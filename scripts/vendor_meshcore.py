"""PlatformIO pre-build hook.

Vendors the upstream MeshCore tree from MESHCORE_DIR (default ./upstream, the pinned submodule)
into lib/meshcore so the project builds with a normal relative include path, and
writes firmware/build info that the firmware reports in `ver.meshos`.
"""
import os
import shutil

Import("env")  # noqa: F821  (PlatformIO SCons)

proj = env.subst("$PROJECT_DIR")                     # noqa: F821
default_dir = os.path.normpath(os.path.join(proj, "upstream"))
src = os.environ.get("MESHCORE_DIR", default_dir)
dst = os.path.join(proj, "vendored", "meshcore")

if not os.path.isdir(src):
    raise SystemExit(
        f"MeshCore sources not found at {src}.\n"
        "Set MESHCORE_DIR to a checkout of meshcore-dev/MeshCore at the tag in .gitmodules."
    )

# copy only what is compiled: src/, variants/, library.json
os.makedirs(dst, exist_ok=True)
for part in ("src", "variants", "lib", "examples"):
    s, d = os.path.join(src, part), os.path.join(dst, part)
    if os.path.isdir(d):
        shutil.rmtree(d)
    shutil.copytree(s, d)
for f in ("library.json", "license.txt"):
    p = os.path.join(src, f)
    if os.path.isfile(p):
        shutil.copy2(p, os.path.join(dst, f))

# The upstream library.json points at build_as_lib.py (an SCons extraScript used
# when MeshCore is consumed as a standalone PlatformIO library).  In this project
# the tree is a plain source directory compiled by build_s rc_filter, so drop the
# script reference and the dependency list (deps come from libs/ in platformio.ini).
lj = os.path.join(dst, "library.json")
if os.path.isfile(lj):
    import json
    data = json.load(open(lj, encoding="utf-8"))
    data.pop("build", None)
    data["dependencies"] = {}
    json.dump(data, open(lj, "w", encoding="utf-8"), indent=2)
    print("[meshos] library.json: dropped extraScript + dependency list")

print(f"[meshos] vendored MeshCore from {src}")
