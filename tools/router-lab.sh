#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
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
set -u
cd "$(dirname "$0")/.." || exit 1
dev=${1:-}
if [ -z "$dev" ] || [ ! -d "/sys/class/net/$dev" ]; then sed -n '3,13s/^# \{0,1\}//p' "$0"; exit 2; fi
if [ "$(id -u)" != 0 ] || [ -z "${SUDO_UID:-}" ]; then echo "call it with sudo"; exit 2; fi
gid=${SUDO_GID:-$SUDO_UID}
ns=nijika-router t=$(mktemp -d)
ip netns list | grep -q "^$ns\b" && { echo "the namespace $ns exists: ip netns del $ns"; exit 2; }
dhcp=""
trap '[ -z "$dhcp" ] || kill $dhcp; ip netns pids $ns | xargs -r kill; ip netns del $ns; rm -rf "$t" log/router.sock' EXIT
trap 'exit 0' INT TERM
cat >"$t/lease" <<'X'
#!/bin/sh
case $1 in bound|renew) ;; *) exit 0 ;; esac
ip addr show dev "$interface" | grep -q " $ip/32 " || { ip addr flush dev "$interface"; ip addr add "$ip/32" dev "$interface"; }
ip link set "$interface" mtu "${mtu:-1500}"
ip route replace "$router" dev "$interface" scope link
ip route replace default via "$router" dev "$interface"
echo "$1: $ip, gateway $router, MTU ${mtu:-1500}"
X
chmod 755 "$t/lease"
ip netns add $ns || exit 1
ip link add link "$dev" name hb0 netns $ns type macvlan mode private || exit 1
ip netns exec $ns ip link set lo up
ip netns exec $ns ip link set hb0 up
ip netns exec $ns busybox udhcpc -i hb0 -f -O mtu -s "$t/lease" &
dhcp=$!
if [ -n "${2:-}" ]; then
	ip netns exec $ns ip link add link hb0 name "hb0.$2" type vlan id "$2"
	[ -z "${3:-}" ] || ip netns exec $ns ip addr add "$3" dev "hb0.$2"
	ip netns exec $ns ip link set "hb0.$2" up
fi
echo "router ready, Ctrl-C ends it"
ip netns exec $ns setpriv --reuid "$SUDO_UID" --regid "$gid" --clear-groups \
	--no-new-privs python3 tools/router_shell.py log/router.sock
