#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
# SPDX-FileCopyrightText: 2026 Anime4000, ryukura (https://github.com/ryukora)
"""Boots slot 0 or 1 of a unit again and again from the U-Boot prompt.

    tools/boot-test.py --log log/boots.txt --count 20
    tools/boot-test.py --log log/clock.txt --count 1 --time 300

Start it, then reset the unit. It stops the autoboot of U-Boot, starts the watchdog and
the slot with nijika.boottest=<time>, and reads the report on the serial port. It never
saves the U-Boot environment: after the last boot, or without this tool, the unit starts
its committed slot. A boot that hangs ends in a watchdog reset and counts as failed.

With --ram <uImage> the kernel goes over the serial port into the RAM and starts from there,
with the rootfs of the slot. Nothing is written to the flash. It takes about 2 minutes. The
modules and programs of the slot must fit this kernel.

Exit status 0: each boot was good, and the clock of the unit agrees with this PC.
"""
import argparse
import fcntl
import os
import re
import select
import sys
import termios
import time
import tty

AUTOBOOT = rb'Hit any key to stop autoboot'
PROMPT = rb'[\r\n][^\r\n]{0,30}[#>] ?$'
# U-Boot has the address of each kernel and the partitions in these variables.
BOOT = ('setenv bootargs ${{bootargs_base}} ${{mtdparts{slot}}} nijika.boottest={time}; '
        'run en_wdt; bootm {kernel}')
# In the middle: the kernel unpacks to the start of the RAM, U-Boot is at its end.
RAM_ADDRESS = '81000000'
STATE = re.compile(rb'boottest: state ([^\r\n]*)\r?\n')
CLOCK = re.compile(rb'\[ *([0-9]+\.[0-9]{6})\] boottest: clock ([0-9.]+)\r?\n')
END = re.compile(rb'boottest: end\r?\n')


