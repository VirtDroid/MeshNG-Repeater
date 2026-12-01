#!/usr/bin/env python3
"""Three-hour side-by-side observation of the two repeaters.

Records every metric both nodes expose, once a minute, to a JSONL file, so the
comparison can be recomputed afterwards rather than reconstructed from
screenshots.  Read-only: it never POSTs a command to either node.

  MeshNG  http://192.168.1.116  (our fork, 1.0.1)
  ORIG    http://192.168.1.44   (MeshOS 1.6.3, the stock image)

Usage:  python tools/observe3h.py --hours 3 --out work/obs/obs.jsonl
"""

import argparse
import base64
import json
import os
import sys
import time
import urllib.error
import urllib.request

AUTH = "Basic " + base64.b64encode(b"admin:password").decode()
NODES = [("MeshNG", "192.168.1.116"), ("ORIG", "192.168.1.44")]

# Read-only endpoints that both firmwares expose.
ENDPOINTS = ["/api/status", "/api/channels", "/api/finder", "/api/trace"]


def get(ip, path, timeout=12):
    req = urllib.request.Request("http://%s%s" % (ip, path), headers={"Authorization": AUTH})
    try:
        with urllib.request.urlopen(req, timeout=timeout) as r:
            return json.loads(r.read().decode("utf-8", "replace"))
    except Exception as ex:
        return {"__error": "%s: %s" % (type(ex).__name__, ex)}


def sample():
    row = {"t": int(time.time()), "iso": time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime())}
    for name, ip in NODES:
        node = {}
        for path in ENDPOINTS:
            node[path] = get(ip, path)
        # a couple of CLI reads that are pure status (no side effects)
        row[name] = node
    return row


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--hours", type=float, default=3.0)
    ap.add_argument("--interval", type=int, default=60, help="seconds between samples")
    ap.add_argument("--out", default="work/obs/obs.jsonl")
    args = ap.parse_args()

    os.makedirs(os.path.dirname(args.out), exist_ok=True)
    end = time.time() + args.hours * 3600
    n = 0
    # Start on a minute boundary so rows line up neatly.
    time.sleep(60 - (time.time() % 60))
    while time.time() < end:
        row = sample()
        with open(args.out, "a", encoding="utf-8") as f:
            f.write(json.dumps(row, separators=(",", ":")) + "\n")
        n += 1
        if n % 10 == 0:
            print("samples: %d  (%s)" % (n, row["iso"]), flush=True)
        # sleep to the next tick, accounting for the request time
        time.sleep(max(1, args.interval - ((time.time() - row["t"]) % args.interval)))
    print("done: %d samples -> %s" % (n, args.out), flush=True)


if __name__ == "__main__":
    main()
