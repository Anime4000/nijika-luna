#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
# SPDX-FileCopyrightText: 2026 Anime4000, ryukura (https://github.com/ryukora)
"""A PC on the wire of the host port: test/link_local.py <own socket> <socket of qemu> <password>

It knows no address of the unit. It asks by MNDP, takes the MAC address of the answer, makes the IPv6
link-local address of it and uses the web API there. Raw Ethernet frames, one in each datagram, so the network of
this PC has no part in it.
"""
import json
import os
import socket
import struct
import sys
import time

path, peer, password = sys.argv[1:4]
wire = socket.socket(socket.AF_UNIX, socket.SOCK_DGRAM)
wire.bind(path)
MAC = b'\x02\0\0\0\0\x77'
ME = socket.inet_pton(socket.AF_INET6, 'fe80::77')
failed = 0
heard = []      # MAC addresses that asked for this PC


def check(name, ok, more=''):
    global failed
    print('ok   ' if ok else 'FAIL ', name, '' if ok else str(more)[:300])
    failed += not ok


def total(b):
    b += b'\0' * (len(b) % 2)
    n = sum(struct.unpack(f'!{len(b) // 2}H', b))
    while n >> 16:
        n = (n & 0xffff) + (n >> 16)
    return ~n & 0xffff


def ip6(to_mac, source, to, kind, data, at):
    """at: where the checksum is"""
    c = total(source + to + struct.pack('!II', len(data), kind) + data)
    data = data[:at] + struct.pack('!H', c) + data[at + 2:]
    return to_mac + MAC + b'\x86\xdd' + struct.pack('!IHBB', 6 << 28, len(data), kind, 255) + source + to + data


def send(frame):
    wire.sendto(frame.ljust(60, b'\0'), peer)


def frames(seconds):
    end = time.monotonic() + seconds
    while (left := end - time.monotonic()) > 0:
        wire.settimeout(left)
        try:
            f = wire.recv(2048)
        except socket.timeout:
            return
        # The unit asks for the address of this PC: RFC 4861
        if f[12:14] == b'\x86\xdd' and f[20] == 58 and f[54] == 135 and f[62:78] == ME:
            heard.append(f[6:12])
            send(ip6(f[6:12], ME, f[22:38], 58, b'\x88\0\0\0\x60\0\0\0' + ME + b'\2\1' + MAC, 2))
        else:
            yield f


def find():
    """MNDP: a request is a broadcast to UDP 5678. The answer has the MAC address in field 1"""
    udp = struct.pack('!HHHH', 5678, 5678, 12, 0) + b'\0' * 4
    head = struct.pack('!BBHHHBBH4s4s', 0x45, 0, 20 + len(udp), 1, 0, 64, 17, 0, b'\0' * 4, b'\xff' * 4)
    head = head[:10] + struct.pack('!H', total(head)) + head[12:]
    for _ in range(5):
        send(b'\xff' * 6 + MAC + b'\x08\0' + head + udp)
        for f in frames(3):
            if f[12:14] == b'\x08\0' and f[23] == 17 and f[36:38] == b'\x16\x2e' and f[6:12] != MAC:
                b = f[42:34 + struct.unpack('!H', f[38:40])[0]][4:]
                while len(b) >= 4:
                    kind, n = struct.unpack('!HH', b[:4])
                    if kind == 1:
                        return b[4:4 + n]
                    b = b[4 + n:]
    return None


def neighbour(address, tries=5):
    group = b'\x33\x33\xff' + address[13:]
    many = socket.inet_pton(socket.AF_INET6, 'ff02::1:ff00:0')[:13] + address[13:]
    for _ in range(tries):
        send(ip6(group, ME, many, 58, b'\x87\0\0\0\0\0\0\0' + address + b'\1\1' + MAC, 2))
        for f in frames(1):
            if f[12:14] == b'\x86\xdd' and f[20] == 58 and f[54] == 136 and f[62:78] == address:
                return f[6:12]
    return None


port = 40000


