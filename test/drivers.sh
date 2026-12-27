#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# SPDX-FileCopyrightText: 2026 Anime4000, ryukura (https://github.com/ryukora)
#
# The drivers against a model of their registers, with the compiler of the PC and the
# sanitizers. A pass says that the driver does what docs/hw says, not that docs/hw is
# correct.
set -u
cd "$(dirname "$0")/.." || exit 1
# shellcheck source=test/lib.sh
. test/lib.sh
t=$(mktemp -d); trap 'rm -rf "$t"' EXIT
for f in test/model/*.c; do
	n=$(basename "$f" .c)
	mkdir -p "$t/$n"
	# Each kernel header that the driver wants is an empty file: kernel.h has it all.
	src=$(sed -n 's/^#include "\.\.\/\.\.\/\(.*\)"$/\1/p' "$f")
	# shellcheck disable=SC2046,SC2086 # more than one driver file
	sed -n 's/^#include <\(\(linux\|asm\)\/.*\)>.*$/\1/p' $src $(dirname $src | sort -u | sed 's/$/\/gpon_*.h/') 2>/dev/null | grep -v '^asm/mach-rtl9602c/\|^linux/errno.h$\|^linux/nijika_' |
		while IFS= read -r h; do mkdir -p "$t/$n/$(dirname "$h")"; : >"$t/$n/$h"; done
	python3 tools/switch-table.py kernel/tables "$t/$n" >/dev/null
	run() {
		# setarch -R: the sanitizer of GCC 12 crashes at random when the kernel of the
		# PC uses 32 bits for the address randomisation.
		cc -std=gnu11 -g -Wall -Wextra -Werror -Wno-unused-parameter \
			-fsanitize=address,undefined -fno-sanitize-recover=all \
			-I "$t/$n" -I kernel/overlay/arch/mips/include \
			-I kernel/overlay/include/uapi \
			-o "$t/$n/test" "$f" && ASAN_OPTIONS=detect_leaks=0 timeout 60 setarch -R "$t/$n/test"
	}
	check "driver: $n" run
done
finish drivers
