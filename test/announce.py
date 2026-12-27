#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
# SPDX-FileCopyrightText: 2026 Anime4000, ryukura (https://github.com/ryukora)
"""The LLDP and MNDP frames: test/announce.py <nijika command...>

A reader of its own for both, after IEEE 802.1AB and what RouterOS sends."""
import os
import shutil
import struct
import subprocess
import sys
import tempfile

NIJIKA = sys.argv[1:]
here = os.path.dirname(os.path.abspath(__file__))
tmp = tempfile.TemporaryDirectory()
R = tmp.name + '/r'
passed = failed = 0


def check(name, ok, more=''):
    global passed, failed
    if ok:
        passed += 1
    else:
        failed += 1
        print('FAIL ', name, str(more)[:500])


def frames(settings=''):
    os.makedirs(R + '/etc/config/nijika', exist_ok=True)
    with open(R + '/etc/config/nijika/settings', 'w', encoding='ascii') as f:
        f.write(settings)
    p = subprocess.run(NIJIKA + ['-R', R, 'announce', 'print'], capture_output=True, text=True, timeout=30, check=True)
    return {k: bytes.fromhex(v) for k, v in (x.split() for x in p.stdout.splitlines())}


def lldp(b):
    out, at = [], 14
    while True:
        head = struct.unpack('>H', b[at:at + 2])[0]
        n = head & 511
        out.append((head >> 9, b[at + 2:at + 2 + n]))
        assert at + 2 + n <= len(b), 'a value past the end'
        at += 2 + n
        if not head >> 9:
            return out, b[at:]


def mndp(b):
    out, at = {}, 14 + 20 + 8 + 4
    while at < len(b):
        kind, n = struct.unpack('>HH', b[at:at + 4])
        assert at + 4 + n <= len(b) and kind not in out, 'a value past the end, or twice'
        out[kind] = b[at + 4:at + 4 + n]
        at += 4 + n
    return out


def checksum(b):
    b += b'\0' * (len(b) % 2)
    s = sum(struct.unpack(f'>{len(b) // 2}H', b))
    while s >> 16:
        s = (s & 0xffff) + (s >> 16)
    return s


shutil.copytree(here + '/fixtures/web', R)
MAC = bytes.fromhex('020000000001')
f = frames('LAN_IP=10.77.3.9\n')
b = f['lldp']
t, rest = lldp(b)
check('LLDP: addresses and type', b[:6] == bytes.fromhex('0180c200000e') and b[6:12] == MAC and b[12:14] == b'\x88\xcc')
check('LLDP: the three first ones in their order, one end, zeros after it', [k for k, _ in t[:3]] == [1, 2, 3] and [k for k, _ in t].count(0) == 1 and not any(rest) and len(b) >= 60, t)
d = dict(t)
check('LLDP: who and how long', d[1] == b'\4' + MAC and d[2] == b'\5eth0' and d[3] == struct.pack('>H', 120) and d[5] == b'nijika-luna' and b'nijika-r00-000000-preview' in d[6], d)
check('LLDP: the address', [v for k, v in t if k == 8] == [b'\5\1' + bytes([10, 77, 3, 9]) + b'\2' + struct.pack('>I', 2) + b'\0'], t)
b = f['mndp']
ip, udp = b[14:34], b[34:]
check('MNDP: a broadcast to port 5678', b[:6] == b'\xff' * 6 and b[6:14] == MAC + b'\x08\0' and ip[9] == 17 and ip[12:16] == bytes([10, 77, 3, 9]) and ip[16:] == b'\xff' * 4 and
      struct.unpack('>HH', udp[:4]) == (5678, 5678))
check('MNDP: lengths and checksums', struct.unpack('>H', ip[2:4])[0] == len(b) - 14 and struct.unpack('>H', udp[4:6])[0] == len(udp) and checksum(ip) == 0xffff and
      checksum(ip[12:] + b'\0\x11' + udp[4:6] + udp) == 0xffff)
m = mndp(b)
with open(R + '/proc/uptime', encoding='ascii') as x:
    seconds = int(float(x.read().split()[0]))
check('MNDP: what WinBox shows', m[1] == MAC and m[5] == b'nijika-luna' and m[7] == b'nijika-r00-000000-preview' and m[8] == b'Nijika Luna' and m[12] == b'M110 GPON SFP' and
      m[17] == bytes([10, 77, 3, 9]) and m[16] == b'eth0', m)
check('MNDP: uptime, the one value in little-endian', struct.unpack('<I', m[10])[0] == seconds, (m[10], seconds))
f = frames('')
check('the default address', mndp(f['mndp'])[17] == bytes([192, 168, 1, 1]))
f = frames('GPON_SN=TEST12345678\nPPPOE_USER=someone@isp.example\nLOID=LOID-0042\n')
check('nothing of the PON or the account', not any(x in b for b in f.values() for x in (b'TEST1234', bytes.fromhex('12345678'), b'someone', b'LOID', b'100.64', bytes([100, 64, 0, 2]))))
with open(R + '/etc/hostname', 'w', encoding='ascii') as x:
    x.write('x' * 300 + '\n')
f = frames('')
check('a long name is cut, and the frame is right', 0 < len(mndp(f['mndp'])[5]) < 64 and lldp(f['lldp'])[0][-1][0] == 0)
print(f'announce: {passed} passed, {failed} failed')
sys.exit(failed > 0)
