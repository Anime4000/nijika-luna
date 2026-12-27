#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
# SPDX-FileCopyrightText: 2026 Anime4000, ryukura (https://github.com/ryukora)
"""Runs shell commands from a local socket. Part of router-lab.sh.

With the socket and a command as arguments it is the other side: it sends the command and
prints the output."""
import os
import socket
import subprocess
import sys

LIMIT = 90


def serve(path):
    if os.geteuid() == 0:
        sys.exit("not as root")
    if os.path.exists(path):
        os.unlink(path)
    os.umask(0o177)
    s = socket.socket(socket.AF_UNIX)
    s.bind(path)
    s.listen(4)
    while True:
        c, _ = s.accept()
        with c:
            line = c.makefile().readline()
            try:
                p = subprocess.run(["bash", "-c", line], stdin=subprocess.DEVNULL, timeout=LIMIT,
                                   stdout=subprocess.PIPE, stderr=subprocess.STDOUT, check=False)
                out = p.stdout
            except subprocess.TimeoutExpired as e:
                out = (e.stdout or b"") + b"\ntimeout\n"
            try:
                c.sendall(out)
            except OSError:
                pass


def call(path, line):
    s = socket.socket(socket.AF_UNIX)
    s.connect(path)
    s.sendall(line.encode() + b"\n")
    while True:
        b = s.recv(65536)
        if not b:
            break
        sys.stdout.buffer.write(b)


if len(sys.argv) == 2:
    serve(sys.argv[1])
else:
    call(sys.argv[1], " ".join(sys.argv[2:]))
