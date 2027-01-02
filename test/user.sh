#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# SPDX-FileCopyrightText: 2026 Anime4000, ryukura (https://github.com/ryukora)
#
# Test level 3: the MIPS programs with qemu-mips-static, in a copy of the staged
# rootfs. bubblewrap makes the root directory, so no root rights are needed. A
# program started by a shell needs the binfmt entry of the PC, with flag F.
set -u
cd "$(dirname "$0")/.." || exit 1
# shellcheck source=test/lib.sh
. test/lib.sh

if ! grep -qs '^flags:.*F' /proc/sys/fs/binfmt_misc/qemu-mips; then
	skip "no binfmt entry qemu-mips with flag F on this PC"
	finish "test level 3"; exit 1
fi
command -v bwrap >/dev/null || { skip "no bwrap"; finish "test level 3"; exit 1; }
[ -d build/rootfs ] || { bad "no build/rootfs"; finish "test level 3"; exit 1; }
t=$(mktemp -d); trap 'rm -rf "$t"' EXIT
cp -a build/rootfs "$t/root"
cp -r image/fwu.sh test "$t/root/root/"

# unit <command...>: in the rootfs, read-only as on the unit
unit() {
	timeout 60 bwrap --unshare-all --uid 0 --gid 0 --cap-add ALL --die-with-parent \
		--ro-bind "$t/root" / --dev /dev --proc /proc --ro-bind /sys /sys --clearenv \
		--setenv PATH /sbin:/bin:/usr/sbin:/usr/bin --chdir / "$@" </dev/null
}
shell() { unit /bin/sh -c "$1"; }

check "the shell is big-endian MIPS" sh -c \
	"readelf -h '$t/root/bin/busybox' | grep -q 'big endian'"
