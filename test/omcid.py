#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
# SPDX-FileCopyrightText: 2026 Anime4000, ryukura (https://github.com/ryukora)
"""omcid without an OLT: messages in, answers out.

    test/omcid.py <command...>      for example a build for the PC, or qemu and the MIPS one

G.988, annex A has the layout of each message. The CRC is computed here by other code.
"""
import os
import re
import subprocess
import sys
import tempfile

COMMAND = sys.argv[1:]
RESET, UPLOAD, NEXT, CREATE, DELETE, SET, GET, GET_NEXT = 15, 13, 14, 4, 6, 8, 9, 26
failed = passed = 0
tmp = tempfile.TemporaryDirectory()
PROC = tmp.name + '/proc'
os.mkdir(PROC)
for name, text in {
        'nijika_pon': 'state O5\nserial TEST12345678\n',
        'nijika_optics': 'temperature_mc 70000\nsupply_uv 3200000\nbias_ua 12000\n'
                         'tx_nw 1000000\nrx_nw 50000\n',
        'nijika_host': 'set auto\nlink 1\n'}.items():
    with open(f'{PROC}/{name}', 'w') as f:
        f.write(text)


def crc(data):
    c = 0xffffffff
    for byte in data:
        for bit in range(7, -1, -1):
            c = (c << 1 & 0xffffffff) ^ (0x04c11db7 if (c >> 31) ^ (byte >> bit & 1) else 0)
    return c ^ 0xffffffff


assert crc(b'123456789') == 0xfc891918    # the known value of this CRC


def message(kind, cls=2, inst=0, body=b'', ar=0x40, tci=None):
    message.tci += 1
    tci = message.tci if tci is None else tci
    return (tci.to_bytes(2, 'big') + bytes([kind | ar, 10]) + cls.to_bytes(2, 'big') +
            inst.to_bytes(2, 'big') + body.ljust(32, b'\0'))


message.tci = 0


def run(messages, settings=''):
    with open(tmp.name + '/settings', 'w') as f:
        f.write(settings)
    p = subprocess.run(COMMAND + ['-r', '-s', tmp.name + '/settings', '-p', PROC],
                       input='\n'.join(m.hex() for m in messages) + '\n', text=True,
                       capture_output=True, timeout=60)
    if p.returncode:
        sys.exit(f'exit {p.returncode}: {p.stderr[-2000:]}')
    answers = [bytes.fromhex(l) for l in p.stdout.split()]
    for a in answers:
        if a[3] == 11:
            assert len(a) == 14 + n16(a, 8) and int.from_bytes(a[-4:], 'big') == crc(a[:-4])
            continue
        assert len(a) == 48 and a[40:44] == b'\0\0\0\x28'
        assert int.from_bytes(a[44:], 'big') == crc(a[:44])
    run.log = p.stderr
    return answers


def check(what, ok):
    global failed, passed
    passed += bool(ok)
    failed += not ok
    if not ok:
        print(f'FAIL {what}')


def n16(b, at=0):
    return int.from_bytes(b[at:at + 2], 'big')


def b16(*v):
    return b''.join(x.to_bytes(2, 'big') for x in v)


def body(answer):
    return answer[8:40]


def upload(settings=''):
    """All records of an upload: {(class, instance): {attribute mask: values}}"""
    count = n16(body(run([message(RESET), message(UPLOAD)], settings)[1]))
    a = run([message(RESET), message(UPLOAD)] +
            [message(NEXT, body=b16(i)) for i in range(count + 1)], settings)
    check('upload: one more is an error', body(a[-1])[0] == 3 and not any(body(a[-1])[1:]))
    mib = {}
    for x in a[2:-1]:
        b = body(x)
        mib.setdefault((n16(b), n16(b, 2)), {})[n16(b, 4)] = b[6:]
    return mib


# ---- header of an answer, dropped messages
a = run([message(GET, 256, 0, b16(0x2000), tci=0x1234), message(GET, 256, 0, b16(0x2000), ar=0)])
check('answer: header', len(a) == 1 and a[0][:8] == bytes.fromhex('1234290a01000000'))
check('ONU-G: serial number of the PON', body(a[0])[:11] == b'\0\x20\0TEST\x12\x34\x56\x78')
bad = bytearray(message(GET)); bad[3] = 0x0b
check('extended format: no answer from an ONT that reports the baseline', run([bytes(bad)], 'ONT_PRESET=gn630e\n') == [])
check('an answer is not answered', run([message(GET, ar=0x60)]) == [])

# ---- identity and shape
mib = upload()
get = lambda m, c, i=0: b''.join(m[c, i][k] for k in sorted(m[c, i], reverse=True))
check('default: HG8240H5, HWTC, OMCC 0xb0', get(mib, 257).startswith(b'HG8240H5\0') and
      get(mib, 256).startswith(b'HWTC') and get(mib, 257)[20] == 0xb0)
check('two phones: card, ports, VoIP', get(mib, 5, 0x102)[:3] == b'\x20\x20\2' and
      [i for c, i in mib if c == 53] == [0x201, 0x202] and (138, 0) in mib)
check('Huawei: private classes with their values', get(mib, 350)[:4] == b'\0\2\1\2' and
      [i for c, i in mib if c == 370] == [0x101, 0x102, 0x103, 0x104] and
      get(mib, 373)[8:16].hex() == 'ff808000e000c000' and get(mib, 353, 1)[14:17] == b'\0\0\0' and
      get(mib, 353, 2)[14:17] == b'\1\1\1' and not any(c == 65530 for c, _ in mib))
own_mib = lambda s: {c for c, _ in upload(s) if 240 <= c < 256 or 350 <= c < 400 or c >= 65280}
check('no private class of another vendor', own_mib('ONT_PRESET=dpn-fx3060v\n') == set() and
      247 in own_mib('ONT_PRESET=f670l\n') and 370 not in own_mib('ONT_PRESET=f670l\n'))
count = lambda first: n16(body(run([message(RESET), *first, message(RESET), message(UPLOAD)])[-1]))
tcont, own350 = message(SET, 262, 0x8000, b16(0x8000, 300)), message(SET, 350, 0, b16(0x8000) + b'\1')
nokia, huawei = (message(SET, 131, 0, b16(0x8000) + v) for v in (b'ALCL', b'HWTC'))
check('another OLT gets class 350 only', count([tcont]) == count([nokia]) == count([own350, nokia]) <
      count([own350, tcont]) == count([huawei]) == count([]))
check('a private table: accepted, not stored', [body(x)[0] for x in run([
      message(SET, 65411, 0x101, b16(0x4000) + b'\1' * 7), message(GET, 65411, 0x101, b16(0x4000))])] == [0, 0])
mib = upload('ONT_PRESET=custom\nONT_VENDOR=TEST\nONT_MODEL=Model 1\nONT_HWVER=H1\nONT_SWVER1=S1\nONT_OMCC=160\n'
             'ONT_TRAFFIC=1\nONT_LAN=2\nONT_POTS=0\nONT_VEIP=off\nLOID=loid-1\nLOID_PASSWD=pw-1\n')
