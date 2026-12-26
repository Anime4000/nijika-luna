#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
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
check('extended format: no answer', run([bytes(bad)]) == [])
check('an answer is not answered', run([message(GET, ar=0x60)]) == [])

# ---- identity and shape
mib = upload()
get = lambda m, c, i=0: b''.join(m[c, i][k] for k in sorted(m[c, i], reverse=True))
check('default: HG8240H, HWTC', get(mib, 257).startswith(b'HG8240H\0') and
      get(mib, 256).startswith(b'HWTC'))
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

# ---- errors
a = run([message(GET, 351), message(CREATE, 256), message(DELETE, 256), message(CREATE, 46, 1),
         message(SET, 256, 0, b16(0x8000) + b'ABCD'), message(GET, 262, 0x8000, b16(0xf000)),
         message(SET, 6, 0x10e, b16(0x0400) + b'\0'), message(GET, 6, 0x10e, b16(0x8000)),
         message(25, 256), message(16, 256), message(GET, 257, 0, b16(0xffff))])
check('unknown class: 4', body(a[0])[0] == 4)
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
a = run([message(25, 256)], 'OMCI_REBOOT=on\n')
check('reboot when allowed', body(a[0])[0] == 0 and 'reboot by the OLT' in run.log)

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
check('image: never over the running one', body(run([message(19, 7, 0, b'\x1f' + total)])[0])[0] == 3)

# ---- recorded sessions. The lab OLT asks for a private class and goes on without it
here = os.path.dirname(os.path.abspath(__file__))
for name, private in ('unifi', ()), ('lab', (65530,)):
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

# ---- rubbish: no crash, and each answer is well formed (checked in run())
import random
random.seed(1)
kinds = [RESET, UPLOAD, NEXT, CREATE, DELETE, SET, GET, GET_NEXT, 18, 19, 20, 21, 22, 23, 28]
classes = [int(x) for x in re.findall(r'^\t\{ (\d+), BY', open(here + '/../src/omcid/me.c').read(), re.M)]
check('classes of me.c', len(classes) > 50)
run([message(random.choice(kinds[3:] if i % 500 else kinds), random.choice(classes),
             random.choice([0, 1, 0x101, 0x601, 0x8000, 0x8001]), random.randbytes(32),
             tci=random.randrange(65536)) for i in range(20000)])

print(f'omcid: {passed} passed, {failed} failed')
sys.exit(failed > 0)
