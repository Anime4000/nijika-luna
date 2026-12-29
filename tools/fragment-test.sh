#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
# SPDX-FileCopyrightText: 2026 Anime4000, ryukura (https://github.com/ryukora)
#
# Who routes IPv4 fragments: the CPU or the switch? For a unit with the Half-Bridge and hardware
# forwarding on, from a PC behind its router.
#
#   tools/fragment-test.sh [address of the unit] [address on the Internet that answers to ping]
#
# Three rounds: CPU, switch, CPU again. Each sends 75 pings that must be split and 75 that fit, and counts their
# fragments on the CPU of the unit with two firewall rules that only count. About 70 s. It is a run time
# switch: no reboot, and nothing is saved. The unit goes back to what it had and drops the two rules by itself after
# 100 s, also when this PC loses it.
set -u
unit=${1:-198.51.100.1} far=${2:-1.1.1.1} f=/proc/nijika_l34_fragments
t=$(mktemp -d) mark=/var/run/fragment-test.$$ bad=0
u() { timeout 15 ssh -q -o ConnectTimeout=5 -o StrictHostKeyChecking=no -o UserKnownHostsFile=/dev/null "root@$unit" "$@"; }
rules() { echo "iptables -t mangle -$1 FORWARD -f -s $far; iptables -t mangle -$1 FORWARD -f -d $far;"; }
# shellcheck disable=SC2317,SC2329 # the trap calls it
finish() { u "rm -f $mark; echo $was >$f; $(rules D)" 2>/dev/null; rm -rf "$t"; }
if ! u "[ -e $f ] && [ \"\$(cat /proc/nijika_l34_route)\" != off ]"; then
	echo "$unit: no answer, no $f in its image, or hardware forwarding is off"; rm -rf "$t"; exit 2
fi
was=$(u "cat $f")
case $was in cpu|switch) ;; *) echo "$unit: no value in $f"; rm -rf "$t"; exit 2 ;; esac
trap finish EXIT
trap 'exit 1' INT TERM
[[ $far =~ ^[0-9.]+$ ]] || { echo "$far: not an IPv4 address"; exit 2; }
u ": >$mark; $(rules I) (sleep 100; [ -e $mark ] || exit; rm $mark; echo $was >$f; $(rules D)) >/dev/null 2>&1 </dev/null &" || { echo "FAIL  the rules that count"; exit 1; }

# <fragments of the test on the CPU> <total ticks> <idle ticks> <session>
look() {
	u "iptables -t mangle -L FORWARD -v -n -x | awk -v a=$far '\$0 ~ / -f / && (\$7 == a || \$8 == a) { n += \$1 } END { print n + 0 }'; awk '/^cpu / { n = 0; for (i = 2; i <= NF; i++) n += \$i; print n, \$5 }' /proc/stat
		cut -d' ' -f1 /proc/nijika_l34_route" | tr '\n' ' '
}
got() { sed -n 's/.* \([0-9]*\) received.*/\1/p' "$1"; }

round() { # round <name> <cpu or switch>
	local a b
	u "echo $2 >$f"
	[ "$(u "cat $f")" = "$2" ] || { echo "FAIL  $f does not take $2"; exit 1; }
	sleep 1
	read -r -a a <<<"$(look)"
	# The pattern: ping tells when a byte of the answer is wrong
	ping -4 -M dont -c 75 -i 0.2 -W 2 -s 2000 -p a55a "$far" >"$t/split" 2>&1 &
	ping -4 -c 75 -i 0.2 -W 2 -s 1200 -p a55a "$far" >"$t/whole" 2>&1 &
	wait
	read -r -a b <<<"$(look)"
	if [ ${#a[@]} != 4 ] || [ ${#b[@]} != 4 ]; then echo "FAIL  $1: the unit does not answer"; exit 1; fi
	forwarded=$((b[0] - a[0])) split=$(got "$t/split") whole=$(got "$t/whole")
	printf '%-10s split %s/75, whole %s/75, their fragments on the CPU %s, CPU busy %s %%\n' "$1" "${split:-0}" "${whole:-0}" "$forwarded" \
		$((100 - 100 * (b[2] - a[2]) / (b[1] - a[1])))
	grep -h 'wrong data' "$t/split" "$t/whole" && bad=1
	[ "${a[3]}" = "${b[3]}" ] || { echo "FAIL  another PPPoE session"; bad=1; }
}
round CPU cpu; f1=$forwarded s1=${split:-0}
round switch switch; f2=$forwarded s2=${split:-0} w2=${whole:-0}
round "CPU again" cpu; f3=$forwarded
[ "$s1" -gt 0 ] || { echo "SKIP  $far does not answer to split pings"; exit 2; }
# -f counts all but the first fragment, so 75 pings give 75 or more
if [ "$f1" -lt 50 ] || [ "$f3" -lt 50 ]; then echo "FAIL  the count does not work"; bad=1; fi
if [ "$s2" -lt $((s1 - 4)) ] || [ "$w2" -lt 71 ]; then echo "FAIL  packets are lost with the switch"; bad=1; fi
if [ "$f2" -gt 5 ]; then echo "FAIL  the fragments are still on the CPU"; bad=1; fi
[ $bad = 0 ] && echo "ok    the switch routes fragments"
exit $bad
