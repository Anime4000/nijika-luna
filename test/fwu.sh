#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# SPDX-FileCopyrightText: 2026 Anime4000, ryukura (https://github.com/ryukora)
#
# Test of image/fwu.sh with files in the place of the flash. The shell that runs this
# file also runs the flasher, so the same test works on the PC and with the MIPS
# busybox. PATH of the flasher has only the commands that it asks for.
#
#     TOOLS="<path of sed> ..." sh test/fwu.sh <fwu.sh> <shell...>
set -u
here=${0%/*}
# shellcheck source=test/lib.sh
. "$here/lib.sh"
fwu=$1; shift
t=${TMPDIR:-/tmp}/fwu-test.$$
mkdir -p "$t/bin" "$t/dev" "$t/img"
trap 'rm -rf "$t"' EXIT

for c in tar sed cksum md5sum cmp; do
	p=$(command -v $c) || { bad "no $c"; finish fwu; exit 1; }
	ln -s "$p" "$t/bin/$c"
done
# The partition is longer than the member. A file is not, so this cmp makes it so.
rm "$t/bin/cmp"
printf '#!/bin/sh\nprintf xxxx >>"$2"\nexec %s "$@"\n' "$(command -v cmp)" >"$t/bin/cmp"
printf '#!/bin/sh\necho "erase ${1##*/}" >>%s/log\n: >"$1"\n' "$t" >"$t/bin/flash_eraseall"
printf '#!/bin/sh\n[ "$*" = "getenv sw_commit" ] && echo sw_commit=$(/bin/cat %s/commit)
[ "$*" = "getenv nijika_hw" ] && [ -s %s/hw ] && /bin/cat %s/hw\n:\n' "$t" "$t" "$t" >"$t/bin/nv"
chmod +x "$t/bin/cmp" "$t/bin/flash_eraseall" "$t/bin/nv"

setup() { # a unit that runs slot 0, and a correct image
	rm -f "$t/dev/"* "$t/log"; : >"$t/log"
	cat >"$t/mtd" <<'E'
dev:    size   erasesize  name
mtd0: 00040000 00001000 "boot"
mtd3: 0003c000 00001000 "config"
mtd4: 0014c000 00001000 "k0"
mtd5: 00274000 00001000 "r0"
mtd6: 0014c000 00001000 "k1"
mtd7: 00274000 00001000 "r1"
mtd13: 00274000 00001000 "rootfs"
E
	echo 'console=ttyS0 root=31:9 root=31:5 rest' >"$t/cmdline"
	echo 0 >"$t/commit"
	for d in 4 5 6 7; do echo old >"$t/dev/mtd$d"; done
	echo nijika-luna-x-m110 >"$t/img/fwu_ver"
	echo "the kernel" >"$t/img/uImage"
	echo "the root file system" >"$t/img/rootfs"
	pack
}
pack() {
	(cd "$t/img" && md5sum fwu_ver uImage rootfs >md5.txt &&
		tar -cf ../image.tar fwu_ver md5.txt uImage rootfs)
}
flash() { # flash <slot>
	(cd "$t/img" && PATH=$t/bin MTD=$t/mtd CMDLINE=$t/cmdline DEV=$t/dev \
		"$SHELL_PATH" ${SHELL_ARG:-} "$fwu" "$1" "$t/image.tar") >"$t/out" 2>&1
}
refuse() { # refuse <name> <slot> <pattern>: an error, and the flash not touched
	if flash "$2"; then bad "$1: no error"; return; fi
	if ! grep -q -e "$3" "$t/out"; then bad "$1: $(cat "$t/out")"; return; fi
	if [ -s "$t/log" ]; then bad "$1: something was erased"; return; fi
	for d in 4 5 6 7; do
		[ "$(cat "$t/dev/mtd$d")" = old ] || { bad "$1: mtd$d was written"; return; }
	done
	pass "$1"
}
SHELL_PATH=$1; SHELL_ARG=${2:-}

