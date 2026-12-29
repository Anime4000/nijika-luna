#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
# SPDX-FileCopyrightText: 2026 Anime4000, ryukura (https://github.com/ryukora)
"""The DHCPv6 client against a server made here: test/dhcp6c.py <program...>

The program is built with -DDHCP6C_TEST: its socket is file number 3, the one for
router advertisements number 4, and a second lasts 20 ms.
"""
import fcntl
import ipaddress
import os
import random
import select
import signal
import socket
import struct
import subprocess
import sys
import tempfile
import time

SECOND = .02
DUID = bytes([0, 3, 0, 1, 2, 0, 0, 0, 0, 0x55])
SERVER = b"\0\3\0\1\2\0\0\0\0\x09"
SOLICIT, ADVERTISE, REQUEST, RENEW, REBIND, REPLY, RELEASE = 1, 2, 3, 5, 6, 7, 8
passed = failed = 0


def check(name, ok, more=""):
    global passed, failed
    if ok:
        passed += 1
    else:
        failed += 1
        print("FAIL ", name, more)


def opt(code, data):
    return struct.pack(">HH", code, len(data)) + data


def options(b):
    out = []
    while b:
        code, n = struct.unpack(">HH", b[:4])
        out.append((code, b[4:4 + n]))
        assert len(b) >= 4 + n
        b = b[4 + n:]
    return out


def prefix(p="fd00:1:2::/56", pref=100, valid=200, more=b""):
    addr, n = p.split("/")
    return opt(26, struct.pack(">IIB", pref, valid, int(n)) + ipaddress.ip_address(addr).packed + more)


def dns(*servers):
    return opt(23, b"".join(ipaddress.ip_address(x).packed for x in servers))


def ia(*inner, t1=50, t2=80, iaid=1):
    return opt(25, struct.pack(">III", iaid, t1, t2) + b"".join(inner))


def ia_na(addr="2001:db8:9::4", pref=100, valid=200, iaid=1, more=b""):
    return opt(3, struct.pack(">III", iaid, 50, 80) + opt(5, ipaddress.ip_address(addr).packed + struct.pack(">II", pref, valid)) + more)


def advert(p="2001:db8:5::", pref=100, valid=200, bits=64, flags=0x40, kind=134, more=b"\5\1\0\0\0\0\5\xd4"):
    return bytes([kind, 0, 0, 0, 64, 0, 7, 8]) + bytes(8) + more + bytes([3, 4, bits, flags]) + \
        struct.pack(">III", valid, pref, 0) + ipaddress.ip_address(p).packed


def status(n):
    return opt(13, struct.pack(">H", n) + b"text")


class Client:
    def __init__(self):
        self.s, c = socket.socketpair(socket.AF_UNIX, socket.SOCK_DGRAM)
        self.dir = tempfile.TemporaryDirectory()
        self.file = self.dir.name + "/prefix"
        self.r, d = socket.socketpair(socket.AF_UNIX, socket.SOCK_DGRAM)
        a, b = os.dup(c.fileno()), os.dup(d.fileno())     # not 3 or 4 themselves
        a, b = [fcntl.fcntl(x, fcntl.F_DUPFD, 20) for x in (a, b)]

        def pre():
            os.dup2(a, 3)
            os.dup2(b, 4)
        self.p = subprocess.Popen(sys.argv[1:] + ["lo", "02:00:00:00:00:55", self.file], preexec_fn=pre,
                                  close_fds=False, stderr=subprocess.PIPE)
        for x in (a, b):
            os.close(x)
        c.close()
        d.close()

    def get(self, kind=None, seconds=30):
        """The next message, or the next one of this kind"""
        end = time.time() + seconds * SECOND + .5
        while time.time() < end:
            if select.select([self.s], [], [], max(0, end - time.time()))[0]:
                m = self.s.recv(2000)
                if kind in (None, m[0]):
                    return m
        return None

    def answer(self, m, kind, *opts, server=SERVER, duid=DUID, xid=None):
        self.s.send(bytes([kind]) + (xid or m[1:4]) + opt(1, duid) + opt(2, server) + b"".join(opts))

    def state(self, want=True, seconds=20):
        """The file as a dictionary, None without one. Waits until there is one, or none."""
        end = time.time() + seconds * SECOND + .5
        while os.path.exists(self.file) != want and time.time() < end:
            time.sleep(.005)
        if not os.path.exists(self.file):
            return None
        with open(self.file, encoding="ascii") as f:
            return dict(x.rstrip("\n").split("=", 1) for x in f)

    def bound(self, *opts):
        self.answer(self.get(SOLICIT), ADVERTISE, *opts)
        self.answer(self.get(REQUEST), REPLY, *opts)
        return self.state()

    def end(self):
        if self.p.poll() is None:
            self.p.send_signal(signal.SIGKILL)
        err = self.p.stderr.read().decode()
        self.p.wait()
        self.s.close()
        self.r.close()
        self.dir.cleanup()
        check("no error of the sanitizers", "runtime error" not in err and "Sanitizer" not in err, err[:2000])


