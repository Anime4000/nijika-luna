#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
# SPDX-FileCopyrightText: 2026 Anime4000, ryukura (https://github.com/ryukora)
#
# Size of the uImage with more options, for docs/size.md. It needs a finished kernel
# step and does not change its result.
#
#     tools/kernel-size.sh <name> <option...>
#
# Each run has its own copy of the kernel tree, so several can run at the same time.
# Only what the options change is compiled. NIJIKA_FLAGS replaces the last flag.
set -euo pipefail
cd "$(dirname "$0")/.."
name=$1; shift
t=build/size/$name
rm -rf "$t"; mkdir -p "$t"
cp -a build/linux "$t/linux"
cat kernel/config >"$t/options"
printf '%s\n' "$@" >>"$t/options"
root=$(docker image ls -q --filter "reference=nijika-luna-root" | head -n 1)
docker run --rm --init --network none --user "$(id -u):$(id -g)" -e JOBS="${JOBS:-4}" \
	-e LAST="${NIJIKA_FLAGS--fno-schedule-insns2}" -v "$PWD/$t:/t" \
	-v "$PWD/$t/linux:/src/build/linux" -v "$PWD/build/nijika:/opt/nijika:ro" \
	-w /src/build/linux "$root" bash -euc '
	export PATH=/opt/nijika/bin:$PATH
	f=$(make -s -f /opt/nijika/share/nijika/flags.mk --eval="print: ; @echo \$(NIJIKA_UCLIBC_ARCH_FLAGS)" print)
	m=(make ARCH=mips CROSS_COMPILE=/opt/nijika/bin/mips-linux-uclibc- KCFLAGS="$f${LAST:+ $LAST}"
		KBUILD_BUILD_USER=nijika KBUILD_BUILD_HOST=nijika KBUILD_BUILD_VERSION=1)
	{ "${m[@]}" KCONFIG_ALLCONFIG=/t/options allnoconfig
	  "${m[@]}" -j"$JOBS" vmlinux; } >/t/log 2>&1 || { tail -20 /t/log; exit 1; }
	mips-linux-uclibc-objcopy -O binary -R .note -R .comment -S vmlinux /t/linux.bin
	xz --format=lzma -9 -c /t/linux.bin >/t/lzma'
for o in "$@"; do
	grep -qxF -- "$o" "$t/linux/.config" || echo "$name: $o was dropped" >&2
done
# The header of a uImage has 64 bytes.
echo "$name $(($(stat -c %s "$t/lzma") + 64)) $(stat -c %s "$t/linux.bin")"
rm -rf "$t/linux"
