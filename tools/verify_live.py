"""Verify the reconstructed derivations against the live repeater.

Run with the node reachable (default http://192.168.1.116, admin/password):

    python tools/verify_live.py [host] [user] [pass]

Checks, against the real device:

  1. channelHash() — every `chan.hash` lookup performed by the device must equal
     SHA-256(SHA-256("#tag")[0:16])[0], which is what src/meshos/blocklist.cpp
     implements.
  2. The API shapes the reconstruction emits: every key present in the device's
     /api/status, /api/prefs, /api/hello, /api/channels, /api/graph, /api/finder,
     /api/trace, /api/regions must also be produced by the same-named format
     string in src/meshos/.
  3. Every CLI command the reconstruction answers must be accepted by the device
     (no "Unknown command" for read-only ones).

Exit code 0 only if all checks pass.
"""
import base64
import hashlib
import json
import os
import sys
import urllib.parse
import urllib.request

HOST = sys.argv[1] if len(sys.argv) > 1 else 'http://192.168.1.116'
USER = sys.argv[2] if len(sys.argv) > 2 else 'admin'
PASS = sys.argv[3] if len(sys.argv) > 3 else 'password'

AUTH = 'Basic ' + base64.b64encode(f'{USER}:{PASS}'.encode()).decode()
PROJECT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))


def get(path):
    req = urllib.request.Request(HOST + path, headers={'Authorization': AUTH})
    with urllib.request.urlopen(req, timeout=15) as r:
        return r.read().decode('utf-8', 'replace')


def cmd(c):
    data = ('cmd=' + urllib.parse.quote(c)).encode()
    req = urllib.request.Request(HOST + '/api/cmd', data=data,
                                 headers={'Authorization': AUTH,
                                          'Content-Type': 'application/x-www-form-urlencoded'})
    with urllib.request.urlopen(req, timeout=20) as r:
        return r.read().decode('utf-8', 'replace').strip()


def channel_hash(tag: str) -> int:
    """Mirror of BlockList::channelHash()."""
    if not tag.startswith('#'):
        tag = '#' + tag
    secret = hashlib.sha256(tag.encode()).digest()[:16]
    return hashlib.sha256(secret).digest()[0]


def check_channel_hash():
    tags = ['#test', '#public', '#abc', '#lora', '#russia', '#a', '#b', '#meshcore',
            '#uk', '#test2', '#Hello']
    bad = []
    for t in tags:
        reply = cmd('chan.hash ' + t)
        if '->' not in reply:
            bad.append((t, reply, 'no hash in reply'))
            continue
        got = int(reply.split('->')[-1].strip(), 16)
        want = channel_hash(t)
        if got != want:
            bad.append((t, f'{got:02X}', f'{want:02X}'))
    print(f'channelHash: {len(tags) - len(bad)}/{len(tags)} match')
    for b in bad:
        print('   MISMATCH', b)
    return not bad


def check_api_shapes():
    src = []
    for d, _dd, files in os.walk(os.path.join(PROJECT, 'src')):
        for f in files:
            if f.endswith(('.cpp', '.h')):
                src.append(open(os.path.join(d, f), encoding='utf-8', errors='replace').read())
    blob = '\n'.join(src)

    failures = []
    for path in ('/api/hello', '/api/status', '/api/prefs', '/api/channels',
                 '/api/graph', '/api/finder', '/api/trace', '/api/regions'):
        body = get(path)
        try:
            j = json.loads(body)
        except json.JSONDecodeError:
            failures.append((path, 'not JSON'))
            continue
        missing = [k for k in j if k != 'proto' and f'\\"{k}\\":' not in blob]
        print(f'{path:16} {len(j):3d} keys, {len(missing)} not emitted by src/')
        for k in missing:
            print('     -', k)
            failures.append((path, k))
    return not failures


def check_cli_known():
    # read-only commands only: safe on a live node
    cmds = ['ver.meshos', 'clock', 'get net', 'net.status', 'get transport',
            'get repeat', 'get radio', 'get observer', 'get guard.near',
            'get repeat.public', 'get airlink', 'airlink.status', 'get blocked',
            'get blocked.entry', 'heap', 'fs.status', 'neighbors', 'get regions',
            'stats-core', 'stats-radio', 'stats-packets', 'get ble.pin',
            'get web', 'get wifi.ssid']
    unknown = []
    for c in cmds:
        r = cmd(c)
        if 'Unknown command' in r or r.startswith('??:'):
            unknown.append(c)
    print(f'CLI: {len(cmds) - len(unknown)}/{len(cmds)} accepted by the device')
    for u in unknown:
        print('   UNKNOWN', u)
    return not unknown


if __name__ == '__main__':
    print(f'target {HOST}\n')
    ok = True
    ok &= check_channel_hash(); print()
    ok &= check_api_shapes(); print()
    ok &= check_cli_known()
    print('\n' + ('ALL CHECKS PASSED' if ok else 'FAILURES ABOVE'))
    sys.exit(0 if ok else 1)
