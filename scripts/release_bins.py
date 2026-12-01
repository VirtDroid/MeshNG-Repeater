#!/usr/bin/env python3
"""Publish the built images: checksums into git, binaries into a GitHub release.

    python scripts/release_bins.py            # write firmware/SHA256SUMS
    python scripts/release_bins.py --upload   # ... and attach both images to a release
    python scripts/release_bins.py --copy     # ... and keep local copies in firmware/

Binaries do not belong in git: every blob stays in history forever, and a pair
of images is about 2.5 MB per build.  GitHub release assets live outside the
repository and are neither size- nor bandwidth-billed (docs: About releases,
"Storage and bandwidth quotas"), so the release is the home for the images and
the repository keeps only their checksums.

The upload needs a token.  It is taken, in order, from --token, $GITHUB_TOKEN,
then from the git credential helper for github.com - the same credential git
already pushes with.
"""
import argparse
import hashlib
import io
import json
import os
import re
import shutil
import subprocess
import sys
import urllib.error
import urllib.parse
import urllib.request

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
BUILD = os.path.join(ROOT, ".pio", "build", "heltec_v4_meshos_repeater")
INFO = os.path.join(ROOT, ".pio", "buildstamp.json")
OUT = os.path.join(ROOT, "firmware")

IMAGES = (
    ("firmware.bin", "app", "flash at 0x10000 - upgrade, keeps settings"),
    ("firmware-merged.bin", "merged", "flash at 0x0 - blank board, whole layout"),
)


# ---------------------------------------------------------------- helpers

def git(*args):
    return subprocess.run(["git", "-C", ROOT, *args], capture_output=True,
                          text=True, check=True).stdout.strip()


