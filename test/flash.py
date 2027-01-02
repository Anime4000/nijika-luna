#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
# SPDX-FileCopyrightText: 2026 Anime4000, ryukura (https://github.com/ryukora)
"""Boot slots, the U-Boot environment and the firmware update: test/flash.py <nijika command...>

The flash is the files of flash_files.py. With NIJIKA_TEST=--test-build the program can stop
after each step of a write, as at a power cut."""
import atexit
import json
import os
import re
import shutil
import socket
import struct
import subprocess
import sys
import tempfile
import time
import zlib

import flash_files as ff

NIJIKA = sys.argv[1:]
here = os.path.dirname(os.path.abspath(__file__))
tmp = tempfile.TemporaryDirectory()
R = tmp.name + '/r'
os.environ['NIJIKA'] = ' '.join(os.path.abspath(a) if os.path.exists(a) else a for a in NIJIKA)    # nv runs in another directory
passed = failed = 0
NUM = {name: i for i, (name, _) in enumerate(ff.PARTS)}


def check(name, ok, more=''):
    global passed, failed
    if ok:
        passed += 1
    else:
        failed += 1
        print('FAIL ', name, str(more)[:500])


def cli(*args, **env):
    p = subprocess.run(NIJIKA + ['-R', R, *args], capture_output=True, text=True, timeout=60, env={**os.environ, **env}, check=False)
    return p.returncode, p.stdout, p.stderr


def unit(run=0, values=None, marks=(0, 1)):
    shutil.rmtree(R, ignore_errors=True)
    shutil.copytree(here + '/fixtures/web', R)
    os.makedirs(R + '/usr/libexec/nijika')
    shutil.copy(here + '/../image/fwu.sh', R + '/usr/libexec/nijika/')
    os.makedirs(R + '/etc/config/nijika', exist_ok=True)
    os.makedirs(R + '/var/tmp', exist_ok=True)
    with open(R + '/etc/shadow', 'w', encoding='ascii') as f:
        f.write('root::0:0:99999:7:::\n')
    ff.make(R, values, marks)
    with open(R + '/proc/cmdline', 'w', encoding='ascii') as f:
        f.write(f'root=31:9 x root=31:{5 + 2 * run}\n')


def part(name, data=None):
    p = f'{R}/dev/mtd{NUM[name]}'
    if data is not None:
        with open(p, 'wb') as f:
            f.write(data)
    with open(p, 'rb') as f:
        return f.read()


def uboot():
    """The copy that U-Boot uses, by its rule. None: it has none and takes its built-in values"""
    good = []
    for i, name in enumerate(('env', 'env2')):
        b = part(name)
        crc, mark = struct.unpack('>IB', b[:5])
        if len(b) == 8192 and crc == zlib.crc32(b[5:]):
            good.append((mark, -i, b[5:]))
    if not good:
        return None
    text = max(good)[2]
    return dict(p.decode().split('=', 1) for p in text[:text.index(b'\0\0')].split(b'\0'))


def flash_state():
    return [part(n) for n in ('boot', 'config', 'k0', 'r0', 'k1', 'r1')]


# ---- the environment
unit()
check('nv getenv', cli('nv', 'getenv', 'sw_commit') == (0, 'sw_commit=0\n', ''))
check('nv getenv: a key that is not there', cli('nv', 'getenv', 'sw_comm') == (0, '', ''))
before = part('env'), part('env2')
for args in (['sw_tryactive', '3'], ['sw_tryactive', ''], ['sw_tryactive', '01'], ['sw_commit', '1'], ['bootcmd', 'x'], ['sw_tryactive']):
    check(f'nv setenv {args}: refused', cli('nv', 'setenv', *args)[0] == 2 and before == (part('env'), part('env2')))
STARTS = {'env2 in use': (0, 1), 'env in use': (1, 0), 'both the same': (0, 0), 'both marked': (1, 1), 'env bad': 'env', 'env2 bad': 'env2'}
for name, start in STARTS.items():
    cuts = range(8) if '--test-build' in os.environ.get('NIJIKA_TEST', '') else [1000]
    for cut in cuts:
        unit(marks=start if isinstance(start, tuple) else (1, 1))
        if isinstance(start, str):
            part(start, b'\xff' * 8192)
        rest = flash_state()
        rc, _, e = cli('nv', 'setenv', 'sw_tryactive', '1', NIJIKA_CUT=str(cut))
        u = uboot()
        want = {**ff.BASE, 'sw_tryactive': '1'}
        ok = u == want if rc == 0 else rc == 99 and u in (ff.BASE, want)
        check(f'{name}, power cut after step {cut}', ok and rest == flash_state(), (rc, e, u))
        if rc == 99:    # and the next try works on what is left
            check(f'{name}, again after step {cut}', cli('nv', 'setenv', 'sw_tryactive', '1')[0] == 0 and uboot() == want, uboot())
    check(f'{name}: all steps were cut' if len(cuts) > 1 else f'{name}: written', rc == 0)
