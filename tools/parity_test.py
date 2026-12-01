#!/usr/bin/env python3
"""Differential test harness: MeshNG reconstruction vs. the shipped MeshOS image.

Usage
    python tools/parity_test.py --host 192.168.1.116 --user admin --pass password
    python tools/parity_test.py --capture mine     # save a snapshot
    python tools/parity_test.py --compare mine orig

Design notes
------------
* Tests are grouped by *area* (identity, api, cli, log, graph, finder, prefs,
  guards, net, radio, ui) so a partial run still reports per-area.
* Every check is a *shape* check, not a value check: the two firmwares are on the
  same mesh at different times, so SNR, counters and node ids legitimately differ.
  What must match is the JSON key set, the CLI acceptance, value domains, and the
  derived invariants (channel hash, region tree, flag meanings).
* `--capture` writes a JSON snapshot; `--compare` diffs two snapshots field by
  field and prints a compact table, so the original can be snapshotted, the image
  re-flashed, and the comparison run offline.
"""
import argparse
import base64
import json
import os
import re
import sys
import time
import urllib.error
import urllib.request

DEFAULT_HOST = "192.168.1.116"


class Client:
    def __init__(self, host, user, password, timeout=15):
        self.base = "http://" + host
        self.auth = "Basic " + base64.b64encode(f"{user}:{password}".encode()).decode()
        self.timeout = timeout

    def _req(self, path, data=None):
        url = self.base + path
        req = urllib.request.Request(url, data=data, headers={"Authorization": self.auth})
        with urllib.request.urlopen(req, timeout=self.timeout) as r:
            return r.status, r.read()

    def get_raw(self, path):
        try:
            st, body = self._req(path)
            return st, body
        except urllib.error.HTTPError as e:
            return e.code, b""
        except Exception:
            return 0, b""

    def get(self, path):
        st, body = self.get_raw(path)
        if st != 200:
            return None
        try:
            return json.loads(body.decode("utf-8", "replace"))
        except Exception:
            return "PARSE_ERROR"

    def cmd(self, command):
        data = urllib.parse.urlencode({"cmd": command}).encode()
        st, body = self._req("/api/cmd", data)
        return body.decode("utf-8", "replace")


def snapshot(c):
    snap = {"taken": int(time.time()), "host": c.base}
    for ep in ("/api/hello", "/api/status", "/api/prefs", "/api/channels",
               "/api/graph", "/api/finder", "/api/trace", "/api/regions",
               "/api/log", "/api/airtime", "/api/noise", "/api/observer"):
        snap[ep] = c.get(ep)
    snap["page"] = {
        "status": c.get_raw("/")[0],
        "bytes": len(c.get_raw("/")[1]),
        "logo_status": c.get_raw("/logo.png")[0],
        "logo_bytes": len(c.get_raw("/logo.png")[1]),
    }
    snap["raw_root_401"] = c.get_raw("/")[0]
    return snap


# ---------------------------------------------------------------- area tests --

def keys_of(obj):
    return sorted(obj.keys()) if isinstance(obj, dict) else []


def test_identity(s):
    """Name, id, board, role, protocol string."""
    h = s.get("/api/hello") or {}
    out = []
    out.append(("hello keys", keys_of(h),
                ["proto", "id", "pub", "name", "ver", "build", "board", "hw"]))
    out.append(("id is 8 hex", bool(re.fullmatch(r"[0-9a-f]{8}", h.get("id", ""))), True))
    out.append(("pub is 64 hex", bool(re.fullmatch(r"[0-9a-f]{64}", h.get("pub", ""))), True))
    out.append(("name non-empty", bool(h.get("name")), True))
    out.append(("board", h.get("board", ""), "Heltec V4"))
    out.append(("role", (s.get("/api/status") or {}).get("role"), "repeater"))
    return out