setup
if flash 1 && grep -q 'It is not active' "$t/out"; then pass "slot 1 is written"
else bad "slot 1 is written: $(cat "$t/out")"; fi
if [ "$(cat "$t/log")" = "erase mtd6
erase mtd7" ]; then pass "only slot 1 is erased, the kernel first"
else bad "erase order: $(cat "$t/log")"; fi
if grep -q '^the kernel' "$t/dev/mtd6" && grep -q '^the root' "$t/dev/mtd7" &&
   [ "$(cat "$t/dev/mtd4" "$t/dev/mtd5")" = "old
old" ]; then pass "the right content is in the right partition"; else bad "content"; fi
if [ "$(sed -n 's/^fwu: write \([^ ]*\).*/\1/p' "$t/out")" = "rootfs
uImage" ]; then pass "the kernel is written last"; else bad "write order"; fi

setup; echo 'root=31:7' >"$t/cmdline"; echo 1 >"$t/commit"
if flash 0; then pass "slot 0 is written from slot 1"; else bad "slot 0: $(cat "$t/out")"; fi

setup; refuse "the running slot" 0 "slot 0 is running"
setup; refuse "a wrong slot name" 2 "usage"
setup; echo 1 >"$t/commit"; refuse "sw_commit is the target" 1 "sw_commit"
setup; echo >"$t/commit"; refuse "sw_commit is not readable" 1 "sw_commit"
setup; echo 'root=/dev/sda' >"$t/cmdline"; refuse "running slot not known" 1 "which slot"
setup; sed 's/0014c000/00200000/' "$t/mtd" >"$t/m"; mv "$t/m" "$t/mtd"
refuse "partitions of another board" 1 "not those of an M110"
setup; sed '/"k1"/d' "$t/mtd" >"$t/m"; mv "$t/m" "$t/mtd"
refuse "a partition is missing" 1 "slot 1: want"
setup; echo nijika-luna-x-m110-stub >"$t/img/fwu_ver"; pack
refuse "a build test image of stage 1" 1 "not for an M110"
setup; echo nijika-luna-x-z110 >"$t/img/fwu_ver"; pack
refuse "an image of another board" 1 "not for an M110"
setup; sed 's/^[0-9a-f]\{8\}\(.*rootfs\)/00000000\1/' "$t/img/md5.txt" >"$t/m"
mv "$t/m" "$t/img/md5.txt"; refuse "a wrong checksum" 1 "wrong checksum"
setup; dd if=/dev/zero of="$t/img/uImage" bs=1359873 count=1 2>/dev/null; pack
refuse "a kernel that is one byte too long" 1 "do not fit"
setup; : >"$t/img/rootfs"; pack; refuse "an empty rootfs" 1 "do not fit"
setup; dd if="$t/image.tar" of="$t/short.tar" bs=1024 count=2 2>/dev/null
mv "$t/short.tar" "$t/image.tar"; refuse "a short archive" 1 "Nothing was written"
setup; mv "$t/bin/flash_eraseall" "$t/fe"; refuse "no flash_eraseall" 1 "no flash_eraseall"
mv "$t/fe" "$t/bin/flash_eraseall"

# An image for a Nijika stick: the board of the U-Boot environment. The line in the archive counts,
# since a running Nijika Luna uses its own copy of the flasher
hw_image() { # hw_image <revision>
	setup; rm -f "$t/hw"
	sed "s/^hw=\$/hw=$1/" "$fwu" >"$t/img/fwu.sh"
	(cd "$t/img" && tar -cf ../image.tar fwu.sh fwu_ver md5.txt uImage rootfs)
}
hw_image V2.0; refuse "image for a Nijika, a board without nijika_hw" 1 'this board is not a Nijika'
hw_image V2.0; echo nijika_hw=V1.0 >"$t/hw"; refuse "image for a Nijika, another revision" 1 'this board is V1.0'
hw_image V2.0; printf 'nijika_hw=V2.0\r\n' >"$t/hw"
if flash 1 && grep -q 'board: Nijika V2.0' "$t/out"; then pass "image for a Nijika, its board"
else bad "image for a Nijika, its board: $(cat "$t/out")"; fi
hw_image ''; if flash 1; then pass "image without a board: any M110"; else bad "image without a board: $(cat "$t/out")"; fi

# A flash that does not keep what was written
setup; mv "$t/bin/cmp" "$t/cmp"
printf '#!/bin/sh\necho Broken >"$2"\nexec %s "$@"\n' "$(command -v cmp)" >"$t/bin/cmp"
chmod +x "$t/bin/cmp"
if ! flash 1 && grep -q 'does not work now' "$t/out" && [ ! -s "$t/dev/mtd6" ]; then
	pass "a write error is found, and the kernel stays erased"
else bad "write error: $(cat "$t/out")"; fi

finish fwu
