#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
#
# ./build.sh preview: the MIPS webd of the image under qemu, with recorded data, on
# http://127.0.0.1:8080 (PORT=). No password, and nothing is started or scanned. Ctrl-C ends it.
# BRIDGE=1: Half-Bridge disabled. NO_FIBRE=1: ONU state O1. SESSION=lab: the lab OLT, no VLAN.
set -e
cd "$(dirname "$0")/.."
port=${PORT:-8080}
t=$(mktemp -d)
trap 'rm -rf "$t"' EXIT
trap 'exit 0' INT TERM
[ -d build/rootfs/www ] || { echo "first: ./build.sh packages rootfs"; exit 1; }
[ -z "${BRIDGE:-}" ] || export HALF_BRIDGE=off
sh test/web_root.sh "$t" "${SESSION:-unifi}" qemu-mips-static build/omcid.elf
[ -z "${NO_FIBRE:-}" ] || {
	printf 'on 1\nstate O1\nstate_seconds 62\nlos 1\n' >"$t/proc/nijika_pon"
	printf 'temperature_mc 41000\nsupply_uv 3248300\nbias_ua 0\ntx_nw 0\nrx_nw 0\n' >"$t/proc/nijika_optics"
	rm -f "$t"/var/run/omcid.* "$t"/var/run/halfbridge/* "$t"/var/run/nijika/*
}
echo "http://127.0.0.1:$port"
qemu-mips-static -0 webd build/cli.elf -R "$t" -l "127.0.0.1:$port" -w "$PWD/build/rootfs/www"
