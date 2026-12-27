# SPDX-License-Identifier: GPL-2.0-only
# SPDX-FileCopyrightText: 2026 Anime4000, ryukura (https://github.com/ryukora)
# shellcheck shell=sh
#
# Result lines of the tests, for ". test/lib.sh". A skipped test is no pass: the
# last line counts it, and build.sh prints it.
passed=0 failed=0 skipped=0
pass() { echo "ok    $*"; passed=$((passed + 1)); }
bad() { echo "FAIL  $*"; failed=$((failed + 1)); }
skip() { echo "SKIP  $*"; skipped=$((skipped + 1)); }
# check <name> <command...>
check() {
	_name=$1; shift
	if _out=$("$@" 2>&1); then pass "$_name"; else
		bad "$_name"; printf '%s\n' "$_out" | sed 's/^/      /'
	fi
}
finish() { # finish <name>
	echo "$1: $passed passed, $failed failed, $skipped skipped"
	[ "$failed" = 0 ] && [ "$passed" -gt 0 ]
}