check('custom: each value', get(mib, 256).startswith(b'TESTH1\0') and get(mib, 256)[26] == 1 and
      get(mib, 257).startswith(b'Model 1\0') and get(mib, 257)[20] == 160 and
      get(mib, 7, 0).startswith(b'S1\0') and get(mib, 7, 1).startswith(b'S1\0') and
      [i for c, i in mib if c == 11] == [0x101, 0x102] and not {53, 329} & {c for c, _ in mib})
check('LOID in the ONU-G', b'loid-1\0' in get(mib, 256) and b'pw-1\0' in get(mib, 256))
mib = upload('ONT_PRESET=custom\nONT_SWVER2=S2\nONT_OMCC=77\nONT_LAN=9\n')
check('custom: the rest is the default', get(mib, 257).startswith(b'HG8240H5\0') and get(mib, 257)[20] == 0xb0 and
      get(mib, 7, 1).startswith(b'S2\0') and (11, 0x104) in mib)
mib = upload('ONT_PRESET=dpn-fx3060v\n')
check('HGU: 4 LAN, VEIP, TR-069', all((11, 0x101 + i) in mib for i in range(4)) and
      (329, 0x601) in mib and (340, 0x601) in mib)
check('16 T-CONTs, 8 queues each', sum(c == 262 for c, _ in mib) == 16 and
      sum(c == 277 and i & 0x8000 != 0 for c, i in mib) == 128)
check('T-CONT without an Alloc-ID', get(mib, 262, 0x8000)[:2] == b'\0\xff')
check('no table and no OMCI entity in an upload', not any(c == 287 for c, _ in mib))
check('an attribute is in one record only', all(
    sum(bin(k).count('1') for k in r) == bin(sum(r)).count('1') for r in mib.values()))
mib = upload('ONT_PRESET=eg8010gv6\n')
check('SFU: 1 LAN, no VEIP', (11, 0x101) in mib and (11, 0x102) not in mib and
      not any(c in (329, 340, 134) for c, _ in mib))
check('preset by number', get(upload('ONT_PRESET=8\n'), 256).startswith(b'ALCL'))
upload('ONT_PRESET=nothing\n')
check('unknown preset: the default, and a log line', 'not known' in run.log)

# ---- values that are measured
a = run([message(GET, 263, 0x8001, b16(0x0044)), message(18, 263, 0x8001),
         message(GET, 11, 0x101, b16(0x0600)), message(GET, 11, 0x102, b16(0x0600))])
level = lambda v: int.from_bytes(v, 'big', signed=True) * 0.002
check('light: -13.01 and 0 dBm', abs(level(body(a[0])[3:5]) + 13.0103) < 0.01 and
      abs(level(body(a[0])[5:7])) < 0.01)
check('test: answer first, then the result', a[1][2] == 0x32 and a[2][2] == 27 and
      a[1][:2] == a[2][:2])
r = body(a[2])
check('test: values', r[0] == 1 and n16(r, 1) == 160 and r[3] == 3 and
      abs(level(r[4:6]) - 16.9897) < 0.01 and r[6] == 5 and abs(level(r[7:9]) - 30) < 0.01 and
      r[9] == 9 and n16(r, 10) == 6000 and r[12] == 12 and n16(r, 13) == 70 * 256)
check('LAN 1 up, LAN 2 down', body(a[3])[3:5] == b'\0\x03' and body(a[4])[3:5] == b'\x01\0')

# ---- create, set, delete and the data sync
sync = message(GET, 2, 0, b16(0x8000))
gem = message(CREATE, 268, 0x101, b16(0x101, 0x8001) + b'\3' + b16(0, 0) + b16(0, 0) + b'\0')
a = run([gem, sync, gem, sync,
         message(CREATE, 268, 0x101, b16(9)), sync,
         message(GET, 268, 0x101, b16(0xe000)),
         message(DELETE, 268, 0x101), sync, message(DELETE, 268, 0x101),
         message(GET, 268, 0x101, b16(0x8000)), message(RESET), sync])
check('create', body(a[0])[0] == 0 and body(a[1])[3] == 1)
check('the same message again: same answer, counted once', a[2] == a[0] and body(a[3])[3] == 1)
check('create of what exists: 7, not counted', body(a[4])[0] == 7 and body(a[5])[3] == 1)
check('create stores the values', body(a[6])[:8] == b'\0\xe0\0' + b16(0x101, 0x8001) + b'\3')
check('delete', body(a[7])[0] == 0 and body(a[8])[3] == 2 and body(a[9])[0] == 5 and
      body(a[10])[0] == 5)
check('reset: data sync is 0', body(a[12])[3] == 0)
a = run([message(SET, 2, 0, b16(0x8000) + b'\xfe'), sync,
         message(SET, 11, 0x101, b16(0x0800) + b'\1'), sync,
         message(GET, 11, 0x101, b16(0x0800))])
check('data sync goes from 255 to 1', body(a[1])[3] == 255 and body(a[3])[3] == 1)
check('set', body(a[4])[3] == 1)

# ---- the extended format
def extended(kind, cls=2, inst=0, content=b''):
    m = bytearray(message(kind, cls, inst)[:8])
    m[3] = 11
    return bytes(m) + len(content).to_bytes(2, 'big') + content


more = lambda x: x[10:-4]
a = run([extended(RESET), extended(UPLOAD)])
check('extended: header', a[0][2:4] == b'\x2f\x0b' and more(a[0]) == b'\0' and len(more(a[1])) == 2)
count = n16(more(a[1]))
a = run([extended(RESET), extended(UPLOAD)] + [extended(NEXT, content=b16(i)) for i in range(count + 1)])
ext, twice = {}, 0
for x in a[2:-1]:
    c = more(x)
    while c:
        twice += (n16(c, 2), n16(c, 4)) in ext
        ext[n16(c, 2), n16(c, 4)] = c[8:8 + n16(c)]
        c = c[8 + n16(c):]
mib = upload()
check('extended: the same entities', more(a[-1]) == b'' and not twice and count < 20 and ext.keys() == mib.keys())
check('extended: values', ext[257, 0].startswith(b'HG8240H5\0') and
      all(get(mib, *k).startswith(v[:4]) for k, v in ext.items()))
new = extended(CREATE, 268, 0x101, b16(0x101, 0x8001) + b'\3' + b16(0, 0) + b16(0, 0) + b'\0')
rows = b''.join((8 << 28 | v << 15).to_bytes(4, 'big') + b'\1' * 4 + (8 << 28 | v << 15).to_bytes(4, 'big') + b'\0' * 4 for v in (5, 7))
a = run([new, new, extended(GET, 268, 0x101, b16(0xe001)), extended(GET, 256, 0, b16(0xffff)), extended(DELETE, 268, 0x101),
         message(CREATE, 171, 1, b'\2' + b16(1)), extended(29, 171, 1, b16(0x0400) + rows), extended(GET, 171, 1, b16(0x0400)),
         extended(GET_NEXT, 171, 1, b16(0x0400, 0)), extended(SET, 256, 0, b16(0x8000) + b'ABCD'), extended(11, content=b'\0'),
         extended(12, content=b16(0)), message(GET, 2, 0, b16(0x8000))])
