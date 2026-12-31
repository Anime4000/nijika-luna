#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# SPDX-FileCopyrightText: 2026 Anime4000, ryukura (https://github.com/ryukora)
#
# ./build.sh preview: the MIPS webd of the image under qemu, with recorded data, on
# http://127.0.0.1:8080 (PORT=). No password, and nothing is started or scanned. Ctrl-C ends it.
# BRIDGE=1: Half-Bridge disabled. NO_FIBRE=1: ONU state O1. SESSION=lab: the lab OLT, no VLAN.
# VARIANT=dev: the pages of the variant for the lab, else those of a release.
# OLT_FILE=<file>: a file that the OLT sent, for example test/fixtures/voip-profile.xml
set -e
cd "$(dirname "$0")/.."
port=${PORT:-8080}
t=$(mktemp -d)
ticker=""
trap '[ -z "$ticker" ] || kill $ticker; rm -rf "$t"' EXIT
trap 'exit 0' INT TERM
[ -d build/rootfs/www ] || { echo "first: ./build.sh packages rootfs"; exit 1; }
[ -z "${BRIDGE:-}" ] || export HALF_BRIDGE=off
sh test/web_root.sh "$t" "${SESSION:-unifi}" qemu-mips-static build/omcid.elf
[ -z "${NO_FIBRE:-}" ] || {
	printf 'on 1\nstate O1\nstate_seconds 62\nlos 1\n' >"$t/proc/nijika_pon"
	printf 'temperature_mc 41000\nsupply_uv 3248300\nbias_ua 0\ntx_nw 0\nrx_nw 0\n' >"$t/proc/nijika_optics"
	rm -f "$t"/var/run/omcid.* "$t"/var/run/halfbridge/* "$t"/var/run/nijika/*
}
[ -z "${OLT_FILE:-}" ] || {
	mkdir -p "$t/var/olt"
	cp "$OLT_FILE" "$t/var/olt/image"
	kind=other
	if grep -q '<VoIPProfile' "$OLT_FILE"; then kind=voip; elif head -c 5 "$OLT_FILE" | grep -q '<?xml'; then kind=xml; elif LC_ALL=C grep -Iq . "$OLT_FILE"; then kind=text; fi
	printf 'state complete\nstored 1\nreason -\nkind %s\nsize %s\ncrc 1234abcd\nat %s\n' "$kind" "$(wc -c <"$OLT_FILE")" "$(($(cut -d. -f1 /proc/uptime) - 200))" >"$t/var/olt/info"
}
# The counters go on, as on a running unit: made up, about 160 Mbit/s for this ONU and 9 percent of
# the PON
tick() {
	n=0
	while sleep 1; do
		n=$((n + 1))
		j=$((n * 7919 % 13))
		{ echo "ds_frames $((1467480000 + n * 8000))"; echo "ds_fec 0"
			echo "ds_gem_idle $((11290000000000 + n * 56600000 + j * 90000))"
			echo "ds_bip_bits 5"; echo "ds_fec_lost_words 0"; } >"$t/c.new" && mv "$t/c.new" "$t/proc/nijika_pon_counters"
		{ echo "host_rx_bytes $((123456789012 + n * 3000000 + j * 40000))"
			echo "host_tx_bytes $((987654321012 + n * 20000000 + j * 300000))"
			echo "pon_rx_bytes $((987654321012 + n * 20000000 + j * 300000))"
			echo "pon_tx_bytes $((123456789012 + n * 3000000 + j * 40000))"; echo "chip_mc $((64000 + j % 3 * 1000))"; } >"$t/p.new" &&
			mv "$t/p.new" "$t/proc/nijika_ports"
		echo "cpu  $((6828 + n * 2)) 0 $((40858 + n * 3)) $((427356 + n * 95)) 0 0 726 0 0 0" >"$t/proc/stat"
	done 2>/dev/null
}
[ -n "${NO_FIBRE:-}" ] || { tick & ticker=$!; }
echo "http://127.0.0.1:$port"
# The firmware update works on files in the temporary directory. TRIAL=1: the running slot is not committed
python3 test/flash_files.py "$t"
[ -z "${TRIAL:-}" ] || NIJIKA="qemu-mips-static build/cli.elf" python3 -c "import sys; sys.path.insert(0, 'test'); import flash_files as f; f.make(sys.argv[1], {'sw_commit': '1'})" "$t"
export NIJIKA="qemu-mips-static $PWD/build/cli.elf"
qemu-mips-static -0 webd build/cli.elf -R "$t" -l "127.0.0.1:$port" -w "$PWD/build/rootfs/www"
