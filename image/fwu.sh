#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# SPDX-FileCopyrightText: 2026 Anime4000, ryukura (https://github.com/ryukora)
#
# Writes one boot slot of an M110.
#
#     fwu.sh <slot> <archive> [check]
#
# It runs in the directory where the archive is unpacked, on the stock firmware
# and on this one. Facts: docs/hw/flash.md. The checks and the order of the writes
# follow what ODI OSS (image/fwu.sh, commit 6aa82124, Andre Ziviani) found on the
# hardware; the code is written for this project.
#
# Nothing is erased before every check passed. The slot does not start by itself
# after this: that needs "nv setenv sw_tryactive <slot>" by the user.
#
# The stock shell is old and has few commands: no "command -v", dd, head, cut, tr.

# The tests set these three.
MTD=${MTD:-/proc/mtd}
CMDLINE=${CMDLINE:-/proc/cmdline}
DEV=${DEV:-/dev}

KERNEL_SIZE=0014c000
ROOTFS_SIZE=00274000

# The board that the image is for: the revision nijika_hw of the U-Boot environment. build.sh writes it
# here for the variant oem. Empty: no check. The line in the archive counts, so an update from a
# running Nijika Luna, which uses its own copy of this file, makes the same check.
hw=

stop() { echo "fwu: $*. Nothing was written." >&2; exit 1; }
broken() {
	echo "fwu: $*" >&2
	echo "fwu: slot $slot does not work now. Do not start it. Flash it again." >&2
	exit 1
}

slot=$1
tar=$2
only=$3	# check: writes nothing
case $slot in 0|1) ;; *) stop "usage: fwu.sh <0|1> <archive>" ;; esac
[ -f "$tar" ] || stop "no file $tar"
[ -f md5.txt ] || stop "no md5.txt in this directory"

# A missing command gives an empty answer, not an error. So ask for each one.
for c in sed cksum md5sum cmp flash_eraseall; do
	found=
	old=$IFS; IFS=:
	for d in $PATH; do [ -x "$d/$c" ] && found=1; done
	IFS=$old
	[ "$found" ] || stop "this system has no $c"
done

# member <name>: the file in the archive, on stdout
member() { tar -xOf "$tar" "$1"; }

case $(member fwu_ver) in
*-m110) ;;
*) stop "this image is not for an M110" ;;
esac

want=$(member fwu.sh 2>/dev/null | sed -n 's/^hw=\([A-Za-z0-9._-]*\)$/\1/p')
[ "$want" ] || want=$hw
if [ "$want" ]; then
	board=$(nv getenv nijika_hw 2>/dev/null | sed -n 's/^nijika_hw=\([A-Za-z0-9._-]*\).*/\1/p')
	[ "$board" ] || stop "this image is for Nijika $want, and this board is not a Nijika: no nijika_hw"
	[ "$board" = "$want" ] || stop "this image is for Nijika $want, and this board is $board"
	echo "fwu: board: Nijika $board"
fi

# part <name>: device and size of a partition
part() { sed -n "s/^\(mtd[0-9]*\): *\([0-9a-f]*\) .*\"$1\"\$/\1 \2/p" "$MTD"; }
for s in 0 1; do
	set -- $(part k$s) $(part r$s)
	[ $# = 4 ] || stop "slot $s: want one kernel and one rootfs partition"
	[ "$2" = $KERNEL_SIZE ] && [ "$4" = $ROOTFS_SIZE ] ||
		stop "slot $s: partition sizes $2 and $4 are not those of an M110"
	eval "k$s=$1 r$s=$3"
done
eval "kdev=\$k$slot rdev=\$r$slot"

# The running slot: root=31:<number of the rootfs partition>. The last one counts.
root=$(sed -n 's/.*root=31:\([0-9]*\).*/\1/p' "$CMDLINE")
case mtd$root in
"$r0") running=0 ;;
"$r1") running=1 ;;
*) stop "cannot tell which slot is running" ;;
esac
[ "$running" != "$slot" ] || stop "slot $slot is running"

# A failed trial goes back to the committed slot. That must not be this one.
commit=$(nv getenv sw_commit 2>/dev/null | sed -n 's/^sw_commit=//p')
[ "$commit" = "$running" ] ||
	stop "sw_commit is \"$commit\", want $running, the running slot"

# check <member> <size of its partition in hex>
check() {
	want=$(sed -n "s/^\([0-9a-f]*\)  *$1\$/\1/p" md5.txt)
	got=$(member "$1" | md5sum)
	[ "$want" ] && [ "$want" = "${got%% *}" ] || stop "$1: wrong checksum"
	set -- "$1" "$2" $(member "$1" | cksum)
	[ "$4" -gt 0 ] && [ "$4" -le $((0x$2)) ] || stop "$1: $4 bytes do not fit"
	echo "fwu: $1: $4 bytes, checksum correct"
}
check uImage $KERNEL_SIZE
check rootfs $ROOTFS_SIZE
echo "fwu: version: $(member fwu_ver)"
if [ "$only" = check ]; then
	echo "fwu: image valid for slot $slot"
	exit 0
fi

# U-Boot refuses a kernel that is erased or short. With the kernel first in the
# erase and last in the write, a power cut never leaves a slot that starts.
write() { # write <member> <device>
	echo "fwu: write $1 to $2"
	member "$1" >"$DEV/$2" || broken "$1: write error"
	# The partition is longer, so cmp must reach the end of its input. It says
	# the same when tar ends too early, so the status of tar counts too.
	out=$({ { member "$1"; echo "tar=$?" >&3; } | cmp - "$DEV/$2"; } 3>&1 2>&1)
	case $out in
	*differ*) broken "$1: $2 has other content" ;;
	*tar=0*) ;;
	*) broken "$1: cannot read the archive again: $out" ;;
	esac
	case $out in
	tar=0|*"EOF on -"*) ;;
	*) broken "$1: $2: $out" ;;
	esac
}
echo "fwu: erase slot $slot"
# It writes a line for each 4 KB. Its errors are on stderr
flash_eraseall "$DEV/$kdev" >/dev/null || broken "$kdev: erase error"
flash_eraseall "$DEV/$rdev" >/dev/null || broken "$rdev: erase error"
write rootfs "$rdev"
write uImage "$kdev"

echo "fwu: slot $slot is written and checked. It is not active."
echo "fwu: one trial boot: nv setenv sw_tryactive $slot, then reboot"