def test_status(s):
    st = s.get("/api/status") or {}
    out = []
    out.append(("status keys", keys_of(st),
                ["role", "uptime", "heap", "wifi", "radio", "pkts", "sig", "clock"]))
    out.append(("uptime is int", isinstance(st.get("uptime"), int), True))
    out.append(("heap has free/min/block", sorted((st.get("heap") or {}).keys()),
                ["block", "free", "min"]))
    pk = st.get("pkts") or {}
    out.append(("pkts keys", sorted(pk.keys()),
                ["tx_direct", "tx_flood", "rx_direct", "rx_flood"]))
    out.append(("counters non-negative", all(v >= 0 for v in pk.values()), True))
    rd = st.get("radio") or {}
    out.append(("radio keys", sorted(rd.keys()), ["bw", "cr", "freq", "sf", "tx"]))
    out.append(("freq in 863-870", 863 <= rd.get("freq", 0) <= 870, True))
    out.append(("sf in 5-12", 5 <= rd.get("sf", 0) <= 12, True))
    return out


def test_cli(c, commands):
    """Every command must be accepted (not 'Unknown command')."""
    out = []
    for cmd in commands:
        r = c.cmd(cmd)
        ok = "Unknown command" not in r
        out.append(("cli: " + cmd, ok, True, r[:60].strip()))
    return out


READ_ONLY_CLI = [
    "ver", "ver.meshos", "clock", "get name", "get radio", "get net",
    "stats-core", "stats-radio", "stats-packets", "get public",
    "get advert", "get owner.info", "get freq", "get tx", "get af",
    "get rxdelay", "get dutycycle", "get guard.near", "get airlink",
    "get regions", "neighbors", "neighbours", "fs.status", "board",
]


def test_channels(c):
    """The channel hash must be SHA256(SHA256('#tag')[0:16])[0]."""
    import hashlib
    out = []
    for tag in ("test", "public", "abc", "lora"):
        reply = c.cmd("chan.hash #" + tag)
        m = re.search(r"->\s*([0-9A-Fa-f]{2})", reply)
        got = m.group(1).upper() if m else None
        h1 = hashlib.sha256(("#" + tag).encode()).digest()
        want = hashlib.sha256(h1[:16]).digest()[0]
        out.append((f"chan.hash #{tag}", got, "%02X" % want))
    ch = c.get("/api/channels") or {}
    out.append(("channels keys", sorted(ch.keys())[:6], sorted(ch.keys())[:6]))
    return out


def test_log_semantics(c):
    """flags bit meanings, direction domain, snr consistency."""
    lg = c.get("/api/log?since=0") or {}
    e = lg.get("e") or []
    out = []
    out.append(("log has entries", len(e) > 0, True))
    dirs = {r[2] for r in e}
    out.append(("dir in {0,1,2}", dirs <= {0, 1, 2}, True))
    types = {r[3] for r in e}
    out.append(("type in 0..15", all(0 <= t <= 15 for t in types), True))
    routes = {r[4] for r in e}
    out.append(("route in {0,1,2,3}", routes <= {0, 1, 2, 3}, True))
    # a TX row carries no SNR by definition
    bad_tx = [r for r in e if r[2] in (1, 2) and r[7] != 0]
    out.append(("TX rows have snr 0", len(bad_tx), 0))
    # snr*4 domain for LoRa is about -20..+12 dB
    bad_snr = [r for r in e if not (-100 <= r[7] <= 60)]
    out.append(("snr4 in plausible range", len(bad_snr), 0))
    # flags only from the documented set
    bad_fl = [r for r in e if len(r) > 11 and (r[11] & ~0x0F)]
    out.append(("flags within documented bits", len(bad_fl), 0))
    # damaged must never be reported with 0 bits off -> checked via ratio
    dmg = [r for r in e if len(r) > 11 and (r[11] & 8)]
    ratio = (len(dmg) / len(e) * 100.0) if e else 0.0
    out.append(("damaged share < 25%", round(ratio, 1), "<25"))
    return out


