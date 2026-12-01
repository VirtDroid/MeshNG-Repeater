#!/usr/bin/env python3
"""Sample both repeaters side by side for N minutes and dump a comparison.

Collects every value both firmwares expose over HTTP at the same moment, so
differences cannot be blamed on traffic drift.  Each sample is appended to a
JSON-lines file; a summary is printed at the end.

Usage:  python tools/compare_live.py --minutes 20 --out work/compare.jsonl
"""
import argparse
import base64
import json
import os
import sys
import time
import urllib.error
import urllib.request

ENDPOINTS = ("/api/hello", "/api/status", "/api/channels", "/api/graph",
             "/api/finder", "/api/trace", "/api/regions", "/api/prefs",
             "/api/log?since=0")

CLI = ("ver.meshos", "get net", "get radio", "stats-core", "stats-radio",
       "stats-packets", "get guard.near", "get airlink", "clock", "board",
       "fs.status", "get freq", "get tx", "get af", "get rxdelay",
       "get dutycycle", "neighbors")


class Dev:
    def __init__(self, tag, host, user="admin", password="password", timeout=12):
        self.tag = tag
        self.base = "http://" + host
        self.auth = "Basic " + base64.b64encode(f"{user}:{password}".encode()).decode()
        self.timeout = timeout

    def _get(self, path):
        try:
            req = urllib.request.Request(self.base + path,
                                         headers={"Authorization": self.auth})
            with urllib.request.urlopen(req, timeout=self.timeout) as r:
                return r.read()
        except Exception:
            return None

    def json(self, path):
        b = self._get(path)
        if not b:
            return None
        try:
            return json.loads(b.decode("utf-8", "replace"))
        except Exception:
            return "PARSE_ERROR"

    def cmd(self, c):
        try:
            data = urllib.parse.urlencode({"cmd": c}).encode()
            req = urllib.request.Request(self.base + "/api/cmd", data=data,
                                         headers={"Authorization": self.auth})
            with urllib.request.urlopen(req, timeout=self.timeout) as r:
                return r.read().decode("utf-8", "replace")
        except Exception:
            return ""


def sample(dev):
    rec = {"t": int(time.time()), "tag": dev.tag}
    for ep in ENDPOINTS:
        rec[ep] = dev.json(ep)
    rec["cli"] = {c: dev.cmd(c) for c in CLI}
    return rec


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--minutes", type=float, default=20)
    ap.add_argument("--interval", type=float, default=60)
    ap.add_argument("--a", default="192.168.1.116", help="MeshNG host")
    ap.add_argument("--b", default="192.168.1.44", help="MeshOS host")
    ap.add_argument("--out", default="work/compare.jsonl")
    args = ap.parse_args()

    os.makedirs(os.path.dirname(args.out) or ".", exist_ok=True)
    A = Dev("MeshNG", args.a)
    B = Dev("MeshOS", args.b)

    end = time.time() + args.minutes * 60
    n = 0
    with open(args.out, "w", encoding="utf-8") as f:
        while time.time() < end:
            t0 = time.time()
            ra, rb = sample(A), sample(B)
            n += 1
            row = {"i": n, "wall": time.strftime("%H:%M:%S"), "a": ra, "b": rb}
            f.write(json.dumps(row) + "\n")
            f.flush()
            el = time.time() - t0
            print(f"[{row['wall']}] sample {n}: "
                  f"A rx={((ra.get('/api/status') or {}).get('pkts') or {}).get('rx_flood')} "
                  f"B rx={((rb.get('/api/status') or {}).get('pkts') or {}).get('rx_flood')} "
                  f"({el:.1f}s)", flush=True)
            time.sleep(max(0, args.interval - el))
    print(f"done: {n} samples -> {args.out}")


if __name__ == "__main__":
    main()
