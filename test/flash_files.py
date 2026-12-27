#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
# SPDX-FileCopyrightText: 2026 Anime4000, ryukura (https://github.com/ryukora)
"""The flash of an M110 as files, for nijika -R and webd -R: test/flash_files.py <directory>

Slot 0 has an image of this firmware, slot 1 another firmware. The contents are made up."""
import hashlib
import io
import os
import struct
import sys
import tarfile
import zlib

PARTS = [('boot', 0x40000), ('env', 0x2000), ('env2', 0x2000), ('config', 0x3c000), ('k0', 0x14c000), ('r0', 0x274000), ('k1', 0x14c000), ('r1', 0x274000)]
BASE = {'bootdelay': '5', 'sw_active': '0', 'sw_commit': '0', 'sw_tryactive': '2', 'note': 'keep = this'}


def env(values, mark):
    data = b''.join(f'{k}={v}'.encode() + b'\0' for k, v in values.items()).ljust(8192 - 5, b'\0')
    return struct.pack('>IB', zlib.crc32(data), mark) + data


def uimage(name, body, date=1798000000):
    def head(crc):
        return struct.pack('>IIIIIIIBBBB32s', 0x27051956, crc, date, len(body), 0x80000000, 0x80000000, zlib.crc32(body), 5, 5, 2, 3, name.encode())
    return head(zlib.crc32(head(0))) + body


def squashfs(size):
    return b'hsqs' + bytes(36) + struct.pack('<Q', size) + b'\x5a' * (size - 48)


def image(version='nijika-luna-test-000000-new-m110', kernel=None, rootfs=None, spoil=None, leave=()):
    files = {'fwu.sh': b'echo from the file >"$HOME/../was_run"\n', 'fwu_ver': version.encode() + b'\n',
             'rootfs': rootfs or squashfs(900000), 'uImage': kernel or uimage('Linux 6.18.71 nijika', b'new kernel' * 100000)}
    files['md5.txt'] = ''.join(f'{hashlib.md5(files[n]).hexdigest()}  {n}\n' for n in ('fwu.sh', 'fwu_ver', 'rootfs', 'uImage')).encode()
    if spoil:
        files[spoil] = files[spoil][:-1] + b'\0'
    out = io.BytesIO()
    with tarfile.open(fileobj=out, mode='w', format=tarfile.GNU_FORMAT) as t:
        for n in ('fwu.sh', 'fwu_ver', 'md5.txt', 'rootfs', 'uImage'):
            if n not in leave:
                i = tarfile.TarInfo(n)
                i.size = len(files[n])
                t.addfile(i, io.BytesIO(files[n]))
    return out.getvalue()


# What the unit has as programs. NIJIKA is the command of the test
SHIMS = {'flash_eraseall': 'i=0; while [ $i -lt 1000 ]; do i=$((i + 1)); printf "\\rErasing 4 Kibyte @ $i - 50% complete."; done; n=$(stat -c %s "$1") && head -c "$n" /dev/zero | tr "\\0" "\\377" >"$1.x" && cat "$1.x" >"$1" && rm "$1.x"',
         'nv': 'exec $NIJIKA -R "${0%/bin/nv}" nv "$@"'}


def make(root, values=None, marks=(0, 1)):
    values = {**BASE, **(values or {})}
    os.makedirs(root + '/bin', exist_ok=True)
    for name, text in SHIMS.items():
        with open(f'{root}/bin/{name}', 'w', encoding='ascii') as f:
            f.write(f'#!/bin/sh\n{text}\n')
        os.chmod(f'{root}/bin/{name}', 0o755)
    os.makedirs(root + '/dev', exist_ok=True)
    os.makedirs(root + '/proc', exist_ok=True)
    own, other = uimage('Linux 6.18.71 nijika', b'own kernel' * 110000), uimage('Linux Kernel Image', b'other' * 220000, 1766000000)
    content = {'env': env(values, marks[0]), 'env2': env(values, marks[1]), 'k0': own, 'r0': squashfs(921600), 'k1': other, 'r1': b'sqsh' + b'\1' * 2000000}
    with open(root + '/proc/mtd', 'w', encoding='ascii') as f:
        f.write('dev:    size   erasesize  name\n')
        for i, (name, size) in enumerate(PARTS):
            f.write(f'mtd{i}: {size:08x} 00001000 "{name}"\n')
            with open(f'{root}/dev/mtd{i}', 'wb') as d:
                d.write(content.get(name, b'').ljust(size, b'\xff'))


if __name__ == '__main__':
    make(sys.argv[1])
