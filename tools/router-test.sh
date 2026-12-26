#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
#
# This PC plays the router behind a unit with PPPoE Half-Bridge.
#
#   sudo tools/router-test.sh <interface to the unit> [address of this PC on its other network]
#                             [seconds of the upload, default 8]
#
# The router is a network namespace with a macvlan interface on the given one. The settings of
# the PC do not change, and all of it is gone at the end. With the second argument an iperf3
# server runs on that address for the test, and the traffic goes router - unit - PPPoE server -
# this PC. The output goes to the terminal and to log/router-test.txt. About one minute.
set -u
cd "$(dirname "$0")/.." || exit 1
dev=${1:-} peer=${2:-} up=${3:-8}
if [ -z "$dev" ] || [ ! -d "/sys/class/net/$dev" ]; then
	sed -n '3,13s/^# \{0,1\}//p' "$0"; exit 2
fi
[ "$(id -u)" = 0 ] || { echo "root is needed: sudo $0 $*"; exit 2; }
for c in ip busybox ping curl iperf3 python3; do command -v $c >/dev/null || { echo "$c is missing"; exit 2; }; done
ns=nijika-router t=$(mktemp -d) server=""
ip netns list | grep -q "^$ns\b" && { echo "the namespace $ns exists: ip netns del $ns"; exit 2; }
finish() { [ -z "$server" ] || kill "$server" 2>/dev/null; ip netns del $ns 2>/dev/null; rm -rf "$t"; }
trap finish EXIT
mkdir -p log
exec > >(tee log/router-test.txt) 2>&1
[ -z "${SUDO_UID:-}" ] || chown "$SUDO_UID:${SUDO_GID:-0}" log log/router-test.txt 2>/dev/null

n() { ip netns exec $ns "$@"; }
bad=0
check() { # check <text> <command...>
	local what=$1
	shift
	if "$@" >"$t/out" 2>&1; then echo "ok    $what"; else
		echo "FAIL  $what"; sed 's/^/      /' "$t/out" | tail -n 5; bad=$((bad + 1)); fi
}
no() { ! "$@"; }

cat >"$t/lease" <<'X'
#!/bin/sh
[ "$1" = bound ] || [ "$1" = renew ] || exit 0
echo "address=$ip mask=$mask router=$router dns=$dns mtu=$mtu lease=$lease server=$serverid" >"$OUT"
ip addr flush dev "$interface"
ip addr add "$ip/32" dev "$interface"
ip link set "$interface" mtu "${mtu:-1500}"
ip route replace "$router" dev "$interface" scope link
ip route replace default via "$router" dev "$interface"
X
chmod 755 "$t/lease"
dhcp() { n env OUT="$t/$1" busybox udhcpc -i hb0 -n -q -f -t 5 -T 2 -O mtu -s "$t/lease"; }

echo "== $(date '+%F %T'), router on $dev"
ip netns add $ns || exit 1
ip link add link "$dev" name hb0 netns $ns type macvlan mode private || exit 1
n ip link set lo up
n ip link set hb0 up
sleep 1
check "DHCP gives an address" dhcp lease1
[ -s "$t/lease1" ] || { echo "no address, nothing more to test"; exit 1; }
cat "$t/lease1"
# Another DHCP server on the wire: then all below would test the wrong way
if ! grep -q ' server=198\.51\.100\.1$' "$t/lease1"; then
	echo "FAIL  this address is not from the unit, nothing more to test"; exit 1
fi
gw=$(sed 's/.*router=\([^ ]*\).*/\1/' "$t/lease1")
mtu=$(sed 's/.*mtu=\([0-9]*\).*/\1/' "$t/lease1")
case $mtu in ''|*[!0-9]*) mtu=1500 ;; esac

check "ping the unit, $gw" n ping -c 3 -i 0.2 -W 1 "$gw"
check "ping the Internet, 1.1.1.1" n ping -c 5 -i 0.2 -W 2 1.1.1.1
# To the PC when it is there: the Internet of a lab can have a smaller MTU
check "$mtu bytes without fragments" n ping -c 5 -i 0.2 -W 2 -M "do" -s $((mtu - 28)) "${peer:-1.1.1.1}"
check "SSH of the unit at $gw answers" n timeout 5 bash -c "exec 3<>/dev/tcp/$gw/22 || exit 1; read -rt 4 -u 3 l; [ -n \"\$l\" ]"
check "telnet of the unit at $gw is closed" no n timeout 2 bash -c "exec 3<>/dev/tcp/$gw/23"
check "the management address of the unit is closed for this router" \
	no n timeout 2 bash -c "exec 3<>/dev/tcp/192.168.1.1/22"