class Unit:
    def __init__(self, dev, log):
        self.fd = os.open(dev, os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
        fcntl.ioctl(self.fd, termios.TIOCEXCL)  # a second reader would take characters
        tty.setraw(self.fd)
        a = termios.tcgetattr(self.fd)
        a[4] = a[5] = termios.B115200
        a[2] = (a[2] | termios.CS8 | termios.CLOCAL | termios.CREAD) & ~(
            termios.PARENB | termios.CSTOPB | termios.CRTSCTS)
        termios.tcsetattr(self.fd, termios.TCSANOW, a)
        self.log = log
        self.buf = b''
        self.clocks = []

    def read(self, wait):
        if not select.select([self.fd], [], [], wait)[0]:
            return
        now = time.monotonic()
        try:
            data = os.read(self.fd, 4096)
        except (BlockingIOError, OSError):
            return
        self.log.write(data)
        self.log.flush()
        self.buf += data
        # Take each clock line when it comes: its time on the PC is now.
        for m in CLOCK.finditer(self.buf):
            if m.end() > len(self.buf) - len(data):
                self.clocks.append((now, float(m[1]), float(m[2])))

    def until(self, patterns, seconds):
        """The number of the first pattern that comes, None after the time."""
        end = time.monotonic() + seconds
        while True:
            for i, p in enumerate(patterns):
                if re.search(p, self.buf):
                    return i
            left = end - time.monotonic()
            if left <= 0:
                return None
            self.read(min(left, 0.2))

    def send(self, text):
        for c in text.encode():  # the UART of U-Boot has no flow control
            os.write(self.fd, bytes([c]))
            time.sleep(0.002)


def crc16(data):
    crc = 0
    for byte in data:
        crc ^= byte << 8
        for _ in range(8):
            crc = (crc << 1 ^ (0x1021 if crc & 0x8000 else 0)) & 0xffff
    return crc


def ymodem(data, name='kernel'):
    """The packets of a file: its name and size, the data, the end."""
    def packet(number, body):
        return (bytes([2 if len(body) == 1024 else 1, number & 255, 255 - (number & 255)]) +
                body + crc16(body).to_bytes(2, 'big'))
    first = f'{name}\0{len(data)}'.encode().ljust(128, b'\0')
    return ([packet(0, first)] +
            [packet(i // 1024 + 1, data[i:i + 1024].ljust(1024, b'\x1a'))
             for i in range(0, len(data), 1024)] + [packet(0, bytes(128))])


def load(unit, data):
    """The uImage to the RAM. An empty text, or what is wrong."""
    unit.buf = b''
    unit.send(f'loady {RAM_ADDRESS}\r')
    if unit.until([rb'C$'], 15) is None:
        return 'loady does not start'
    packets = ymodem(data)
    for n, p in enumerate([*packets[:-1], b'\x04', packets[-1]]):
        for _ in range(10):
            unit.buf = b''
            view = memoryview(p)
            while view:
                select.select([], [unit.fd], [], 5)
                try:
                    view = view[os.write(unit.fd, view):]
                except BlockingIOError:
                    pass
            # 6 is yes, 0x15 asks for the packet again
            if unit.until([rb'\x06', rb'\x15'], 5) == 0:
                break
        else:
            return f'packet {n} was not taken'
        if p == b'\x04' or n == 0:
            unit.until([rb'C'], 5)
    if unit.until([PROMPT], 10) is None:
        return 'no prompt after the transfer'
    unit.buf = b''
    unit.send(f'iminfo {RAM_ADDRESS}\r')
    if unit.until([rb'Verifying Checksum ... OK'], 10) is None:
        return 'the checksum in the RAM is wrong'
    unit.until([PROMPT], 5)
    return ''


def drift(clocks):
    """Error of the log clock and of the uptime against the PC, in parts per million."""
    (p0, l0, u0), (p1, l1, u1) = clocks[0], clocks[-1]
    pc = p1 - p0
    return pc, ((l1 - l0) / pc - 1) * 1e6, ((u1 - u0) / pc - 1) * 1e6


def one_boot(unit, args):
    """An empty text for a good boot, else what is wrong."""
    unit.buf, unit.clocks = b'', []
    unit.send(' ')
    # Characters can get lost: ask again with an empty line
    if unit.until([PROMPT], 3) is None and not any(
            unit.send('\r') or unit.until([PROMPT], 3) is not None for _ in range(3)):
        return 'no U-Boot prompt'
    if args.ram:
        wrong = load(unit, open(args.ram, 'rb').read())
        if wrong:
            return wrong
    kernel = RAM_ADDRESS if args.ram else f'${{img{args.slot}_kernel}}'
    unit.buf = b''
    unit.send(BOOT.format(slot=args.slot, time=args.time, kernel=kernel) + '\r')
    got = unit.until([STATE, AUTOBOOT], 75)
    if got is None:
        return 'no report and no reset'
    if got == 1:
        return 'reset before the report'
    state = dict(f.split('=', 1) for f in STATE.search(unit.buf)[1].decode().split())
    want = {'root': '31:5' if args.slot == 0 else '31:7', 'services': 'yes',
            'settings': 'yes', 'watchdog': 'yes', 'faults': '0'}
    wrong = [f'{k}={state.get(k)}' for k in want if state.get(k) != want[k]]
    got = unit.until([END, AUTOBOOT], args.time + 30)
    if got != 0:
        return 'no end of the test'
    if wrong:
        return ' '.join(wrong)
    if len(unit.clocks) < 2:
        return 'no clock lines'
    if args.time >= 60:
        pc, log, up = drift(unit.clocks)
        print(f'clock over {pc:.1f} s: log {log:+.0f} ppm, uptime {up:+.0f} ppm')
        if max(abs(log), abs(up)) > args.ppm:
            return f'the clock is off by more than {args.ppm} ppm'
    return ''


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--dev', default='/dev/ttyUSB0')
    ap.add_argument('--log', required=True)
    ap.add_argument('--slot', type=int, choices=(0, 1), default=0)
    ap.add_argument('--count', type=int, default=20)
    ap.add_argument('--time', type=int, default=3)
    ap.add_argument('--ram', metavar='uImage')
    ap.add_argument('--ppm', type=int, default=500)
    ap.add_argument('--wait', type=int, default=300, help='for the first reset')
    args = ap.parse_args()
    good = 0
    with open(args.log, 'wb') as log:
        unit = Unit(args.dev, log)
        print('waiting for U-Boot: reset the unit now', flush=True)
        for n in range(1, args.count + 1):
            if unit.until([AUTOBOOT], args.wait if n == 1 else 75) is None:
                print(f'boot {n}: U-Boot did not come', flush=True)
                break
            t = time.monotonic()
            why = one_boot(unit, args)
            good += not why
            print(f'boot {n}: {why or "good"}, {time.monotonic() - t:.0f} s', flush=True)
            # A failed boot can have the next U-Boot in the buffer already.
            m = re.search(AUTOBOOT, unit.buf)
            unit.buf = unit.buf[m.start():] if m else b''
    print(f'{good} of {args.count} boots good')
    return good != args.count


if __name__ == '__main__':
    sys.exit(main())