check('extended: create, the same again', more(a[0]) == b'\0\0\0' and a[1] == a[0])
check('extended: get', more(a[2]) == b'\x09\xe0\0' + b16(1, 0) + b16(0x101, 0x8001) + b'\3')
check('extended: a whole entity in one answer', n16(more(a[3]), 1) == 0xfff8 and len(more(a[3])) == 7 + 71)
check('extended: rows of a table', more(a[6]) == b'\0' and int.from_bytes(more(a[7])[7:], 'big') == 80 and
      rows[:16] in more(a[8]) and rows[16:] in more(a[8]) and len(more(a[8])) == 83)
check('extended: set of a read-only attribute', more(a[9]) == b'\x09' + b16(0, 0x8000))
check('extended: no alarms', more(a[10]) == b'\0\0' and more(a[11]) == b'')
check('extended: both count for the data sync', body(a[12])[3] == 4)
a = run([extended(18, 263, 0x8001)])
check('extended: test', len(a) == 2 and more(a[1])[:3] == body(run([message(18, 263, 0x8001)])[1])[:3] and len(more(a[1])) == 17)
check('extended: a short or wrong length', run([extended(GET, 256), extended(GET, 256, 0, b'\1'), extended(20, 7, 1)]) == [] and
      '' == ''.join(x.hex() for x in run([extended(GET_NEXT, 171, 1, b'\0\0')])))
data = bytes(range(251)) * 9
size = len(data).to_bytes(4, 'big')
parts = [data[i:i + 1000] for i in range(0, len(data), 1000)]
a = run([extended(19, 7, 1, b'\2' + size + b'\1' + b16(1))] + [extended(20, 7, 1, bytes([i]) + x) for i, x in enumerate(parts)] +
        [extended(21, 7, 1, crc(data).to_bytes(4, 'big') + size + b'\1' + b16(1))])
check('extended: an image is checked and not written', more(a[0]) == b'\0\2\1\0\1\0' and
      [more(x) for x in a[1:-1]] == [bytes([0, i]) for i in range(len(parts))] and more(a[-1]) == b'\0\1\0\1\0')

# ---- errors
a = run([message(GET, 65500), message(CREATE, 256), message(DELETE, 256), message(CREATE, 46, 1),
         message(SET, 256, 0, b16(0x8000) + b'ABCD'), message(GET, 262, 0x8000, b16(0xf000)),
         message(SET, 6, 0x10e, b16(0x0400) + b'\0'), message(GET, 6, 0x10e, b16(0x8000)),
         message(25, 256), message(16, 256), message(GET, 257, 0, b16(0xffff))])
check('unknown class: success by default', body(a[0])[:3] == b'\0\0\0' and 'class not known' in run.log)
check('own entities cannot be made or removed', [body(x)[0] for x in a[1:4]] == [2, 2, 2])
check('set of a read-only attribute: 9', body(a[4])[:5] == b'\x09' + b16(0, 0x8000))
check('get of an attribute that is not there', body(a[5])[:3] == b'\x09\xe0\0' and
      body(a[5])[28:] == b16(0x1000, 0))
check('set of a card that is not here: success, not stored', body(a[6])[0] == 0 and
      body(a[7])[0] == 5)
check('reboot refused by default', body(a[8])[0] == 2)
check('a type that no OLT sends', body(a[9])[0] == 2)
check('get with more than fits: the rest is named', body(a[10])[0] == 9 and
      n16(body(a[10]), 1) == 0xf800 and body(a[10])[28:] == b16(0x0003, 0x07fc))
a = run([message(GET, 256, 0, b16(0xe000))])    # 4, 14 and 8 bytes: one more than the room
check('get: 25 bytes of values, not 26', body(a[0])[:3] == b'\x09\xc0\0' and
      body(a[0])[28:] == b16(0, 0x2000))
counted = lambda a: body(a[-1])[3]
unknown = [message(CREATE, 65500, 1), message(SET, 65500, 1, b16(0x8000) + b'\1'), message(DELETE, 65500, 1)]
a = run([message(RESET)] + unknown + [message(GET, 2, 0, b16(0x8000))])
check('unknown class: create, set and delete, and each counts for the MIB data sync', [body(x)[0] for x in a[1:4]] == [0, 0, 0] and counted(a) == 3)
a = run([message(RESET), message(GET, 65500, 1, b16(0x8000)), message(18, 65500, 1), message(GET, 2, 0, b16(0x8000))])
check('unknown class: a get does not count, a test is refused', body(a[1])[0] == 0 and body(a[2])[0] == 4 and counted(a) == 0)
a = run([message(RESET)] + unknown + [message(GET, 65500), message(GET, 2, 0, b16(0x8000))], 'OMCI_FAKE_OK=off\n')
check('OMCI_FAKE_OK=off: 4, and nothing counts', [body(x)[0] for x in a[1:5]] == [4] * 4 and counted(a) == 0)
a = run([message(CREATE, 256), message(SET, 256, 0, b16(0x8000) + b'ABCD'), message(GET, 47, 77, b16(0x8000))])
check('a class that is known gets its real answer', [body(x)[0] for x in a] == [2, 9, 5])
a = run([message(GET, 370, 0, b16(0x8000)), message(GET, 350, 0, b16(0x8000))], 'OMCI_OLT=huawei\n')
check('a private class that is known, too', all(body(x)[:3] != b'\0\0\0' or body(x)[1:3] != b'\0\0' for x in a) and 'class not known' not in run.log)
a = run([message(25, 256)], 'OMCI_REBOOT=on\n')
check('reboot when allowed', body(a[0])[0] == 0 and 'reboot by the OLT' in run.log)
a = run([message(25, 256), message(25, 7)], 'OMCI_REBOOT=ack\n')
check('reboot acknowledged only', [body(x)[0] for x in a] == [0, 2] and 'reboot by the OLT' not in run.log)
image = [message(19, 7, 1, b'\x1f' + b16(0, 31)), message(20, 7, 1), message(21, 7, 1), message(22, 7, 1), message(23, 7, 1)]
check('OLT_SW_DOWNLOAD=reject: each step is refused', [body(x)[0] for x in run(image, 'OLT_SW_DOWNLOAD=reject\n')] == [2] * 5)

