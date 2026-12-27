#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
# SPDX-FileCopyrightText: 2026 Anime4000, ryukura (https://github.com/ryukora)
"""tools/boot-test.py against a U-Boot and a kernel that are only text on a pty."""
import os
import pty
import subprocess
import sys
import tempfile
import threading
import time

TOOL = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'tools', 'boot-test.py')
STATE = 'root=31:5 services=yes settings=yes watchdog=yes faults=0'


def crc16(data):    # the bitwise way, the tool has its own
    crc = 0
    for bit in ''.join(f'{b:08b}' for b in data) + '0' * 16:
        crc = crc << 1 | int(bit)
        if crc >> 16:
            crc ^= 0x11021
    return crc


def receive(fd, say):
    """loady: refuses packet 2 once. Gives the file."""
    def get(n):
        b = b''
        while len(b) < n:
            b += os.read(fd, n - len(b))
        return b
    size, data, refused = None, b'', False
    say('## Ready for binary (ymodem) download ...\nC')
    while True:
        kind = get(1)[0]
        if kind == 4:
            os.write(fd, b'\x06C')
            continue
        number, inverse = get(2)
        body = get(1024 if kind == 2 else 128)
        good = number + inverse == 255 and crc16(body) == int.from_bytes(get(2), 'big')
        if number == 2 and not refused:
            good, refused = False, True
        os.write(fd, b'\x06' if good else b'\x15')
        if not good:
            continue
        if size is None:
            size = int(body.split(b'\0')[1])
            os.write(fd, b'C')
        elif number == 0 and not any(body):
            say('\n9601D# ')
            return data[:size]
        else:
            data += body


def unit(fd, boots, sent):
    def say(s):
        os.write(fd, s.replace('\n', '\r\n').encode())

    def line():
        b = b''
        while not b.endswith(b'\r'):
            b += os.read(fd, 1)
        return b.decode()

    try:
        for kind in boots + ['last']:
            say('\nU-Boot 2011.12\nHit any key to stop autoboot:  5 ')
            if kind == 'last':
                return
            while os.read(fd, 1) != b' ':
                pass
            say('\n9601D# ')
            cmd = line()
            if cmd.startswith('loady'):
                sent.append(receive(fd, say))
                cmd = line()
                say(cmd + '\n   Verifying Checksum ... '
                    + ('Bad\n' if kind == 'bad ram' else 'OK\n') + '9601D# ')
                if kind == 'bad ram':
                    continue
                cmd = line()
            sent.append(cmd)
            say(cmd + '\nStarting kernel ...\n')
            if kind == 'hang':
                continue  # the watchdog: U-Boot again
            t0 = time.monotonic()
            state = STATE if kind != 'fault' else STATE.replace('faults=0', 'faults=1')
            say(f'[    2.000000] boottest: state {state}\n')
            for i in range(3):
                t = (time.monotonic() - t0) * (1.01 if kind == 'slow clock' else 1)
                say(f'[ {2 + t:.6f}] boottest: clock {2 + t:.2f}\n')
                if i < 2:
                    time.sleep(0.4 if 'clock' in kind else 0.01)
            say('[    5.000000] boottest: end\n')
    except OSError:
        pass


def run(boots, seconds=3, more=()):
    a, b = pty.openpty()
    sent = []
    p = subprocess.Popen([sys.executable, TOOL, '--dev', os.ttyname(b), '--log', os.devnull,
                          '--count', str(len(boots)), '--time', str(seconds), '--ppm', '5000',
                          '--wait', '10', *more], stdout=subprocess.PIPE, text=True)
    p.stdout.readline()
    threading.Thread(target=unit, args=(a, boots, sent), daemon=True).start()
    out = p.communicate(timeout=50)[0]
    return p.returncode, out, sent


def check(name, ok, out):
    print(('ok    ' if ok else 'FAIL  ') + name + ('' if ok else '\n' + out))
    return ok


def main():
    rc, out, sent = run(['good'] * 3)
    ok = check('boot tool: good boots', rc == 0 and '3 of 3' in out, out)
    ok &= check('boot tool: the command for U-Boot', all(
        'run en_wdt; bootm ${img0_kernel}' in s and '${mtdparts0} nijika.boottest=3;' in s
        and 'save' not in s for s in sent) and len(sent) == 3, repr(sent))
    rc, out, _ = run(['good', 'hang', 'good'])
    ok &= check('boot tool: a hang is found, the next boot is read',
                rc == 1 and 'boot 2: reset before the report' in out and '2 of 3' in out, out)
    rc, out, _ = run(['fault'])
    ok &= check('boot tool: a fault in the report', rc == 1 and 'faults=1' in out, out)
    rc, out, _ = run(['clock'], 60)
    ok &= check('boot tool: a correct clock', rc == 0 and 'ppm' in out, out)
    rc, out, _ = run(['slow clock'], 60)
    ok &= check('boot tool: a wrong clock', rc == 1 and 'clock is off' in out, out)
    with tempfile.NamedTemporaryFile() as f:
        kernel = os.urandom(5000)
        f.write(kernel)
        f.flush()
        rc, out, sent = run(['good'], more=['--ram', f.name])
        ok &= check('boot tool: a kernel to the RAM', rc == 0 and sent[0] == kernel and
                    'bootm 81000000' in sent[1], out + repr(sent[1:]))
        rc, out, sent = run(['bad ram'], more=['--ram', f.name])
        ok &= check('boot tool: a wrong checksum in the RAM does not start', rc == 1 and
                    len(sent) == 1 and 'checksum' in out, out + repr(sent[1:]))
    return not ok


if __name__ == '__main__':
    sys.exit(main())
