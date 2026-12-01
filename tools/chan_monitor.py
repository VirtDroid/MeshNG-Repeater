#!/usr/bin/env python3
"""Sample the Channels tab state on both repeaters for N minutes.

Writes one JSON object per sample to work/chan/samples.jsonl so the run survives
interruptions and can be aggregated afterwards.  Each sample keeps the raw
/api/channels body from both nodes plus uptime, so a node that rebooted mid-run
is visible as an uptime drop.
"""
import json
import time
import urllib.request
import base64
import os
import sys

ORIG = "http://192.168.1.44"
MINE = "http://192.168.1.116"
AUTH = "Basic " + base64.b64encode(b"admin:password").decode()

OUT = os.path.join(os.path.dirname(__file__), "..", "work", "chan", "samples.jsonl")


def get(base, path, timeout=12):
    req = urllib.request.Request(base + path, headers={"Authorization": AUTH})
    with urllib.request.urlopen(req, timeout=timeout) as r:
        return json.loads(r.read().decode("utf-8", "replace"))


def get_ch(base):
    try:
        return get(base, "/api/channels")
    except Exception as e:
        return {"_error": repr(e)}


def get_uptime(base):
    try:
        return get(base, "/api/status").get("uptime")
    except Exception:
        return None


def main():
    minutes = 15
    interval = 30
    if "--minutes" in sys.argv:
        minutes = int(sys.argv[sys.argv.index("--minutes") + 1])
    n = max(1, minutes * 60 // interval)

    os.makedirs(os.path.dirname(OUT), exist_ok=True)
    t0 = time.time()
    with open(OUT, "a", encoding="utf-8") as f:
        for i in range(n):
            rec = {
                "i": i,
                "t": round(time.time() - t0, 1),
                "orig": get_ch(ORIG),
                "mine": get_ch(MINE),
                "orig_uptime": get_uptime(ORIG),
                "mine_uptime": get_uptime(MINE),
            }
            f.write(json.dumps(rec) + "\n")
            f.flush()
            oc = rec["orig"].get("chans") or []
            mc = rec["mine"].get("chans") or []
            print(f"[{rec['t']:6.0f}s] orig chans={len(oc)} pub={rec['orig'].get('public')} "
                  f"tail={rec['orig'].get('tail_checked')} | mine chans={len(mc)} "
                  f"pub={rec['mine'].get('public')} tail={rec['mine'].get('tail_checked')}",
                  flush=True)
            if i < n - 1:
                time.sleep(interval)


if __name__ == "__main__":
    main()