unit()
part('env', b'\xff' * 8192)
part('env2', b'\xff' * 8192)
check('no good copy: nothing is written', cli('nv', 'setenv', 'sw_tryactive', '1')[0] == 1 and part('env') == b'\xff' * 8192 == part('env2'))
unit(values={'long': 'x' * 8080})
check('no room: nothing is written', cli('nv', 'setenv', 'sw_tryactive', '1')[0] == 0 or uboot()['long'] == 'x' * 8080)

# ---- slots
unit()
rc, out, _ = cli('flash')
check('list', rc == 0 and 'Slot 0  nijika-r00-000000-preview' in out and 'running committed' in out and 'Slot 1  Linux Kernel Image' in out, out)
check('switch: one start of the other slot', cli('flash', 'switch')[0] == 0 and uboot() == {**ff.BASE, 'sw_tryactive': '1'}, uboot())
unit(run=0, values={'sw_commit': '1'})
check('a trial, back to the committed slot: no trial of that', cli('flash', 'switch')[0] == 0 and uboot() == {**ff.BASE, 'sw_commit': '1'}, uboot())
out = cli('flash')[1]
check('list in a trial, as /etc/init.d/commit reads it', re.search(r'^Slot 0  .* running$', out, re.M) and re.search(r'^Slot 1  .* committed$', out, re.M) and ' running committed' not in out, out)
check('commit of the running slot', cli('flash', 'commit')[0] == 0 and uboot() == ff.BASE, uboot())
for name, data in (('erased', b'\xff' * 0x14c000), ('one wrong byte', part('k1')[:5000] + b'?' + part('k1')[5001:])):
    unit()
    part('k1', data)
    check(f'switch: kernel {name}', cli('flash', 'switch')[0] == 1 and uboot() == ff.BASE, uboot())
unit()
part('r1', b'\xff' * 0x274000)
check('switch: no rootfs', cli('flash', 'switch')[0] == 1 and uboot() == ff.BASE)

# ---- images
FILE = tmp.name + '/new.image'
KERNEL, ROOTFS = ff.uimage('Linux 6.18.71 nijika', b'new kernel' * 100000), ff.squashfs(900000)


def update(data):
    with open(FILE, 'wb') as f:
        f.write(data)
    return cli('flash', 'update', FILE)


for run in (0, 1):
    unit(run=run, values={'sw_commit': str(run)})
    keep = [part(n + str(run)) for n in 'kr']
    r = update(ff.image())
    other = str(1 - run)
    check(f'update from slot {run}', r[0] == 0 and part('k' + other).startswith(KERNEL) and part('r' + other).startswith(ROOTFS) and keep == [part(n + str(run)) for n in 'kr'], r)
    check('update: the slot that starts is the same, the file of the user stays', uboot()['sw_tryactive'] == '2' and uboot()['sw_commit'] == str(run) and os.path.exists(FILE))
    check('update: nothing of the file was executed', not os.path.exists(R + '/var/was_run') and not os.path.exists(R + '/was_run'))
