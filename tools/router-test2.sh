#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
# SPDX-FileCopyrightText: 2026 Anime4000, ryukura (https://github.com/ryukora)
#
# Speed of a unit with PPPoE Half-Bridge beyond 1 Gbit/s, with a second PC behind the server.
#
#   sudo tools/router-test2.sh <interface to the unit> [seconds of each run, default 10]
#
# This PC plays the router, as in router-test.sh. The load comes from a Windows PC on the LAN of
# the PPPoE server, a MikroTik. Both are used over screen sessions of the user who calls sudo:
#   windows    a cmd.exe prompt with iperf3 in the path   (other name: WINDOWS=<session>)
#   mikrotik   a RouterOS prompt                          (other name: MIKROTIK=<session>)
# The Windows PC connects to the router, so its firewall needs no rule. During each run the
# MikroTik reports the load of each CPU core and the rate of its port (PORT=<name>, ether1).
# When a core is at its limit, or its port loses packets, the number is not that of the unit.
# Nothing is changed on both. The output goes to the terminal and to log/router-test2.txt.
set -u
cd "$(dirname "$0")/.." || exit 1
dev=${1:-} time=${2:-10}
if [ -z "$dev" ] || [ ! -d "/sys/class/net/$dev" ]; then sed -n '3,16s/^# \{0,1\}//p' "$0"; exit 2; fi
case $time in *[!0-9]*) echo "seconds: a number"; exit 2 ;; esac
if [ "$(id -u)" != 0 ] || [ -z "${SUDO_USER:-}" ]; then echo "call it with sudo"; exit 2; fi
for c in ip busybox screen iperf3 python3; do command -v $c >/dev/null || { echo "$c is missing"; exit 2; }; done
win=${WINDOWS:-windows} mt=${MIKROTIK:-mikrotik} port=${PORT:-ether1}
scr() { sudo -u "$SUDO_USER" screen -S "$1" -p 0 -X "${@:2}"; }
for s in "$win" "$mt"; do scr "$s" version >/dev/null || { echo "no screen session $s of $SUDO_USER"; exit 2; }; done
ns=nijika-router t=$(mktemp -d) shot=log/screen.tmp
ip netns list | grep -q "^$ns\b" && { echo "the namespace $ns exists: ip netns del $ns"; exit 2; }
finish() { [ ! -s "$t/a4" ] || give_back; ip netns pids $ns 2>/dev/null | xargs -r kill; ip netns del $ns 2>/dev/null; rm -rf "$t" "$shot"; }
trap finish EXIT
trap 'exit 1' INT TERM
sudo -u "$SUDO_USER" mkdir -p log
: >>log/router-test2.txt
chown "$SUDO_USER" log/router-test2.txt
exec > >(tee log/router-test2.txt) 2>&1
n() { ip netns exec $ns "$@"; }
# The unit has one address and one prefix, and the next router gets them only when
# this one gives them back
give_back() {
	ip netns exec $ns busybox udhcpc -i hb0 -n -f -t 3 -T 1 -R -s /bin/true >/dev/null 2>&1 &
	sleep 1.5
	kill $! 2>/dev/null && wait $! 2>/dev/null
	[ ! -s "$t/a6" ] || n python3 tools/release6.py hb0 >/dev/null 2>&1
}
bad=0

cat >"$t/lease" <<'X'
#!/bin/sh
[ "$1" = bound ] || exit 0
ip -4 addr flush dev "$interface"
ip addr add "$ip/32" dev "$interface"
ip link set "$interface" mtu "${mtu:-1500}"
ip route replace "$router" dev "$interface" scope link
ip route replace default via "$router" dev "$interface"
echo "$ip ${mtu:-1500} $serverid" >"$OUT"
X
cat >"$t/lease6" <<'X'
#!/bin/sh
[ -z "$ipv6prefix" ] || echo "$ipv6prefix" >"$OUT"
X
chmod 755 "$t/lease" "$t/lease6"

echo "== $(date '+%F %T'), router on $dev, $(cat "/sys/class/net/$dev/speed") Mbit/s, load from $win"
ip netns add $ns || exit 1
ip link add link "$dev" name hb0 netns $ns type macvlan mode private || exit 1
n ip link set lo up
n sh -c "echo 2 >/proc/sys/net/ipv6/conf/hb0/accept_ra"
n ip link set hb0 up
sleep 1
# A router before this one can have the address for up to 300 s more
for i in $(seq 32); do
	n env OUT="$t/a4" busybox udhcpc -i hb0 -n -q -f -t 5 -T 2 -O mtu -s "$t/lease" >/dev/null 2>&1
	[ ! -s "$t/a4" ] || break
	[ "$i" != 1 ] || echo "      no address yet, another router may have it: waiting up to 5 minutes"
done
[ -s "$t/a4" ] || { echo "FAIL  no address from the unit"; exit 1; }
read -r own4 mtu server <"$t/a4"
[ "$server" = 198.51.100.1 ] || { echo "FAIL  this address is not from the unit"; exit 1; }
own6=""
for _ in 1 2 3 4 5 6 7 8; do n ip -6 route show default | grep -q 'via fe80::1 ' && break; sleep 1; done
if n env OUT="$t/a6" busybox udhcpc6 -i hb0 -n -q -f -t 5 -T 2 -d -r no -s "$t/lease6" >/dev/null 2>&1 && [ -s "$t/a6" ]; then
	own6=$(sed 's/[0-9a-f]*\/.*/1/' "$t/a6")
	n ip -6 addr add "$own6/128" dev lo