# ---- cards and private classes, whatever ONT it is
slots = lambda settings: {(c, i) for c, i in upload(settings) if c in (5, 6, 53, 141, 329, 340) or (c == 264 and i >> 8 != 1)}
check('OMCI_VEIP=off: an HGU without VEIP', not {(329, 0x601), (340, 0x601), (5, 0x106)} & slots('OMCI_VEIP=off\n') and (53, 0x201) in slots('OMCI_VEIP=off\n'))
check('OMCI_VEIP=on: an SFU with VEIP', {(329, 0x601), (5, 0x106)} <= slots('ONT_PRESET=eg8010gv6\nOMCI_VEIP=on\n'))
check('OMCI_VEIP=auto is the default', slots('OMCI_VEIP=auto\n') == slots('') and (329, 0x601) in slots(''))
s = slots('OMCI_VEIP_SLOT_ID=14\nOMCI_POTS_SLOT_ID=9\n')
check('slots of VEIP and phones', {(329, 0xe01), (340, 0xe01), (264, 0xe01), (5, 0x10e), (6, 0x10e), (53, 0x901), (53, 0x902), (141, 0x901), (5, 0x109)} <= s and
      not {(329, 0x601), (5, 0x106), (5, 0x102)} & s)
check('slots that are not usable: the default', slots('OMCI_VEIP_SLOT_ID=255\n') == slots('OMCI_VEIP_SLOT_ID=128\nOMCI_POTS_SLOT_ID=1\n') == slots(''))
s = slots('OMCI_VEIP_SLOT_ID=2\nOMCI_POTS_SLOT_ID=2\n')
check('VEIP and phones never in one slot', {(329, 0x201), (53, 0x301)} <= s and 'is the VEIP' in run.log)
check('OMCI_PRIVATE_ME=off: none', own_mib('OMCI_PRIVATE_ME=off\n') == set() and own_mib('') != set())
z = 'ONT_PRESET=f670l\n'
one = min(k for k in upload(z) if 240 <= k[0] < 256)
a = run([message(RESET), message(DELETE, *one), message(GET, *one, b16(0x8000)), message(GET, 2, 0, b16(0x8000)), message(RESET), message(GET, *one, b16(0x8000))], z)
check('ZTE: a private entity can be deleted, and is back after a reset', [body(x)[0] for x in a[1:3]] == [0, 5] and body(a[3])[3] == 1 and body(a[5])[0] == 0)

# ---- a bridge brings its parts
a = run([message(CREATE, 45, 1), message(CREATE, 47, 0x101, b16(1)), message(GET, 46, 1, b16(0x4000)),
         message(GET, 48, 0x101, b16(0x0000)), message(DELETE, 47, 0x101),
         message(GET, 48, 0x101, b16(0x0000)), message(GET, 46, 1, b16(0x4000))])
check('bridge and port with their parts', [body(x)[0] for x in a] == [0, 0, 0, 0, 0, 5, 0])

# ---- a table: class 171
rule = lambda vid, treat: ((0xf << 28 | 4096 << 15).to_bytes(4, 'big') +
                           (8 << 28 | vid << 15).to_bytes(4, 'big') + treat)
keep = (0x400f0000).to_bytes(4, 'big') + (500 << 3).to_bytes(4, 'big')
new = message(CREATE, 171, 0x101, b'\2' + b16(0x101))
size, part = message(GET, 171, 0x101, b16(0x0400)), lambda i: message(GET_NEXT, 171, 0x101, b16(0x0400, i))
a = run([new, size] + [message(SET, 171, 0x101, b16(0x0400) + rule(v, keep)) for v in (7, 5, 7)] +
        [size, part(0), part(1), part(2), part(3),
         message(SET, 171, 0x101, b16(0x0400) + rule(7, b'\xff' * 8)), size,
         message(GET_NEXT, 171, 0x102, b16(0x0400, 0))])
check('a new class 171 has 3 rows', n16(body(a[1]), 5) == 48)
check('rows: 5 and 7 added once each', n16(body(a[5]), 5) == 80)
rows = b''.join(body(x)[3:] for x in a[6:9])[:80]
check('rows are read back', rule(5, keep) in rows and rule(7, keep) in rows and
      rows.index(rule(5, keep)) < rows.index(rule(7, keep)) and body(a[9])[0] == 3)
check('a row is removed', body(a[10])[0] == 0 and n16(body(a[11]), 5) == 64)
check('next of another table: 3', body(a[12])[0] == 3)
many = [new] + [message(SET, 171, 0x101, b16(0x0400) + rule(v, keep)) for v in range(130)] + [size]
a = run(many)
check('a full table refuses', body(a[125])[0] == 0 and body(a[126])[:5] == b'\x09' + b16(0, 0x0400) and
      n16(body(a[-1]), 5) == 128 * 16)

# ---- an image is answered and not written
data = bytes(range(256)) * 4 + b'end'
parts = [data[i:i + 31].ljust(31, b'\0') for i in range(0, len(data), 31)]
total = len(data).to_bytes(4, 'big')
steps = lambda c: ([message(19, 7, 1, b'\x1f' + total + b'\1' + b16(1))] +
                   [message(20, 7, 1, bytes([i % 32]) + p, ar=0x40 if i % 32 == 31 or
                            i == len(parts) - 1 else 0) for i, p in enumerate(parts)] +
                   [message(21, 7, 1, c.to_bytes(4, 'big') + total + b'\1' + b16(1)),
                    message(GET, 7, 1, b16(0x7000)), message(22, 7, 1), message(23, 7, 1),
                    message(GET, 7, 1, b16(0x7000))])
a = run(steps(crc(data)))
check('image: each step is answered', [body(x)[0] for x in a] == [0] * len(a) and len(a) == 8)
check('image: active and committed in the MIB only', body(a[-1])[3:6] == b'\1\1\1' and
      'not written' in run.log)
a = run(steps(crc(data) ^ 1))
check('image: wrong CRC', body(a[3])[0] == 1 and body(a[4])[3:6] == b'\0\0\0' and body(a[5])[0] == 3)
# ---- the copy of it for the user
def kept():
    try:
        with open(PROC + '/info') as f:
            i = dict(l.split() for l in f)
    except FileNotFoundError:
        return None, None
    try:
        with open(PROC + '/image', 'rb') as f:
            return i, f.read()
    except FileNotFoundError:
        return i, None


def memory(kb):
    with open(PROC + '/meminfo', 'w') as f:
        f.write(f'MemTotal:       26744 kB\nMemAvailable:   {kb} kB\n')


memory(17000)
a = run(steps(crc(data)))
i, copy = kept()
check('image: a copy, exact', [body(x)[0] for x in a] == [0] * len(a) and copy == data and i['state'] == 'complete' and
      i['stored'] == '1' and i['crc'] == f'{crc(data):08x}' and i['size'] == str(len(data)))
check('image: only root reads the copy', os.stat(PROC + '/image').st_mode & 0o777 == 0o600 and not os.path.exists(PROC + '/part'))
run(steps(crc(data) ^ 1))
i, copy = kept()
check('image: no copy of a wrong one, and the one before is gone', copy is None and i['state'] == i['reason'] == 'invalid')
run([steps(crc(data))[0], message(RESET)])
check('image: not complete', kept()[1] is None and kept()[0]['state'] == 'incomplete')
run(steps(crc(data)), 'OLT_SW_DOWNLOAD=reject\n')
check('image: rejected, nothing changes', kept()[0]['state'] == 'incomplete')
memory(5000)
a = run(steps(crc(data)))
i, copy = kept()
check('image: no memory, the OLT gets the same answers', [body(x)[0] for x in a] == [0] * len(a) and copy is None and
      (i['state'], i['stored'], i['reason']) == ('complete', '0', 'memory'))