def normal():
    c = Client()
    m = c.get()
    o = dict(options(m[4:]))
    check("Solicit: DUID, IA_PD with a hint of /56, name servers asked", m[0] == SOLICIT and o[1] == DUID and
          o[25] == struct.pack(">III", 1, 0, 0) + prefix("::/56", 0, 0) and o[6] == b"\0\x17" and 2 not in o)
    good = ia(prefix()), dns("fd00::53", "fd00::53", "2001:db8::53")
    c.answer(m, ADVERTISE, *good)
    q = c.get(REQUEST)
    o = dict(options(q[4:]))
    check("Request: names the server and the prefix", o[2] == SERVER and prefix("fd00:1:2::/56", 0, 0) in o[25])
    check("no file before the Reply", c.state(False) is None)
    c.answer(q, REPLY, *good)
    f, now = c.state(), time.time()
    check("the file", f["PD"] == "fd00:1:2::/56" and f["DNS"] == "fd00::53 2001:db8::53" and
          abs(int(f["PREF"]) - now - 100) < 3 and abs(int(f["VALID"]) - now - 200) < 3, f)
    t = time.time()
    m = c.get(RENEW, 60)
    check("Renew at T1, to this server", m and .8 < (time.time() - t) / 50 / SECOND < 1.3 and
          dict(options(m[4:]))[2] == SERVER)
    c.answer(m, REPLY, ia(prefix("fd00:1:9::/56")))
    time.sleep(.1)
    check("another prefix with the Renew", c.state()["PD"] == "fd00:1:9::/56")
    m = c.get(RENEW, 60)
    c.answer(m, REPLY, ia(prefix("fd00:1:9::/56", 0, 0), prefix("fd00:1:a::/56")))
    time.sleep(.1)
    check("the old one with lifetime 0 beside a new one", c.state()["PD"] == "fd00:1:a::/56")
    c.p.send_signal(signal.SIGTERM)
    m = c.get(RELEASE)
    check("Release at the end", m and prefix("fd00:1:a::/56", 0, 0) in dict(options(m[4:]))[25])
    c.answer(m, REPLY, status(0))
    check("the program ends, the file is gone", c.p.wait(2) == 0 and c.state(False) is None)
    c.end()