def sha256(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def origin_repo():
    """(owner, repo) from the origin URL."""
    url = git("remote", "get-url", "origin")
    m = re.search(r"github\.com[:/]([^/]+)/([^/]+?)(?:\.git)?$", url)
    if not m:
        sys.exit(f"release_bins: cannot read the repo from origin ({url})")
    return m.group(1), m.group(2)


def resolve_token(explicit):
    if explicit:
        return explicit
    if os.environ.get("GITHUB_TOKEN"):
        return os.environ["GITHUB_TOKEN"]
    p = subprocess.run(["git", "credential", "fill"],
                       input="protocol=https\nhost=github.com\n\n",
                       capture_output=True, text=True)
    for line in p.stdout.splitlines():
        if line.startswith("password="):
            return line[len("password="):]
    sys.exit("release_bins: no token - pass --token or set GITHUB_TOKEN")


def api(method, url, token, payload=None, raw=None, ctype="application/json"):
    data = None
    if payload is not None:
        data = json.dumps(payload).encode()
    elif raw is not None:
        data = raw
    req = urllib.request.Request(url, data=data, method=method)
    req.add_header("Authorization", f"Bearer {token}")
    req.add_header("Accept", "application/vnd.github+json")
    req.add_header("X-GitHub-Api-Version", "2022-11-28")
    req.add_header("User-Agent", "MeshNG-Repeater-release")
    req.add_header("Content-Type", ctype)
    if data is not None:
        req.add_header("Content-Length", str(len(data)))
    try:
        with urllib.request.urlopen(req, timeout=300) as r:
            body = r.read()
            return r.status, (json.loads(body) if body else None)
    except urllib.error.HTTPError as e:
        body = e.read()
        try:
            return e.code, json.loads(body)
        except Exception:
            return e.code, {"message": body.decode("utf-8", "replace")[:300]}


# ---------------------------------------------------------------- steps

def load_info():
    if not os.path.isfile(INFO):
        sys.exit("release_bins: no .pio/buildstamp.json - run a build first")
    return json.load(io.open(INFO, encoding="utf-8"))


def collect(info):
    """[(src_path, asset_name, note, sha256, size)] for the images that exist."""
    out = []
    for src_name, suffix, note in IMAGES:
        src = os.path.join(BUILD, src_name)
        if not os.path.isfile(src):
            print(f"  {src_name} missing - skipped")
            continue
        name = f"MeshNG-Repeater-HeltecV4-{info['version_full']}-{suffix}.bin"
        out.append((src, name, note, sha256(src), os.path.getsize(src)))
    if not out:
        sys.exit("release_bins: nothing built")
    return out


def write_sums(info, assets, release_url=None):
    """Checksums in the repository.  The comment header keeps the file readable;
    sha256sum -c skips '#' lines."""
    os.makedirs(OUT, exist_ok=True)
    lines = [
        f"# MeshNG Repeater {info['version_full']}  build #{info['build_num']}  {info['build_stamp']}",
        f"# upstream MeshCore {info['upstream_base']}-{info['upstream_sha']}",
    ]
    if release_url:
        lines.append(f"# {release_url}")
    lines.append("# verify a download: sha256sum -c SHA256SUMS")
    for _, name, _, digest, _ in assets:
        lines.append(f"{digest}  {name}")
    path = os.path.join(OUT, "SHA256SUMS")
    with io.open(path, "w", encoding="utf-8", newline="\n") as f:
        f.write("\n".join(lines) + "\n")
    return path


def release_body(info, assets, owner, repo, tag):
    rows = "\n".join(
        f"| [`{name}`](https://github.com/{owner}/{repo}/releases/download/{tag}/{name}) "
        f"| {size/1048576:.2f} MB | {note} |"
        for _, name, note, _, size in assets)
    return f"""MeshNG Repeater **{info['version_full']}** - build #{info['build_num']}, {info['build_stamp']}.

A layer on top of MeshCore `{info['upstream_base']}` (`{info['upstream_sha']}`), not a fork of it.

| Image | Size | Use |
| --- | --- | --- |
{rows}

```bash
esptool --baud 921600 --port COM11 write_flash 0x10000 {assets[0][1]}
```

`-app` keeps settings, identity and WiFi. `-merged` writes bootloader, partition
table and application, for a blank or wiped board; settings stored in the SPIFFS
partition survive it.

Checksums: [`firmware/SHA256SUMS`](https://github.com/{owner}/{repo}/blob/main/firmware/SHA256SUMS).
The node reports this build as `ver` -> `{info['version_full']} (Build: {info['build_stamp']})`.
"""


def do_upload(info, assets, token):
    owner, repo = origin_repo()
    tag = info["version_full"]
    base = f"https://api.github.com/repos/{owner}/{repo}"

    status, rel = api("GET", f"{base}/releases/tags/{tag}", token)
    if status == 404:
        status, rel = api("POST", f"{base}/releases", token, payload={
            "tag_name": tag,
            "name": f"MeshNG Repeater {info['version_full']}",
            "body": release_body(info, assets, owner, repo, tag),
            "draft": False,
            "prerelease": False,
        })
        if status not in (200, 201):
            sys.exit(f"release_bins: create release failed ({status}): {rel}")
        print(f"release created: {rel['html_url']}")
    elif status == 200:
        print(f"release exists: {rel['html_url']}")
    else:
        sys.exit(f"release_bins: release lookup failed ({status}): {rel}")

    existing = {a["name"]: a["id"] for a in rel.get("assets", [])}
    for src, name, _note, _digest, size in assets:
        if name in existing:
            api("DELETE", f"{base}/releases/assets/{existing[name]}", token)
            print(f"  replacing {name}")
        with open(src, "rb") as f:
            data = f.read()
        status, asset = api(
            "POST",
            "https://uploads.github.com/repos/"
            f"{owner}/{repo}/releases/{rel['id']}/assets?name={urllib.parse.quote(name)}",
            token, raw=data, ctype="application/octet-stream")
        if status not in (200, 201):
            sys.exit(f"release_bins: upload {name} failed ({status}): {asset}")
        print(f"  uploaded {name} ({size/1048576:.2f} MB)")
        print(f"      {asset['browser_download_url']}")
    return rel["html_url"]


def main():
    ap = argparse.ArgumentParser(description="publish built images",
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--upload", action="store_true",
                    help="create or refresh the GitHub release and attach the images")
    ap.add_argument("--copy", action="store_true",
                    help="also keep local copies in firmware/ (git-ignored)")
    ap.add_argument("--token", help="GitHub token; defaults to $GITHUB_TOKEN or the credential helper")
    args = ap.parse_args()

    info = load_info()
    assets = collect(info)

    release_url = do_upload(info, assets, resolve_token(args.token)) if args.upload else None
    sums = write_sums(info, assets, release_url)

    if args.copy:
        os.makedirs(OUT, exist_ok=True)
        for src, name, _, _, _ in assets:
            shutil.copy2(src, os.path.join(OUT, name))

    print(f"\n{info['version_full']}  build #{info['build_num']}  {info['build_stamp']}")
    for _, name, note, digest, size in assets:
        print(f"  {name}")
        print(f"      {size/1048576:.2f} MB  sha256 {digest[:16]}...  {note}")
    print(f"\nsums: {os.path.relpath(sums, ROOT)}")
    if not args.upload:
        print("binaries stay out of git - run with --upload to publish them as release assets")


if __name__ == "__main__":
    main()