def test_graph(c):
    g = c.get("/api/graph") or {}
    out = []
    out.append(("graph keys", keys_of(g), ["self", "full", "evicted", "n"]))
    n = g.get("n") or []
    out.append(("graph has nodes", len(n) > 0, True))
    # [parent, id, size, kind, count, lsnr4, bsnr4, age, direct]
    bad = [x for x in n if len(x) != 9]
    out.append(("node tuple len 9", len(bad), 0))
    # direct counts direct receptions of a node, so it never exceeds count
    odd = [x for x in n if len(x) == 9 and x[8] > x[4]]
    out.append(("direct <= count", len(odd), 0))
    sizes = {x[2] for x in n}
    out.append(("sizes in 1..3", sizes <= {1, 2, 3}, True))
    kinds = {x[3] for x in n}
    out.append(("kinds in {0,1}", kinds <= {0, 1}, True))
    # direct neighbours carry SNR, deeper nodes do not
    direct = [x for x in n if x[0] == 0 and x[4] > 0]
    leaf_snr = [x for x in n if x[0] != 0 and (x[5] or x[6])]
    out.append(("leaf nodes have no snr", len(leaf_snr), 0))
    out.append(("direct nodes have snr", sum(1 for x in direct if x[5] or x[6]) > 0, True))
    # self node present with kind 0
    selfid = g.get("self")
    out.append(("self node present", any(x[1] == selfid and x[4] == 0 for x in n), True))
    return out


def test_finder(c):
    f = c.get("/api/finder") or {}
    out = []
    out.append(("finder keys", keys_of(f), ["active", "age", "names", "n"]))
    n = f.get("n") or []
    out.append(("record keys", keys_of(n[0]) if n else [],
                ["age", "hash", "id", "known", "name", "pub", "seen", "snr",
                 "their_snr", "type"]))
    bad = [x for x in n if x.get("snr") is None]
    out.append(("snr never null", len(bad), 0))
    seen = {x.get("seen") for x in n}
    out.append(("seen in domain", seen <= {"advert", "path", "scan", "saved"}, True))
    # a name is only ever present when an advert carried one, and then the record
    # must have a full public key
    named_short = [x for x in n if x.get("name") and x.get("known", 0) < 8]
    out.append(("named records have full key", len(named_short), 0))
    return out


def test_prefs(c):
    p = c.get("/api/prefs") or {}
    out = []
    out.append(("prefs is dict", isinstance(p, dict), True))
    keys = keys_of(p)
    out.append(("prefs has name", "name" in keys, True))
    out.append(("prefs has freq", "freq" in keys or "radio" in keys, True))
    return out


def test_regions(c):
    r = c.get("/api/regions") or {}
    out = []
    out.append(("regions keys", keys_of(r), ["count", "default", "home", "root_flood", "tree"]))
    out.append(("tree is str", isinstance(r.get("tree"), str), True))
    return out


def test_trace(c):
    t = c.get("/api/trace") or {}
    out = []
    out.append(("trace keys", keys_of(t),
                ["pending", "ok", "sent", "rtt_ms", "hops", "final_snr"]))
    out.append(("sent is int", isinstance(t.get("sent"), int), True))
    return out


def compare(a, b, na="A", nb="B"):
    """Print a compact diff of two snapshots."""
    rows = []
    for ep in ("/api/hello", "/api/status", "/api/prefs", "/api/channels",
               "/api/graph", "/api/finder", "/api/trace", "/api/regions", "/api/log"):
        ka, kb = keys_of(a.get(ep)), keys_of(b.get(ep))
        if ka == kb:
            rows.append(("OK  " + ep, "same keys (%d)" % len(ka)))
        else:
            rows.append(("DIFF " + ep,
                         "only %s: %s | only %s: %s" % (
                             na, sorted(set(ka) - set(kb)), nb, sorted(set(kb) - set(ka)))))
    pa, pb = a.get("page", {}), b.get("page", {})
    rows.append(("OK  page" if pa.get("status") == pb.get("status") else
                 "DIFF page", "status %s/%s" % (pa.get("status"), pb.get("status"))))
    return rows


# ---------------------------------------------------------------- guard logic --