memory(17000)
# The OLT sends a window again: its last answer was lost, or a section was
s = steps(crc(data))
w = s[1:33]
run([s[0], *w, *w, *s[33:]])
check('image: a window that comes twice', kept()[1] == data)
a = run([s[0], *w[:5], *w[6:], *w, *s[33:]])
check('image: a window with a gap is refused and sent again', [body(x)[0] for x in a[:3]] == [0, 1, 0] and kept()[1] == data)
run([s[0], *w[:9], *w[8:], *s[33:]])
check('image: a section that comes twice', kept()[1] == data)
run([s[0], *w[:20], *w, *s[33:]])
check('image: a window that starts again', kept()[1] == data)
big = bytes(range(251)) * 9
run([extended(19, 7, 1, b'\2' + len(big).to_bytes(4, 'big') + b'\1' + b16(1))] + [extended(20, 7, 1, bytes([k]) + big[k * 1000:k * 1000 + 1000]) for k in range(3)] +
    [extended(21, 7, 1, crc(big).to_bytes(4, 'big') + len(big).to_bytes(4, 'big') + b'\1' + b16(1))])
check('image: extended format, a copy', kept()[1] == big)
check('image: the kind of a firmware', kept()[0]['kind'] == 'other')
plain, one = data, None
for data, kind in ((b'<?xml version="1.0"?><VoIPProfileSigned>' + b'x' * 1200, 'voip'), (b'<?xml version="1.0"?><a/>', 'xml'), (b'<?x', 'text'), (b'server=a\r\n\tb=c', 'text'), (b'server=a\0', 'other')):
    parts = [data[i:i + 31].ljust(31, b'\0') for i in range(0, len(data), 31)]
    total = len(data).to_bytes(4, 'big')
    run(steps(crc(data)))
    check(f'image: the kind of {kind}', kept()[1] == data and kept()[0]['kind'] == kind)
data = plain
parts = [data[i:i + 31].ljust(31, b'\0') for i in range(0, len(data), 31)]
total = len(data).to_bytes(4, 'big')
os.remove(PROC + '/meminfo')
check('image: never over the running one', body(run([message(19, 7, 0, b'\x1f' + total)])[0])[0] == 3)

# ---- recorded sessions. The lab OLT asks for the private class 65530
here = os.path.dirname(os.path.abspath(__file__))
for name, private in ('unifi', ()), ('lab', ()):
    with open(f'{here}/fixtures/omci-{name}.txt') as f:
        session = [bytes.fromhex(l.strip())[:40] for l in f if l[0] != '#']
    a = run(session + [sync, message(GET, 171, 0x0e01 if name == 'unifi' else 1, b16(0x0400))])
    a = [x for x in a if x[2] != 27]    # the results of the tests are extra
    check(f'{name}: each message has an answer', len(a) == len(session) + 2)
    done = [(s[2] & 31, n16(s, 4), body(x)[0]) for s, x in zip(session, a)
            if s[2] & 31 in (CREATE, SET, DELETE)]
    wrong = [d for d in done if d[2] and d[1] not in private]
    check(f'{name}: no create or set is refused {wrong}', not wrong)
    since = max([i for i, s in enumerate(session) if s[2] & 31 == RESET], default=-1)
    changes = sum(s[2] & 31 in (CREATE, SET, DELETE) and not body(x)[0]
                  for s, x in list(zip(session, a))[since + 1:])
    check(f'{name}: data sync', body(a[-2])[3] == changes % 255 and changes)
# the content of a message can be a password: only the class and the instance are logged
secret = b'Secret-pw'
run([message(CREATE, 148, 1), message(SET, 148, 1, b16(0x4000) + secret)])
check('no content in the log', '148/0x0001' in run.log and secret.decode() not in run.log and
      secret.hex() not in run.log)

# ---- the bridge that the MIB describes
def bridge(messages, settings=''):
    with open(tmp.name + '/settings', 'w') as f:
        f.write(settings)
    p = subprocess.run(COMMAND + ['-r', '-b', '-s', tmp.name + '/settings', '-p', PROC],
                       input='\n'.join(m.hex() for m in messages) + '\n', text=True,
                       capture_output=True, timeout=60)
    assert not p.returncode, p.stderr[-2000:]
    run.log = p.stderr
    run.out = p.stdout.splitlines()
    return [l for l in p.stdout.splitlines()
            if l.split()[0] in ('queue', 'up', 'down', 'cpu', 'scan', 'rule')]


def alloc_ids(*ids):
    with open(PROC + '/nijika_pon', 'w') as f:
        f.write('state O5\nserial TEST12345678\nalloc_ids ' + ' '.join(map(str, ids)) + '\n')


def recorded(name):
    with open(f'{here}/fixtures/omci-{name}.txt') as f:
        return [bytes.fromhex(l.strip())[:40] for l in f if l[0] != '#']


b = bridge(recorded('lab'))
check(f'lab: one GEM port, all frames as they are {b}', b == [
    'queue 0 alloc 257 weight 0', 'up 0 gem 257 queue 0', 'down gem 257',
    'down gem 4095 multicast',
    'rule up tag no vid -1 pri -1 keep flow 0', 'rule down tag no vid -1 pri -1 keep',
    'rule up tag yes vid -1 pri -1 keep flow 0', 'rule down tag yes vid -1 pri -1 keep'])
b = bridge(recorded('unifi'))
way = {l.split()[5]: b[[x.split()[:2] for x in b].index(['up', l.split()[-1]])].split()[3]
       for l in b if l.startswith('rule up')}
check(f'unifi: VLAN 500, 400 and 209 on their GEM ports {b}',
      way == {'500': '264', '400': '283', '209': '285'} and
      all(f'rule down tag yes vid {v} pri -1 keep' in b for v in way) and
      sum(l.startswith('rule') for l in b) == 6)


def service(vlans, fwd=0x10, mapper=None, table=(), uni=(10, 0x601, 11), weights=None):
    """A bridge with one UNI, a mapper and a filter. mapper: the GEM port of each priority"""
    mapper = mapper or [1] * 8
    m = [message(RESET), message(CREATE, 45, 1), message(CREATE, 47, 1, b16(1) + bytes([1, uni[2]]) +
         b16(uni[1])), message(CREATE, 171, 1, bytes([uni[0]]) + b16(uni[1]))]
    m += [message(SET, 171, 1, b16(0x0400) + row) for row in table]
    for g in sorted({x for x in mapper if x}):
        queue = 0x8000 + 8 * (g - 1)
        if weights:
            queue = 0x8000 + g - 1
            m.append(message(SET, 277, queue, b16(0x0100) + bytes([weights[g - 1]])))
        m += [message(SET, 262, 0x8000 + g - 1, b16(0x8000, 300 + g)),
              message(CREATE, 268, g, b16(1000 + g, 0x8000 if weights else 0x8000 + g - 1) + b'\3' +
                      b16(queue)),
              message(CREATE, 266, g, b16(g) + b'\5' + b16(1))]
    m += [message(CREATE, 130, 1, b16(0xffff, *[x or 0xffff for x in mapper], 0) + b'\1\0\0'),
          message(CREATE, 47, 2, b16(1) + bytes([2, 3]) + b16(1))]
    if fwd is not None:
        m.append(message(CREATE, 84, 2, b16(*vlans).ljust(24, b'\0') + bytes([fwd, len(vlans)])))
    return m


