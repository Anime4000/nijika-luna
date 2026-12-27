#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
# SPDX-FileCopyrightText: 2026 Anime4000, ryukura (https://github.com/ryukora)
"""Gives a prefix of udhcpc6 back to the DHCPv6 server: tools/release6.py <interface>

For the router tests, inside their network namespace. The udhcpc6 of busybox 1.36 crashes when
it does that itself. The client is known by its MAC address (DUID-LL), as udhcpc6 makes it.
"""
import os
import socket
import struct
import sys

SOLICIT, ADVERTISE, REPLY, RELEASE = 1, 2, 7, 8
CLIENTID, SERVERID, ELAPSED, IA_PD = 1, 2, 8, 25


def option(code, data):
    return struct.pack(">HH", code, len(data)) + data


def options(b):
    out = {}
    while len(b) >= 4:
        code, n = struct.unpack(">HH", b[:4])
        out.setdefault(code, b[4:4 + n])
        b = b[4 + n:]
    return out


def ask(s, to, kind, want, body):
    xid = os.urandom(3)
    for _ in range(3):
        s.sendto(bytes([kind]) + xid + body + option(ELAPSED, b"\0\0"), to)
        try:
            while True:
                m = s.recv(1500)
                if m[:4] == bytes([want]) + xid:
                    return options(m[4:])
        except socket.timeout:
            pass
    sys.exit("no answer from a DHCPv6 server")


def main():
    dev = sys.argv[1]
    with open(f"/sys/class/net/{dev}/address", encoding="ascii") as f:
        me = option(CLIENTID, b"\0\3\0\1" + bytes.fromhex(f.read().strip().replace(":", "")))
    s = socket.socket(socket.AF_INET6, socket.SOCK_DGRAM)
    s.bind(("::", 546))
    s.settimeout(1)
    to = ("ff02::1:2", 547, 0, socket.if_nametoindex(dev))
    a = ask(s, to, SOLICIT, ADVERTISE, me + option(IA_PD, struct.pack(">III", 1, 0, 0)))
    if len(a.get(IA_PD, b"")) < 12 or SERVERID not in a:
        sys.exit("the server has no prefix for this client")
    ask(s, to, RELEASE, REPLY, me + option(SERVERID, a[SERVERID]) + option(IA_PD, a[IA_PD]))


main()