links() {
	n=0
	find "$t/root" -type l >"$t/links"
	while IFS= read -r l; do
		to=$(readlink "$l")
		case $to in
		/var/*) continue ;; # made by rcS, tested below
		/*) to=$t/root$to ;;
		*) to=$(dirname "$l")/$to ;;
		esac
		[ -e "$to" ] || { echo "$l points to nothing"; return 1; }
		n=$((n + 1))
	done <"$t/links"
	[ $n -gt 50 ]
}
check "no link points to nothing" links

# Each word at the start of a command in our scripts must be something that this
# shell can run.
commands() {
	sed -E -e '/<<X$/,/^X$/d' -e "s/'[^']*'//g" \
		-e 's/^[[:space:]]*#.*//; s/\$\{[^}]*\}//g; s/#.*//; s/\$\(\([^)]*\)\)//g; s/"[^"]*"//g' \
		rootfs/etc/init.d/* image/fwu.sh |
		tr ';|&(){}`' '\n\n\n\n\n\n\n\n' |
		sed -nE 's/^[[:space:]]*((if|then|else|elif|do|while|until|!|exec)[[:space:]]+)*([a-z][a-z0-9_]*)([[:space:]].*|)$/\3/p' |
		sort -u |
		grep -vxE 'if|then|else|elif|fi|for|do|done|case|esac|in|while|until|nv|log|stop|broken|ask|changes|gone|guard|pon|state_seconds|vlans|settled|member|part|check|write|usage|dropbear|omcid|pppd|iptables|ip6tables|dhcp6c|ipv6_rules|quote|options|end_old|release|wanted|pppoe-ctl|logger|run-c|say|clock|value|router6|off|nijika|webd|because|line_up|flag|env_value|well'
}
known() {
	miss=$(shell "for c in $(commands | tr '\n' ' '); do type \$c >/dev/null 2>&1 || echo \$c; done")
	[ -z "$miss" ] || { echo "not in busybox: $miss"; return 1; }
	[ "$(commands | wc -l)" -gt 15 ]
}
check "each command of the scripts is there" known

boot() { # the first script, with real mounts in a namespace of its own
	shell '
		/etc/init.d/rcS || exit 1
		[ -d /var/config/nijika ] || { echo "no settings directory"; exit 1; }
		cmp /etc/shadow /etc/shadow.default || exit 1
		[ "$(ls -ld /tmp/. | cut -c1-10)" = drwxrwxrwt ] || { echo "/tmp"; exit 1; }
		echo x >/tmp/x || exit 1
		grep -q "^tmpfs /var tmpfs" /proc/mounts || { echo "no tmpfs"; exit 1; }
		ip addr show lo | grep -q 127.0.0.1 || { echo "lo"; exit 1; }
		[ "$(hostname)" = nijika-luna ] || { echo "host name"; exit 1; }' >"$t/boot" 2>&1 ||
		{ cat "$t/boot"; return 1; }
	! grep -iE 'not found|applet|invalid|usage|mount:|denied' "$t/boot"
}
check "rcS runs without an error" boot

own_password() {
	shell 'mount -t tmpfs none /var && mkdir -p /var/config/nijika &&
		echo "root:other:0:0:99999:7:::" >/var/config/nijika/shadow &&
		sed "/^mount -t tmpfs/d" /etc/init.d/rcS | sh >/dev/null 2>&1
		grep -q "^root:other:" /etc/shadow'
}
check "the password of the user wins" own_password

# The first mode to try, by the lines of rcS itself: the own file, else the stock key
first_mode() {
	sed -n '/first=.*host_last/,/head -n 1)$/p' rootfs/etc/init.d/rcS >"$t/root/root/first"
	[ "$(wc -l <"$t/root/root/first")" = 4 ] || { echo "not the lines of rcS"; return 1; }
	shell 'mount -t tmpfs none /var && mkdir -p /var/config/nijika; conf=/etc/config/nijika
		key() { echo "  <Value Name=\"LAN_SDS_MODE\" Value=\"$1\"/>" >/etc/config/lastgood_hs.xml; }
		want() { . /root/first; [ "$first" = "$1" ] || { echo "$2: \"$first\""; exit 1; }; }
		want "" "no file"
		for v in 1 2 3 4 5 6 7; do key $v; want $v "stock key $v"; done
		for v in 0 8 44 x; do key "$v"; want "" "stock key $v"; done
		key 3; echo 4 >$conf/host_last; want 4 "own file"
		echo rubbish >$conf/host_last; want 3 "own file without a mode"'
}
check "first mode of the host port: own file, else LAN_SDS_MODE" first_mode

# The part of rcS for the PON, with a directory in place of the driver
pon_settings() {
	sed -n '/^param=.*nijika_gpon/,/^fi$/p; /^# The PON starts last/,/^fi$/p' rootfs/etc/init.d/rcS |
		sed 's|^param=.*|param=/var/param|' >"$t/root/root/pon"
	[ "$(grep -c 'param/' "$t/root/root/pon")" = 5 ] || { echo "not the lines of rcS"; return 1; }
	# shellcheck disable=SC2016 # the shell of the unit expands it
	shell 'mount -t tmpfs none /var && mkdir -p /var/config/nijika; conf=/etc/config/nijika
		log() { echo "$*" >>/var/log.txt; }
		stock() { echo "  <Value Name=\"$2\" Value=\"$3\"/>" >/etc/config/$1; }
		run() { rm -rf /var/param; mkdir /var/param; rm -f /var/log.txt; . /root/pon; }
		want() { [ "$(cat /var/param/$1 2>/dev/null)" = "$2" ] || { echo "$3: $1"; exit 1; }; }
		run; want serial "" "no file"; want on 1 "no file"
		stock lastgood_hs.xml GPON_SN TEST12345678
		stock lastgood.xml GPON_PLOAM_PASSWD "a b*c"
		run; want serial TEST12345678 "stock"; want password "a b*c" "stock"; want on 1 "stock"
		printf "PON=on\nGPON_SN=OWNA00000001\n" >$conf/settings
		run; want serial OWNA00000001 "own"; want on 1 "own"
		printf "GPON_SN=OWNA00000001\nPON=off\n" >$conf/settings; run; want on "" "off"
		want serial OWNA00000001 "off"; grep -q "PON=off" /var/log.txt || { echo "no log"; exit 1; }
		all="laser_unverified dying_gasp mcast_drop keep_disable held"
		for p in $all; do want $p "" "not set"; done
		: >$conf/gpon_held; run
		want held "" "not set"; [ ! -e $conf/gpon_held ] || { echo "gpon_held stays without GPON_KEEP_DISABLE"; exit 1; }
		printf "BOSA_LASER_UNVERIFIED=on\nGPON_DYING_GASP=on\nGPON_MCAST_DROP=on\nGPON_KEEP_DISABLE=on\n" >$conf/settings; run
		for p in dying_gasp mcast_drop keep_disable on; do want $p 1 "set"; done; want held "" "not disabled"
		laser=1; ! grep -qx variant=oem /etc/nijika-release || laser=""
		want laser_unverified "$laser" "set"
		[ "$(cat /var/log.txt 2>/dev/null | grep -c BOSA_LASER_UNVERIFIED)" = "${laser:-0}" ] || { echo "the log about the laser"; cat /var/log.txt; exit 1; }
		/usr/libexec/nijika/gpon-hold 1; run; want held 1 "disabled by the OLT"
		/usr/libexec/nijika/gpon-hold 0; run; want held "" "enabled again"
		! grep -q "TEST\|a b" /var/log.txt || { echo "a secret is in the log"; exit 1; }'
}
check "PON: starts by itself, not with PON=off, with the values of the unit" pon_settings

# The board check at the start, with another nv
hwcheck() {
	sed 's|/etc/nijika-hw|/var/hw|; s|timeout 10 nv|nv|' build/rootfs/usr/libexec/nijika/hwcheck >"$t/root/root/hwcheck"
	# shellcheck disable=SC2016 # the shell of the unit expands it
	shell 'mount -t tmpfs none /var; mkdir /var/bin; PATH=/var/bin:$PATH
		printf "#!/bin/sh\ngrep \"^\$2=\" /var/env\n" >/var/bin/nv; chmod 755 /var/bin/nv
		want() { got=$(sh /root/hwcheck); rc=$?; [ "$rc:$got" = "$1" ] || { echo "$2: $rc:$got"; exit 1; }; }
		: >/var/env; want "0:" "an image for any board"
		echo V2.0 >/var/hw; want "0:" "no environment"
		echo sw_commit=0 >/var/env; want "1:this image is for Nijika V2.0, this board is not a Nijika" "no nijika_hw"
		echo nijika_hw=V1.0 >>/var/env; want "1:this image is for Nijika V2.0, this board is V1.0" "another revision"
		printf "sw_commit=0\nnijika_hw=V2.0\r\n" >/var/env; want "0:" "its board"'
}
check "board check: only the Nijika that the image is for" hwcheck

auto_commit() { # /etc/init.d/commit with another nijika, and no time between its looks
	sed -e 's|^export PATH.*||; s|sleep 10|step|; s|/etc/nijika-release|/var/x/release|; s|/proc/|/var/x/|; s|/usr/libexec/nijika/hwcheck|/var/x/hwcheck|' \
		-e 's|/etc/config/nijika/settings|/var/x/settings|' build/rootfs/etc/init.d/commit >"$t/root/root/commit"
	# shellcheck disable=SC2016 # the shell of the unit expands it
	shell 'mount -t tmpfs none /var; mkdir /var/x; cd /var/x
		nijika() {
			if [ "$2" = commit ]; then echo commit >>did; [ ! -e busy ] || { rm busy; echo "flash operation in progress"; return 1; }; return; fi
			cat slots
		}
		pidof() { cat pid.$1 2>/dev/null; }
		dmesg() { cat kernel; }
		netstat() { cat ports; }
		logger() { echo "$3" >>log; }
		step() { steps=$((steps + 1)); [ -z "$at" ] || eval "$at"; }
		set_up() {
			rm -f did log busy pid.*; steps=0 at=""
			echo variant=oem >release; echo "/dev/root / squashfs ro 0 0" >mounts; echo "root=31:7" >cmdline; : >kernel; : >settings
			printf "Slot 0  nijika-r1-0-a                      committed\nSlot 1  nijika-r2-0-b                      running\n" >slots
			printf "#!/bin/sh\nexit 0\n" >hwcheck; chmod 755 hwcheck
			echo 40 >pid.webd; echo 30 >pid.watchdog; echo "tcp 0 0 192.168.1.1:80 0.0.0.0:* LISTEN" >ports
		}
		run() { (. /root/commit; echo $steps >steps); [ -e steps ] || echo 0 >steps; }
		end() { got="$(cat did 2>/dev/null | wc -l) $(tail -n 1 log 2>/dev/null)"; [ "$got" = "$2" ] || { echo "$1: $got"; exit 1; }; }
		one="1 slot 1 committed" none="0 " never="0 slot 1 is not committed: the services do not run without a break"
		try() { (. /root/commit); end "$1" "$2"; }
		set_up; try "a start that is good" "$one"
		set_up; at="echo \$steps >steps"; (. /root/commit); [ "$(cat steps)" = 7 ] || { echo "after $(cat steps) looks"; exit 1; }
		set_up; : >busy; try "a write at the same time: again" "2 slot 1 committed"
		set_up; at="[ \$steps != 4 ] || echo 41 >pid.webd"; try "one new start of the web server" "$one"
		set_up; echo WEB=off >settings; rm pid.webd; try "no web server is wanted" "$one"
		set_up; at="echo 4\$steps >pid.webd"; try "the web server starts again and again" "$never"
		set_up; rm pid.webd; try "no web server" "$never"
		set_up; echo "tcp 0 0 192.168.1.1:22 0.0.0.0:* LISTEN" >ports; try "a web server that only waits" "$never"
		set_up; rm pid.watchdog; try "no watchdog" "$never"
		set_up; echo "Oops[#1]:" >kernel; try "a fault of the kernel" "$never"
		set_up; echo variant=dev >release; try "dev" "$none"
		set_up; echo "rootfs / rootfs rw 0 0" >mounts; try "a system in the RAM" "$none"
		set_up; echo "root=31:7 nijika.boottest=60" >cmdline; try "a boot test" "$none"
		set_up; printf "#!/bin/sh\nexit 1\n" >hwcheck; try "another board" "$none"
		set_up; printf "Slot 0  nijika-r1-0-a\nSlot 1  nijika-r2-0-b                      running committed next\n" >slots; try "committed already" "$none"
		set_up; : >slots; try "no M110" "$none"'
}
check "oem commits a slot that runs, and no other one" auto_commit

variant() { # what an image for a release has, and the one for the lab has not
	r=$t/root/etc
	if grep -qx variant=oem "$r/nijika-release"; then
		[ "$(cat "$r/nijika-hw")" = V2.0 ] && ! grep -q '^root::' "$r/shadow.default" || return 1
		[ "$(stat -c %a "$r/nijika/ssh")" = 700 ] || { echo "mode of the directory of the key"; return 1; }
		k=$r/nijika/ssh/authorized_keys
		if [ -f image/oem.pub ]; then
			[ -s "$k" ] && [ "$(stat -c %a "$k")" = 600 ] && [ "$(awk '{ print NF }' "$k" | sort -u)" = 2 ]
		else
			[ -n "${OEM_KEY:-}" ] || [ ! -e "$k" ]
		fi
	else
		grep -qx variant=dev "$r/nijika-release" && [ ! -e "$r/nijika-hw" ] && [ ! -e "$r/nijika/ssh" ]
	fi
}
check "the files of the variant" variant
pon_last() { # the management address comes before it
	# After the host port has its own, before the PON and each service can turn pon0 on
	[ "$(grep -n 'ip link set eth0 up' rootfs/etc/init.d/rcS | cut -d: -f1)" -lt \
		"$(grep -n 'ip link set pon0 address' rootfs/etc/init.d/rcS | cut -d: -f1)" ] || return 1
	! grep -rq 'pon0 address' rootfs/etc/init.d/pppoe || return 1
	[ "$(grep -n 'ip link set pon0 address' rootfs/etc/init.d/rcS | cut -d: -f1)" -lt \
		"$(grep -n '>$param/on' rootfs/etc/init.d/rcS | tail -n 1 | cut -d: -f1)" ] || return 1
	[ "$(grep -n 'ip link set eth0 up' rootfs/etc/init.d/rcS | cut -d: -f1)" -lt \
		"$(grep -n '>$param/on' rootfs/etc/init.d/rcS | tail -n 1 | cut -d: -f1)" ]
}
check "PON: starts after the management address is up" pon_last

check "host key: made and read" shell 'mount -t tmpfs none /var && mkdir /var/tmp &&
	dropbearkey -t ed25519 -f /tmp/k >/dev/null 2>&1 && dropbearkey -y -f /tmp/k |
	grep -q "^ssh-ed25519 "'

echo "-- flasher, with the MIPS busybox"
if out=$(shell 'mount -t tmpfs none /var && mkdir /var/tmp &&
	sh /root/test/fwu.sh /root/fwu.sh /bin/sh'); then
	echo "$out"; pass "flasher"
else echo "$out"; bad "flasher"; fi
check "pppd: static, version, and the PPPoE part asks for its kernel driver" shell '
	pppd --version 2>&1 | grep -q "2\.5\.5" || pppd 2>&1 | grep -q "does not support PPPoE"'
check "iptables: static, with the MSS target" shell 'iptables --version | grep -q legacy &&
	iptables -j TCPMSS -h | grep -q set-mss'
check "ip6tables: the ICMPv6 match and the MSS target. ip and pppd know IPv6" shell '
	ip6tables -p icmpv6 -h | grep -q icmpv6-type && ip6tables -j TCPMSS -h | grep -q set-mss &&
	! ip -6 route 2>&1 | grep -qi "invalid\|usage" && grep -q "+ipv6" /sbin/pppd'

trap_read() { # read in a trap, and after one: busybox 1.38.0 spins without the patch
	shell 'mount -t tmpfs none /var; echo 7 >/var/n
		f() { read -r x </var/n; echo "$x"; }
		trap "a=\$(f)" TERM
		(sleep 1; kill $$) & (sleep 5; echo "read does not end"; kill -9 $$) & w=$!
		wait $w; read -r b </var/n; kill -9 $w
		[ "$a$b" = 77 ]'
}
check "shell: read works in a trap and after it" trap_read

hb_settings() { # the settings as pppoe-half-bridge sees them, with its own shell library
	shell 'mount -t tmpfs none /var && mkdir -p /var/config/nijika
		PATH=/usr/libexec/halfbridge:$PATH
		get() { . /usr/share/halfbridge/lib.sh; hb_config
			echo "$HB_ENABLED $HB_PLATFORM $HB_BACKEND $HB_PORT $HB_FW $HB_ADDR $HB_IPV6 $HB_TABLE $NL_MGMT"; }
		[ "$(get)" = "0 nijika-luna c eth0 iptables 198.51.100.1 1 270 192.168.1.1/24" ] || { get; exit 1; }
		echo HALF_BRIDGE=on >/var/config/nijika/settings
		[ "$(get)" = "1 nijika-luna c eth0 iptables 198.51.100.1 1 270 192.168.1.1/24" ] || { get; exit 1; }
		more() { . /usr/share/halfbridge/lib.sh; hb_config; hb_subnet; echo "$HB_LEASE $HB_RECONF $HB_SUBNET $(hb_pool 100.64.0.2 $HB_SUBNET | wc -l)"; }
		[ "$(more)" = "300 0  1" ] || { echo "defaults: $(more)"; exit 1; }
		printf "HALF_BRIDGE_LEASE=1800\nHALF_BRIDGE_RECONF=on\nHALF_BRIDGE_SUBNET=203.0.113.8/29\nLAN_IP=10.1.2.3\nLAN_MASK=255.255.254.0\n" >>/var/config/nijika/settings
		[ "$(get)" = "1 nijika-luna c eth0 iptables 198.51.100.1 1 270 10.1.2.3/23" ] || { get; exit 1; }
		[ "$(more)" = "1800 1 203.0.113.8/29 9" ] || { more; exit 1; }'
}
check "Half-Bridge: off without a setting, on with HALF_BRIDGE=on" hb_settings

hb_commands() { # each program that the scripts of that project need for IPv4
	shell 'for c in awk cat cut date grep head ip kill logger mkdir mv rm sed sleep sort tr wc chmod; do
			type $c >/dev/null 2>&1 || { echo "no $c"; exit 1; }; done
		ip rule 2>&1 | grep -q "not found" && exit 1
		/usr/libexec/halfbridge/nbdhcpd 2>&1 | grep -qi usage && /usr/libexec/halfbridge/nbdhcp6d 2>&1 | grep -qi usage'
}
check "Half-Bridge: the programs are there, the DHCP server starts" hb_commands

telnet_oem() { # the service starts telnetd with TELNET=on, in the variant oem with the Developer Options only
	shell 'mount -t tmpfs none /var && mkdir -p /var/config/nijika /var/bin
		echo "echo \"{\\\"enabled\\\":\$(cat /var/on)}\"" >/var/bin/nijika; chmod 755 /var/bin/nijika
		sed -e "s#^export PATH=#export PATH=/var/bin:#" -e "s#/etc/nijika-release#/var/release#" -e "s#exec sleep 3600#{ echo closed; exit; }#" \
			-e "s#^until .*##" -e "s#^exec telnetd.*#echo open#" /etc/init.d/telnet >/var/x
		for c in "dev on false open" "dev off false closed" "oem on false closed" "oem on true open" "oem off true closed"; do
			set -- $c; echo "variant=$1" >/var/release; echo "TELNET=$2" >/var/config/nijika/settings; echo "$3" >/var/on
			[ "$(sh /var/x)" = "$4" ] || { echo "$c: $(sh /var/x)"; exit 1; }
		done'
}
check "Telnet: in the variant oem only with the Developer Options" telnet_oem

hb_mtu() { # DHCP option 26: the last -m counts in the server
	shell 'mount -t tmpfs none /var && mkdir -p /var/config/nijika
		sed "s#^exec [^ ]*#echo#" /usr/libexec/halfbridge/nbdhcpd >/var/x; [ -x /usr/libexec/halfbridge/nbdhcpd.bin ] || exit 1
		for v in "" on off; do
			[ -z "$v" ] || echo "HALF_BRIDGE_DHCP_MTU=$v" >/var/config/nijika/settings
			[ "$v" = off ] && want=" -m 0" || want=
			[ "$(sh /var/x -i eth0 -m 1492)" = "-i eth0 -m 1492$want" ] || { sh /var/x -i eth0 -m 1492; exit 1; }
		done'
}
check "Half-Bridge: the MTU by DHCP option 26 can be turned off" hb_mtu

hb_rules() { # each match and target of the rules for the port is in this ip6tables and iptables
	shell 'PATH=/usr/libexec/halfbridge:$PATH; . /usr/share/halfbridge/lib.sh; hb_config; HB_FW=iptables
		hb_chain() { shift 4; for r in "$@"; do echo "$r"; done; }
		rules=$(hb_fw6 ppp0 1492 2001:db8::ff00 2001:db8:1200::/56; hb_fw4 ppp0 1500 100.64.0.2/32)
		[ "$(echo "$rules" | wc -l)" -ge 12 ] || { echo "$rules"; exit 1; }
		for m in $(echo "$rules" | sed -n "s/.* -m \([a-z0-9]*\).*/\1/p" | sort -u); do
			ip6tables -m $m -h >/dev/null 2>&1 || { echo "no match $m"; exit 1; }; done
		for m in $(echo "$rules" | sed -n "s/.* -j \([A-Z]*\).*/\1/p" | sort -u); do
			case $m in ACCEPT|DROP|RETURN) continue ;; esac
			ip6tables -j $m -h >/dev/null 2>&1 || { echo "no target $m"; exit 1; }; done'
}
check "Half-Bridge: this iptables knows each rule" hb_rules

