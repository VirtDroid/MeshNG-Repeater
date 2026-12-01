#!/usr/bin/env python3
"""One-hour probe of graph ticks and per-node packet counts.

Read-only. Samples /api/status, /api/graph and /api/finder every 60 s and
records, for each direct (parent==0) node: id, hash width, count and age, plus
the graph header numbers and the packet counters, so the three claims can be
checked afterwards:

  1. ticks: a node marks "verified" when its count of direct receptions is at
     least DIRECT_OK (5 in the page). A tick must not appear and vanish again.
  2. xN for a 0-hop node is the number of packets heard from it directly - NOT
     the sum of the nodes behind it.
  3. consistency: sum(xN over direct children) may not exceed the total number
     of receptions, otherwise something is counted twice.

  python tools/graph_stats.py --minutes 60 --out work/obs/stats.jsonl
"""
import argparse
import base64
import json
import os
import time
import urllib.request

AUTH = "Basic " + base64.b64encode(b"admin:password").decode()
BASE = "http://192.168.1.116"


def get(path):
    req = urllib.request.Request(BASE + path, headers={"Authorization": AUTH})
    with urllib.request.urlopen(req, timeout=25) as r:
        return json.loads(r.read().decode())


def sample():
    st = get("/api/status")
    g = get("/api/graph")
    fd = get("/api/finder")

    self_id = g["self"]
    direct = []
    for a in g["n"]:
        parent, nid, size, kind, count = a[0], a[1], a[2], a[3], a[4]
        if parent != 0 or nid == self_id:
            continue
        direct.append({
            "id": nid, "size": size, "kind": kind, "count": count,
            "snr": a[5] / 4.0, "age": a[7],
        })

    pk = st.get("pkts") or {}
    return {
        "t": int(time.time()),
        "iso": time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime()),
        "uptime": st.get("uptime"),
        "rx_flood": pk.get("rx_flood", 0),
        "rx_direct": pk.get("rx_direct", 0),
        "rx_total": pk.get("rx_flood", 0) + pk.get("rx_direct", 0),
        "tx_flood": pk.get("tx_flood", 0),
        "graph_nodes": len(g["n"]),
        "graph_full": g["full"],
        "graph_evicted": g["evicted"],
        "direct": direct,
        "direct_sum": sum(d["count"] for d in direct),
        "table_rows": len(fd["n"]),
        "table_ids": [x["id"] for x in fd["n"]],
    }


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--minutes", type=float, default=60)
    ap.add_argument("--interval", type=int, default=60)
    ap.add_argument("--out", default="work/obs/stats.jsonl")
    args = ap.parse_args()

    os.makedirs(os.path.dirname(args.out), exist_ok=True)
    end = time.time() + args.minutes * 60
    n = 0
    while time.time() < end:
        try:
            row = sample()
        except Exception as ex:
            row = {"iso": time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime()),
                   "error": "%s: %s" % (type(ex).__name__, ex)}
        with open(args.out, "a", encoding="utf-8") as f:
            f.write(json.dumps(row, separators=(",", ":")) + "\n")
        n += 1
        if "error" not in row and n % 5 == 0:
            ticks = [d["id"] for d in row["direct"] if d["count"] >= 5]
            print("nodes=%d direct=%d xN_sum=%d rx_total=%d table=%d ticked=%s"
                  % (row["graph_nodes"], len(row["direct"]), row["direct_sum"],
                     row["rx_total"], row["table_rows"], ",".join(ticks) or "-"), flush=True)
        if "error" in row:
            print("sample error:", row["error"], flush=True)
        time.sleep(max(1, args.interval))
    print("done: %d samples -> %s" % (n, args.out), flush=True)


if __name__ == "__main__":
    main()
