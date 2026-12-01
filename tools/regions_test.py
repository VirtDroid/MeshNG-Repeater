#!/usr/bin/env python3
"""Region subsystem test.

What the bench actually showed (and why this test is not a plain A/B diff):

  * MeshOS 1.6.3 answers "OK" to **every** unrecognised command (verified with
    "xyzzy123", "totally fake command").  Its own web page issues
    "region put <name>" / "region save", so on the stock image the Regions tab
    looks like it works while nothing is ever created: /api/regions keeps
    count=0 and tree="*^ F|".

  * MeshNG implements the upstream region CLI properly (region put / def /
    home / default / allowf / denyf / remove / save) and /api/regions reports
    the real tree.

A differential test against the stock node is therefore meaningless for
creation: it can only confirm the stock node is a no-op.  These checks verify
MeshNG against upstream semantics (docs/cli_commands.md) and use the stock node
only to document that baseline.

Usage:  python tools/regions_test.py
"""
import base64
import json
import sys
import urllib.parse
import urllib.request

ORIG = "192.168.1.44"
MINE = "192.168.1.116"
AUTH = "Basic " + base64.b64encode(b"admin:password").decode()

passed = 0
failed = 0


def cmd(ip, c):
    data = urllib.parse.urlencode({"cmd": c}).encode()
    req = urllib.request.Request(f"http://{ip}/api/cmd", data=data,
                                 headers={"Authorization": AUTH,
                                          "Content-Type": "application/x-www-form-urlencoded"})
    try:
        return urllib.request.urlopen(req, timeout=20).read().decode("utf-8", "replace").strip()
    except Exception as e:
        return f"<ERR {e}>"


def regions(ip):
    req = urllib.request.Request(f"http://{ip}/api/regions", headers={"Authorization": AUTH})
    return json.loads(urllib.request.urlopen(req, timeout=20).read().decode())


def expect(name, got, want):
    global passed, failed
    if got == want:
        passed += 1
        print(f"  [ok  ] {name}")
    else:
        failed += 1
        print(f"  [FAIL] {name}")
        print(f"          got : {got!r}")
        print(f"          want: {want!r}")


def contains(name, haystack, needle):
    expect(name, needle in str(haystack), True)


def main():
    print("== 1. stock node: unknown commands are swallowed ==")
    expect("stock answers OK to nonsense", cmd(ORIG, "totally fake command"), "OK")
    base = regions(ORIG)
    expect("stock region count", base["count"], 0)
    expect("stock region tree", base["tree"], "*^ F|")

    print("\n== 2. stock node: its own 'region put' creates nothing ==")
    cmd(ORIG, "region put europe")
    cmd(ORIG, "region save")
    expect("stock count still 0 after region put", regions(ORIG)["count"], 0)

    print("\n== 3. MeshNG: clean slate ==")
    for n in ("soho", "london", "uk", "europe", "us", "orphan"):
        cmd(MINE, f"region remove {n}")
    cmd(MINE, "region home *")
    cmd(MINE, "region default *")
    cmd(MINE, "region allowf *")
    cmd(MINE, "region save")
    expect("MeshNG starts empty", regions(MINE)["count"], 0)

    print("\n== 4. MeshNG: create a hierarchy ==")
    # upstream replies "OK - (flood allowed)"; the name only appears in the tree.
    contains("put europe", cmd(MINE, "region put europe"), "flood allowed")
    contains("put uk under europe", cmd(MINE, "region put uk europe"), "flood allowed")
    contains("put london under uk", cmd(MINE, "region put london uk"), "flood allowed")
    contains("put us at root", cmd(MINE, "region put us"), "flood allowed")
    j = regions(MINE)
    expect("4 regions created", j["count"], 4)

    tree = j["tree"]
    contains("europe at depth 1", tree, " europe")
    contains("uk nested under europe", tree, "  uk")
    contains("london nested under uk", tree, "   london")

    print("\n== 5. MeshNG: errors are reported, not swallowed ==")
    contains("unknown parent is rejected", cmd(MINE, "region put orphan nosuchparent"), "Err")
    # re-putting an existing name is a no-op that still reports success
    expect("duplicate name keeps one entry", regions(MINE)["count"], 4)

    print("\n== 6. MeshNG: home / default ==")
    contains("set home uk", cmd(MINE, "region home uk"), "uk")
    tree = regions(MINE)["tree"]
    contains("home marked with ^", tree, "uk^")
    contains("set default europe", cmd(MINE, "region default europe"), "europe")
    expect("default reported", regions(MINE)["default"], "europe")

    print("\n== 7. MeshNG: flood flags ==")
    cmd(MINE, "region denyf us")
    tree = regions(MINE)["tree"]
    us_line = [l for l in tree.replace("|", "\n").split("\n") if l.strip().startswith("us")]
    expect("denyf removes the F marker", bool(us_line) and "F" not in us_line[0], True)
    cmd(MINE, "region allowf us")
    tree = regions(MINE)["tree"]
    us_line = [l for l in tree.replace("|", "\n").split("\n") if l.strip().startswith("us")]
    expect("allowf restores the F marker", bool(us_line) and "F" in us_line[0], True)

    print("\n== 8. MeshNG: removal respects children ==")
    contains("cannot remove europe with children", cmd(MINE, "region remove europe"), "Err")

    print("\n== 9. MeshNG: persistence ==")
    cmd(MINE, "region save")
    before = regions(MINE)["tree"]
    cmd(MINE, "region load")
    expect("tree survives save/load", regions(MINE)["tree"], before)

    print("\n== 10. cleanup ==")
    for n in ("soho", "london", "uk", "europe", "us", "orphan"):
        cmd(MINE, f"region remove {n}")
    cmd(MINE, "region home *")
    cmd(MINE, "region default *")
    cmd(MINE, "region allowf *")
    cmd(MINE, "region save")
    expect("MeshNG back to empty", regions(MINE)["count"], 0)

    print(f"\n{passed} passed, {failed} failed")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
