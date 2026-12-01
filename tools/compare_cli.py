"""Diff the reconstruction's CLI surface against the shipped firmware.

Reads every CLI command token and reply literal out of the extracted string
tables (work/tables.json) and checks that each one appears in the reconstructed
sources, so a command that was dropped shows up immediately.
"""
import json
import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
PROJECT = os.path.dirname(HERE)
ROOT = os.path.dirname(PROJECT)          # the RE workspace (holds work/ and the .bin files)
TABLES = os.path.join(ROOT, 'work', 'tables.json')
SRC = os.path.join(PROJECT, 'src')

# command tokens the fork implements (recovered from the binary)
CLI_TOKENS = """
ver ver.meshos setup.done setup.reset clock reboot advert advert.zerohop heap
neighbors neighbours neighbours.clear neighbors.clear discover.neighbors finder.start
graph.clear trace region chan.hash net.reset net.status fs.status fs.cleanup
start ota clear stats setperm
""".split()

PREFIXED = ["set ", "get ", "block.", "unblock.", "fw.", "wifi.", "radio.", "power",
            "log ", "sensor ", "gps ", "dutycycle", "owner.info", "guest.password",
            "web.password."]


def source_text():
    blob = []
    for dirpath, _dirs, files in os.walk(SRC):
        for f in files:
            if f.endswith(('.cpp', '.h')):
                blob.append(open(os.path.join(dirpath, f), encoding='utf-8', errors='replace').read())
    return '\n'.join(blob)


def main():
    tables = json.load(open(TABLES, encoding='utf-8'))
    strings = []
    for t in tables:
        if t['seg'] in (0, 3):
            strings.extend(t['strings'])
    src = source_text()

    # Upstream MeshCore @ repeater-v1.17.1 supplies these — check that too, so a
    # literal only counts as missing when *neither* tree has it.
    upstream = []
    up_dir = os.path.join(ROOT, 'src', 'MeshCore-upstream')
    for dirpath, _d, files in os.walk(up_dir):
        for f in files:
            if f.endswith(('.cpp', '.h')):
                upstream.append(open(os.path.join(dirpath, f), encoding='utf-8', errors='replace').read())
    up_src = '\n'.join(upstream)
    src_all = src + '\n' + up_src

    # every CLI-ish literal in the firmware
    cmds = sorted({s for s in strings
                   if re.fullmatch(r'[a-z][a-z0-9._]{2,30}', s)
                   and ('.' in s or s.split()[0] in CLI_TOKENS)
                   and not s.startswith(('ap.', 'sta.', 'bt_', 'i2c_', 'ieee80211', 'lld',
                                         'llm', 'llc', 'wl_', 'wdev', 'rf_', 'emi', 'intc',
                                         'vhci', 'rwip', 'nvs.', 'bcn.', 'auto.conn',
                                         'bssid.set', 'controller_param', 'attr_val',
                                         'arch_main', 'pool.ntp', 'time.google', 'heap.lows',
                                         'airlink.log', 'wifi.log', 'wifi.drop'))})

    missing = [c for c in cmds if f'"{c}"' not in src_all and f'"{c} ' not in src_all
               and c not in src_all]

    # reply literals
    replies = sorted({s for s in strings
                      if s.startswith(('OK - ', 'OK, ', 'Err - ', 'Error', 'ERR:', '>> ',
                                       'Started: ', 'blocked:', 'blocked entries',
                                       'transport=', '> ', '-none-', 'no ', 'No extra',
                                       'ACL:', 'Password: '))
                      and len(s) < 120})
    miss_replies = [r for r in replies if r.strip() not in src_all]

    print(f'CLI tokens found in firmware: {len(cmds)}')
    print(f'  not present in src/: {len(missing)}')
    for m in missing:
        print('    -', m)
    print(f'reply literals: {len(replies)}   not present in src/: {len(miss_replies)}')
    for m in miss_replies:
        print('    -', m)
    return 0 if not missing and not miss_replies else 1


if __name__ == '__main__':
    sys.exit(main())