good = ff.image()
for name, data in (('a wrong rootfs', ff.image(spoil='rootfs')), ('a wrong kernel', ff.image(spoil='uImage')), ('another board', ff.image('nijika-luna-test-1-z110')),
                   ('no kernel', ff.image(leave=('uImage',))), ('no checksums', ff.image(leave=('md5.txt',))), ('a short file', good[:len(good) // 2]),
                   ('no image', b'<html>' * 1000), ('an empty file', b''), ('a kernel too long', ff.image(kernel=ff.uimage('x', b'k' * 0x14c000)))):
    unit()
    rest = flash_state()
    r = update(data)
    check(f'refused: {name}', r[0] == 1 and rest == flash_state() and uboot() == ff.BASE, r)
unit(values={'sw_commit': '1'})
rest = flash_state()
check('refused: the running slot is a trial', update(good)[0] == 1 and rest == flash_state())

# ---- by the web server
unit()
os.makedirs(R + '/www', exist_ok=True)
with socket.socket() as s:
    s.bind(('127.0.0.1', 0))
    PORT = s.getsockname()[1]
ME = f'127.0.0.1:{PORT}'
webd = subprocess.Popen(NIJIKA + ['webd', '-R', R, '-l', ME, '-w', R + '/www'])
atexit.register(webd.kill)    # also when this script fails: the caller waits for the end of its output
cookie = ''


def connect():
    for _ in range(100):
        try:
            return socket.create_connection(('127.0.0.1', PORT), 10)
        except ConnectionRefusedError:
            time.sleep(.05)
    raise SystemExit('no webd')


def head(method, path, length, extra=None):
    h = {'Host': ME, 'Origin': 'http://' + ME, 'X-Nijika': '1', 'Cookie': cookie, 'Content-Length': str(length), **(extra or {})}
    return (f'{method} {path} HTTP/1.1\r\n' + ''.join(f'{k}: {v}\r\n' for k, v in h.items() if v is not None) + '\r\n').encode()


def ask(method, path, body=b'', extra=None, steps=None):
    out = b''
    with connect() as c:
        try:
            data = head(method, path, len(body), extra) + body
            for i in range(0, len(data), steps or len(data)):
                c.sendall(data[i:i + (steps or len(data))])
        except (ConnectionResetError, BrokenPipeError):
            pass
        try:
            while (b := c.recv(65536)):
                out += b
        except ConnectionResetError:
            pass
    return (int(out.split()[1]) if out else 0), out


def state():
    return json.loads(ask('GET', '/api/flash')[1].split(b'\r\n\r\n', 1)[1])


def wait(*ends):
    for _ in range(300):
        s = state()['job']
        if s['state'] in ends:
            return s
        time.sleep(.1)
    return s


check('upload: not without a session', ask('POST', '/api/firmware', b'x' * 5000)[0] == 401 and ask('GET', '/api/flash')[0] == 401)
cookie = ask('POST', '/api/login', b'username=root&password=')[1].split(b'Set-Cookie: ')[1].split(b';')[0].decode()
j = state()
check('state', j['running'] == j['committed'] == 0 and j['next'] == -1 and j['refused'] is None and j['job']['state'] == 'none' and [s['valid'] for s in j['slots']] == [True, True], j)
check('auto_commit is false for dev', j['auto_commit'] is False)
with open(R + '/etc/nijika-release', encoding='ascii') as x:
    release = x.read()
with open(R + '/etc/nijika-release', 'w', encoding='ascii') as x:
    x.write(re.sub('variant=.*\n', '', release) + 'variant=oem\n')
check('auto_commit is true for oem', state()['auto_commit'] is True)
fine = {}
for i in (1, 2):
    with open(f'{R}/dev/mtd{i}', 'rb') as x:
        fine[i] = x.read()
    with open(f'{R}/dev/mtd{i}', 'r+b') as x:
        x.write(b'\0' * 64)
a = ask('POST', '/api/developer', b'enabled=on&agree=yes')
check('Developer Options: an environment that is not valid is not written', a[0] == 409 and b'environment invalid' in a[1] and b'"enabled":false' in ask('GET', '/api/developer')[1], a)
for i in (1, 2):
    with open(f'{R}/dev/mtd{i}', 'wb') as x:
        x.write(fine[i])
with open(R + '/etc/nijika-release', 'w', encoding='ascii') as x:
    x.write(release)
check('partitions', [(p['name'], p['size']) for p in j['partitions']] == ff.PARTS and j['partitions'][-1]['offset'] + 0x274000 == 8 << 20)
rest = flash_state()
for name, extra in (('no mark', {'X-Nijika': None}), ('another origin', {'Origin': 'http://evil.example'})):
    check('upload: ' + name, ask('POST', '/api/firmware', b'x' * 100, extra)[0] == 403)
check('upload: too long', ask('POST', '/api/firmware', b'x', {'Content-Length': str(5 << 20)})[0] == 413 and ask('POST', '/api/firmware', b'')[0] == 413)
check('write: no image yet', ask('POST', '/api/flash/write')[0] == 409)
c = connect()    # one that ends in the middle, and a second one beside it
c.sendall(head('POST', '/api/firmware', len(good)) + good[:300000])
time.sleep(.5)
check('upload: one at a time', os.path.exists(R + '/var/tmp/firmware.image') and ask('POST', '/api/firmware', good[:1000])[0] == 409 and ask('POST', '/api/flash/switch')[0] == 409)
c.close()
time.sleep(.5)
check('upload: a part of a file does not stay', not os.path.exists(R + '/var/tmp/firmware.image'))
check('upload: a wrong image', ask('POST', '/api/firmware', ff.image(spoil='rootfs'))[0] == 200 and (s := wait('refused', 'checked'))['state'] == 'refused' and any('checksum' in x for x in s['lines']), s)
check('write: not after that', ask('POST', '/api/flash/write')[0] == 409 and rest == flash_state())
check('upload: the image, in pieces', ask('POST', '/api/firmware', good, steps=1000)[0] == 200 and (s := wait('refused', 'checked'))['state'] == 'checked' and any('nijika-luna-test-000000-new-m110' in x for x in s['lines']), s)
check('the check writes nothing', rest == flash_state() and uboot() == ff.BASE)
check('write', ask('POST', '/api/flash/write')[0] == 200 and (s := wait('written', 'failed'))['state'] == 'written' and part('k1').startswith(KERNEL) and part('r1').startswith(ROOTFS), s)
check('write: only the other slot, and it does not start by itself', rest[:4] == flash_state()[:4] and uboot() == ff.BASE and not os.path.exists(R + '/var/tmp/firmware.image'))
check('write: not a second time', ask('POST', '/api/flash/write')[0] == 409)
check('switch', ask('POST', '/api/flash/switch')[0] == 200 and uboot()['sw_tryactive'] == '1' and state()['next'] == 1)
webd.terminate()
check('webd ends without a fault', webd.wait(10) in (-15, 143), webd.returncode)
print(f'flash: {passed} passed, {failed} failed')
sys.exit(failed > 0)
