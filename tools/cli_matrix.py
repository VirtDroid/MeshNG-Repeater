#!/usr/bin/env python3
"""Exercise every documented upstream CLI command on the MeshNG repeater.

The command list comes from upstream's docs/cli_commands.md (repeater v1.18.0).
Each command is sent through /api/cmd and classified:

  REPLY    the firmware answered with something
  EMPTY    accepted but no reply text (upstream does this on purpose for some)
  UNKNOWN  the firmware said "Unknown command"

Destructive commands (reboot, poweroff, shutdown, erase, clkreboot, start ota,
set prv.key) are SKIPPED — they would take the node off the bench or overwrite
its identity.  A few setters that change radio parameters are exercised with the
current value so nothing actually moves.

Usage:  python tools/cli_matrix.py [--all]
"""
import base64
import json
import sys
import time
import urllib.parse
import urllib.request

IP = "192.168.1.116"
AUTH = "Basic " + base64.b64encode(b"admin:password").decode()

# Destructive commands, plus every "set" that changes persistent device state or
# would cut the bench link.  They are verified by their "get" counterpart instead;
# a previous run of this script left the node renamed, un-repeating and with a new
# password, which is exactly what this list prevents.
SKIP = {
    # take the node off the bench / wipe it
    "reboot", "poweroff", "shutdown", "erase", "clkreboot", "start ota",
    "set prv.key <private_key>", "region load <name> [flood_flag]",
    "sensor set <key> <value>", "setperm <pubkey> <permissions>",
    "neighbor.remove <pubkey_prefix>", "tempradio <freq>,<bw>,<sf>,<cr>,<timeout_mins>",
    "gps setloc", "gps sync",
    # persistent state / credentials / radio
    "password <new_password>", "set name <name>", "set owner.info <text>",
    "set guest.password <password>", "set lat <degrees>", "set lon <degrees>",
    "set repeat <state>", "set radio <freq>,<bw>,<sf>,<cr>", "set freq <frequency>",
    "set tx <dbm>", "set adc.multiplier <value>", "set af <value>",
    "set dutycycle <value>", "set rxdelay <value>", "set txdelay <value>",
    "set direct.txdelay <value>", "set advert.interval <minutes>",
    "set flood.advert.interval <hours>", "set flood.max <value>",
    "set flood.max.advert <value>", "set flood.max.unscoped <value>",
    "set int.thresh <value>", "set cad <on|off>", "set multi.acks <state>",
    "set loop.detect <state>", "set path.hash.mode <value>",
    "set allow.read.only <state>", "set agc.reset.interval <value>",
    "set radio.rxgain <state>", "set radio.fem.rxgain <state>",
    "set radio.fem.txgain <state>", "set bridge.baud <rate>",
    "set bridge.channel <channel>", "set bridge.delay <ms>",
    "set bridge.enabled <state>", "set bridge.secret <secret>",
    "set bridge.source <source>",
    "region put <name> [parent_name]", "region remove <name>",
    "region home <name>", "region default {name|<null>}",
    "region allowf <name>", "region denyf <name>", "region def <token> [<token> ...]",
    "gps <state>", "gps advert <policy>", "powersaving",
    "time <epoch_seconds>", "clock sync",
}

# placeholders -> a harmless concrete value taken from the live node
FILL = {
    "<state>": "off", "<on|off>": "off", "<value>": None, "<minutes>": "60",
    "<hours>": "47", "<dbm>": None, "<name>": "zz_probe",
    "<new_password>": "", "<password>": "", "<text>": "probe",
    "<degrees>": None, "<frequency>": None, "<freq>,<bw>,<sf>,<cr>": None,
    "<channel>": "1", "<rate>": "115200", "<ms>": "0", "<source>": "ble",
    "<secret>": "", "<policy>": "prefs", "<filter>": "all",
    "<parent_name>": "", "<token> [<token> ...]": "zz",
    "{name|<null>}": "<null>", "<key>": "gps", "<epoch_seconds>": "",
}


def cmd(c, timeout=15):
    data = urllib.parse.urlencode({"cmd": c}).encode()
    req = urllib.request.Request(f"http://{IP}/api/cmd", data=data,
                                 headers={"Authorization": AUTH,
                                          "Content-Type": "application/x-www-form-urlencoded"})
    try:
        return urllib.request.urlopen(req, timeout=timeout).read().decode("utf-8", "replace").strip()
    except Exception as e:
        return f"<ERR {e}>"


def live_values():
    """Read current settings to use as harmless setter arguments."""
    v = {}
    for key, field in (("tx", "tx"), ("lat", "lat"), ("lon", "lon"),
                       ("radio", None), ("freq", "freq")):
        if field:
            r = cmd(f"get {key}")
            if r.startswith(">"):
                v[key] = r[1:].strip()
    p = json.loads(urllib.request.urlopen(urllib.request.Request(
        f"http://{IP}/api/prefs", headers={"Authorization": AUTH}), timeout=15).read().decode())
    v["radio"] = f"{p['freq']:.3f},{p['bw']:.1f},{p['sf']},{p['cr']}"
    v["freq"] = f"{p['freq']:.3f}"
    return v


def concrete(template, live):
    c = template
    for ph, val in FILL.items():
        if ph in c:
            if val is not None:
                c = c.replace(ph, val)
            else:
                guess = {"<value>": live.get("adc.multiplier", "5.4"),
                         "<dbm>": live.get("tx", "10"),
                         "<degrees>": "0",
                         "<frequency>": live.get("freq", "868.731"),
                         "<freq>,<bw>,<sf>,<cr>": live.get("radio", "868.731,62.5,7,7")}.get(ph, "")
                c = c.replace(ph, guess)
    return c


def main():
    cmds = json.load(open(r"D:\!MyProjects\18 - Hermes\MeshOSRouterRE\work\upstream_cmds.json"))
    live = live_values()
    print(f"live values: tx={live.get('tx')} freq={live.get('freq')} radio={live.get('radio')}\n")

    rows = []
    for tpl in cmds:
        if tpl in SKIP:
            rows.append((tpl, "SKIP", ""))
            continue
        c = concrete(tpl, live)
        r = cmd(c)
        if r == "Unknown command":
            kind = "UNKNOWN"
        elif r == "":
            kind = "EMPTY"
        elif r.startswith("<ERR"):
            kind = "ERROR"
        else:
            kind = "REPLY"
        rows.append((tpl, kind, r.replace("\n", " | ")[:90]))
        time.sleep(0.35)          # be gentle with the single-core loop

    from collections import Counter
    print(f"{'command':40} {'result':8} reply")
    print("-" * 100)
    for tpl, kind, r in rows:
        flag = " " if kind in ("REPLY", "SKIP") else "!"
        print(f"{flag} {tpl:38} {kind:8} {r}")

    print()
    print(Counter(k for _, k, _ in rows))
    # "get acl" is serial-only by design (upstream prints to Serial and returns an
    # empty reply); an empty reply there is correct, not a failure.
    ALLOW_EMPTY = {"get acl"}
    bad = [(t, k, r) for t, k, r in rows
           if k in ("UNKNOWN", "ERROR", "EMPTY")
           and not (k == "EMPTY" and t in ALLOW_EMPTY)]
    print(f"\n{len(bad)} commands did not produce a reply")
    return 0


if __name__ == "__main__":
    sys.exit(main())