hb_web() { # the rule of the web server on IPv6 stays before the chain of that project. The fake has the lists in files
	shell 'mount -t tmpfs none /var && mkdir -p /var/x/bin /var/x/fw && cd /var/x/fw && echo "-P INPUT DROP" >INPUT && : >FORWARD
		cat >/var/x/real <<"X"
#!/bin/sh
cd /var/x/fw; [ "$1" != -w ] || shift 2
do=$1 c=$2; shift 2
case $do in
-S) [ -e $c ] && { [ $c = INPUT ] || echo "-N $c"; sed "s/-i eth0 \(-s .*\) -p tcp --dport/\1 -i eth0 -p tcp -m tcp --dport/" $c; } ;;
-N) [ ! -e $c ] && : >$c ;;
-F) : >$c ;;
-X) rm $c ;;
-A) echo "-A $c $*" >>$c ;;
-I) shift; { [ $c != INPUT ] || head -n 1 INPUT; echo "-A $c $*"; if [ $c = INPUT ]; then sed 1d $c; else cat $c; fi; } >n; mv n $c ;;
-D) n=$(grep -nxF -e "-A $c $*" $c | head -n 1); [ "$n" ] && sed -i "${n%%:*}d" $c ;;
esac
X
		sed "s#^real=.*#real=/var/x/real#" /usr/libexec/halfbridge/ip6tables >/var/x/bin/ip6tables; chmod 755 /var/x/real /var/x/bin/ip6tables
		PATH=/usr/libexec/halfbridge:$PATH; . /usr/share/halfbridge/lib.sh; hb_config; HB_FW=iptables HB_DIR=/var/x; PATH=/var/x/bin:$PATH
		web="-A INPUT -i eth0 -s fe80::/10 -d fe80::/10 -p tcp --dport 80 -j ACCEPT"
		echo "$web" >>INPUT; echo "-A INPUT -i ppp+ -j ACCEPT" >>INPUT
		for i in 1 2 3; do
			hb_fw6 ppp0 1492 - 2001:db8:1200::/56
			[ "$(sed -n 2,3p INPUT)" = "$web
-A INPUT -j HALFBRIDGE6_IN" ] && [ "$(wc -l <INPUT)" = 4 ] || { echo "round $i"; cat INPUT; exit 1; }
		done
		[ "$(tail -n 1 HALFBRIDGE6_IN)" = "-A HALFBRIDGE6_IN -j DROP" ] || { cat HALFBRIDGE6_IN; exit 1; }
		hb_fw6_drop; [ "$(sed -n 2p INPUT)" = "$web" ] && [ "$(wc -l <INPUT)" = 3 ] || { cat INPUT; exit 1; }
		/sbin/ip6tables -p tcp --dport 80 -h >/dev/null'
}
check "Half-Bridge: the web server on IPv6 stays reachable from the host port only" hb_web

