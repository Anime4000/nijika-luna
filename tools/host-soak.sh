#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
# SPDX-FileCopyrightText: 2026 Anime4000, ryukura (https://github.com/ryukora)
#
# Long run of the host port on a unit with a test image (no root password).
#
#     tools/host-soak.sh <directory for the logs> [hours] [mode]
#
# It sets the mode, 8 by default, then each minute reads the write counter, the state and
# the uptime over SSH. Ping runs each second. In each hour it restarts services and saves a
# setting at minute 15, and sends nothing from minute 30 to 35. The last line of
# result.txt has the verdict. It goes on after an error, so that the log shows what came next.
set -u
dir=$1 hours=${2:-24} mode=${3:-8}
unit=192.168.1.1
param=/sys/module/nijika_host/parameters/mode
mkdir -p "$dir"
unit_sh() {
	timeout 20 ssh -q -o StrictHostKeyChecking=accept-new -o UserKnownHostsFile="$dir/known" \
		-o PubkeyAuthentication=no -o PasswordAuthentication=no -o ConnectTimeout=10 \
		"root@$unit" "$@"
}
state() { # uptime, set mode, running mode, sync, writes
	unit_sh 'cut -d. -f1 /proc/uptime; sed -nE "s/^(set|mode|sync|writes) //p" /proc/nijika_host' |
		tr '\n' ' '
}
say() { echo "$(date '+%F %T') $*" | tee -a "$dir/result.txt"; }

[ "$(unit_sh "cat $param")" = "$mode" ] || unit_sh "(sleep 1; echo $mode >$param) >/dev/null 2>&1 &"
sleep 15
read -r up0 set0 _ sync0 writes0 <<<"$(state)"
[ "${set0:-}" = "$mode" ] && [ "$sync0" = 1 ] || { say "START FAILED: $set0 $sync0"; exit 1; }
say "start: mode $mode, uptime $up0 s, writes $writes0, $hours h"

start=$SECONDS end=$((SECONDS + hours * 3600)) bad=0 polls=0 lost=0 ping=
trap 'kill $ping 2>/dev/null' EXIT
up=$up0
while [ $SECONDS -lt $end ]; do
	minute=$(((SECONDS - start) / 60 % 60))
	if [ $minute -ge 30 ] && [ $minute -lt 35 ]; then
		[ -z "$ping" ] || { kill "$ping"; ping=; }
		sleep 10
		continue
	fi
	if [ -z "$ping" ]; then
		ping -D -O -i 1 "$unit" >>"$dir/ping.txt" 2>&1 &
		ping=$!
	fi
	if [ $minute = 15 ]; then
		unit_sh 'killall syslogd klogd hostport; kill $(pidof watchdog)
			touch /etc/config/nijika/settings; sync' || true
	fi
	read -r now set run sync writes <<<"$(state)"
	polls=$((polls + 1))
	echo "$(date +%s) $now $set $run $sync $writes" >>"$dir/state.txt"
	if [ -z "${now:-}" ]; then
		lost=$((lost + 1)); say "no answer over SSH"
	elif [ "$now" -lt "$up" ] || [ "$set $sync $writes" != "$mode 1 $writes0" ]; then
		bad=$((bad + 1)); say "CHANGED: uptime $now, set $set, mode $run, sync $sync, writes $writes"
	fi
	up=${now:-$up}
	sleep $((60 - (SECONDS - start) % 60))
done
kill "$ping" 2>/dev/null; ping=; wait
answers=$(grep -c 'bytes from' "$dir/ping.txt") none=$(grep -c 'no answer yet' "$dir/ping.txt")
say "end: $polls polls, $bad with a change, $lost without an answer, ping $answers answers, $none without"
[ $bad = 0 ] && [ $lost = 0 ] && [ "$none" = 0 ] && say PASS || say "NOT CLEAN, see the logs"
