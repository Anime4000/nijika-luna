#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# SPDX-FileCopyrightText: 2026 Anime4000, ryukura (https://github.com/ryukora)
#
# Test level 1: what runs with the programs of the PC.
set -u
cd "$(dirname "$0")/.." || exit 1
# shellcheck source=test/lib.sh
. test/lib.sh

check "shellcheck: scripts of the PC" shellcheck -x -S warning build.sh test/*.sh
check "shellcheck: scripts of the unit" shellcheck -s sh -S warning -e SC2046,SC2154 \
	image/fwu.sh rootfs/etc/init.d/*

no_apostrophe() { ! grep -nE "^[[:space:]]*#.*'" "$@"; }
check "no apostrophe in a shell comment" no_apostrophe build.sh image/fwu.sh \
	rootfs/etc/init.d/* test/*.sh sources.conf

# docs/board is not tracked: design files of other boards
ascii() { ! LC_ALL=C grep -rnP --exclude-dir=board --exclude='*.png' '[^\x00-\x7f]' "$@"; }
check "only ASCII" ascii build.sh sources.conf README.md CHANGELOG.md NOTICE docs image kernel \
	packages rootfs test tools

pinned() {
	# shellcheck source=sources.conf
	. ./sources.conf
	for s in $(sed -n 's/^\([A-Z]*\)_FILE=.*/\1/p' sources.conf); do
		eval "f=\$${s}_FILE h=\$${s}_SHA256 u=\$${s}_URL v=\$${s}_VERSION"
		# shellcheck disable=SC2154 # set by the eval
		[ "${#h}" = 64 ] || { echo "$s: no SHA-256"; return 1; }
		# shellcheck disable=SC2154
		case $f in *"$v"*) ;; *) echo "$s: $f is not version $v"; return 1 ;; esac
		# shellcheck disable=SC2154
		case $u in ""|https://*/"$f"|https://*.git) ;; *) echo "$s: URL and file"; return 1 ;; esac
	done
}
check "each source has a version and a hash" pinned

if [ -f build/kernel.config ]; then
	check "file systems: unit kernel and test kernel" sh test/fs_options.sh \
		build/kernel.config /opt/nijika/share/nijika/malta/config
	check "a missing file system is found" sh -c '
		grep -v ^CONFIG_TMPFS=y build/kernel.config >/tmp/config
		! sh test/fs_options.sh /tmp/config'
else
	skip "file systems: no kernel is built"
fi

echo "-- drivers, with register models and sanitizers"
if out=$(sh test/drivers.sh 2>&1); then echo "$out"; pass "drivers"
else echo "$out"; bad "drivers"; fi

session() { # both formats give the same two messages, without the password
	t=$(mktemp -d)
	a=00014f0a00020000$(printf '%080d' 0) b=0002480a009400014000536563726574$(printf '%064d' 0)
	printf '< %s\n> %s\n< %s\n' "$a" "$a" "$b" >"$t/1"
	printf '7 12 down 48 0x00 %s\n8 12 up 48 0x00 %s\n9 13 down 48 0x01 %s [secret]\n' \
		"$a" "$a" "$b" >"$t/2"
	for n in 1 2; do python3 tools/omci-session.py "$t/$n" >"$t/$n.txt" 2>/dev/null || return 1; done
	cmp "$t/1.txt" "$t/2.txt" && [ "$(grep -vc '^#' "$t/1.txt")" = 2 ] &&
		grep -q ^0002480a0094000140000000 "$t/1.txt" && ! grep -q 536563 "$t/1.txt"
}
check "recorded OMCI sessions: omcid and Peter-PON, no secret" session