ppp_scripts() { # the state files of ip-up and ip-down, and an account with quotes
	shell 'mount -t tmpfs none /var && mkdir -p /var/run/nijika && cd /usr/libexec/nijika
		DNS1=192.0.2.1 DNS2=192.0.2.2 MRU=1500 sh /dev/fd/5 5<ip-up lo pon0.500 0 100.64.0.3 100.64.0.1 2>/dev/null
		[ "$(tr "\n" " " </var/run/nijika/session)" = "PPP=lo IP=100.64.0.3 GW=100.64.0.1 DNS=192.0.2.1 192.0.2.2 MRU=1500 " ] || exit 1
		sh /dev/fd/5 5<ip-down lo 2>/dev/null
		[ ! -e /var/run/nijika/session ] && [ -e /var/run/nijika/down ] || exit 1
		eval "$(grep "^quote()" /etc/init.d/pppoe)"
		[ "$(quote "a\"b\\c d")" = "a\\\"b\\\\c d" ] || { quote "a\"b\\c d"; exit 1; }'
}
check "PPPoE: session file of ip-up and ip-down, quotes in the account" ppp_scripts

mtu_1500() { # the options of a session, and what ip-up does with a server that answers no large echo
	shell 'mount -t tmpfs none /var && mkdir -p /var/run/nijika /var/ppp /var/config/nijika /var/x && cd /var/x
		conf=/var/config/nijika/settings run=/var/run/nijika vlan=500 user=a ipv6=""
		eval "$(sed -n "/^value()/p; /^quote()/p; /^options() {/,/^}/p" /etc/init.d/pppoe)"
		got() { options; grep -E "^(mtu|mru|send-mru|ignore-peer-mru)" /var/ppp/options | tr "\n" " "; }
		for v in "" PPPOE_MTU=1492 PPPOE_IGNORE_MAX_PAYLOAD=both; do echo "$v" >$conf
		[ "$(got)" = "mtu 1492 mru 1492 " ] || { echo "$v"; got; exit 1; }; done
		echo PPPOE_MTU=1500 >$conf
		[ "$(got)" = "mtu 1500 mru 1500 send-mru " ] || { got; exit 1; }
		: >$run/mtu_1492
		[ "$(got)" = "mtu 1492 mru 1492 " ] || { echo "after a lost frame"; got; exit 1; }
		rm $run/mtu_1492
		for v in ipv4 both on; do printf "PPPOE_MTU=1500\nPPPOE_IGNORE_MAX_PAYLOAD=$v\n" >$conf
		[ "$(got)" = "mtu 1500 mru 1500 send-mru ignore-peer-mru " ] || { got; exit 1; }; done
		pppd nodetach send-mru ignore-peer-mru dryrun notty noauth >out 2>&1
		grep -q "unrecognized" out && { cat out; exit 1; }
		sed "s#/proc/net/pppoe#/var/x/pppoe#; s#/sys/class/net/.ppp/mtu#/var/x/mtu#; s#/etc/config/#/var/config/#; s#^last=.*#last=/var/x/last#; /^export PATH/d" \
			/usr/libexec/nijika/ip-up >up
		printf "Id  Address  Device\n0000001A 02:00:00:00:00:09  pon0.500\n" >pppoe
		echo 1500 >mtu
		pppoe-ctl() { echo $5 >>asked; [ $5 -le $most ]; }
		logger() { :; }
		sync() { :; }
		kill() { echo killed >>asked; }
		try() { rm -f asked $run/session $run/mtu_1492; most=$1; (set -- ppp0 x 0 100.64.0.3 100.64.0.1; . ./up); echo "$(cat asked 2>/dev/null | tr "\n" " ")$([ -e $run/session ] && echo up)"; }
		: >$conf
		[ "$(try 1500)" = "1500 up" ] || { echo "whole: $(try 1500)"; exit 1; }
		[ "$(try 1492)" = "1500 1492 killed " ] || { echo "OLT: $(try 1492)"; exit 1; }
		[ "$(try 512)" = "1500 1492 up" ] || { echo "Unifi: $(try 512)"; exit 1; }
		grep MTU6 $run/session && exit 1
		for v in ipv4 on both; do echo PPPOE_IGNORE_MAX_PAYLOAD=$v >$conf
			[ "$(try 512)" = up ] || { echo "ignore $v: $(try 512)"; exit 1; }
			case $v-$(sed -n s/^MTU6=//p $run/session) in ipv4-1492|on-1492|both-) ;; *) echo "$v"; cat $run/session; exit 1 ;; esac
		done
		echo 1492 >mtu; echo PPPOE_IGNORE_MAX_PAYLOAD=ipv4 >$conf; try 512 >/dev/null
		grep MTU6 $run/session && exit 1; true'
}
check "PPPoE: MTU 1492 by default, 1500 as a setting, and the check of the way" mtu_1500

frames() { # RFC 2516 and RFC 1661. No answer: the exit code is 1
	shell 'a=$(pppoe-ctl padt - 02:00:00:00:00:09 0000000D)
		[ "$a" = 020000000009000000000000886311a7000d0000 ] || { echo "$a"; exit 1; }
		a=$(pppoe-ctl echo - 02:00:00:00:00:09 0000010D 1500)
		[ ${#a} = 3044 ] || { echo "length ${#a}"; exit 1; }
		case $a in 02000000000900000000000088641100010d05dec02109e705dc00000000*) ;; *) echo "$a"; exit 1 ;; esac
		pppoe-ctl padt - 01:00:00:00:00:09 1 2>/dev/null && exit 1
		pppoe-ctl padt - 02:00:00:00:00:09 10000 2>/dev/null && exit 1
		pppoe-ctl echo - 02:00:00:00:00:09 1 1501 2>/dev/null && exit 1
		pppoe-ctl nothing 2>/dev/null; [ $? = 2 ]'
}
check "pppoe-ctl: frames, and wrong arguments" frames

offload() { # the line for the engine, from made-up state files
	shell 'mount -t tmpfs none /var && mkdir -p /var/x
		sed -e "s#^state=.*#state=/var/x/state#; s#^leases=.*#leases=/var/x/leases#; s#^own6=.*#own6=/var/x/own6#" \
			-e "s#/proc/net/pppoe#/var/x/pppoe#; /^until/,\$d" /etc/init.d/offload >/var/x/f
		mode=auto; . /var/x/f
		is() { [ "$(wanted)" = "$1" ] || { echo "$(wanted), not $1"; exit 1; }; }
		is off
		printf "Id  Address  Device\n0000001A 02:00:00:00:00:09  pon0.500\n" >/var/x/pppoe
		is off
		printf "ST=up\nWANIP=100.64.0.2\nMTU=1500\n" >/var/x/state
		is off
		echo "300 02:00:00:00:00:55 100.64.0.2 0 -" >/var/x/leases
		is "0000001A 02:00:00:00:00:09 100.64.0.2 02:00:00:00:00:55 1500"
		printf "ST=up\nWANIP=100.64.0.2\nMTU=1492\n" >/var/x/state
		is "0000001A 02:00:00:00:00:09 100.64.0.2 02:00:00:00:00:55 1492"
		# IPv6: only a prefix that the same router has
		printf "ST=up\nWANIP=100.64.0.2\nMTU=1500\nP6=2001:db8:0:100::/56\nP6LEN=56\n" >/var/x/state
		four="0000001A 02:00:00:00:00:09 100.64.0.2 02:00:00:00:00:55 1500"
		is "$four"
		mac6=02:00:00:00:00:66; is "$four"
		mac6=02:00:00:00:00:55; is "$four 2001:db8:0:100::/56"
		echo W6=2001:db8:5::/64 >>/var/x/state; is "$four 2001:db8:0:100::/56,2001:db8:5::/64"
		# The router has the address below that of the unit
		echo 2001:db8:5:0:ffff:ffff:ffff:ff00 >/var/x/own6
		is "$four 2001:db8:0:100::/56,2001:db8:5::/64,2001:db8:5:0:ffff:ffff:ffff:fffe/128"
		echo A6=2001:db8:9::4 >>/var/x/state; is "$four 2001:db8:0:100::/56,2001:db8:5::/64,2001:db8:9::4/128"
		sed -i "/^[WA]6=/d" /var/x/state; echo MTU6=1492 >>/var/x/state; is "$four-1492 2001:db8:0:100::/56"
		sed -i "s/^MTU6=.*/MTU6=1500/" /var/x/state; is "$four 2001:db8:0:100::/56"
		sed -i "s#/56#/65#" /var/x/state; is "$four"
		printf "ST=down\nWANIP=100.64.0.2\nMTU=1500\n" >/var/x/state
		is off'
}
check "offload: which session goes to the switch" offload

offload_loop() { # the service itself, 1 s for each round. The engine is a program that can refuse
	shell 'mount -t tmpfs none /var && mkdir -p /var/x /var/run/nijika && cd /var/x
		sed -e "s#^state=.*#state=/var/x/state#; s#^leases=.*#leases=/var/x/leases#; s#^engine=.*#engine=/var/x/engine#" \
			-e "s#^conf=.*#conf=/var/x/conf#; s#/proc/net/pppoe#/var/x/pppoe#; /^until/d; s/^log() .*/log() { echo \"\$*\" >>log; }/" \
			-e "s/if echo \"\$want\" >\$engine 2>.dev.null; then/if take \"\$want\"; then/; s/sleep 2 &/sleep 0 \&/; s/% 15/% 3/" \
			-e "s/^while :; do/while [ -e go ]; do/; s/exec sleep 3600/exit 0/" /etc/init.d/offload >f
		grep -q "if take" f && grep -q "e go" f || { echo "not the lines of offload"; exit 1; }
		take() { echo "try $1" >>log; { [ ! -e refuse ] || [ "$1" = off ]; } && echo "$1" >engine; }
		round() { rm -f go; : >go; (. ./f) & sleep 1; rm -f go; wait $!; }
		why() { cat /var/run/nijika/offload; }
		is() { [ "$(why)" = "$1" ] || { echo "reason $(why), not $1"; cat log; exit 1; }; }
		echo off >engine; : >log
		echo HALF_BRIDGE=off >conf; round; is disabled
		printf "HALF_BRIDGE=on\nHALF_BRIDGE_SUBNET=192.0.2.0/29\n" >conf; round; is subnet
		printf "HALF_BRIDGE=on\n" >conf
		printf "Id  Address  Device\n0000001A 02:00:00:00:00:09  pon0.500\n" >pppoe
		printf "ST=up\nWANIP=100.64.0.2\nMTU=1500\n" >state
		round; is router
		echo "300 02:00:00:00:00:55 100.64.0.2 0 -" >leases
		: >refuse; : >log; round; is refused
		[ "$(grep -c "^try" log)" -ge 2 ] && [ "$(grep -c "did not take" log)" = 1 ] || { echo "no second try"; tail -5 log; exit 1; }
		rm refuse; round; is ""
		grep -q "^0000001A" engine'
}
check "offload: the reason for the CPU, and a new try after a refusal" offload_loop

line_up() { # no search for a server without a line
	shell 'mount -t tmpfs none /var && mkdir /var/x && cd /var/x
		eval "$(grep "^line_up()" /etc/init.d/pppoe | sed "s#/proc/#/var/x/#g")"
		line_up || { echo "no driver: goes on"; exit 1; }
		echo "state O5" >nijika_pon; echo "queue 0" >nijika_bridge; line_up && { echo "no way yet"; exit 1; }
		echo "up 0 gem 257 queue 0" >>nijika_bridge; line_up || { echo "all there"; exit 1; }
		echo "state O1" >nijika_pon; ! line_up'
}
check "PPPoE: waits for O5 and the way of the OLT" line_up

guard() { # after a break of the line. Each sleep and each question takes the next line of a made-up story
	shell 'mount -t tmpfs none /var && mkdir /var/x && cd /var/x
		sed -n "/^pon() {/,/^wait=5/{/^wait=5/d;p}" /etc/init.d/pppoe |
			sed "s#/proc/#/var/x/#g; s#/etc/config/nijika/#/var/x/#; s#kill -0 #alive #; s#kill \"#ended \"#" >f
		grep -q "^guard()" f && grep -q "alive" f && grep -q "ended" f || { echo "not the lines of pppoe"; exit 1; }
		. ./f; run=/var/x
		log() { :; }
		next() { # state, seconds in it, changes of the bridge, answer of the server
			read -r st se ch ans <story || { : >over; return; }
			sed -i 1d story
			printf "state %s\nstate_seconds %s\n" $st $se >nijika_pon; echo "changes $ch" >nijika_bridge; }
		sleep() { next; }
		alive() { [ ! -e over ]; }
		ended() { echo ended >result; }
		pppoe-ctl() { a=$ans; next; echo x >>asked; return $a; }
		echo "1A 02:00:00:00:00:09 pon0.500" >pppoe_session
		story() { # the wanted result, the wanted number of questions, the story
			rm -f over result asked again; : >session; printf "$3" >story; next; guard 1
			[ "$(cat result 2>/dev/null)" = "$1" ] && [ "$(grep -c x asked)" = "$2" ] || { echo "$4: $(cat result 2>/dev/null) $(grep -c x asked)"; exit 1; }; }
		story "" 1 "O5 9 1 0\nO5 9 1 0\nO5 11 1 0\nO5 13 1 0\n" "no break"
		story "" 2 "O5 9 1 0\nO5 9 1 0\nO1 0 1 0\nO5 0 1 0\nO5 1 1 0\nO5 3 1 0\n" "a short break, the session is good"
		story "" 2 "O5 9 1 0\nO5 9 1 0\nO5 0 1 0\nO5 1 1 0\nO5 3 1 0\n" "a break between two looks"
		story "" 3 "O5 9 1 0\nO5 9 1 0\nO1 0 1 1\nO5 0 1 1\nO5 3 2 0\nO5 6 2 0\nO5 8 2 0\n" "frames pass after the OLT is done"
		story ended 4 "O5 9 1 0\nO5 9 1 0\nO1 0 1 1\nO5 0 1 1\nO5 3 1 1\nO5 6 3 1\nO5 9 3 1\nO5 12 3 1\n" "another server"
		[ -e again ] || { echo "no mark"; exit 1; }
		story ended 5 "O5 9 1 0\nO5 9 1 0\nO1 0 1 1\nO5 0 1 1\nO5 3 1 1\nO5 6 1 1\nO5 9 1 1\nO5 12 1 1\n" "no answer, no change of the bridge"
		story "" 1 "O5 9 1 1\nO5 9 1 1\nO1 0 1 1\nO5 0 1 1\nO5 3 1 1\n" "a server that never answers this"
		story "" 1 "O5 9 1 0\nO5 9 1 0\nO1 0 1 1\nO1 2 1 1\n" "pppd ends during the break"'
}
check "PPPoE: asks the server after a break of the line" guard

discovery() { # one time for the VLANs of an OLT, again for other ones
	shell 'mount -t tmpfs none /var && mkdir /var/x && cd /var/x
		sed -n "/^pon() {/,\$p" /etc/init.d/pppoescan | sed "s#/proc/#/var/x/#g; s#/etc/config/nijika/#/var/x/#; s#^while :; do#while [ ! -e over ]; do#" >f
		grep -q "over" f && grep -q "^settled()" f || { echo "not the lines of pppoescan"; exit 1; }
		run=/var/x; : >settings; : >scan
		logger() { :; }
		nijika() { case "$*" in "json vlans") echo "{\"scan_vlans\":[$(cat vids)],\"scan\":{}}" ;; "scan once") echo "$(cat vids)" >>asked ;; esac; }
		sleep() { # each long one is the next line: state, seconds, VLANs
			[ "$1" = 10 ] || return 0
			read -r st se v <story || { : >over; return 0; }
			sed -i 1d story; echo "$v" >vids
			printf "state %s\nstate_seconds %s\n" $st $se >nijika_pon; }
		printf "O5 5 500\nO5 90 500\nO5 200 500\nO1 3\nO5 4 500\nO5 100 500\nO1 2\nO5 6 209,400,500\nO5 80 209,400,500\n" >story
		: >asked; echo "state O1" >nijika_pon; . ./f
		[ "$(cat asked)" = "500
209,400,500" ] || { echo "asked: $(cat asked)"; exit 1; }'
}
check "PPPoE discovery: one time for the VLANs of an OLT" discovery

