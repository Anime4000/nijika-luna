#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
# SPDX-FileCopyrightText: 2026 Anime4000, ryukura (https://github.com/ryukora)
#
# This PC plays the router behind a unit with PPPoE Half-Bridge.
#
#   sudo tools/router-test.sh <interface to the unit> [address of this PC on its other network]
#                             [seconds of the upload, default 8]
#
# The router is a network namespace with a macvlan interface on the given one. The settings of
# the PC do not change, and all of it is gone at the end. With the second argument an iperf3
# server runs on that address for the test, and the traffic goes router - unit - PPPoE server -
# this PC. The output goes to the terminal and to log/router-test.txt. About two minutes.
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
# shellcheck disable=SC2086 # more than one
finish() { [ ! -s "$t/lease1" ] || give_back; [ -z "$server" ] || kill $server 2>/dev/null; ip netns del $ns 2>/dev/null; rm -rf "$t"; }
trap finish EXIT
mkdir -p log
exec > >(tee log/router-test.txt) 2>&1
[ -z "${SUDO_UID:-}" ] || chown "$SUDO_UID:${SUDO_GID:-0}" log log/router-test.txt 2>/dev/null

n() { ip netns exec $ns "$@"; }
# The unit has one address and one prefix, and the next router gets them only when
# this one gives them back
give_back() {
	ip netns exec $ns busybox udhcpc -i hb0 -n -f -t 3 -T 1 -R -s /bin/true >/dev/null 2>&1 &
	sleep 1.5
	kill $! 2>/dev/null && wait $! 2>/dev/null
	[ ! -s "$t/prefix1" ] || n python3 tools/release6.py hb0 >/dev/null 2>&1
}
bad=0
check() { # check <text> <command...>
	local what=$1
	shift
	if "$@" >"$t/out" 2>&1; then echo "ok    $what"; else
		echo "FAIL  $what"; sed 's/^/      /' "$t/out" | tail -n 5; bad=$((bad + 1)); fi
}
no() { ! "$@"; }
# The CPU of the unit alone gives about 90 Mbit/s, so a lower rate than this is a routing engine
# that is not on. For a unit with OFFLOAD=off: sudo MIN_RATE=0 tools/router-test.sh ...
min=${MIN_RATE:-300}
rate() { # rate <output of iperf3>: the receiver got that much
	awk -v min="$min" '/^\[SUM\].*receiver/ { r = $6; if ($7 ~ /^G/) r *= 1000; if ($7 ~ /^K/) r /= 1000; got = 1 }
		END { printf "%d Mbit/s, at least %d\n", r, min; exit !(got && r >= min) }' "$1"
}

cat >"$t/lease" <<'X'
#!/bin/sh
[ "$1" = bound ] || [ "$1" = renew ] || exit 0
echo "address=$ip mask=$mask router=$router dns=$dns mtu=$mtu lease=$lease server=$serverid" >"$OUT"
ip -4 addr flush dev "$interface"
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
n sh -c "echo 2 >/proc/sys/net/ipv6/conf/hb0/accept_ra"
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
# The engine can still have the router before this one. The service looks every 2 s.
answered() {
	local from now
	from=$(date +%s%3N)
	until n ping -c 1 -W 0.2 1.1.1.1; do [ $(($(date +%s%3N) - from)) -lt 3000 ] || return 1; done
	now=$(date +%s%3N)
	echo "first answer after $((now - from)) ms"
}
check "the Internet answers a new router within 3 s" answered
tail -n 1 "$t/out"
check "ping the Internet, 1.1.1.1" n ping -c 5 -i 0.2 -W 2 1.1.1.1
# To the PC when it is there: the Internet of a lab can have a smaller MTU
check "$mtu bytes without fragments" n ping -c 5 -i 0.2 -W 2 -M "do" -s $((mtu - 28)) "${peer:-1.1.1.1}"
check "SSH of the unit at $gw answers" n timeout 5 bash -c "exec 3<>/dev/tcp/$gw/22 || exit 1; read -rt 4 -u 3 l; [ -n \"\$l\" ]"
check "telnet of the unit at $gw is closed" no n timeout 2 bash -c "exec 3<>/dev/tcp/$gw/23"
check "the management address of the unit is closed for this router" \
	no n timeout 2 bash -c "exec 3<>/dev/tcp/192.168.1.1/22"

