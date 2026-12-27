#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# SPDX-FileCopyrightText: 2026 Anime4000, ryukura (https://github.com/ryukora)
#
# Test level 4 boots the rootfs with another kernel. It would hide a file system that
# the unit kernel does not have. So: each file system that a script mounts, and the one
# of the rootfs, must be on in both.
#
#     sh test/fs_options.sh <config of the unit kernel> <config of the test kernel>
set -eu
types=$(sed -n 's/.*mount.* -t \([a-z0-9]*\) .*/\1/p' "$(dirname "$0")"/../rootfs/etc/init.d/* |
	sort -u)
[ -n "$types" ] || { echo "no mount command found"; exit 1; }
rc=0
for t in $types squashfs devtmpfs; do
	case $t in
	proc) o=PROC_FS ;;
	sysfs) o=SYSFS ;;
	tmpfs) o=TMPFS ;;
	devpts) o=UNIX98_PTYS ;;
	jffs2) o=JFFS2_FS ;;
	squashfs) o=SQUASHFS_XZ ;;
	devtmpfs) o=DEVTMPFS_MOUNT ;;
	*) echo "$t: add its option to this test"; rc=1; continue ;;
	esac
	for c in "$@"; do
		grep -qx "CONFIG_$o=y" "$c" || { echo "$t: CONFIG_$o is off in $c"; rc=1; }
	done
done
exit $rc
