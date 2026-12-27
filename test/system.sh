#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
# SPDX-FileCopyrightText: 2026 Anime4000, ryukura (https://github.com/ryukora)
#
# Test level 4: the squashfs of the image with its init and services, in
# qemu-system-mips -M malta with the test kernel of the toolchain. It says nothing
# about the RTL9602C kernel and its drivers.
set -u
cd "$(dirname "$0")/.." || exit 1
# shellcheck source=test/lib.sh
. test/lib.sh
kernel=/opt/nijika/share/nijika/malta/vmlinux
t=$(mktemp -d)
trap 'kill $qemu $qemu2 2>/dev/null; rm -rf "$t"' EXIT
[ -f build/rootfs.img ] || { bad "no build/rootfs.img"; finish "test level 4"; exit 1; }
# A disk has whole sectors.
cp build/rootfs.img "$t/disk"; truncate -s %4096 "$t/disk"

# The unit has 32 MB. This kernel is bigger, so its limit is 64.
mkfifo "$t/serial.in" "$t/serial.out"
cat "$t/serial.out" >"$t/console" &
qemu-system-mips -M malta -m 64 -display none -vga none -no-reboot \
	-serial "pipe:$t/serial" -monitor none \
	-kernel "$kernel" -drive "file=$t/disk,format=raw,if=ide,snapshot=on" \
	-append "console=ttyS0 root=/dev/sda ro panic=-1" \
	-netdev "user,id=n,net=192.168.1.0/24,host=192.168.1.2,restrict=on,hostfwd=tcp:127.0.0.1:2222-192.168.1.1:22,hostfwd=tcp:127.0.0.1:2280-192.168.1.1:80" \
	-device pcnet,netdev=n,romfile= >"$t/qemu" 2>&1 &
qemu=$!
# A second system beside it, with the argument of the boot test. Its end is a reboot.
timeout 90 qemu-system-mips -M malta -m 64 -nographic -vga none -nic none -no-reboot -kernel "$kernel" \
	-drive "file=$t/disk,format=raw,if=ide,snapshot=on" \
	-append "console=ttyS0 root=/dev/sda ro panic=-1 nijika.boottest=12" \
	</dev/null >"$t/console2" 2>&1 &
qemu2=$!
exec 9>"$t/serial.in"

wait_for() { # wait_for <seconds> <pattern in the console>
	local i
	for ((i = 0; i < $1 * 5; i++)); do
		grep -qE "$2" "$t/console" && return 0
		kill -0 $qemu 2>/dev/null || return 1
		sleep 0.2
	done
	return 1
}
remote() {
	timeout 30 sshpass -p "$password" ssh -q -p 2222 -o StrictHostKeyChecking=no \
		-o UserKnownHostsFile="$t/known" -o PreferredAuthentications=password \
		-o ConnectTimeout=20 root@127.0.0.1 "$@" </dev/null
}
remote_retry() {
	local i
	for ((i = 0; i < 15; i++)); do remote "$@" && return 0; sleep 1; done
	return 1
}

if wait_for 60 'rcS: done'; then pass "init runs rcS to its end"; else
	bad "no end of rcS"; tail -n 30 "$t/console" "$t/qemu"; finish "test level 4"; exit 1
fi
check "the management address is set" grep -q 'rcS: management address 192.168.1.1' "$t/console"
check "no settings partition: rcS says so and goes on" grep -q 'rcS: settings: no config' "$t/console"
password=
check "SSH: login without a password, as a test image has none" remote_retry true
[ "$failed" = 0 ] || { tail -n 30 "$t/console"; finish "test level 4"; exit 1; }
check "SSH: the host key is Ed25519" grep -q ' ssh-ed25519 ' "$t/known"
check "pid 1 is init, on a read-only squashfs" remote '
	[ "$(cat /proc/1/comm)" = init ] && grep -q " / squashfs ro" /proc/mounts &&
	! touch /etc/x 2>/dev/null'
check "/var is a tmpfs with a limit" remote '
	[ "$(df -k /var | tail -1 | awk "{ print \$2 }")" = 8192 ]'
check "syslogd and klogd: the kernel log is in logread" remote '
	logger marker-1 && sleep 2 && logread | grep -q marker-1 && logread | grep -q "Linux version"'
# The time stamps of the kernel log are not tested here: the test kernel has them off.
wrong_password() { # the server must say it. An ssh that does not start is no pass.
	timeout 30 sshpass -p wrong ssh -p 2222 -o StrictHostKeyChecking=no \
		-o UserKnownHostsFile="$t/known" -o PreferredAuthentications=password \
		-o NumberOfPasswordPrompts=1 root@127.0.0.1 true </dev/null 2>&1 |
		grep "Permission denied"
}
check "the login text warns of the missing password" remote 'grep -q WARNING /etc/motd'
serial() {
	printf '\r' >&9; wait_for 15 'login:' || return 1
	printf 'root\r' >&9; sleep 3
	printf 'echo serial-$((40 + 2))\r' >&9; wait_for 15 'serial-42'
}
check "serial port: login after Enter" serial

