#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# SPDX-FileCopyrightText: 2026 Anime4000, ryukura (https://github.com/ryukora)
#
# Makes a directory that looks like a running unit, for nijika -R and webd -R: test/web_root.sh
# <directory> <session: unifi or lab> <omcid command...>. The status is made up, the OMCI
# entities come from omcid and the recorded session.
set -e
to=$1 session=$2
shift 2
cd "$(dirname "$0")/.."
mkdir -p "$to"
cp -r test/fixtures/web/. "$to/"
mkdir -p "$to/etc/config/nijika" "$to/var/etc"
python3 test/flash_files.py "$to"
mkdir -p "$to/usr/libexec/nijika"
cp image/fwu.sh "$to/usr/libexec/nijika/"
printf 'root::0:0:99999:7:::\n' >"$to/etc/shadow"
echo "variant=${VARIANT:-dev}" >>"$to/etc/nijika-release"
printf 'HALF_BRIDGE=%s\nPPPOE_VLAN=500\nPPPOE_USER=user@isp.example\nPPPOE_PASSWORD=not-a-real-one\nONT_PRESET=%s\n' \
	"${HALF_BRIDGE:-on}" "${ONT_PRESET:-dpn-fx3060v}" >"$to/etc/config/nijika/settings"
"$@" -r -b -s "$to/etc/config/nijika/settings" -p "$to/proc" -m "$to/var/run/omcid.mib" -q "$to/var/run/omcid.stats" \
	<"test/fixtures/omci-$session.txt" 2>/dev/null | grep -vE '^[0-9a-f]{96}$' >"$to/var/run/omcid.bridge" || true
# The leases of the router end some time after now: the files have the time of the PC
soon=$(($(date +%s) + 270))
{ echo "$soon 02:00:00:00:00:02 100.64.0.2 0 router"; echo "1573 02:00:00:00:00:03 100.64.0.2 0 -"; } >"$to/var/run/halfbridge/leases"
echo "$soon 00030001020000000002 00000001 2001:db8:1200::/56 fe80::2 0" >"$to/var/run/halfbridge/leases6"
# The PON Logger: light 400 s ago, so the capture is not complete
up=$(cut -d. -f1 /proc/uptime)
printf 'attempt 1\nlight %s000\no5 %s412\ndark -1\nlost 1\nsince %s000\nhighest 5\nin_o5 1\nbaseline 0\n' "$((up - 400))" "$((up - 398))" "$((up - 400))" >"$to/var/run/nijika/ponlog.state"
cp test/fixtures/ponlog.txt "$to/var/run/nijika/ponlog.first"
# The vendor of the OLT is masked in the recording
sed -i 's/^\(131\/0x0000 OLT-G[^:]*:\) 00000000/\1 414c434c/' "$to/var/run/omcid.mib"
# Made up: a class that this ONT does not have
[ ! -e "$to/var/run/omcid.stats" ] || echo 'me 1024 fake 3 0 0 -' >>"$to/var/run/omcid.stats"
printf 'server 162.159.200.1\nstratum 3\noffset_ms 12\nat %s\n' "$(($(cut -d. -f1 "$to/proc/uptime") - 200))" >"$to/var/run/nijika/ntp"
