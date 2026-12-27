#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# SPDX-FileCopyrightText: 2026 Anime4000, ryukura (https://github.com/ryukora)
#
# Test level 2: each program of the rootfs, and vmlinux, against the ISA lists of
# the toolchain. The programs must pass isa-allowlist. The kernel must pass
# isa-audit, and what isa-allowlist reports must be in isa-kernel.txt.
#
#     OBJDUMP=... READELF=... sh test/isa.sh <rootfs directory> <vmlinux>
set -eu
rootfs=$1 vmlinux=$2
table=$(dirname "$0")/isa-kernel.txt
tmp=$(mktemp -d); trap 'rm -rf "$tmp"' EXIT
find "$rootfs" -type f | while IFS= read -r f; do
	[ "$(head -c 4 "$f" | od -An -tx1 | tr -d ' ')" != 7f454c46 ] || echo "$f"
done >"$tmp/list"
n=$(wc -l <"$tmp/list")
# busybox, dropbear, omcid, pppd, pppoe-ctl, dhcp6c, iptables, nbdhcpd and nbdhcp6d are always there. Fewer: the search is wrong.
[ "$n" -ge 9 ] || { echo "isa: only $n programs found"; exit 1; }
xargs isa-allowlist <"$tmp/list"

isa-audit "$vmlinux"
rc=0
isa-allowlist "$vmlinux" >"$tmp/kernel" 2>/dev/null || rc=$?
case $rc in
0) ;;
2)
	# "UNVERIFIED instructions: name(count) name(count)"
	sed -n 's/.*UNVERIFIED instructions: //p' "$tmp/kernel" | tr ' ' '\n' |
		sed 's/(.*//' | grep . >"$tmp/names"
	"$OBJDUMP" -d -m mips:isa32 "$vmlinux" | awk -F'\t' '
		FILENAME == ARGV[1] { names[$0] = 1; next }
		FILENAME == ARGV[2] {
			if ($0 ~ /^#/ || $0 == "") next
			split($0, w, " "); ok[w[1], w[2]] = 1; next
		}
		/^[0-9a-f]+ <.*>:$/ { fn = $0; sub(/^[^<]*</, "", fn); sub(/>:$/, "", fn); next }
		NF >= 3 {
			name = $3; gsub(/ /, "", name); code = $2; gsub(/ /, "", code)
			if (!(name in names)) next
			seen++
			if ((code, "*") in ok || (code, fn) in ok) next
			print "vmlinux: " fn ": " name " " code " is not in isa-kernel.txt"; bad++
		}
		END { if (!seen) { print "vmlinux: nothing found to compare"; bad++ }
			print "vmlinux: " seen + 0 " not on the allow list, " bad + 0 " of them not in isa-kernel.txt"; exit bad > 0 }
	' "$tmp/names" "$table" -
	;;
*) cat "$tmp/kernel"; exit 1 ;;
esac
echo "isa: $n programs and vmlinux pass"