# From here on with a password, as a user sets it
hash=$(echo test-1234 | openssl passwd -6 -stdin)
check "a password is set" remote "sed 's|^root::|root:$hash:|' /etc/shadow >/tmp/s && cat /tmp/s >/etc/shadow"
password=test-1234
check "a wrong password is refused" wrong_password
check "the right password is accepted" remote true
check "SSH listens on the management address only" remote '
	[ "$(netstat -tln | grep -c ":22 ")" = 1 ] && netstat -tln | grep -q "192.168.1.1:22 "'
web() { # web <path> [form]: as a browser at the management address does it
	python3 - "$t/cookie" "$@" <<'X'
import gzip, os, sys, urllib.error, urllib.request
jar, path, form = sys.argv[1], sys.argv[2], sys.argv[3].encode() if len(sys.argv) > 3 else None
head = {'Host': '192.168.1.1', 'Origin': 'http://192.168.1.1', 'X-Nijika': '1'}
if os.path.exists(jar):
    head['Cookie'] = open(jar).read()
try:
    r = urllib.request.urlopen(urllib.request.Request('http://127.0.0.1:2280' + path, form, head), timeout=20)
except urllib.error.HTTPError as e:
    r = e
b = r.read()
if r.headers['Set-Cookie']:
    open(jar, 'w').write(r.headers['Set-Cookie'].split(';')[0])
print((gzip.decompress(b) if r.headers['Content-Encoding'] == 'gzip' else b).decode())
X
}
web_page() { web / | grep -q '<title>Nijika Luna' && web /gpl-2.0.txt | grep -q 'GNU GENERAL PUBLIC LICENSE'; }
check "web: the pages and the license come" web_page
web_login() {
	web /api/status | grep -q 'login required' && web /api/login 'username=root&password=wrong' | grep -q 'invalid username or password' &&
		web /api/login 'username=admin&password=test-1234' | grep -q 'invalid username or password' &&
		web /api/login 'username=root&password=test-1234' | grep -q '"ok":true' && web /api/status | grep -q '"version":"'
}
check "web: sign-in with the password of root" web_login
web_save() {
	web /api/settings OFFLOAD=off | grep -q '"ok":true' && web /api/settings OFFLOAD=maybe | grep -q 'invalid value' &&
		remote 'grep -qx OFFLOAD=off /etc/config/nijika/settings'
}
check "web: a setting is saved, a wrong one is refused" web_save
web_apply() { # a change of the Half-Bridge: the servers start again, this session stays
	local i
	remote '(sleep 1; /usr/libexec/nijika/apply halfbridge) >/dev/null 2>&1 & sleep 6; echo still here' | grep -q 'still here' || return 1
	for ((i = 0; i < 15; i++)); do web /api/session 2>/dev/null | grep -q '"hostname":"nijika-luna"' && break; sleep 1; done
	[ $i -lt 15 ] && remote_retry true
}
check "services start again after a change, an SSH session stays" web_apply
lan_change() { # another address in the same subnet and back. The unit itself writes down what it saw
	local i
	remote 'cat >/tmp/lan.sh <<"X"
look() { ip -4 addr show dev eth0 | sed -n "s/^ *inet \([0-9./]*\) .*/\1/p"; netstat -tln | awk "\$4 ~ /:(22|80)\$/ { print \$4 }" | sort; }
nijika set LAN_IP 192.168.1.9; sleep 7; look >/tmp/lan.new
nijika set LAN_MASK 25; sleep 7; look >/tmp/lan.mask
nijika set LAN_MASK; nijika set LAN_IP
X
	(sleep 1; sh /tmp/lan.sh) >/dev/null 2>&1 &' || return 1
	sleep 18
	remote_retry true || return 1
	remote 'cat /tmp/lan.new /tmp/lan.mask; [ "$(cat /tmp/lan.new | tr "\n" " ")" = "192.168.1.9/24 192.168.1.9:22 192.168.1.9:80 " ] &&
		[ "$(cat /tmp/lan.mask | tr "\n" " ")" = "192.168.1.9/25 192.168.1.9:22 192.168.1.9:80 " ]' || return 1
	for ((i = 0; i < 15; i++)); do web /api/session 2>/dev/null | grep -q '"hostname":"nijika-luna"' && return 0; sleep 1; done
	return 1
}
check "the management address changes and comes back, SSH and web follow" lan_change
check "web listens on the management address only" remote '
	[ "$(netstat -tln | grep -c ":80 ")" = 1 ] && netstat -tln | grep -q "192.168.1.1:80 "'