ntp_open() { # the answer of an NTP server comes before the rules of the Half-Bridge, also after those came again
	shell 'mount -t tmpfs none /var && mkdir /var/x && cd /var/x
		echo "LAN_DNS=192.0.2.53" >settings; echo HALFBRIDGE_IN >rules
		iptables() { # -w 10 -D|-I INPUT [1] rule
			shift 2; op=$1; shift 2; [ "$op" = -D ] || shift
			grep -vxF -e "$*" rules >r; [ "$op" = -D ] || { echo "$*"; cat r; } >r2; [ "$op" = -D ] && mv r rules || mv r2 rules; }
		sed "s#/etc/config/nijika/#/var/x/#" /usr/libexec/nijika/ntp-open | grep -v "^export" >f
		. ./f; { echo HALFBRIDGE_IN; grep -v HALF rules; } >n; mv n rules; . ./f
		[ "$(sed -n "\$p" rules)" = HALFBRIDGE_IN ] && [ "$(grep -c . rules)" = 3 ] && grep -q -- "--sport 123 --dport 51123" rules && grep -q -- "-s 192.0.2.53 --sport 53" rules || { cat rules; exit 1; }'
}
check "NTP: its rule is above those of the Half-Bridge" ntp_open

# The same test as on the PC: byte order and libc
check "omcid answers as on the PC" python3 test/omcid.py qemu-mips-static build/rootfs/sbin/omcid
check "nijika and webd as on the PC" python3 test/nijika.py qemu-mips-static build/rootfs/sbin/omcid -- \
	qemu-mips-static build/rootfs/sbin/nijika
check "LLDP and MNDP frames as on the PC" python3 test/announce.py qemu-mips-static build/rootfs/sbin/nijika
check "PON Logger and report as on the PC" python3 test/logger.py qemu-mips-static build/rootfs/sbin/nijika
check "boot slots and firmware update as on the PC" python3 test/flash.py qemu-mips-static build/rootfs/sbin/nijika

# A change that nobody confirmed, and then a restart
unconfirmed() {
	sed -n '/^if \[ -e .*settings.before/,/^fi/p' rootfs/etc/init.d/rcS >"$t/root/root/before"
	shell 'mount -t tmpfs none /var && mkdir -p /var/config/nijika && cd /var/config/nijika || exit 1
		log() { :; }
		echo HALF_BRIDGE=on >settings; . /root/before; grep -q on settings || exit 1
		echo HALF_BRIDGE=off >settings.before; . /root/before
		grep -q off settings && [ ! -e settings.before ]'
}
check "rcS: settings that nobody confirmed go back" unconfirmed

finish "test level 3"