def loss():
    c = Client()
    a, b = c.get(SOLICIT), c.get(SOLICIT)
    check("Solicit again, the same transaction", a and b and a[1:4] == b[1:4])
    c.answer(b, ADVERTISE, ia(prefix()))
    first = c.get(REQUEST)
    n = 1
    while (m := c.get(None, 45)) and m[0] == REQUEST:
        n += 1
    check("10 Requests without an answer, then Solicit", first and n == 10 and m and m[0] == SOLICIT, n)
    c.end()

    c = Client()
    c.bound(ia(prefix(pref=40, valid=60), t1=10, t2=20))
    check("Renew, then Rebind without a server", c.get(RENEW, 20) and 2 not in dict(options(c.get(REBIND, 30)[4:])))
    check("the file is there until the lifetime ends", c.state(True, 1) is not None)
    check("and goes with it, then Solicit", c.get(SOLICIT, 70) and c.state(False) is None)
    c.end()

    c = Client()
    c.bound(ia(prefix(), t1=5, t2=80))
    c.answer(c.get(RENEW), REPLY, ia(status(3)))
    m = c.get(REQUEST)
    check("NoBinding: Request for the same prefix", m and prefix("fd00:1:2::/56", 0, 0) in dict(options(m[4:]))[25])
    check("the prefix stays meanwhile", c.state() is not None)
    c.end()

    c = Client()
    c.bound(ia(prefix(), t1=5, t2=80))
    c.answer(c.get(RENEW), REPLY, ia(prefix(valid=0, pref=0)))
    check("the server ends the prefix", c.get(SOLICIT) and c.state(False) is None)
    c.end()


def choice():
    c = Client()
    m = c.get()
    c.answer(m, ADVERTISE, opt(7, b"\x05"), ia(prefix()), server=b"\0\3\0\1low")
    c.answer(m, ADVERTISE, opt(7, b"\x09"), ia(prefix("fd00:9::/48")), server=b"\0\3\0\1high")
    c.answer(m, ADVERTISE, opt(7, b"\xff"), ia(status(6)), server=b"\0\3\0\1none")
    q = c.get(REQUEST)
    check("the server with the highest preference that has a prefix", q and dict(options(q[4:]))[2] == b"\0\3\0\1high")
    c.answer(q, REPLY, ia(prefix("fd00:9::/48", 0xffffffff, 0xffffffff), t1=0, t2=0))
    f = c.state()
    check("a prefix without an end", f and int(f["VALID"]) - time.time() > 3e8)
    c.end()

    c = Client()
    m = c.get()
    t = time.time()
    c.answer(m, ADVERTISE, opt(7, b"\xff"), ia(prefix()))
    check("preference 255: no wait", c.get(REQUEST) and time.time() - t < .015)
    c.end()

    c = Client()
    c.answer(c.get(), ADVERTISE, ia(prefix()))
    c.answer(c.get(REQUEST), REPLY, ia(status(6)))
    m = c.get(SOLICIT)
    t = time.time()
    check("NoPrefixAvail: Solicit, and then a pause of 30 s", m and c.get(SOLICIT, 40) and
          time.time() - t > 25 * SECOND and c.state(False) is None)
    c.end()


def wrong():
    """None of these may be taken"""
    big = ia(prefix())
    c = Client()
    m = c.get()
    c.answer(m, ADVERTISE, big, xid=b"\0\0\0")
    c.answer(m, ADVERTISE, big, duid=b"\0\3\0\1other")
    c.answer(m, REPLY, big)
    for bad in (ia(prefix(), iaid=2), ia(prefix("fd00:1::/80")), ia(prefix("fd00::/8")), ia(prefix("fe80::/56")),
                ia(prefix("ff00::/56")), ia(prefix("::/56")), ia(prefix(pref=300, valid=200)), ia(prefix(valid=0)),
                ia(prefix(more=status(6))), ia(prefix(), t1=90, t2=80), ia(), b""):
        c.answer(m, ADVERTISE, bad)
    c.s.send(bytes([ADVERTISE]) + m[1:4] + opt(1, DUID) + big)
    c.s.send(bytes([ADVERTISE]) + m[1:4] + opt(2, SERVER) + big)
    c.s.send(bytes([ADVERTISE]) + m[1:4] + opt(1, DUID) + opt(2, SERVER) + big + b"\0")
    c.s.send(bytes([ADVERTISE]) + m[1:4] + opt(1, DUID) + opt(2, bytes(200)) + big)
    n = c.get(None, 3)
    check("wrong answers do not count", n and n[0] == SOLICIT, n)
    c.answer(n, ADVERTISE, ia(prefix("fd00:1:2:3ff::/56")))
    m = c.get(REQUEST)
    check("bits after the length are cleared", m and prefix("fd00:1:2:300::/56", 0, 0) in dict(options(m[4:]))[25])
    c.end()