def tcp(to_mac, address, to_port, request=None):
    """All that comes back. None: refused. False: no answer"""
    global port
    port += 1
    seq, ack, out = 1000, 0, b''

    def segment(flags, data=b''):
        send(ip6(to_mac, ME, address, 6, struct.pack('!HHIIBBHHH', port, to_port, seq, ack, 5 << 4, flags, 60000, 0, 0) + data, 16))

    for _ in range(3):
        segment(2)
        for f in frames(1.5):
            if f[6:14] != to_mac + b'\x86\xdd' or f[20] != 6 or f[22:38] != address or struct.unpack('!HH', f[54:58]) != (to_port, port):
                continue
            s, a, off, flags = struct.unpack('!IIBB', f[58:68])
            data = f[54 + (off >> 4) * 4:54 + struct.unpack('!H', f[18:20])[0]]
            if flags & 4:
                return out if ack else None
            if flags & 2 and not ack:
                seq, ack = seq + 1, s + 1
                segment(16)
                if request is None:
                    segment(20)
                    return b''
                segment(24, request)
                seq += len(request)
                break
        if ack:
            break
    if not ack:
        return False
    sent = time.monotonic()
    while time.monotonic() - sent < 20:
        for f in frames(2):
            if f[6:14] != to_mac + b'\x86\xdd' or f[20] != 6 or f[22:38] != address or struct.unpack('!HH', f[54:58]) != (to_port, port):
                continue
            s, a, off, flags = struct.unpack('!IIBB', f[58:68])
            data = f[54 + (off >> 4) * 4:54 + struct.unpack('!H', f[18:20])[0]]
            if flags & 4:
                return out
            if s == ack and data:
                out += data
                ack += len(data)
            if s + len(data) == ack and flags & 1:
                ack += 1
                segment(17)
                return out
            segment(16)
    return out


def web(what, form=None, cookie='', host=None, origin=None):
    h = host or f'[{name}]'
    body = (form or '').encode()
    r = f"{'GET' if form is None else 'POST'} {what} HTTP/1.1\r\nHost: {h}\r\nCookie: {cookie}\r\n"
    if form is not None:
        r += f'Origin: {origin or "http://" + h}\r\nX-Nijika: 1\r\nContent-Length: {len(body)}\r\n'
    a = tcp(mac, unit, 80, r.encode() + b'\r\n' + body) or b''
    top, _, rest = a.partition(b'\r\n\r\n')
    return int(top.split()[1]) if top else 0, top.decode('latin-1'), rest


mac = find()
check('found by MNDP, with its MAC address', mac and len(mac) == 6, mac)
if not mac:
    sys.exit(1)
unit = b'\xfe\x80' + b'\0' * 6 + bytes([mac[0] ^ 2]) + mac[1:3] + b'\xff\xfe' + mac[3:]
name = socket.inet_ntop(socket.AF_INET6, unit)
check('the address that comes from the MAC address has an owner', neighbour(unit) == mac, name)
a = web('/api/session')
check('the web server answers there', a[0] == 200 and json.loads(a[2])['hostname'] == 'nijika-luna', a)
check('the unit asked for the address of this PC by the same way', set(heard) <= {mac}, heard)
check('no status without a session', web('/api/status')[0] == 401)
check('a wrong password is refused', web('/api/login', 'username=root&password=wrong')[0] == 401)
a = web('/api/login', f'username=root&password={password}')
check('login with the password of root', a[0] == 200 and 'Set-Cookie: ' in a[1], a)
cookie = a[1].partition('Set-Cookie: ')[2].partition(';')[0]
a = web('/api/status', cookie=cookie)
check('the status, more than one packet', a[0] == 200 and b'"version":"' in a[2] and json.loads(a[2]) and len(a[1]) + len(a[2]) > 1440, a)
a = web('/api/settings', 'OFFLOAD=on', cookie)
check('a setting is saved', a[0] == 200 and b'"ok":true' in a[2], a)
check('the address in another form, with a zone', web('/api/status', cookie=cookie, host=f'[{name.upper()}%25eth0]')[0] == 200)
check('no other name', web('/api/status', cookie=cookie, host='evil.example')[0] == 403 and web('/api/status', cookie=cookie, host='[fe80::1]')[0] == 403)
check('no other origin', web('/api/settings', 'OFFLOAD=off', cookie, origin='http://evil.example')[0] == 403)
check('and set back', web('/api/settings', 'OFFLOAD=off', cookie)[0] == 200)
web('/api/logout', '', cookie)
check('no session after the logout', web('/api/status', cookie=cookie)[0] == 401)
for p in (22, 23, 8080):
    check(f'port {p} is closed', tcp(mac, unit, p) is None)
# A router advertisement: this unit takes no address, no route and no server from it
prefix = socket.inet_pton(socket.AF_INET6, '2001:db8:77::')
send(ip6(b'\x33\x33\0\0\0\1', ME, socket.inet_pton(socket.AF_INET6, 'ff02::1'), 58,
         b'\x86\0\0\0\x40\0\x07\x08' + b'\0' * 8 + b'\1\1' + MAC + b'\3\4\x40\xc0' + struct.pack('!III', 3600, 3600, 0) + prefix, 2))
made = prefix[:8] + unit[8:]
time.sleep(2)
check('no address of the prefix of a router', neighbour(made, 2) is None)
os.unlink(path)
sys.exit(failed > 0)