def row(pri, vid, treat, outer=15, kind=0):
    return ((outer << 28 | 4096 << 15).to_bytes(4, 'big') +
            (pri << 28 | vid << 15 | kind).to_bytes(4, 'big') + treat)


def treat(remove, pri=15, vid=0):
    return (remove << 30 | 15 << 16).to_bytes(4, 'big') + (pri << 16 | vid << 3 | 4).to_bytes(4, 'big')


rules = lambda *a, **k: [l[5:] for l in bridge(service(*a, **k)) if l.startswith('rule')]
drop = row(14, 4096, treat(3))

# ---- a UNI that the OLT locks, and a VEIP in another slot
lock = lambda v: message(SET, 11, 0x101, b16(0x0800) + bytes([v]))
lan = service([500], uni=(2, 0x101, 1))
count_rules = lambda b: sum(l.startswith('rule') for l in b)
full = count_rules(bridge(lan))
check('UNI lock: ignored by default', full > 0 and count_rules(bridge(lan + [lock(1)])) == full)
check('UNI lock: no service, and back after an unlock', count_rules(bridge(lan + [lock(1)], 'OMCI_UNI_LOCK=on\n')) == 0 and 'locked by the OLT' in run.log and
      count_rules(bridge(lan + [lock(1), lock(0)], 'OMCI_UNI_LOCK=on\n')) == full)
check('UNI lock: the VEIP keeps its service', count_rules(bridge(service([500]) + [lock(1)], 'OMCI_UNI_LOCK=on\n')) == count_rules(bridge(service([500]))) > 0)
check('the bridge finds the VEIP in its slot', bridge(service([500], uni=(10, 0xe01, 11)), 'OMCI_VEIP_SLOT_ID=14\n') == bridge(service([500])))

# ---- the Alloc-ID of a T-CONT that the OLT did not set
alloc_ids(300, 301, 302)
ask = [message(GET, 262, 0x8000 + i, b16(0x8000)) for i in range(4)]
ids = lambda a: [n16(body(x), 3) for x in a[-4:]]
setting = 'OMCI_TCONT_ALLOC_UNSET=ploam\n'
check('unset Alloc-ID: 0x00ff', ids(run(ask)) == [255] * 4)
check('unset Alloc-ID: that of PLOAM', ids(run(ask, setting)) == [300, 301, 302, 255])
check('unset Alloc-ID: one that the OLT set is taken', ids(run([message(SET, 262, 0x8001, b16(0x8000, 300))] + ask, setting)) == [301, 300, 302, 255])
check('unset Alloc-ID: in an upload', [get(upload(setting), 262, 0x8000 + i)[:2] for i in (0, 3)] == [b16(300), b16(255)])
check('unset Alloc-ID: the bridge is the same', bridge(recorded('lab'), setting) == bridge(recorded('lab')))
r = rules([500], table=[row(10 - 2, 7, treat(1, 8, 500)), row(15, 4096, treat(3))])
check(f'a VID is changed and changed back {r}', r[:2] == [
    'up tag yes vid 7 pri -1 set 500/-1 flow 0', 'down tag yes vid 500 pri -1 set 7/-1'])
r = rules([500], table=[row(15, 4096, treat(0, 3, 500)), row(8, 500, treat(3)), drop])
check(f'a discarded VID has no rule, untagged has one {r}', r == [
    'up tag no vid -1 pri -1 set 500/3 flow 0', 'down tag yes vid 500 pri -1 remove'])
r = rules([], fwd=0, table=[row(8, 600, treat(3))])
check(f'one VID is discarded, any other passes {r}', 'up tag yes vid 600 pri -1 discard' in r and
      r.index('up tag yes vid 600 pri -1 discard') < r.index('up tag yes vid -1 pri -1 keep flow 0'))
r = rules([500, 600], table=[drop])
check(f'the default discard does not stop the VLANs of the filter {r}', r == [
    f'{d} tag yes vid {v} pri -1 keep{f}' for v in (500, 600)
    for d, f in (('up', ' flow 0'), ('down', ''))])
check('the default discard without a filter stops tagged frames',
      not any('tag yes' in x for x in rules([], fwd=0, table=[drop])))
r = rules([500], mapper=[1, 1, 1, 1, 2, 2, 2, None], table=[drop])
check(f'two GEM ports by priority, one priority has none {r}',
      [x for x in r if x.startswith('up')] ==
      [f'up tag yes vid 500 pri {p} keep flow {int(p > 3)}' for p in range(7)])
r = rules([500], mapper=[None, 1] + [None] * 6, table=[drop])
check(f'one GEM port takes all priorities {r}', r[0] == 'up tag yes vid 500 pri -1 set 500/1 flow 0' and len(r) == 2)
r = rules([], fwd=0, table=[row(15, 4096, treat(0, 0, 9), kind=2), row(15, 4096, treat(3))])
check(f'PPPoE only: both EtherTypes {r}', r[:3] == [
    'up tag no vid -1 pri -1 type 8863 set 9/0 flow 0', 'down tag yes vid 9 pri -1 remove',
    'up tag no vid -1 pri -1 type 8864 set 9/0 flow 0'])
b = bridge(service([500], mapper=[1, 2, 3, 3, 3, 3, 3, 3], weights=[0, 0, 0]))
check(f'strict queues: the highest priority last {b[:6]}', b[:3] == ['queue %d alloc 301 weight 0' % i
      for i in range(3)] and [l.split()[-1] for l in b if l.startswith('up')] == ['2', '1', '0'])
on_lan2 = service([500], uni=(2, 0x102, 1))
has = lambda s='': [l for l in bridge(on_lan2, s) if l.startswith('rule')]
check('a service on LAN2 only: LAN2 is the host port', len(has()) >= 2 and any('up tag yes vid 500' in l for l in has()))
check('UNI_PORT names another LAN port: no rule', has('UNI_PORT=1\n') == [] and has('UNI_PORT=2\n') == has() and has('UNI_PORT=9\n') == has())