def rubbish():
    """Broken messages with a correct head: nothing for the sanitizers, and the client goes on"""
    rnd = random.Random(1)
    c = Client()
    m = c.get()
    good = opt(1, DUID) + opt(2, SERVER) + ia(prefix(more=status(0)), status(0)) + opt(23, bytes(32)) + opt(7, b"\1")
    for i in range(3000):
        b = bytearray(good)
        for _ in range(rnd.randrange(1, 6)):
            k = rnd.randrange(3)
            if k == 0 and b:
                b[rnd.randrange(len(b))] = rnd.choice((0, 1, 0x7f, 0xff, rnd.randrange(256)))
            elif k == 1:
                del b[rnd.randrange(len(b) + 1):]
            else:
                at = rnd.randrange(len(b) + 1)
                b[at:at] = rnd.randbytes(rnd.randrange(1, 9))
        # As a Reply it is parsed, and a client without a Request does not take it
        c.s.send(bytes([REPLY]) + m[1:4] + bytes(b))
    check("alive after 3000 broken messages", c.p.poll() is None and c.get(SOLICIT) and c.state(False) is None)
    c.end()


def servers():
    c = Client()
    f = c.bound(ia(prefix(), t1=5, t2=80), dns("::", "::1", "fe80::1", "ff02::1", "fd00::1"),
                dns("fd00::2", "fd00::3", "fd00::4", "fd00::5"), opt(23, bytes(15)))
    check("name servers: four that a router can reach", f["DNS"] == "fd00::1 fd00::2 fd00::3 fd00::4", f)
    c.answer(c.get(RENEW), REPLY, ia(prefix(), t1=5, t2=80))
    time.sleep(.05)
    check("a renewal without them keeps them", c.state()["DNS"] == f["DNS"])
    c.answer(c.get(RENEW), REPLY, ia(prefix(), t1=5, t2=80), dns("fd00::9"))
    time.sleep(.05)
    check("a renewal with others changes them", c.state()["DNS"] == "fd00::9")
    c.answer(c.get(RENEW), REPLY, ia(prefix("fd00:1:9::/56")))
    time.sleep(.05)
    check("another prefix without them: none", c.state()["DNS"] == "")
    c.end()

    c = Client()
    f = c.bound(ia(prefix()))
    check("a server without name servers", f["DNS"] == "" and f["PD"] == "fd00:1:2::/56")
    c.end()


def address():
    c = Client()
    m = c.get()
    check("Solicit asks for an address too", dict(options(m[4:])).get(3) == struct.pack(">III", 1, 0, 0))
    good = ia(prefix(), t1=5, t2=80), ia_na()
    c.answer(m, ADVERTISE, *good)
    q = c.get(REQUEST)
    check("Request: the address of the Advertise", ipaddress.ip_address("2001:db8:9::4").packed in dict(options(q[4:]))[3])
    c.answer(q, REPLY, *good)
    check("the address is in the file", c.state().get("ADDR") == "2001:db8:9::4")
    m = c.get(RENEW)
    check("Renew has both", {3, 25} <= dict(options(m[4:])).keys())
    c.answer(m, REPLY, ia(prefix(), t1=5, t2=80))
    time.sleep(.05)
    check("a renewal without it keeps it", c.state().get("ADDR") == "2001:db8:9::4")
    c.answer(c.get(RENEW), REPLY, ia(prefix(), t1=5, t2=80), ia_na(pref=0, valid=0))
    time.sleep(.05)
    check("its lifetime 0 ends it, the prefix stays", "ADDR" not in c.state() and c.state()["PD"] == "fd00:1:2::/56")
    check("the next Renew is without it", 3 not in dict(options(c.get(RENEW)[4:])))
    c.end()

    c = Client()
    f = c.bound(ia(prefix()), opt(3, struct.pack(">III", 1, 0, 0) + status(2)))
    check("no address for us: the prefix alone", f and "ADDR" not in f)
    c.end()
    for bad in (ia_na("fe80::1"), ia_na("ff02::1"), ia_na("::"), ia_na(pref=300), ia_na(iaid=2), opt(3, b"\0\0\0\1"), opt(3, bytes(12) + opt(5, bytes(23)))):
        c = Client()
        f = c.bound(ia(prefix()), bad)
        check("a wrong address does not count", f and "ADDR" not in f, f)
        c.end()

    c = Client()
    n = [3 in dict(options(c.get(SOLICIT, 40)[4:])) for _ in range(4)]
    check("no answer: the 4th Solicit is for a prefix alone", n == [True, True, True, False], n)
    c.end()


