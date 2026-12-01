#!/usr/bin/env python3
"""Guard against silent drift between this fork and its upstream base.

Run it before and after bumping `upstream/`:

    python tools/check_upstream.py

It reports three things:

1. Whether the submodule moved away from the pinned baseline
   (`upstream-baseline.txt`, which records the commit the firmware was last
   verified against).

2. Build-flag drift: board defines and pin assignments that upstream sets for
   Heltec V4 but this project does not (and the reverse).  The fork keeps its
   own flat platformio.ini because the PlatformIO project root is not upstream's
   root, so `extends` cannot be used directly - this check is what replaces it.

3. CLI key collisions: commands this fork intercepts that upstream's CommonCLI
   also defines.  Our dispatcher runs first, so a collision silently changes
   upstream's meaning for that command.

Exit code is 0 when nothing needs attention, 1 when at least one of the three
checks found something to look at.
"""
import os
import re
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
UPSTREAM = os.path.join(ROOT, "upstream")
BASELINE = os.path.join(ROOT, "upstream-baseline.txt")

problems = []


def read(path):
    try:
        with open(path, encoding="utf-8", errors="replace") as f:
            return f.read()
    except FileNotFoundError:
        return ""


def git(*args):
    try:
        out = subprocess.run(["git", "-C", UPSTREAM] + list(args),
                             capture_output=True, text=True, timeout=20)
        return out.stdout.strip() if out.returncode == 0 else ""
    except Exception:
        return ""


# --------------------------------------------------------------- 1. baseline --
def check_baseline():
    head = git("rev-parse", "HEAD")
    base = read(BASELINE).strip().splitlines()
    base_sha = base[0].strip() if base else ""

    if not head:
        problems.append("upstream/ is missing or not a git checkout - run "
                        "`git submodule update --init --recursive`")
        return
    if not base_sha:
        problems.append(f"no baseline recorded; write {head} into upstream-baseline.txt")
        return
    if head.startswith(base_sha) or base_sha.startswith(head[:12]):
        print(f"baseline      : {head[:12]} (matches upstream-baseline.txt)")
        return

    changed = git("diff", "--name-only", base_sha, head)
    files = [f for f in changed.splitlines() if f.strip()]
    print(f"baseline      : upstream MOVED {base_sha[:12]} -> {head[:12]}")
    interesting = [f for f in files if re.search(
        r"(examples/simple_repeater/|examples/companion_radio/|src/Dispatcher|"
        r"src/Mesh\.|src/Packet|src/helpers/(CommonCLI|ClientACL|RegionMap|StatsFormatHelper)|"
        r"src/helpers/radiolib/|variants/heltec_v4/)", f)]
    if interesting:
        print(f"                {len(interesting)} changed file(s) this fork depends on:")
        for f in interesting[:25]:
            print(f"                  {f}")
        problems.append("upstream moved; review the diff above, rebuild, retest on a device, "
                        "then update upstream-baseline.txt")
    else:
        print("                no changes in the files this fork depends on")


# ------------------------------------------------------------ 2. build flags --
DEFINE = re.compile(r"-D\s*([A-Za-z_][A-Za-z0-9_]*)(?:=(\S+))?")
PLACEHOLDER = re.compile(r"\$\{([^}]+)\}")


def flags_of(text, section):
    """Collect -D defines from a platformio.ini section, following ${...} refs."""
    m = re.search(r"^\[" + re.escape(section) + r"\]\s*$(.*?)(?=^\[|\Z)", text,
                  re.M | re.S)
    if not m:
        return {}
    # Drop comment lines first: upstream keeps optional flags such as
    # ";  -D MESH_DEBUG=1" commented out, and counting those as real makes the
    # check cry wolf on every run.
    body = "\n".join(
        line for line in m.group(1).splitlines()
        if not line.lstrip().startswith((";", "#"))
    )
    # Trailing comments on a real line ("-D X=1   ; note") are not flags either.
    body = re.sub(r";.*$", "", body, flags=re.M)

    flags = {}
    for name, value in DEFINE.findall(body):
        flags[name] = (value or "").strip('"')
    for ref in PLACEHOLDER.findall(body):
        if ref.endswith(".build_flags"):
            flags.update(flags_of(text, ref[: -len(".build_flags")]))
    return flags


