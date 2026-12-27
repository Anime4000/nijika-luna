#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
# SPDX-FileCopyrightText: 2026 Anime4000, ryukura (https://github.com/ryukora)
"""Makes a session for test/fixtures from a recording of OMCI messages.

    tools/omci-session.py <recording>  >test/fixtures/omci-<name>.txt

It reads two formats: the trace of omcid ("< hex" from the OLT, "> hex" to it), and the lines of
"omci_trace --raw" of Peter-PON (number, time, direction, length, flags, hex), as its PON Logger
gives them. The result has the messages of the OLT only, one for each line.

The content of a message that can name the line or a person is replaced by zeros: OLT-G (131), IP
host (134), authentication (148), large string (157), TR-069 server (340), the serial number and the
registration ID of the ONU-G (256), the SIP classes, all classes from 240 to 255 and from 350 on
(private ones), and each record that Peter-PON marks as secret. Look at the result before a commit
all the same: a VLAN or a GEM port can be known to be that of one ISP.
"""
import re
import sys

SECRET = {131, 134, 138, 139, 146, 148, 150, 153, 157, 340}
SET, CREATE, UPLOAD_NEXT = 8, 4, 14


def messages(lines):
    for n, line in enumerate(lines, 1):
        line = line.strip()
        if not line or line.startswith('#'):
            continue
        if line[0] in '<>':
            if line[0] == '<':
                yield bytes.fromhex(line[1:].strip()), False
            continue
        m = re.match(r'(\d+)\s+(\S+)\s+(\S+)\s+(\d+)\s+(\S+)\s+([0-9a-fA-F]+)\b(.*)', line)
        if not m:
            sys.exit(f'line {n}: no format that is known')
        if m[3].lower() in ('down', 'd', 'rx', '<', 'olt>onu'):
            yield bytes.fromhex(m[6]), 'secret' in m[7]
        elif m[3].lower() not in ('up', 'u', 'tx', '>', 'onu>olt'):
            sys.exit(f'line {n}: direction {m[3]} is not known')


def main(path):
    kept = blanked = other = 0
    print('# The OLT side of a recorded session, made by tools/omci-session.py. CRC zero.')
    for msg, marked in messages(open(path, encoding='ascii', errors='replace')):
        if len(msg) < 40 or msg[3] != 0x0a or msg[2] & 0x20:
            other += 1    # extended format, or not from the OLT
            continue
        kind, cls = msg[2] & 31, int.from_bytes(msg[4:6], 'big')
        if kind == UPLOAD_NEXT and int.from_bytes(msg[8:10], 'big') > 2:
            continue    # hundreds of them, all the same to the ONU
        body = msg[8:40]
        if kind in (SET, CREATE) and (marked or cls in SECRET or cls == 256 or 240 <= cls < 256 or
                                      cls >= 350):
            # The mask of a Set stays, so the test still sees which attributes are set
            body = (body[:2] if kind == SET else b'').ljust(32, b'\0')
            blanked += 1
        print((msg[:8] + body).hex() + '0' * 16)
        kept += 1
    print(f'{kept} messages, {blanked} blanked, {other} left out', file=sys.stderr)


if __name__ == '__main__':
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    main(sys.argv[1])