check "Telnet is off, and on the management address only when it is on" remote '
	! netstat -ltn 2>/dev/null | grep -q ":23 " && ! pidof telnetd && nijika set TELNET on >/dev/null && sleep 3 &&
	pidof telnetd >/dev/null && tr "\0" " " </proc/$(pidof telnetd | cut -d" " -f1)/cmdline | grep -q -- "-b 192.168.1.1:23 " &&
	nijika set TELNET off >/dev/null && sleep 2 && ! pidof telnetd'
check "routes: gateway, a static one, and gone again" remote '
	nijika set LAN_GATEWAY 192.168.1.254 >/dev/null && nijika set LAN_ROUTES 10.9.0.0/16:192.168.1.253 >/dev/null && sleep 1 &&
	ip route | grep -q "^default via 192.168.1.254 dev eth0" && ip route | grep -q "^10.9.0.0/16 via 192.168.1.253 dev eth0" &&
	nijika set LAN_GATEWAY "" >/dev/null && nijika set LAN_ROUTES "" >/dev/null && sleep 1 && ! ip route | grep -q via'
check "DNS and time zone reach the C library" remote '
	nijika set LAN_DNS "192.168.1.250 192.168.1.251" >/dev/null && nijika set TIMEZONE -03:30 >/dev/null && sleep 1 &&
	[ "$(grep -c nameserver /etc/resolv.conf)" = 2 ] && [ "$(date -d @1800000000 "+%H:%M %z")" = "04:30 -0330" ] &&
	nijika set TIMEZONE "" >/dev/null && nijika set LAN_DNS "" >/dev/null && sleep 1 && [ "$(date -d @1800000000 "+%H:%M %z")" = "16:00 +0800" ]'
check "NTP: the service runs, and without a way the clock stays" remote '
	sleep 3; for p in $(pidof nijika); do tr "\0" " " </proc/$p/cmdline; echo; done | grep -qx "nijika ntp " && [ ! -e /var/run/nijika/ntp ]'
check "LLDP and MNDP: the service runs and takes requests" remote '
	ps | grep -q "[n]ijika announce" && [ "$(sed 1d /proc/net/packet | grep -c " 0800 ")" -ge 1 ]'
check "nijika on the command line" remote 'nijika status | grep -q "^Firmware Version" && [ "$(nijika get OFFLOAD)" = off ]'
check "no watchdog here: its service waits" remote '
	[ ! -e /dev/watchdog ] && ps | grep -q "[i]nit.d/watchdog"'
check "no OMCI here: its service waits" remote '
	[ ! -e /dev/nijika_omci ] && ps | grep -q "[i]nit.d/omcid"'
check "the image names its versions" remote 'grep -q ^kernel= /etc/nijika-release'

respawn() {
	local old new
	old=$(remote 'pidof syslogd') || return 1
	remote "kill $old"
	sleep 2
	new=$(remote 'pidof syslogd') || return 1
	echo "$old, then $new"
	[ -n "$new" ] && [ "$old" != "$new" ]
}
check "init starts syslogd again" respawn
respawn_ssh() {
	# The first dropbear is the server. Its end does not end this session.
	remote 'p=$(ps | awk "/[d]ropbear -F/ { print \$1; exit }"); (sleep 1; kill $p) >/dev/null 2>&1 &' ||
		return 1
	sleep 3
	remote_retry true
}
check "init starts dropbear again, with the same host key" respawn_ssh

quiet() { ! grep -E ': not found|applet not|Oops|Kernel panic|segfault|Segmentation' "$t/console"; }
check "no error on the console" quiet

no_boottest() { ! grep boottest "$t/console"; }
check "no boot test without its argument" no_boottest
boottest() {
	local i
	# No wait: check runs this in a subshell, and qemu is no child of that.
	for ((i = 0; i < 300; i++)); do kill -0 $qemu2 2>/dev/null || break; sleep 0.2; done
	[ $i -lt 300 ] || echo "it did not end"
	grep boottest: "$t/console2"
	grep -q 'boottest: state root=/dev/sda services=yes settings=no watchdog=no faults=0' \
		"$t/console2" && [ "$(grep -c 'boottest: clock [0-9]' "$t/console2")" = 3 ] &&
		grep -q 'boottest: end' "$t/console2" && grep -q 'Restarting system' "$t/console2"
}
check "boot test: report, clock lines, end, reboot" boottest

remote reboot
down() { local i; for ((i = 0; i < 75; i++)); do kill -0 $qemu 2>/dev/null || return 0; sleep 0.2; done; return 1; }
check "reboot ends the system" down
[ "$failed" = 0 ] || { echo "-- console"; tail -60 "$t/console"; }
finish "test level 4"
