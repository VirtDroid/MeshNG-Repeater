#!/usr/bin/env python3
"""Watch the network graph fill up and report when 'verified' ticks appear.

Polls /api/graph every 60 s and records: node count, whether the table is full,
evictions, how many nodes carry a short->long hash pair under the same parent
(the rule the page uses for its green tick), and the pair count ignoring the
parent (what the graph would have if the rule were looser).

Read-only.

  python tools/graph_watch.py --minutes 60 --out work/obs/graph.jsonl
"""
import argparse
import base64
import json
import os
import time
import urllib.request

AUTH = "Basic " + base64.b64encode(b"admin:password").decode()
URL = "http://192.168.1.116/api/graph"


def sample():
    req = urllib.request.Request(URL, headers={"Authorization": AUTH})
    with urllib.request.urlopen(req, timeout=20) as r:
        g = json.loads(r.read().decode())

    nodes = [{"i": i, "parent": a[0], "id": a[1], "size": a[2], "kind": a[3], "count": a[4]}
             for i, a in enumerate(g["n"])]
    by_index = {n["i"]: n["id"] for n in nodes}

    # the page's rule: same parent, same kind, shorter id is a prefix of a longer one
    same_parent = 0
    any_parent = 0
    for a in nodes:
        if a["i"] == 0:
            continue
        for b in nodes:
            if b["i"] == 0 or b["i"] == a["i"]:
                continue
            if b["size"] <= a["size"] or not b["id"].startswith(a["id"]):
                continue
            if b["parent"] == a["parent"] and b["kind"] == a["kind"]:
                same_parent += 1
            any_parent += 1

    sizes = {}
    for n in nodes:
        sizes[n["size"]] = sizes.get(n["size"], 0) + 1

    return {
        "t": int(time.time()),
        "iso": time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime()),
        "nodes": len(nodes),
        "full": g["full"],
        "evicted": g["evicted"],
        "pairs_same_parent": same_parent,
        "pairs_any_parent": any_parent,
        "size_hist": sizes,
        "root_children": sorted(
            [{"id": n["id"], "size": n["size"], "count": n["count"]}
             for n in nodes if n["parent"] == 0 and n["i"] != 0],
            key=lambda r: -r["count"])[:12],
        "index_ids": by_index,
    }


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--minutes", type=float, default=60)
    ap.add_argument("--interval", type=int, default=60)
    ap.add_argument("--out", default="work/obs/graph.jsonl")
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
            print("nodes=%d full=%d evicted=%d pairs(same parent)=%d pairs(any)=%d %s"
                  % (row["nodes"], row["full"], row["evicted"],
                     row["pairs_same_parent"], row["pairs_any_parent"], row["iso"]), flush=True)
        time.sleep(max(1, args.interval - int(time.time() - row.get("t", time.time())) % args.interval))
    print("done: %d samples -> %s" % (n, args.out), flush=True)


if __name__ == "__main__":
    main()
