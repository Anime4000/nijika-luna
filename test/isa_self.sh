#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# SPDX-FileCopyrightText: 2026 Anime4000, ryukura (https://github.com/ryukora)
#
# Test of the gate itself: isa.sh must refuse a program and a kernel with an
# instruction that is not allowed. Part of test level 2.
set -u
cd "$(dirname "$0")/.." || exit 1
# shellcheck source=test/lib.sh
. test/lib.sh
t=$(mktemp -d); trap 'rm -rf "$t"' EXIT
elf() { # elf <output> <function> <instruction>
	printf '\t.set noreorder\n\t.set mips32r2\n\t.globl _start\n\t.text\n_start:\tor $2, $3, $4\n%s:\t%s\n\tjr $31\n\taddu $2, $3, $4\n' \
		"$2" "$3" >"$t/s.s"
	"${CROSS}as" -EB -mabi=32 -march=mips2 -o "$t/o.o" "$t/s.s" &&
		"${CROSS}ld" -EB -static -e _start -o "$1" "$t/o.o"
}
root() { # root <instruction>: a rootfs with nine programs, the last one has it
	rm -rf "$t/r"; mkdir "$t/r"
	elf "$t/r/a" f 'lw $2, 0($3)' && cp "$t/r/a" "$t/r/c" && cp "$t/r/a" "$t/r/d" &&
		cp "$t/r/a" "$t/r/e" && cp "$t/r/a" "$t/r/f" && cp "$t/r/a" "$t/r/g" && cp "$t/r/a" "$t/r/h" && cp "$t/r/a" "$t/r/i" && elf "$t/r/b" f "$1"
}
gate() { sh test/isa.sh "$t/r" "$t/k" >"$t/out" 2>&1; }
refused() { # refused <pattern>
	if gate; then echo "not refused"; return 1; fi
	grep -q -e "$1" "$t/out" || { cat "$t/out"; return 1; }
}
root 'or $2, $3, $4'; elf "$t/k" f 'mfc0 $2, $12'
check "gate: clean programs pass" gate
root 'clz $2, $3'; check "gate: a program with clz" refused 'clz'
root ssnop; check "gate: a program with ssnop, which only a kernel may have" refused ssnop
root 'or $2, $3, $4'; elf "$t/k" f 'teq $2, $3'; check "gate: a kernel with teq" refused teq
elf "$t/k" f 'seb $2, $3'; check "gate: a kernel with a new instruction" refused 'not in isa-kernel'
elf "$t/k" f deret; check "gate: deret in another function" refused 'f: deret'
elf "$t/k" ejtag_return deret; check "gate: deret in the function of the table" gate
finish "gate"