def router():
    c = Client()
    m = c.r.recv(100)
    check("Router Solicitation", m == b"\x85" + bytes(7))
    c.r.send(advert())
    time.sleep(.05)
    check("an advertisement alone waits for DHCPv6", not os.path.exists(c.file))
    f = c.bound(ia(prefix(pref=1000, valid=2000), t1=900, t2=950))
    now = time.time()
    check("both in the file", f["PD"] == "fd00:1:2::/56" and f["RA"] == "2001:db8:5::/64" and abs(int(f["RAPREF"]) - now - 100) < 9 and
          abs(int(f["RAVALID"]) - now - 200) < 9 and abs(int(f["VALID"]) - now - 2000) < 3, f)
    c.r.send(advert("2001:db8:6::"))
    time.sleep(.05)
    check("another /64", c.state()["RA"] == "2001:db8:6::/64" and c.state()["PD"] == f["PD"])
    c.r.settimeout(3)
    t = time.time()
    c.r.recv(100)
    check("asks again after half of the lifetime", 80 < (time.time() - t) / SECOND < 130)
    c.r.send(advert("2001:db8:6::", 0, 0))
    time.sleep(.05)
    check("lifetime 0 takes it back", "RA" not in c.state() and c.state()["PD"] == f["PD"])
    c.end()

    c = Client()
    t = time.time()
    c.r.send(advert(valid=60, pref=60))
    f = c.state()
    check("no DHCPv6: the /64 alone after 15 s", f and "PD" not in f and f["RA"] == "2001:db8:5::/64" and .9 < (time.time() - t) / 15 / SECOND < 2, f)
    check("it goes with its lifetime", c.state(False, 80) is None)
    c.end()

    c = Client()
    for _ in range(3):
        c.r.recv(100)
    c.r.settimeout(12 * SECOND)
    try:
        more = c.r.recv(100)
    except TimeoutError:
        more = None
    check("three solicitations", more is None)
    for bad in (advert(bits=56), advert(flags=0x80), advert("fe80::"), advert("ff00::"), advert("::"), advert(pref=300), advert(kind=133), advert()[:-1],
                advert(more=b"\5\0" + bytes(6)), advert(more=b"\1\xff" + bytes(6)), advert()[:12], advert()[:16], b""):
        c.r.send(bad)
    rnd = random.Random(2)
    for _ in range(2000):
        b = bytearray(advert(flags=0))
        for _ in range(rnd.randrange(1, 5)):
            b[rnd.choice((0, 1, 17, 24, 25, 26, rnd.randrange(len(b))))] = rnd.choice((0, 1, 3, 4, 0xff, rnd.randrange(256)))
        b[27] &= 0xbf       # never for addresses
        c.r.send(bytes(b[:rnd.randrange(1, len(b) + 1)]))
    f = c.bound(ia(prefix()))
    check("wrong advertisements do not count", f and "RA" not in f, f)
    c.end()


for test in (normal, servers, loss, choice, wrong, rubbish, address, router):
    test()
print(f"dhcp6c: {passed} passed, {failed} failed")
sys.exit(failed > 0)
