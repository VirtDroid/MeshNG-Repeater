# AGENTS.md — how this repository is meant to be worked on

## Purpose

MeshNG-Repeater is a **layer on top of upstream MeshCore**, not a fork of it.

```
upstream/            git submodule, pinned to a MeshCore release tag, never edited
src/                 everything this project adds
platformio.ini       build description for this project only
```

Upstream's repeater is *inherited*, not copied:

```cpp
#include "../upstream/examples/simple_repeater/MyMesh.h"
class MeshOSMesh : public MyMesh { ... };
```

Three virtual methods are overridden (`allowPacketForward`, `onControlDataRecv`,
`onTraceRecv`). Everything else — forwarding policy, adverts, ACL, regions,
telemetry, the neighbour table, the CLI — is upstream's.

## Principles

- **Never edit anything under `upstream/`.** If a change seems to need it, find
  the access path instead: a subclass, a protected member, another public
  method, or an extern declaration of a global upstream already defines.
  The submodule must stay byte-identical to its tag; `git -C upstream status`
  has to stay empty.
- **Additive over modifying.** New behaviour goes in `src/meshos/`, wired in
  through overrides and hooks, not by rewriting upstream files.
- **Inherit, don't copy.** `mycpp`/`main.cpp` are the only files that mirror
  upstream code, because the entry point cannot be overridden. Keep them small
  and treat them as a port target (see the sync checklist).
- **No unrelated refactors** while bumping upstream — a bump commit contains
  the bump and nothing else.

## Upstream sync workflow

Never merge upstream into `main` directly, and never track a moving branch.
Reproducibility matters more than freshness: a firmware must rebuild identically
a year later.

1. Pick a release tag of `meshcore-dev/MeshCore` (e.g. `repeater-v1.18.0`).
2. Check out that tag inside the submodule and record it:

   ```bash
   git -C upstream fetch --tags
   git -C upstream checkout repeater-vX.Y.Z
   git -C upstream rev-parse HEAD > upstream-baseline.txt
   git add upstream upstream-baseline.txt .gitmodules
   ```

3. Review what changed in the files this project depends on:

   ```bash
   python tools/check_upstream.py        # flags, CLI collisions, changed files
   git -C upstream diff <old-baseline> repeater-vX.Y.Z -- \
       examples/simple_repeater/ src/Dispatcher.h src/Mesh.h src/Packet.h \
       src/helpers/CommonCLI.h src/helpers/CommonCLICallbacks* \
       src/helpers/ClientACL.h src/helpers/radiolib/
   ```

4. **Port the checklist below by hand.** The compiler catches most of it; the
   rest only shows up on a device.
5. Build, flash, run `tools/parity_test.py`, look at the web page and the OLED.
6. Commit as a single `chore(upstream): bump to repeater-vX.Y.Z` with the
   verification results in the body.

### Porting checklist

| What | Why it can silently break |
| --- | --- |
| `src/main.cpp` | Mirrors upstream's `setup()`/`loop()`. Upstream 1.18.0 added `board.loop()` (watchdog + housekeeping) and two serial-buffer fixes; a wholesale copy misses them. Diff it every bump. |
| `setup()` order | Board, radio, RNG seed, filesystem mount, identity, sensors must stay in upstream's order. |
| `CommonCLICallbacks` | If upstream adds a pure virtual, `MeshOSMesh` stops compiling — that one is loud. |
| Override signatures | `allowPacketForward`, `onControlDataRecv`, `onTraceRecv` are stable so far; verify each bump. |
| CLI keys | Our dispatcher answers before upstream's. A new upstream key that we already claim changes behaviour silently. `check_upstream.py` reports collisions. |
| Build flags | Board defines and pin map are copied from `upstream/variants/heltec_v4/platformio.ini`, because our PlatformIO project root is not upstream's root and `extends` cannot reach across. `check_upstream.py` diffs them. |
| `formatStatsReply` and friends | Not overridden, but the web panel reads their fields. |

## Versioning

Two versions, always both visible:

```
MESHNG_VERSION        1.1.0        our release           (version.txt)
MESHNG_UPSTREAM_BASE  1.18.0       upstream tag          (read from the submodule)
MESHNG_UPSTREAM_SHA   81dbae5      that tag's commit     (read from the submodule)

reported:  v1.18.0-meshng-1.1.0-81dbae5
```

`scripts/buildstamp.py` derives the upstream half from git at build time, so a
firmware can never claim a base it was not built from. The official
configurator at config.meshcore.io parses the first `\d+.\d+.\d+`, which is why
the upstream part comes first.

Bump `version.txt` when the fork's own behaviour changes, not on every upstream
bump.

## Build

```bash
export PLATFORMIO_CORE_DIR=C:/Users/andrey/.platformio
python -m platformio run -e heltec_v4_meshos_repeater      # build
esptool.cmd --port COM11 write_flash 0x10000 .pio/build/heltec_v4_meshos_repeater/firmware.bin
```

Merged image for a blank device (erases nothing, but writes the whole layout):

```bash
python -m platformio run -e heltec_v4_meshos_repeater     # also produces firmware-merged.bin
esptool.cmd --port COM11 write_flash 0x0 .pio/build/heltec_v4_meshos_repeater/firmware-merged.bin
```

`upstream/` is copied into `vendored/meshcore/` by `scripts/vendor_meshcore.py`
before compile. The copy exists because upstream's `library.json` points at an
SCons `extraScript` that would run inside this project; the hook drops that and
the dependency list. Nothing in the copy is edited.

## Firmware images

Images are published as GitHub release assets, tagged with the version the node
reports; the repository keeps only their checksums.

```bash
python scripts/release_bins.py --upload    # build must have run first
```

The script creates or refreshes the release for `.pio/buildstamp.json`'s
version, attaches both images, and rewrites `firmware/SHA256SUMS`. Commit that
file — it is the only tracked thing that changes.

Why not keep the binaries here: git keeps every blob in history forever, so a
pair costs about 2.5 MB permanently per build. Release assets live outside the
repository and are neither size- nor bandwidth-billed (docs: About releases,
"Storage and bandwidth quotas"). The upload takes its token from `--token`,
`$GITHUB_TOKEN`, or the git credential helper.

Never commit `firmware/*.bin` — it is in `.gitignore` for that reason.

## Verification

| Tool | What it proves |
| --- | --- |
| `tools/parity_test.py --host <ip>` | 76 checks against the live device: identity, status JSON, graph, finder, prefs, regions, CLI |
| `tools/check_upstream.py` | fork and upstream are in sync |
| `tools/mqtt_probe.py` | broker reachability and the real CONNACK code |
| `python scripts/release_bins.py --upload` | the release assets match the build (compare `SHA256SUMS`) |
| `tools/extract_page.py` | regenerates `src/meshos/web_page.h` from the shipped HTML — **it overwrites the file**, edit the source, not the header |

A build that compiles is not a working firmware. Every UI change gets looked at
in a browser; every radio or timing change gets a device run.

## Layout

```
src/MyMesh.h/.cpp          MeshOSMesh : public MyMesh — the layer's spine
src/main.cpp               entry point (mirrors upstream, see checklist)
src/meshos/                subsystems: web, api, observer, filter, finder, graph,
                           packet log, block lists, CLI, OLED, NetNG
src/meshos/filter/         packet filter (own small module)
src/meshcore_adapter/      thin glue where the layer meets MeshCore types
scripts/                   build stamp, vendor step, merge-bin
tools/                     dev tools, not part of the firmware
upstream/                  submodule — never edited
vendored/meshcore/         generated copy of upstream at build time (git-ignored)
```