fi
echo "ok    router: $own4, MTU $mtu, IPv6 ${own6:-none}"
n ping -c 5 -i 0.2 -W 1 1.1.1.1 >/dev/null
[ -z "$own6" ] || n ping -6 -I "$own6" -c 5 -i 0.2 -W 1 2606:4700:4700::1111 >/dev/null
sleep 3	# the routing engine takes both

# One line for each half second: load of the cores in percent, bits/s in and out of the port
# shellcheck disable=SC2016 # the variables are those of RouterOS, screen needs \$
watch='{:local a [/interface monitor-traffic '$port' once as-value]; :local c ""; :foreach k in=[/system resource cpu find] do={:set c (\$c . " " . [/system resource cpu get \$k load])}; :put ("NL" . \$c . " rx " . (\$a->"rx-bits-per-second") . " tx " . (\$a->"tx-bits-per-second") . " full " . [/interface ethernet get '$port' rx-overflow]); :delay 500ms}'

report() { # the lines of the MikroTik, then the results of the iperf3 servers
	python3 - "$@" <<'X'
import json, re, sys
shot, seconds, what, files = sys.argv[1], int(sys.argv[2]), sys.argv[3], sys.argv[4:]
bad, text = 0, []
for f in files:
    way, name = f.split("=")
    try:
        with open(name, encoding="utf-8") as h:
            end = json.load(h)["end"]
        rate = (end.get("sum_received") or {}).get("bits_per_second") or end["sum_sent"]["bits_per_second"]
        text.append(f"{way} {rate / 1e6:.0f} Mbit/s, {end['sum_sent'].get('retransmits', '-')} sent again")
    except (OSError, ValueError, KeyError) as e:
        text.append(f"{way} no result ({type(e).__name__})")
        bad = 1
print("FAIL " if bad else "ok   ", what + ":", "; ".join(text))
rows, full = [], []
with open(shot, encoding="utf-8", errors="replace") as h:
    screen = h.read()
for m in re.finditer(r"^NL((?: \d+)+) rx (\d+) tx (\d+)(?: full (\d+))?", screen[screen.rfind("> :for i from="):], re.M):
    rows.append(([int(x) for x in m[1].split()], int(m[2]), int(m[3])))
    full.append(int(m[4] or 0))
rows = rows[2:-1] if len(rows) > 6 else rows  # without the start and the end of the run
if rows:
    cores = [sum(r[0][i] for r in rows) / len(rows) for i in range(len(rows[0][0]))]
    print("      MikroTik cores", " ".join(f"{c:.0f}%" for c in cores), "highest", f"{max(max(r[0]) for r in rows)}%,",
          f"port in {sum(r[1] for r in rows) / len(rows) / 1e6:.0f} and out {sum(r[2] for r in rows) / len(rows) / 1e6:.0f} Mbit/s,",
          len(rows), "samples")
    if full[-1] > full[0]:
        print(f"      {full[-1] - full[0]} packets lost at the port of the MikroTik, its receive buffer was full")
    if max(cores) >= 90:
        print("      a core of the MikroTik is at its limit: the unit can be faster than this")
else:
    print("      no numbers from the MikroTik")
sys.exit(bad)
X
}
run() { # run <text> <seconds> <way>=<address> ...: way is up, down or up@<Mbit/s>, seen from the router
	local what=$1 sec=$2 p=5401 cmd="" files=() pids=() one way more
	shift 2
	for one in "$@"; do
		way=${one%%=*}
		n iperf3 -s -1 -J -B "${one#*=}" -p $p >"$t/$p.json" 2>&1 &
		pids+=($!)
		files+=("$way=$t/$p.json")
		case $way in down) more="" ;; up) more=" -R" ;; *) more=" -R -b $((${way#*@} / 4))M" ;; esac
		cmd="$cmd${cmd:+ & }start /b iperf3 -c ${one#*=} -p $p -P 4 -t $sec$more"
		p=$((p + 1))
	done
	sleep 0.5
	scr "$win" stuff "cls & $cmd"$'\r'
	scr "$mt" stuff ":for i from=1 to=$((sec * 2 - 2)) do=$watch"$'\r'
	for _ in $(seq $((sec + 12))); do
		sleep 1
		kill -0 "${pids[@]}" 2>/dev/null || break
	done
	kill "${pids[@]}" 2>/dev/null
	sleep 2
	scr "$mt" hardcopy -h "$PWD/$shot"
	sleep 0.5
	report "$shot" "$sec" "$what" "${files[@]}" && return
	bad=$((bad + 1))
	scr "$win" hardcopy "$PWD/$shot"
	sleep 0.5
	grep -av '^ *$' "$shot" | tail -n 6 | sed 's/^/      /'
}
run "IPv4 up" "$time" "up=$own4"
run "IPv4 down" "$time" "down=$own4"
run "IPv4 both ways" "$time" "up=$own4" "down=$own4"
# The same with room on the fibre: tells if a full upload is what holds the download back
run "IPv4 both ways, upload with a limit" "$time" "up@800=$own4" "down=$own4"
if [ -n "$own6" ]; then
	run "IPv6 up" "$time" "up=$own6"
	run "IPv6 down" "$time" "down=$own6"
else
	echo "skip  IPv6: the unit gives no prefix"
fi
echo "== $bad failed"
[ $bad = 0 ]
