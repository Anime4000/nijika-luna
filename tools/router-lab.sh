#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
# SPDX-FileCopyrightText: 2026 Anime4000, ryukura (https://github.com/ryukora)
#
# A router behind the unit that stays, for tests of the routing engine.
#
#   sudo tools/router-lab.sh <interface to the unit> [VLAN] [address/length on that VLAN]
#
# As router-test.sh it makes a network namespace with a macvlan interface and gets an address
# by DHCP. Then it waits for commands on the socket log/router.sock, until Ctrl-C. The
# commands run in this namespace as the user who called sudo, never as root, and only that
# user can open the socket. The settings of the PC do not change. With a VLAN the router has
# that one too, with its tag, for tests of the bridge beside the Half-Bridge.
# Over IPv6 the router takes the default route from the router advertisement and asks for a
# prefix by DHCPv6. The first address of that prefix is its own. For tests of the firewall it
# also has 192.0.2.77 and 2001:db8:bad::77, which nobody gave it.
set -u
cd "$(dirname "$0")/.." || exit 1
dev=${1:-}
if [ -z "$dev" ] || [ ! -d "/sys/class/net/$dev" ]; then sed -n '3,16s/^# \{0,1\}//p' "$0"; exit 2; fi
if [ "$(id -u)" != 0 ] || [ -z "${SUDO_UID:-}" ]; then echo "call it with sudo"; exit 2; fi
gid=${SUDO_GID:-$SUDO_UID}
ns=nijika-router t=$(mktemp -d)
ip netns list | grep -q "^$ns\b" && { echo "the namespace $ns exists: ip netns del $ns"; exit 2; }
dhcp=""
# The unit has one address and one prefix, and the next router gets them only when they are given back
finish() {
	if [ -n "$dhcp" ]; then
		# shellcheck disable=SC2086 # more than one
		kill $dhcp
		# Only the clients of this namespace
		for p in $(ip netns pids $ns); do
			if [ "$(cat "/proc/$p/comm")" = busybox ]; then kill "$p"; fi
		done
		ip netns exec $ns busybox udhcpc -i hb0 -n -f -t 3 -T 1 -R -s /bin/true >/dev/null 2>&1 &
		sleep 1.5
		kill $!
		ip netns exec $ns python3 tools/release6.py hb0
	fi 2>/dev/null
	ip netns pids $ns | xargs -r kill
	ip netns del $ns
	rm -rf "$t" log/router.sock
}
trap finish EXIT
trap 'exit 0' INT TERM
cat >"$t/lease" <<'X'
#!/bin/sh
case $1 in bound|renew) ;; *) exit 0 ;; esac
ip addr show dev "$interface" | grep -q " $ip/32 " || { ip -4 addr flush dev "$interface"; ip addr add "$ip/32" dev "$interface"; }
ip link set "$interface" mtu "${mtu:-1500}"
ip route replace "$router" dev "$interface" scope link
ip route replace default via "$router" dev "$interface"
echo "$1: $ip, gateway $router, MTU ${mtu:-1500}"
X
chmod 755 "$t/lease"
cat >"$t/lease6" <<'X'
#!/bin/sh
[ -n "$ipv6prefix" ] || exit 0
own=$(echo "${ipv6prefix%/*}" | sed 's/[0-9a-fA-F]*$/1/')
ip -6 addr show dev lo | grep -q " $own/" || ip -6 addr add "$own/128" dev lo
echo "$1: $own of $ipv6prefix, name servers ${dns:-none}"
X
chmod 755 "$t/lease6"
ip netns add $ns || exit 1
ip link add link "$dev" name hb0 netns $ns type macvlan mode private || exit 1
ip netns exec $ns ip link set lo up
ip netns exec $ns sh -c 'echo 2 >/proc/sys/net/ipv6/conf/hb0/accept_ra
	echo "0 2147483647" >/proc/sys/net/ipv4/ping_group_range'
ip netns exec $ns ip link set hb0 up
ip netns exec $ns ip addr add 192.0.2.77/32 dev lo
ip netns exec $ns ip -6 addr add 2001:db8:bad::77/128 dev lo
ip netns exec $ns busybox udhcpc -i hb0 -f -O mtu -s "$t/lease" &
dhcp=$!
# That of busybox 1.36 can end at a renewal
while sleep 1; do ip netns exec $ns busybox udhcpc6 -i hb0 -f -d -r no -O dns -s "$t/lease6"; done &
dhcp="$dhcp $!"
if [ -n "${2:-}" ]; then
	ip netns exec $ns ip link add link hb0 name "hb0.$2" type vlan id "$2"
	[ -z "${3:-}" ] || ip netns exec $ns ip addr add "$3" dev "hb0.$2"
	ip netns exec $ns ip link set "hb0.$2" up
fi
echo "router ready, Ctrl-C ends it"
ip netns exec $ns setpriv --reuid "$SUDO_UID" --regid "$gid" --clear-groups \
	--no-new-privs python3 tools/router_shell.py log/router.sock
