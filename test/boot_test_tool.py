#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""tools/boot-test.py against a U-Boot and a kernel that are only text on a pty."""
import os
import pty
import subprocess
import sys
import threading
import time

TOOL = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'tools', 'boot-test.py')
STATE = 'root=31:5 services=yes settings=yes watchdog=yes faults=0'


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


def run(boots, seconds=3):
    a, b = pty.openpty()
    sent = []
    p = subprocess.Popen([sys.executable, TOOL, '--dev', os.ttyname(b), '--log', os.devnull,
                          '--count', str(len(boots)), '--time', str(seconds), '--ppm', '5000',
                          '--wait', '10'], stdout=subprocess.PIPE, text=True)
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
    return not ok


if __name__ == '__main__':
    sys.exit(main())