# Another ISP on the fibre of Unifi. LAN1 has a bridge and no way to the PON.
b = bridge(recorded('maxis'))
up = {l.split()[5] for l in b if l.startswith('rule up tag yes')}
check(f'a line of another ISP: the VLANs of LAN2 on the host port {b}', {'621', '821'} <= up and '500' in up and 'lan 2' in run.out)
b1 = bridge(recorded('maxis'), 'UNI_PORT=1\n')
check('the same with LAN1: only those of the VEIP', not {'621', '821'} & {l.split()[5] for l in b1 if l.startswith('rule up tag yes')} and 'lan 1' in run.out)
b = bridge(recorded('time'))
check(f'TIME, Huawei OLT: VLAN 499 and 140 with their tags on their GEM ports {b}', [l for l in b if not l.startswith(('queue', 'down'))] == [
    'up 0 gem 405 queue 0', 'up 1 gem 661 queue 1', 'rule up tag yes vid 140 pri -1 keep flow 0', 'rule down tag yes vid 140 pri -1 keep',
    'rule up tag yes vid 499 pri -1 keep flow 1', 'rule down tag yes vid 499 pri -1 keep'] and 'mode 15' in run.log)


def operation(up, tci, down, kind=0, me=0x101, to=0):
    """The line of TIME with another VLAN tagging operation"""
    m = [x for x in recorded('time') if n16(x, 4) != 78]
    return [l for l in bridge(m + [message(CREATE, 78, me, bytes([up]) + b16(tci) + bytes([down, kind]) + b16(to))]) if '499' in l]


plain = ['rule up tag yes vid 499 pri -1 keep flow 1', 'rule down tag yes vid 499 pri -1 keep']
r = operation(1, 499, 1)
check(f'78, one tag, taken off again {r}', r[0].startswith('rule up tag no vid -1 pri -1 set 499/0 flow 1') and 'rule down tag yes vid 499 pri -1 remove' in r and
      not any(l.startswith('rule down') and 'keep' in l for l in r))
check('78, by the bridge port, and by the pointer', operation(1, 499, 1, 3, 9, 3) == r == operation(1, 499, 1, 10, 9, 0x101))
check('78 of another port, and as it is: no change', operation(1, 499, 1, 3, 9, 7) == plain == operation(0, 0, 0))
r = operation(1, 499, 0)
check(f'78, one tag up, down as it is {r}', 'rule down tag yes vid 499 pri -1 keep' in r)
r = operation(2, 6 << 13 | 499, 1)
check(f'78, a tag before: only for frames without one {r}', r[0] == 'rule up tag no vid -1 pri -1 set 499/6 flow 1' and 'rule up tag yes vid 499 pri -1 keep flow 1' in r)
bridge(recorded('unifi'))
check('Unifi itself: LAN1', 'lan 1' in run.out)
bridge(recorded('lab'))
check('the lab line: LAN1', 'lan 1' in run.out)
b = bridge(recorded('maxis'), 'HALF_BRIDGE=on\nPPPOE_VLAN=621\n')
check('PPPoE of this unit on the VLAN of LAN2', any(l.startswith('cpu vlan 621') for l in b) and not any('vid 621' in l for l in b))
both = (service([500], table=[drop]) +
        [message(CREATE, 47, 9, b16(1) + b'\x09\x01' + b16(0x101)),
         message(CREATE, 171, 9, b'\2' + b16(0x101)),
         message(SET, 171, 9, b16(0x0400) + row(15, 4096, treat(0, 0, 500)))])
first = lambda s: [l for l in bridge(both, s) if l.startswith('rule down')]
check('VEIP first, or PPTP first', first('') == ['rule down tag yes vid 500 pri -1 keep'] and
      first('UNI_FIRST=pptp\n') == ['rule down tag yes vid 500 pri -1 remove'])
first('')
check('VEIP and PPTP disagree on a tag: a log line', 'VLAN 500: VEIP and PPTP' in run.log)
only84 = lambda *a, **k: [x for x in service(*a, **k) if not (
    n16(x, 4) == 171 or (n16(x, 4) == 47 and x[11] == 11))]
r = [l[5:] for l in bridge(only84([500, 600])) if l.startswith('rule')]
check(f'only a filter, no VEIP and no PPTP: its VLANs go to the host port {r}', r == [
    f'{d} tag yes vid {v} pri -1 keep{f}' for v in (500, 600)
    for d, f in (('up', ' flow 0'), ('down', ''))])
check('no VEIP, no PPTP and no filter: no rule',
      not any(l.startswith('rule') for l in bridge(only84([], fwd=None))))
mixed = service([500], table=[drop]) + [
    message(CREATE, 45, 2), message(CREATE, 47, 5, b16(2) + b'\5\3' + b16(1)),
    message(CREATE, 84, 5, b16(700).ljust(24, b'\0') + b'\x10\1')]
check('a VEIP with rules: a filter elsewhere adds none',
      not any('vid 700' in l for l in bridge(mixed)))
hb = 'HALF_BRIDGE=on\nPPPOE_VLAN=500\n'
b = bridge(recorded('lab'), hb)
check(f'PPPoE on the lab line: VLAN 500 to the CPU, the rest as before {b}',
      'cpu vlan 500 flow 0' in b and sum(l.startswith('rule') for l in b) == 4)
b = bridge(recorded('unifi'), hb)
check(f'PPPoE on the Unifi line: flow of VLAN 500, 400 and 209 stay {b}',
      'cpu vlan 500 flow 0' in b and not any('vid 500' in l for l in b) and
      sum('vid 400' in l or 'vid 209' in l for l in b) == 4)
b = bridge(service([400], table=[drop]), hb)
check('PPPoE on a VLAN that the OLT does not have: a log line, the bridge stays',
      not any(l.startswith('cpu') for l in b) and len(b) == 5 and 'no way for VLAN 500' in run.log)
def search(session, settings, vlan):
    with open(PROC + '/scan_vlan', 'w', encoding='ascii') as f:
        f.write(f'VLAN={vlan}\n')
    out = bridge(session, settings)
    os.unlink(PROC + '/scan_vlan')
    return out


plain, with_it = bridge(recorded('unifi'), hb), search(recorded('unifi'), hb, 400)
check('a search beside the session: only one more line', [l for l in with_it if not l.startswith('scan')] == plain and
      [l for l in with_it if l.startswith('scan')] == [next('scan vlan 400 flow ' + l.split('flow ')[1] for l in plain if l.startswith('rule up tag yes vid 400'))])