echo "-- DHCPv6 client, with the sanitizers"
dhcp6c() {
	t=$(mktemp -d)
	cc -std=gnu11 -Wall -Wextra -Werror -Wno-missing-field-initializers -O1 -g -DDHCP6C_TEST \
		-fsanitize=address,undefined -fno-sanitize-recover=all -o "$t/dhcp6c" src/dhcp6c/*.c &&
		ASAN_OPTIONS=detect_leaks=0 python3 test/dhcp6c.py setarch -R "$t/dhcp6c"
	rc=$?
	rm -rf "$t"
	return $rc
}
check "DHCPv6 client" dhcp6c

echo "-- omcid, with the sanitizers"
t=$(mktemp -d)
omcid() {
	python3 tools/presets.py presets/ont.tsv "$t/presets.h" presets/vendor-me.tsv "$t/vendor_me.h" &&
		cc -std=gnu11 -g -O1 -Wall -Wextra -Werror -Wno-missing-field-initializers \
			-fsanitize=address,undefined -fno-sanitize-recover=all -I"$t" -Ikernel/overlay/include/uapi -o "$t/omcid" \
			src/omcid/*.c &&
		ASAN_OPTIONS=detect_leaks=0 python3 test/omcid.py setarch -R "$t/omcid"
}
if out=$(omcid 2>&1); then echo "$out"; pass "omcid"
else echo "$out"; bad "omcid"; fi

echo "-- command line and web server, with the sanitizers"
nijika() {
	cc -std=gnu11 -D_GNU_SOURCE -DNIJIKA_TEST -g -O1 -Wall -Wextra -Werror -Wno-missing-field-initializers \
		-fsanitize=address,undefined -fno-sanitize-recover=all -I"$t" -o "$t/nijika" src/nijika/*.c -lcrypt -lm &&
		NIJIKA_TEST=--test-build ASAN_OPTIONS=detect_leaks=0 python3 test/nijika.py setarch -R "$t/omcid" -- setarch -R "$t/nijika" &&
		NIJIKA_TEST=--test-build ASAN_OPTIONS=detect_leaks=0 python3 test/flash.py setarch -R "$t/nijika" &&
		NIJIKA_TEST=--test-build ASAN_OPTIONS=detect_leaks=0 python3 test/logger.py setarch -R "$t/nijika" &&
		ASAN_OPTIONS=detect_leaks=0 python3 test/announce.py setarch -R "$t/nijika"
}
if out=$(nijika 2>&1); then echo "$out"; pass "nijika and webd"
else echo "$out"; bad "nijika and webd"; fi
rm -rf "$t"

echo "-- tool for the boot test"
if out=$(python3 test/boot_test_tool.py 2>&1); then echo "$out"; pass "boot test tool"
else echo "$out"; bad "boot test tool"; fi

echo "-- flasher, with $(readlink -f /bin/sh)"
if out=$(sh test/fwu.sh "$PWD/image/fwu.sh" /bin/sh); then
	echo "$out"; pass "flasher"
else echo "$out"; bad "flasher"; fi

image=$(ls out/nijika-luna-"$(sed -n 's/^variant=//p' build/rootfs/etc/nijika-release)"-*.image 2>/dev/null)
if [ -f "$image" ]; then
	d=$(mktemp -d); trap 'rm -rf "$d"' EXIT
	tar xf "$image" -C "$d"
	check "image: five members in order" test "$(tar tf "$image" | tr '\n' ' ')" = \
		"fwu.sh fwu_ver md5.txt rootfs uImage "
	# The old tar of the stock firmware wants the magic and the mode of GNU tar.
	check "image: GNU tar header" test "$(dd if="$image" bs=1 skip=257 count=8 2>/dev/null |
		od -An -tx1 | tr -d ' ')" = 7573746172202000
	check "image: checksums" sh -c "cd '$d' && md5sum -c md5.txt"
	check "image: kernel fits" test "$(stat -c %s "$d/uImage")" -le 1359872
	check "image: rootfs fits" test "$(stat -c %s "$d/rootfs")" -le 2572288
	check "image: U-Boot header and data checksum" mkimage -l "$d/uImage"
	check "image: kernel unpacks to the built one" sh -c "
		tail -c +65 '$d/uImage' | xz --format=lzma -dc | cmp - build/linux.bin"
	check "image: the time stamp of the log is on" grep -qx CONFIG_PRINTK_TIME=y \
		build/kernel.config
	# Without these a trial that hangs does not go back to the committed slot.
	for o in RTL9602C_WDT=y WATCHDOG_OPEN_TIMEOUT=120 WATCHDOG_HANDLE_BOOT_ENABLED=y; do
		check "image: watchdog, $o" grep -qx "CONFIG_$o" build/kernel.config
	done
else
	skip "image: none is built"
fi
finish "test level 1"