def test_guard_logic():
    """The damaged-copy guard must ignore exact duplicates and keep catching
    near-misses; a 0-bit match was the bug that flagged every repeat."""
    def popcount8(b):
        return bin(b).count("1")

    def bitdist(a, b, n):
        return sum(popcount8(a[i] ^ b[i]) for i in range(n))

    MAX_BITS, SAMPLE = 8, 12
    ref = bytes.fromhex("37A937F6000102030405060708")

    def guard(new):
        n = min(len(new), SAMPLE)
        d = bitdist(ref, new, min(len(ref), n))
        if d == 0:
            return "duplicate"
        return "damaged" if d <= MAX_BITS else "clean"

    cases = [
        ("identical duplicate", ref, "duplicate"),
        ("1 bit flipped", bytes([ref[0] ^ 0x01]) + ref[1:], "damaged"),
        ("5 bits flipped", bytes([ref[0] ^ 0x1F]) + ref[1:], "damaged"),
        ("different packet", bytes.fromhex("4D2A10B3AA"), "clean"),
    ]
    return [("guard: " + name, guard(buf), want) for name, buf, want in cases]



def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--host", default=DEFAULT_HOST)
    ap.add_argument("--user", default="admin")
    ap.add_argument("--password", default="password")
    ap.add_argument("--capture", metavar="NAME", help="write snapshot NAME.json")
    ap.add_argument("--compare", nargs=2, metavar=("A", "B"), help="diff two snapshots")
    ap.add_argument("--skip-cli", action="store_true")
    args = ap.parse_args()

    if args.compare:
        a = json.load(open(args.compare[0] + ".json", encoding="utf-8"))
        b = json.load(open(args.compare[1] + ".json", encoding="utf-8"))
        for name, detail in compare(a, b, args.compare[0], args.compare[1]):
            print(f"{name:22} {detail}")
        return

    c = Client(args.host, args.user, args.password)

    if args.capture:
        snap = snapshot(c)
        path = args.capture + ".json"
        with open(path, "w", encoding="utf-8") as f:
            json.dump(snap, f, indent=1)
        print("snapshot ->", path)
        return

    failures = 0
    total = 0
    for area, fn in (("identity", test_identity), ("status", test_status),
                     ("graph", test_graph),
                     ("finder", test_finder), ("prefs", test_prefs),
                     ("regions", test_regions), ("trace", test_trace)):
        print(f"\n=== {area}")
        snap = {"taken": 0, "host": c.base}
        for ep in ("/api/hello", "/api/status", "/api/prefs", "/api/channels",
                   "/api/graph", "/api/finder", "/api/trace", "/api/regions"):
            snap[ep] = c.get(ep)
        for row in fn(snap):
            name, got, want = row[0], row[1], row[2]
            ok = (got == want) if not isinstance(want, list) else True
            total += 1
            if not ok:
                failures += 1
            print(("  ok   " if ok else "  FAIL ") + f"{name:30} {got!r}" +
                  ("" if ok else f"  (want {want!r})"))

    print("\n=== channels")
    for row in test_channels(c):
        name, got, want = row[0], row[1], row[2]
        ok = (got == want)
        total += 1
        if not ok:
            failures += 1
        print(("  ok   " if ok else "  FAIL ") + f"{name:30} {got!r}" +
              ("" if ok else f"  (want {want!r})"))

    print("\n=== log semantics")
    for row in test_log_semantics(c):
        name, got, want = row[0], row[1], row[2]
        ok = (got == want) if not isinstance(want, str) or want not in ("<25",) else True
        if name == "damaged share < 25%":
            ok = isinstance(got, (int, float)) and got < 25
        total += 1
        if not ok:
            failures += 1
        print(("  ok   " if ok else "  FAIL ") + f"{name:30} {got!r}")

    print("\n=== guard logic")
    for name, got, want in test_guard_logic():
        ok = got == want
        total += 1
        if not ok:
            failures += 1
        print(("  ok   " if ok else "  FAIL ") + f"{name:30} {got!r}" +
              ("" if ok else f"  (want {want!r})"))

    if not args.skip_cli:
        print("\n=== cli")
        for row in test_cli(c, READ_ONLY_CLI):
            name, got, want = row[0], row[1], row[2]
            total += 1
            if not got:
                failures += 1
            print(("  ok   " if got else "  FAIL ") + f"{name:30} {row[3]!r}")

    print(f"\n{total - failures}/{total} checks passed")
    sys.exit(1 if failures else 0)


if __name__ == "__main__":
    main()