check('a search on the VLAN of the session, and on one that the OLT does not have: none', search(recorded('unifi'), hb, 500) == plain and search(recorded('unifi'), hb, 77) == plain)
b = search(recorded('lab'), '', 209)
check('a search without a session', 'scan vlan 209 flow 0' in b and not any(l.startswith('cpu') for l in b))
b = bridge(recorded('unifi'), 'OMCI_FWDOP=0xe103:0x01\n')
check('OMCI_FWDOP: no tagged frame on that port, the others stay', not any('vid 400' in l for l in b) and any('vid 500' in l for l in b) and any('vid 209' in l for l in b))
b = bridge(recorded('time'), 'OMCI_FWDOP=0x0002:0x02,0x9999:0x00\n')
check(f'OMCI_FWDOP: all tagged frames {b}', 'rule up tag yes vid -1 pri -1 keep flow 1' in b)
# The priority of a VLAN on its way up
plain = bridge(recorded('unifi'))
check(f'P-bit of a known ISP {run.out}', any(l.startswith('rule up tag yes vid 400 pri -1 set 400/4') for l in plain) and 'mark 400 4 Unifi' in run.out and sum('set ' in l for l in plain) == 1)
b = bridge(service([400, 500]))
check(f'P-bit: VLAN 400 of another ISP stays {b}', not any('set ' in l for l in b) and not any(l.startswith('mark') for l in run.out))
check('P-bit: nothing for the ISP of the other recordings', not any(' Unifi' in l for n in ('maxis', 'time', 'lab') for l in (bridge(recorded(n)), run.out)[1]))
b = bridge(recorded('unifi'), 'VLAN_PBIT=400:2\n')
check(f'VLAN_PBIT: only the rule up of that VLAN {b}', [l for l in b if l not in plain] ==
      [l.replace('400/4', '400/2') for l in plain if l.startswith('rule up tag yes vid 400')] and len(b) == len(plain) and 'mark 400 2 setting' in run.out)
b = bridge(recorded('unifi'), hb + 'VLAN_PBIT=400:4,500:6\n')
check('VLAN_PBIT on the VLAN of the session: the session stays', [l for l in b if l.startswith('cpu')] == [l for l in bridge(recorded('unifi'), hb) if l.startswith('cpu')] != [] and
      not any('vid 500' in l for l in b))
b = bridge(recorded('lab'), 'VLAN_PBIT=400:4\n')
check(f'VLAN_PBIT: an OLT that names no VLAN {b}', b.index('rule up tag yes vid 400 pri -1 set 400/4 flow 0') < b.index('rule up tag yes vid -1 pri -1 keep flow 0'))
b = bridge(service([400], mapper=[1, 1, 1, 1, 2, 2, 2, 2]), 'VLAN_PBIT=400:4\n')
up = [l for l in b if l.startswith('rule up')]
gem = {l.split()[1]: l.split()[3] for l in b if l.startswith('up ')}
check(f'VLAN_PBIT names the GEM port too {b}', len(up) == 1 and ' set 400/4 ' in up[0] and gem[up[0].split()[-1]] == '1002')
# Without a setting: the one priority that the OLT has a place for
only5 = [0, 0, 0, 0, 0, 1, 0, 0]
ups = lambda m, s='': [l for l in bridge(m, s) if l.startswith('rule up')]
check(f'P-bit: a mapper with one priority names it {[l for l in run.out if "rule" in l]}', ups(service([500], mapper=only5)) == ['rule up tag yes vid 500 pri -1 set 500/5 flow 0'])
check(f'P-bit: a mapper with all or with two priorities names none {[l for l in run.out if "rule" in l]}', ups(service([500])) == ups(service([500], mapper=[1, 0, 0, 0, 0, 1, 0, 0])) == ['rule up tag yes vid 500 pri -1 keep flow 0'])
check(f'P-bit: a filter with one priority names it {[l for l in run.out if "rule" in l]}', ups(service([5 << 13 | 500], fwd=0x14)) == ['rule up tag yes vid 500 pri -1 set 500/5 flow 0'])
b = ups(service([5 << 13 | 500, 500], fwd=0x14))
check(f'P-bit: a filter with two priorities names none {[l for l in run.out if "rule" in l]}', len(b) == 2 and all('keep' in l for l in b))
b = ups(service([5 << 13 | 500], fwd=0x14, mapper=[0, 0, 0, 1, 0, 0, 0, 0]))
check(f'P-bit: filter and mapper do not agree {[l for l in run.out if "rule" in l]}', all('set' not in l for l in b))
check(f'P-bit: the setting comes first {[l for l in run.out if "rule" in l]}', ups(service([500], mapper=only5), 'VLAN_PBIT=500:3\n') == ['rule up tag yes vid 500 pri -1 set 500/3 flow 0'])
b = ups(service([500], mapper=only5, table=[row(8, 500, treat(1, 2, 500)), drop]))
check(f'P-bit: a rule of the OLT comes first {[l for l in run.out if "rule" in l]}', b == ['rule up tag yes vid 500 pri -1 set 500/2 flow 0'])
second = [message(CREATE, 268, 9, b16(1009, 0x8000) + b'\3' + b16(0x8000)), message(CREATE, 266, 9, b16(9) + b'\5' + b16(2)),
          message(CREATE, 130, 2, b16(0xffff, 9, *[0xffff] * 7, 0) + b'\1\0\0'), message(CREATE, 47, 3, b16(1) + bytes([3, 3]) + b16(2)),
          message(CREATE, 84, 3, b16(500).ljust(24, b'\0') + bytes([0x10, 1]))]
b = ups(service([500], mapper=only5) + second)
check(f'P-bit: two ports for one VLAN, the priority of the router chooses {[l for l in run.out if "rule" in l]}', all('set' not in l for l in b) and b)
b = bridge(service([500, 400], mapper=only5), hb)
check(f'P-bit: the session on such a VLAN {[l for l in run.out if "rule" in l]}', any(l.startswith('cpu vlan 500') for l in b) and 'rule up tag yes vid 400 pri -1 set 400/5 flow 0' in b)
check('VLAN_PBIT that is not right: no effect', bridge(recorded('unifi'), 'VLAN_PBIT=400:9,0:4,x\n') == plain)
check('OMCI_FWDOP that is not right: no effect', bridge(recorded('unifi'), 'OMCI_FWDOP=0xe103:0x77,x\n') == bridge(recorded('unifi')))
check('without the role no VLAN goes to the CPU',
      not any(l.startswith('cpu') for l in bridge(recorded('unifi'), 'PPPOE_VLAN=500\n')))
alloc_ids(700, 301, 800)
unset = service([500], mapper=[1, 2, 3, 3, 3, 3, 3, 3])
unset = [x for x in unset if not (n16(x, 4) == 262 and n16(x, 6) != 0x8000)]
b = bridge(unset)
check(f'T-CONTs without a value take the Alloc-IDs of PLOAM in order {b[:3]}',
      [l.split()[3] for l in b[:3]] == ['301', '700', '800'])

# ---- rubbish: no crash, and each answer is well formed (checked in run())
import random
random.seed(1)
kinds = [RESET, UPLOAD, NEXT, CREATE, DELETE, SET, GET, GET_NEXT, 18, 19, 20, 21, 22, 23, 28]
classes = [int(x) for x in re.findall(r'^\t\{ (\d+), BY', open(here + '/../src/omcid/me.c').read(), re.M)]
check('classes of me.c', len(classes) > 50)
bridge([message(random.choice(kinds[3:] if i % 500 else kinds), random.choice(classes),
             random.choice([0, 1, 0x101, 0x601, 0x8000, 0x8001]), random.randbytes(32),
             tci=random.randrange(65536)) for i in range(20000)])

print(f'omcid: {passed} passed, {failed} failed')
sys.exit(failed > 0)