# What arrives at this PC, once from the right source and once from a wrong one. The engine
# may take the session a moment after the first packets, so both ways are tested.
arrives() { # arrives <source address>: 0 when one of 20 packets came
	python3 - "$peer" "$1" "$ns" <<'X'
import socket, subprocess, sys
peer, source, ns = sys.argv[1:]
r = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
r.bind((peer, 5298))
r.settimeout(2)
send = ("import socket,sys,time\ns=socket.socket(socket.AF_INET,socket.SOCK_DGRAM)\ns.bind((sys.argv[2],0))\n"
        "for i in range(20):\n s.sendto(b'nijika',(sys.argv[1],5298)); time.sleep(.02)")
subprocess.run(["ip", "netns", "exec", ns, "python3", "-c", send, peer, source], check=True)
got = set()
try:
    while True:
        got.add(r.recvfrom(100)[1][0])
except socket.timeout:
    pass
print("came from:", got or "none")
sys.exit(0 if source in got else 1)
X
}
if [ -n "$peer" ]; then
	n ip addr add 192.0.2.77/32 dev lo
	sleep 4
	check "a packet with the right source address arrives" arrives "$(sed 's/address=\([^ ]*\).*/\1/' "$t/lease1")"
	check "one with another source address does not" no arrives 192.0.2.77
fi

# The MSS that each side of a TCP connection got from the other. The router says 1500 bytes for
# this test, as a host behind it would. A PPPoE server can correct the MSS as well, so the rule
# of the unit also needs a look at its counters: iptables -nvL HALFBRIDGE_FWD
mss() {
	python3 - "$peer" "$ns" "$1" <<'X'
import socket, subprocess, sys
peer, ns, most = sys.argv[1:]
s = socket.socket()
s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
s.bind((peer, 5297))
s.listen()
s.settimeout(5)
get = "s.getsockopt(socket.IPPROTO_TCP, socket.TCP_MAXSEG)"
c = subprocess.Popen(["ip", "netns", "exec", ns, "python3", "-c", "import socket,sys,time\n"
    "s=socket.create_connection((sys.argv[1],5297),5); time.sleep(.3); print(" + get + ")", peer],
    stdout=subprocess.PIPE)
a, _ = s.accept()
up, down = a.getsockopt(socket.IPPROTO_TCP, socket.TCP_MAXSEG), int(c.communicate()[0])
print("MSS for the server", up, "and for the router", down, "at most", most)
sys.exit(max(up, down) > int(most))
X
}
if [ -n "$peer" ]; then
	n ip link set hb0 mtu 1500
	check "the MSS fits, both ways" mss $((mtu - 40))
	cat "$t/out"
	if [ "$mtu" -lt 1500 ]; then
		# A host with 1500 bytes behind the router. The unit answers for the smaller way.
		# shellcheck disable=SC2016 # for the inner shell
		check "too large a packet: the unit answers with its MTU" n sh -c \
			'ping -c 3 -i 0.3 -W 1 -M "do" -s 1472 "$1" 2>&1 | grep "From $2 .*mtu = $3"' x "$peer" "$gw" "$mtu"
		n ip route flush cache
		check "the same packet without DF arrives" n ping -c 3 -i 0.3 -W 1 -M dont -s 1472 "$peer"
	fi
	n ip link set hb0 mtu "$mtu"
fi

host=speed.cloudflare.com
a=$(getent ahostsv4 $host | awk 'NR == 1 { print $1 }')
if [ -n "$a" ]; then
	check "a web server, 20 MB by HTTPS" n curl -sS -m 25 --resolve "$host:443:$a" -o /dev/null \
		-w '%{size_download} bytes, %{speed_download} bytes/s\n' "https://$host/__down?bytes=20000000"
	cat "$t/out"
else
	echo "skip  a web server: no name service on this PC"
fi
if [ -n "$peer" ]; then
	iperf3 -s -B "$peer" -p 5299 >/dev/null 2>&1 &
	server=$!
	sleep 0.5
	for way in "up:$up" "down:8 -R"; do
		# shellcheck disable=SC2086 # the time, and -R or nothing
		check "TCP $way s" n timeout $((up + 20)) iperf3 -c "$peer" -p 5299 -P 4 -t ${way#*:}
		grep -E '^\[SUM\].*(sender|receiver)' "$t/out"
	done
fi

n ip link set hb0 down; sleep 3; n ip link set hb0 up; sleep 1
check "the router starts again: DHCP" dhcp lease2
check "the same address as before" cmp <(cut -d' ' -f1 "$t/lease1") <(cut -d' ' -f1 "$t/lease2")
check "ping the Internet again" n ping -c 3 -i 0.2 -W 2 1.1.1.1
echo "== $bad failed"
[ $bad = 0 ]