# What arrives at this PC, once from the right source and once from a wrong one. The engine
# may take the session a moment after the first packets, so both ways are tested.
arrives() { # arrives <address of this PC> <source address>: 0 when one of 20 packets came
	python3 - "$1" "$2" "$ns" <<'X'
import ipaddress, socket, subprocess, sys
peer, source, ns = sys.argv[1:]
source = str(ipaddress.ip_address(source))
fam = "AF_INET6" if ":" in peer else "AF_INET"
r = socket.socket(getattr(socket, fam), socket.SOCK_DGRAM)
r.bind((peer, 5298))
r.settimeout(2)
send = ("import socket,sys,time\ns=socket.socket(socket." + fam + ",socket.SOCK_DGRAM)\ns.bind((sys.argv[2],0))\n"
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
	check "a packet with the right source address arrives" arrives "$peer" "$(sed 's/address=\([^ ]*\).*/\1/' "$t/lease1")"
	check "one with another source address does not" no arrives "$peer" 192.0.2.77
fi

# The MSS that each side of a TCP connection got from the other. The router says 1500 bytes for
# this test, as a host behind it would. A PPPoE server can correct the MSS as well, so the rule
# of the unit also needs a look at its counters: iptables -nvL HALFBRIDGE_FWD
mss() { # mss <address of this PC> <most> [address of the router]
	python3 - "$1" "$ns" "$2" "${3:-}" <<'X'
import socket, subprocess, sys
peer, ns, most, own = sys.argv[1:]
s = socket.socket(socket.AF_INET6 if ":" in peer else socket.AF_INET)
s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
s.bind((peer, 5297))
s.listen()
s.settimeout(5)
get = "s.getsockopt(socket.IPPROTO_TCP, socket.TCP_MAXSEG)"
c = subprocess.Popen(["ip", "netns", "exec", ns, "python3", "-c", "import socket,sys,time\n"
    "s=socket.create_connection((sys.argv[1],5297),5,(sys.argv[2],0) if sys.argv[2] else None); time.sleep(.3); print(" + get + ")", peer, own],
    stdout=subprocess.PIPE)
a, _ = s.accept()
up, down = a.getsockopt(socket.IPPROTO_TCP, socket.TCP_MAXSEG), int(c.communicate()[0])
print("MSS for the server", up, "and for the router", down, "at most", most)
sys.exit(max(up, down) > int(most))
X
}
if [ -n "$peer" ]; then
	n ip link set hb0 mtu 1500
	check "the MSS fits, both ways" mss "$peer" $((mtu - 40))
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
		cp "$t/out" "$t/rate"
		check "TCP $way s: the switch routes, at least $min Mbit/s" rate "$t/rate"
	done
fi

# IPv6: the unit gives the prefix of the session, all of it goes over its CPU. The first address
# of the prefix is the one of this router.
cat >"$t/lease6" <<'X'
#!/bin/sh
[ -z "$ipv6prefix" ] || { echo "$ipv6prefix" >"$OUT"; echo "$dns" >"$OUT.dns"; }
X
chmod 755 "$t/lease6"
dhcp6() { rm -f "$t/$1"; n env OUT="$t/$1" busybox udhcpc6 -i hb0 -n -q -f -t 5 -T 2 -d -r no -O dns -s "$t/lease6" && [ -s "$t/$1" ]; }
ra() { for _ in 1 2 3 4 5 6 7 8; do n ip -6 route show default | grep -q 'via fe80::1 ' && return 0; sleep 1; done; return 1; }
# The name servers in the router advertisement (RFC 8106), one line
rdnss() {
	n python3 - <<'X'
import socket, struct, time
s = socket.socket(socket.AF_INET6, socket.SOCK_RAW, socket.IPPROTO_ICMPV6)
s.setsockopt(socket.IPPROTO_IPV6, socket.IPV6_MULTICAST_HOPS, 255)
on = socket.if_nametoindex("hb0")
end = time.time() + 8
while time.time() < end:
    s.sendto(struct.pack(">BBHI", 133, 0, 0, 0), ("ff02::2", 0, 0, on))
    s.settimeout(2)
    try:
        while True:
            m, a = s.recvfrom(1500)
            if m[0] != 134 or a[0].split("%")[0] != "fe80::1":
                continue
            o, found = m[16:], []
            while len(o) >= 8 and o[1]:
                if o[0] == 25:
                    found += [socket.inet_ntop(socket.AF_INET6, o[i:i + 16]) for i in range(8, o[1] * 8, 16)]
                o = o[o[1] * 8:]
            print(*found)
            raise SystemExit(0)
    except socket.timeout:
        pass
raise SystemExit(1)
X
}
# An AAAA question to this server over IPv6: prints the first address of the answer
ask6() { # ask6 <server> <name>
	n python3 - "$1" "$2" "$own6" <<'X'
import socket, struct, sys
server, name, own = sys.argv[1:]
q = struct.pack(">6H", 0x4e4c, 0x100, 1, 0, 0, 0) + b"".join(bytes([len(x)]) + x.encode() for x in name.split(".")) + b"\0\0\x1c\0\1"
s = socket.socket(socket.AF_INET6, socket.SOCK_DGRAM)
s.bind((own, 0))
s.settimeout(2)
for _ in range(3):
    s.sendto(q, (server, 53))
    try:
        m = s.recv(1500)
    except socket.timeout:
        continue
    p = len(q)
    for _ in range(struct.unpack(">H", m[6:8])[0]):
        while m[p] and m[p] < 0xc0:
            p += m[p] + 1
        p += 2 if m[p] else 1
        kind, _, _, size = struct.unpack(">HHIH", m[p:p + 10])
        if kind == 28:
            print(socket.inet_ntop(socket.AF_INET6, m[p + 10:p + 26]))
            sys.exit(0)
        p += 10 + size
sys.exit("no answer from " + server)
X
}
own6="" peer6=""
if ra; then
	echo "ok    IPv6: default route to the unit, fe80::1"
	# A router before this one can have it for up to 300 s more
	for _ in $(seq 24); do
		dhcp6 prefix1 >/dev/null 2>&1 && break
		[ -n "${waited:-}" ] || echo "      no prefix yet, another router may have it: waiting up to 5 minutes"
		waited=1
	done
	check "DHCPv6 gives a prefix" [ -s "$t/prefix1" ]
	if [ -s "$t/prefix1" ]; then
		cat "$t/prefix1"
		own6=$(sed 's/[0-9a-f]*\/.*/1/' "$t/prefix1")
		n ip -6 addr add "$own6/128" dev lo
	fi
	check "SSH of the unit is closed over IPv6" no n timeout 2 bash -c "exec 3<>/dev/tcp/fe80::1%hb0/22"
else
	echo "skip  IPv6: no router advertisement from the unit"
fi
# The Internet over IPv6. A lab server without a way out has none: skipped, not passed.
if [ -n "$own6" ]; then
	# busybox writes each address in full
	dns6=$(python3 -c 'import ipaddress, sys; print(*[ipaddress.ip_address(x) for x in sys.argv[1].split()])' "$(cat "$t/prefix1.dns")")
	if [ -n "$dns6" ]; then
		echo "name servers by DHCPv6: $dns6"
		# shellcheck disable=SC2016 # for the inner shell
		check "IPv6: the same name servers in the router advertisement" sh -c '[ "$1" = "$2" ]' x "$(rdnss)" "$dns6"
		for d in $dns6; do check "IPv6: the name server $d answers" ask6 "$d" speed.cloudflare.com; done
	else
		echo "skip  IPv6 name servers: the unit gives none"
	fi
	if n ping -6 -I "$own6" -c 3 -i 0.3 -W 2 2606:4700:4700::1111 >/dev/null 2>&1; then
		echo "ok    IPv6: ping the Internet, 2606:4700:4700::1111"
		a=$(ask6 "${dns6%% *}" $host 2>/dev/null)
		[ -n "$a" ] || a=$(getent ahostsv6 $host | awk 'NR == 1 { print $1 }')
		check "IPv6: a web server, 20 MB by HTTPS" n curl -6 -sS -m 25 --interface "$own6" --resolve "$host:443:[$a]" -o /dev/null \
			-w '%{size_download} bytes, %{speed_download} bytes/s, from %{remote_ip}\n' "https://$host/__down?bytes=20000000"
		cat "$t/out"
	else
		echo "skip  IPv6 Internet: no answer from 2606:4700:4700::1111"
	fi
fi
if [ -n "$own6" ] && [ -n "$peer" ]; then
	on=$(ip -4 -o addr show to "$peer" | awk '{ print $2; exit }')
	peer6=$(ip -6 -o addr show dev "$on" scope global -deprecated | awk '{ sub("/.*", "", $4); print $4; exit }')
	[ -n "$peer6" ] || echo "skip  IPv6 to this PC: it has no global address on $on"
fi
if [ -n "$peer6" ]; then
	check "IPv6: ping this PC over the server" n ping -6 -I "$own6" -c 5 -i 0.2 -W 2 "$peer6"
	check "IPv6: $mtu bytes without fragments" n ping -6 -I "$own6" -c 5 -i 0.2 -W 2 -M "do" -s $((mtu - 48)) "$peer6"
	n ip -6 addr add fd00:bad::77/128 dev lo
	check "IPv6: a packet with the right source address arrives" arrives "$peer6" "$own6"
	check "IPv6: one with another source address does not" no arrives "$peer6" fd00:bad::77
	check "IPv6: the MSS fits, both ways" mss "$peer6" $((mtu - 60)) "$own6"
	cat "$t/out"
	iperf3 -s -B "$peer6" -p 5296 >/dev/null 2>&1 &
	server="$server $!"
	sleep 0.5
	for way in "up:6" "down:6 -R"; do
		# shellcheck disable=SC2086 # the time, and -R or nothing
		check "IPv6: TCP $way s" n timeout 20 iperf3 -6 -c "$peer6" -B "$own6" -p 5296 -P 4 -t ${way#*:}
		grep -E '^\[SUM\].*receiver' "$t/out"
		cp "$t/out" "$t/rate"
		check "IPv6: TCP $way s: the switch routes, at least $min Mbit/s" rate "$t/rate"
	done
	n iperf3 -6 -c "$peer6" -B "$own6" -p 5296 -P 4 -t 8 >"$t/six" 2>&1 &
	six=$!
	sleep 1
	check "IPv4 while IPv6 has full load: TCP up, 5 s" n timeout 20 iperf3 -c "$peer" -p 5299 -P 4 -t 5
	grep -E '^\[SUM\].*receiver' "$t/out"
	wait $six
	grep -E '^\[SUM\].*receiver' "$t/six" | sed 's/$/  (IPv6 at the same time)/'
fi

n ip link set hb0 down; sleep 3; n ip link set hb0 up; sleep 1
check "the router starts again: DHCP" dhcp lease2
check "the same address as before" cmp <(cut -d' ' -f1 "$t/lease1") <(cut -d' ' -f1 "$t/lease2")
check "ping the Internet again" n ping -c 3 -i 0.2 -W 2 1.1.1.1
if [ -n "$own6" ]; then
	check "IPv6: the unit advertises itself again" ra
	check "IPv6: DHCPv6 again" dhcp6 prefix2
	check "IPv6: the same prefix as before" cmp "$t/prefix1" "$t/prefix2"
	[ -z "$peer6" ] || check "IPv6: ping again" n ping -6 -I "$own6" -c 3 -i 0.2 -W 2 "$peer6"
fi
echo "== $bad failed"
[ $bad = 0 ]