def check_flags():
    ours = flags_of(read(os.path.join(ROOT, "platformio.ini")),
                    "env:heltec_v4_meshos_repeater")
    # upstream's chain: env:heltec_v4_repeater -> heltec_v4_oled -> Heltec_lora32_v4
    up_text = read(os.path.join(UPSTREAM, "variants", "heltec_v4", "platformio.ini"))
    up_root = read(os.path.join(UPSTREAM, "platformio.ini"))
    theirs = {}
    for text in (up_text, up_root):
        for sect in ("env:heltec_v4_repeater", "heltec_v4_oled", "Heltec_lora32_v4"):
            theirs.update(flags_of(text, sect))

    missing = sorted(k for k in theirs if k not in ours)
    extra = sorted(k for k in ours if k not in theirs)

    print(f"\nbuild flags   : {len(ours)} here, {len(theirs)} in upstream's chain")
    if missing:
        print("                set upstream but NOT here:")
        for k in missing:
            print(f"                  -D {k}={theirs[k]}")
        problems.append("upstream defines flags this build does not; either mirror them "
                        "or confirm they are intentionally dropped")
    if extra:
        print("                fork-only (expected, just listed):")
        for k in extra[:40]:
            print(f"                  -D {k}")
        if len(extra) > 40:
            print(f"                  ... and {len(extra) - 40} more")


# ----------------------------------------------------------------- 3. CLI keys --
def our_cli_keys():
    keys = set()
    src_dir = os.path.join(ROOT, "src", "meshos")
    for name in os.listdir(src_dir):
        if not name.startswith("cli_") or not name.endswith(".cpp"):
            continue
        text = read(os.path.join(src_dir, name))
        # strcmp(command, "get x") / strncmp(command, "set x ", n)
        for m in re.finditer(r'strn?cmp\(\s*command\s*,\s*"([^"]+)"', text):
            keys.add(m.group(1).strip())
    return keys


def upstream_cli_keys():
    text = read(os.path.join(UPSTREAM, "src", "helpers", "CommonCLI.cpp"))
    return {m.group(1).strip() for m in re.finditer(r'memcmp\(\s*config\s*,\s*"([^"]+)"', text)}


def check_cli():
    ours = our_cli_keys()
    theirs = upstream_cli_keys()
    if not ours or not theirs:
        print("\ncli keys      : skipped (could not parse one of the sides)")
        return
    clash = sorted(k for k in ours if k in theirs)
    print(f"\ncli keys      : {len(ours)} intercepted here, {len(theirs)} upstream")
    if clash:
        print("                COLLISION - our dispatcher answers first:")
        for k in clash:
            print(f"                  {k!r}")
        problems.append("CLI keys collide with upstream; decide which side should own them")
    else:
        print("                no collisions")


# ------------------------------------------------------- 4. entry point patch --
def check_main_patch():
    """The entry point is generated: upstream's main.cpp + patches/main.cpp.patch.

    A dry run here is the cheapest early warning that upstream moved a line the
    patch anchors on - the real build fails on it too, but after a minute of
    compiling everything else.
    """
    patch_path = os.path.join(ROOT, "patches", "main.cpp.patch")
    upstream_main = os.path.join(UPSTREAM, "examples", "simple_repeater", "main.cpp")

    if not os.path.isfile(patch_path) or not os.path.isfile(upstream_main):
        print("\nmain.cpp patch: skipped (missing file)")
        return

    import shutil
    import tempfile
    work = os.path.join(tempfile.gettempdir(), "meshng_maincheck")
    shutil.rmtree(work, ignore_errors=True)
    os.makedirs(os.path.join(work, "examples", "simple_repeater"))
    shutil.copy2(upstream_main, os.path.join(work, "examples", "simple_repeater", "main.cpp"))

    with open(patch_path, "rb") as fh:
        proc = subprocess.run(
            ["patch", "-p1", "-F0", "--binary", "--dry-run", "-s"],
            cwd=work, stdin=fh, capture_output=True, text=True,
        )

    if proc.returncode == 0:
        print("\nmain.cpp patch: applies cleanly to the pinned upstream")
    else:
        print("\nmain.cpp patch: DOES NOT APPLY")
        for line in (proc.stdout or proc.stderr or "").splitlines()[:12]:
            print(f"                {line}")
        problems.append("patches/main.cpp.patch no longer applies - update it for the "
                        "new upstream before building")


if __name__ == "__main__":
    if not os.path.isdir(UPSTREAM):
        sys.exit("upstream/ not found - run: git submodule update --init --recursive")
    check_baseline()
    check_flags()
    check_cli()
    check_main_patch()

    print()
    if problems:
        print(f"{len(problems)} item(s) to review:")
        for p in problems:
            print(f"  * {p}")
        sys.exit(1)
    print("OK - fork and upstream are in sync")
