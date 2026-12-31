#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
# SPDX-FileCopyrightText: 2026 Anime4000, ryukura (https://github.com/ryukora)
#
# Builds the firmware image and runs the tests that need no unit.
#
#     ./build.sh                build the image, then test levels 1 to 4
#     ./build.sh <step...>      only these steps
#     ./build.sh dev [step...]  the variant for the lab. It needs the private repository nijika-luna-dev
#
# Variants: oem, the default and the one for a release: board check, password, SSH with a key only, fewer
# settings on the pages. dev: none of that. docs/build.md.
#
# Steps: toolchain kernel busybox dropbear ppp iptables pppoectl
#        dhcp6c halfbridge omcid cli rootfs image test preview
#        test1 test2 test3 test4 (one level each)
#
# On the PC it gets the sources (sources.conf) and makes the build root
# (tools/root/Dockerfile). The build runs in that root, as the calling user and
# without a network. The programs and the kernel are built at the same time. All
# output is in build/ and out/. A finished step runs again when its inputs
# changed. Details: docs/build.md.
#
# Environment: JOBS, ROOT_PW, KCONFIG_ADD (options for a size measurement), OEM_KEY (another public key
# for SSH than image/oem.pub), NIJIKA_DEV (path of nijika-luna-dev),
# NIJIKA_TOOLCHAIN (path of the toolchain archive), NIJIKA_HALFBRIDGE (path of a clone
# of pppoe-half-bridge).
set -euo pipefail
cd "$(dirname "$0")"
TOP=$PWD
# shellcheck source=sources.conf
. ./sources.conf

JOBS=${JOBS:-$(nproc)}
KERNEL_PART=1359872
ROOTFS_PART=2572288
BOARD=m110
VARIANT=${VARIANT:-oem}
case ${1:-} in oem|dev) VARIANT=$1; shift ;; esac
# oem: the revision that a Nijika stick has as nijika_hw in its U-Boot environment, and the first password
HW=V2.0
FIRST_PW="admin"

say() { printf '== %s\n' "$*"; }
die() { echo "build.sh: $*" >&2; exit 1; }

# ------------------------------------------------------------------ on the PC

check_hash() { [ "$(sha256sum "$1" | cut -d' ' -f1)" = "$2" ]; }

fetch_commit() { # fetch_commit <URL> <commit> <file>
	local d=${NIJIKA_HALFBRIDGE:-} t=""
	if [ -z "$d" ]; then
		t=$(mktemp -d); d=$t
		git init -q "$d"
		git -C "$d" fetch -q --depth 1 "$1" "$2" || die "$1 has no commit $2"
	fi
	git -C "$d" archive --format=tar --prefix=pppoe-half-bridge/ -o "$TOP/$3" "$2"
	[ -z "$t" ] || rm -rf "$t"
}

fetch() { # fetch <name in sources.conf>
	local url=$1_URL sha=$1_SHA256 file=$1_FILE f
	url=${!url}; sha=${!sha:-}; f=dl/${!file}
	[ -n "$sha" ] || die "$1: no hash in sources.conf"
	if [ ! -f "$f" ] && [ "$1" = TOOLCHAIN ] && [ -n "${NIJIKA_TOOLCHAIN:-}" ]; then
		cp "$NIJIKA_TOOLCHAIN" "$f"
	fi
	if [ ! -f "$f" ]; then
		[ -n "$url" ] || die "$f is missing and has no URL, see docs/build.md"
		say "fetch ${f#dl/}"
		if [ "$1" = HALFBRIDGE ]; then
			fetch_commit "$url" "$HALFBRIDGE_COMMIT" "$f"
			check_hash "$f" "$sha" || die "$f: wrong SHA-256"
			return
		fi
		curl -fsSL --retry 5 -o "$f.part" "$url"
		check_hash "$f.part" "$sha" || die "$f.part: wrong SHA-256"
		mv "$f.part" "$f"
	fi
	check_hash "$f" "$sha" || die "$f: wrong SHA-256"
}

in_docker() { # in_docker <step>: this script again, in the build root
	# ssh wants a name for the user
	echo "nijika:x:$(id -u):$(id -g)::/tmp:/bin/sh" >"build/passwd.$1"
	# The driver tests need setarch -R, which the filter of Docker refuses
	local opt=()
	[ "$1" != test1 ] || opt=(--security-opt seccomp=unconfined)
	docker run --rm --init --network none "${opt[@]}" --user "$(id -u):$(id -g)" \
		-e HOME=/tmp -e NIJIKA_IN_ROOT=1 -e JOBS="$JOBS" -e LC_ALL=C -e TZ=UTC \
		-e SOURCE_DATE_EPOCH="$EPOCH" -e VERSION="$VERSION" \
		-e ROOT_PW="${ROOT_PW:-}" -e KCONFIG_ADD="${KCONFIG_ADD:-}" -e VARIANT="$VARIANT" \
		-v "$PWD:/src:ro" -v "$PWD/build:/src/build" -v "$PWD/out:/src/out" \
		-v "$PWD/build/passwd.$1:/etc/passwd:ro" \
		-v "$PWD/build/nijika:/opt/nijika:ro" -w /src "$ROOT_TAG" \
		bash ./build.sh "$1"
}

# What only this variant has goes to build/variant: the key of SSH, or the files of nijika-luna-dev
variant_inputs() {
	local d=${NIJIKA_DEV:-$TOP/../nijika-luna-dev} key=${OEM_KEY:-image/oem.pub}
	rm -rf build/variant; mkdir -p build/variant
	if [ "$VARIANT" = dev ]; then
		[ -f "$d/dev.conf" ] || die "dev: no $d/dev.conf. This variant needs the private repository nijika-luna-dev, see AGENTS.md"
		cp -r "$d/." build/variant/
		rm -rf build/variant/.git
	elif [ -f "$key" ]; then
		! grep -q PRIVATE "$key" || die "$key is a private key. The public one is needed"
		# Without the comment, which can be a name or an address
		awk '/^(ssh-ed25519|ssh-rsa|ecdsa-sha2-nistp[0-9]+) [A-Za-z0-9+\/=]+/ { print $1, $2 }' "$key" >build/variant/authorized_keys
		[ -s build/variant/authorized_keys ] || die "$key has no public key"
	else
		say "no $key: the image has no SSH"
	fi
}

on_pc() {
	local s pids=() p rc=0
	mkdir -p dl build/logs build/nijika out
	# Not for a test alone: tests run at the same time
	case " $* " in *" kernel "*|*" packages "*|*" rootfs "*|*" image "*) variant_inputs ;; esac
	for s in TOOLCHAIN LINUX BUSYBOX DROPBEAR PPP IPTABLES HALFBRIDGE; do fetch $s; done
	ROOT_TAG=nijika-luna-root:$({ cat tools/root/Dockerfile
		echo "$ROOT_IMAGE $ROOT_SNAPSHOT"; } | sha256sum | cut -c1-12)
	if ! docker image inspect "$ROOT_TAG" >/dev/null 2>&1; then
		say "build root $ROOT_TAG"
		docker build -q -t "$ROOT_TAG" --build-arg ROOT_IMAGE="$ROOT_IMAGE" \
			--build-arg ROOT_SNAPSHOT="$ROOT_SNAPSHOT" tools/root
	fi
	# The date and the name come from the commit, not from the clock.
	EPOCH=$(git log -1 --format=%ct)
	# The revision is the number of commits up to this one. A clone without its history has a wrong one
	[ "$(git rev-parse --is-shallow-repository)" = false ] || die "shallow clone: git fetch --unshallow"
	VERSION=nijika-r$(git rev-list --count HEAD)-$(date -u -d "@$EPOCH" +%y%m%d)-$(git describe --always --dirty --abbrev=7)
	if [ "$(cat build/nijika/.sha256 2>/dev/null)" != "$TOOLCHAIN_SHA256" ]; then
		say toolchain
		find build/nijika -mindepth 1 -delete
		tar xf "dl/$TOOLCHAIN_FILE" -C build/nijika --strip-components=1
		echo "$TOOLCHAIN_SHA256" >build/nijika/.sha256
	fi
	for s in "$@"; do
		case $s in
		toolchain) ;;
		packages)
			for p in kernel busybox dropbear ppp iptables pppoectl dhcp6c halfbridge omcid cli; do in_docker "$p" & pids+=($!); done
			for p in "${pids[@]}"; do wait "$p" || rc=1; done
			[ "$rc" = 0 ] || die "a package failed" ;;
		kernel|busybox|dropbear|ppp|iptables|pppoectl|dhcp6c|halfbridge|omcid|cli|rootfs|image) in_docker "$s" ;;
		test1|test2|test4) in_docker "$s" ;;
		test3) say "test level 3"; sh test/user.sh ;;
		preview) export VARIANT; exec sh test/preview.sh ;;
		test) all_tests ;;
		*) die "no step $s" ;;
		esac
	done
}

all_tests() { # the levels do not depend on each other: all at the same time
	local n rc=0 pids=()
	for n in 1 2 3 4; do
		./build.sh "test$n" >"build/logs/test$n.log" 2>&1 & pids+=($!)
	done
	for n in 1 2 3 4; do
		if wait "${pids[n - 1]}"; then
			echo "level $n: $(tail -1 "build/logs/test$n.log")"
			grep '^SKIP' "build/logs/test$n.log" || true
		else
			rc=1
			echo "level $n: FAILED, end of build/logs/test$n.log:"
			tail -30 "build/logs/test$n.log"
		fi
	done
	[ "$rc" = 0 ] || die "tests failed"
}

# ---------------------------------------------------------------- in the root

CROSS=/opt/nijika/bin/mips-linux-uclibc-

run() { # run <log name> <command...>: full log in a file, its end on an error
	local log=$TOP/build/logs/$1.log
	shift
	if ! "$@" >"$log" 2>&1; then
		echo "FAILED: $* -- end of $log:" >&2
		tail -40 "$log" >&2
		exit 1
	fi
}

# The flags of the toolchain, and one more until its probe for a load after a
# multiply or divide ran on a unit.
target_flags() {
	# shellcheck disable=SC2016 # for make
	make -s -f /opt/nijika/share/nijika/flags.mk \
		--eval='print: ; @echo $(NIJIKA_UCLIBC_ARCH_FLAGS) -fno-schedule-insns2' print
}

option_name() {
	printf '%s\n' "$1" | sed -nE 's/^([A-Za-z0-9_]+)=.*/\1/p
		s/^# ([A-Za-z0-9_]+) is not set$/\1/p'
}
check_options() { # check_options <.config> <options>: a dropped option is an error
	local line name bad=0
	while IFS= read -r line; do
		name=$(option_name "$line")
		[ -n "$name" ] || continue
		grep -qxF -- "$line" "$1" && continue
		# An option that is off can also be absent: its parent is off.
		if [ "$line" = "# $name is not set" ] && ! grep -q "^$name=" "$1"; then
			continue
		fi
		echo "want: $line" >&2
		echo "have: $(grep -E "^(# )?${name}[= ]" "$1" || echo nothing)" >&2
		bad=1
	done <"$2"
	[ "$bad" = 0 ] || die "$1 is not as $2 wants it"
}

fresh() { # fresh <step> <input file...>: false when the last build had these inputs
	local step=$1
	shift
	KEY=$({ declare -f "do_$step" target_flags
		# Only the kernel has the date in it.
		[ "$step" != kernel ] || echo "$SOURCE_DATE_EPOCH ${KCONFIG_ADD:-}"
		cat /opt/nijika/.sha256 "$@"; } | sha256sum)
	if [ "$(cat "build/$step.key" 2>/dev/null)" = "$KEY" ]; then
		say "$step: finished before"
		return 1
	fi
	say "$step"
	rm -f "build/$step.key"
}
finished() { echo "$KEY" >"build/$1.key"; }

unpack() { # unpack <archive> <directory>
	rm -rf "$2"; mkdir -p "$2"
	tar xf "dl/$1" -C "$2" --strip-components=1
}

kernel_patches() { # those of nijika-luna-dev come last
	printf '%s\n' kernel/patches/*.patch
	[ ! -d build/variant/kernel ] || find build/variant/kernel -name '*.patch' | sort
}

do_kernel() {
	local src=build/linux m entry p tree
	# A new tree only for a new version, a changed patch, or a file that came to or
	# went from the overlay. Else make sees what changed.
	local patches
	mapfile -t patches < <(kernel_patches)
	tree=$({ echo "$LINUX_SHA256 $TOOLCHAIN_SHA256"; cat "${patches[@]}"
		find kernel/overlay -type f | sort; } | sha256sum)
	if [ "$(cat "$src/.nijika-tree" 2>/dev/null)" != "$tree" ]; then
		unpack "$LINUX_FILE" "$src"
		for p in "${patches[@]}"; do
			patch -d "$src" -p1 --batch --forward --fuzz=0 <"$p" >/dev/null ||
				die "$p does not apply"
		done
		echo "$tree" >"$src/.nijika-tree"
	fi
	rsync -rc kernel/overlay/ "$src/"
	run switch-table python3 tools/switch-table.py kernel/tables \
		"$src/drivers/net/ethernet/nijika"
	m=(make -C "$src" ARCH=mips CROSS_COMPILE="$CROSS" KCFLAGS="$(target_flags)"
		KBUILD_BUILD_USER=nijika KBUILD_BUILD_HOST=nijika KBUILD_BUILD_VERSION=1
		KBUILD_BUILD_TIMESTAMP="$(date -u -d "@$SOURCE_DATE_EPOCH")")
	{ cat kernel/config; printf '%b\n' "$KCONFIG_ADD"; } >build/kernel.options
	run kernel-config "${m[@]}" KCONFIG_ALLCONFIG="$PWD/build/kernel.options" allnoconfig
	check_options "$src/.config" build/kernel.options
	run kernel-build "${m[@]}" -j"$JOBS" vmlinux
	"${CROSS}objcopy" -O binary -R .note -R .comment -S "$src/vmlinux" build/linux.bin
	xz --format=lzma -9 -c build/linux.bin >build/linux.bin.lzma
	# The entry is not the load address, see docs/hw/soc.md.
	entry=$(sed -n 's/^\([0-9a-f]*\) T kernel_entry$/\1/p' "$src/System.map")
	[ -n "$entry" ] || die "no kernel_entry in System.map"
	run uimage mkimage -A mips -O linux -T kernel -C lzma -a 80000000 -e "$entry" \
		-n "Linux $LINUX_VERSION nijika" -d build/linux.bin.lzma build/uImage
	cp "$src/.config" build/kernel.config
	cp "$src/vmlinux" build/vmlinux
}

apply_patches() { # apply_patches <package> <directory>
	local p
	for p in packages/"$1"/*.patch; do
		patch -d "$2" -p1 --batch --forward --fuzz=0 <"$p" >/dev/null || die "$p does not apply"
	done
}

do_busybox() {
	local src=build/busybox b
	unpack "$BUSYBOX_FILE" "$src"
	apply_patches busybox "$src"
	b=(make -C "$src" ARCH=mips CROSS_COMPILE="$CROSS" KCONFIG_NOTIMESTAMP=1)
	{ cat packages/busybox/config
		echo "CONFIG_EXTRA_CFLAGS=\"$(target_flags)\""; } >build/busybox.options
	# Its allnoconfig takes no list. So: all off, add the list, and turn off again
	# what came in with a default.
	run busybox-allno "${b[@]}" allnoconfig
	printf '%2000s' '' | tr ' ' '\n' >build/newlines
	busybox_only "$src/.config"
	run busybox-config1 "${b[@]}" oldconfig <build/newlines
	busybox_only "$src/.config"
	run busybox-config2 "${b[@]}" oldconfig <build/newlines
	check_options "$src/.config" build/busybox.options
	run busybox-build "${b[@]}" -j"$JOBS" busybox
	cp "$src/busybox" build/busybox.elf
}

busybox_only() { # turn off each option that is on and not in the list, set the list
	awk -F= 'NR == FNR { if (/^CONFIG_/) { want[$1] = $0 }; next }
		/^CONFIG_/ && $1 in want { next }
		/^# CONFIG_.* is not set$/ { split($0, w, " "); if (w[2] in want) next }
		/^CONFIG_[A-Z0-9_]*=y$/ { print "# " $1 " is not set"; next }
		{ print }
		END { for (o in want) print want[o] }' build/busybox.options "$1" >"$1.new"
	mv "$1.new" "$1"
}

do_dropbear() {
	local src=build/dropbear
	unpack "$DROPBEAR_FILE" "$src"
	cp packages/dropbear/localoptions.h "$src/"
	cd "$src"
	# No login records: the libc has none and /var is RAM.
	run dropbear-configure ./configure --host=mips-linux-uclibc \
		--enable-static --enable-bundled-libtom --disable-zlib --disable-lastlog \
		--disable-utmp --disable-utmpx --disable-wtmp --disable-wtmpx \
		--disable-pututline --disable-pututxline \
		CC="${CROSS}gcc" AR="${CROSS}ar" RANLIB="${CROSS}ranlib" STRIP="${CROSS}strip" \
		CFLAGS="$(target_flags) -Os -ffile-prefix-map=$PWD=."
	run dropbear-build make -j"$JOBS" MULTI=1 PROGRAMS="dropbear dropbearkey"
	"${CROSS}strip" dropbearmulti
	cd ../..
	cp "$src/dropbearmulti" build/dropbear.elf
}

do_ppp() {
	local src=$TOP/build/ppp flags f o=()
	unpack "$PPP_FILE" "$src"
	apply_patches ppp "$src"
	flags="$(target_flags) -Os -ffunction-sections -fdata-sections -DNIJIKA_PPPOE"
	flags="$flags -I$TOP/packages/ppp/include -ffile-prefix-map=$src=."
	cd "$src"
	# PAP and CHAP with MD5. No plug-in from a file: the program is static.
	run ppp-configure ./configure --host=mips-linux-uclibc --disable-plugins \
		--disable-microsoft-extensions --disable-eaptls --disable-peap \
		--disable-shared --without-openssl --without-pcap --without-pam --sysconfdir=/etc \
		--localstatedir=/var --with-runtime-dir=/var/run --with-logfile-dir=/var/log \
		CC="${CROSS}gcc" CFLAGS="$flags" LDFLAGS="-static -Wl,--gc-sections"
	for f in plugin discovery if common; do
		# shellcheck disable=SC2086 # the flags are words
		run "ppp-pppoe-$f" "${CROSS}gcc" $flags -DHAVE_CONFIG_H -DPLUGIN \
			-DSYSCONFDIR='"/etc"' -Dplugin_init=nijika_pppoe_init \
			-Dpppd_version=nijika_pppoe_version -Ipppd/plugins/pppoe -I. \
			-c -o "nijika_$f.o" "pppd/plugins/pppoe/$f.c"
		o+=("$src/nijika_$f.o")
	done
	run ppp-build make -C pppd -j"$JOBS" pppd LIBS="${o[*]} -lcrypt"
	cd "$TOP"
	"${CROSS}strip" -o build/pppd.elf "$src/pppd/pppd"
}

do_iptables() {
	local src=$TOP/build/iptables f
	unpack "$IPTABLES_FILE" "$src"
	cd "$src"
	# Only the matches and targets that the kernel has
	for f in extensions/lib*.c; do
		case ${f##*/} in
		libxt_standard.c|libxt_tcp.c|libxt_udp.c|libxt_TCPMSS.c|libipt_icmp.c|libip6t_icmp6.c) ;;
		*) rm "$f" ;;
		esac
	done
	run iptables-configure ./configure --host=mips-linux-uclibc --disable-nftables \
		--disable-shared --enable-static --enable-ipv6 --disable-connlabel \
		--with-xtlibdir=/none CC="${CROSS}gcc" LDFLAGS="-Wl,--gc-sections" \
		CFLAGS="$(target_flags) -Os -ffunction-sections -fdata-sections -ffile-prefix-map=$src=."
	run iptables-build make -j"$JOBS"
	cd "$TOP"
	"${CROSS}strip" -o build/iptables.elf "$src/iptables/xtables-legacy-multi"
}

do_dhcp6c() {
	local f
	read -ra f < <(target_flags)
	run dhcp6c "${CROSS}gcc" -std=gnu11 "${f[@]}" -Os -static -s -Wall -Wextra -Werror \
		-Wno-missing-field-initializers -ffunction-sections -fdata-sections \
		-Wl,--gc-sections -o build/dhcp6c.elf src/dhcp6c/*.c
}

do_pppoectl() {
	local f
	read -ra f < <(target_flags)
	run pppoectl "${CROSS}gcc" -std=gnu11 "${f[@]}" -Os -static -s -Wall -Wextra -Werror \
		-ffunction-sections -fdata-sections -Wl,--gc-sections \
		-o build/pppoe-ctl.elf src/pppoe-ctl/pppoe-ctl.c
}

do_halfbridge() {
	local src=$TOP/build/halfbridge f
	unpack "$HALFBRIDGE_FILE" "$src"
	read -ra f < <(target_flags)
	src=$src/package/halfbridge-c/src
	run halfbridge "${CROSS}gcc" -std=gnu11 "${f[@]}" -Os -static -s -Wall -Werror \
		-ffunction-sections -fdata-sections -Wl,--gc-sections -I"$src" \
		-o build/nbdhcpd.elf "$src/nbdhcpd.c" "$src/nbreconf.c"
	run halfbridge6 "${CROSS}gcc" -std=gnu11 "${f[@]}" -Os -static -s -Wall -Werror \
		-ffunction-sections -fdata-sections -Wl,--gc-sections -I"$src" \
		-o build/nbdhcp6d.elf "$src/nbdhcp6d.c" "$src/nbreconf.c"
}

do_omcid() {
	local d=build/omcid f
	mkdir -p $d
	python3 tools/presets.py presets/ont.tsv $d/presets.h presets/vendor-me.tsv $d/vendor_me.h
	read -ra f < <(target_flags)
	run omcid "${CROSS}gcc" -std=gnu11 "${f[@]}" -Os -static -s -Wall -Wextra -Werror \
		-Wno-missing-field-initializers -ffunction-sections -fdata-sections \
		-Wl,--gc-sections -I$d -Ikernel/overlay/include/uapi -o build/omcid.elf src/omcid/*.c
}

do_cli() {
	local d=build/cli f
	mkdir -p $d
	python3 tools/presets.py presets/ont.tsv $d/presets.h
	read -ra f < <(target_flags)
	run cli "${CROSS}gcc" -std=gnu11 -D_GNU_SOURCE "${f[@]}" -Os -static -s -Wall -Wextra -Werror \
		-Wno-missing-field-initializers -ffunction-sections -fdata-sections \
		-Wl,--gc-sections -I$d -o build/cli.elf src/nijika/*.c -lcrypt -lm
}

# The pages, compressed: webd sends them as they are. The licenses are in the image because the
# GPL and the others ask for it.
web_pages() { # web_pages <directory>
	local f
	mkdir -p "$1"
	cp src/web/*.{html,css,js,svg} "$1/"
	cp LICENSE "$1/gpl-2.0.txt"
	{ cat NOTICE
		for f in halfbridge/NOTICE dropbear/LICENSE ppp/LICENSE.BSD; do
			printf '\n\n======== %s\n\n' "$f"
			cat "build/$f"
		done; } >"$1/notice.txt"
	gzip -9n "$1"/*
}

do_rootfs() {
	local r=build/rootfs a f
	say rootfs
	rm -rf "$r"; umask 022
	mkdir -p "$r"/{bin,sbin,dev,proc,sys,var,root}
	cp -r rootfs/. "$r/"
	install -m 755 build/busybox.elf "$r/bin/busybox"
	# The names come from the program itself, so no link is without an applet.
	qemu-mips-static build/busybox.elf --list-full >build/applets
	while IFS= read -r a; do
		mkdir -p "$r/$(dirname "$a")"
		[ "$a" = bin/busybox ] || ln -s /bin/busybox "$r/$a"
	done <build/applets
	install -m 755 build/dropbear.elf "$r/sbin/dropbear"
	ln -s dropbear "$r/sbin/dropbearkey"
	install -m 755 build/omcid.elf "$r/sbin/omcid"
	install -m 755 build/pppoe-ctl.elf "$r/sbin/pppoe-ctl"
	install -m 755 build/cli.elf "$r/sbin/nijika"
	ln -s nijika "$r/sbin/webd"
	ln -s nijika "$r/sbin/nv"
	install -m 755 image/fwu.sh "$r/usr/libexec/nijika/fwu.sh"
	web_pages "$r/www"
	install -m 755 build/dhcp6c.elf "$r/sbin/dhcp6c"
	install -m 755 build/pppd.elf "$r/sbin/pppd"
	install -m 755 build/iptables.elf "$r/sbin/iptables"
	ln -s iptables "$r/sbin/ip6tables"
	ln -s /var/ppp "$r/etc/ppp"
	ln -s /var/run "$r/run"
	# pppoe-half-bridge, not changed
	a=build/halfbridge/package
	install -m 755 build/nbdhcpd.elf "$r/usr/libexec/halfbridge/nbdhcpd.bin" # nbdhcpd is a script of rootfs/
	install -m 755 build/nbdhcp6d.elf "$r/usr/libexec/halfbridge/nbdhcp6d"
	install -m 755 $a/halfbridge-c/files/usr/libexec/halfbridge/run-c "$r/usr/libexec/halfbridge/"
	mkdir -p "$r/usr/share/halfbridge/platform"
	install -m 644 $a/halfbridge/files/usr/share/halfbridge/lib.sh "$r/usr/share/halfbridge/"
	install -m 644 $a/halfbridge/files/usr/share/halfbridge/platform/nijika-luna.sh \
		"$r/usr/share/halfbridge/platform/"
	install -m 644 build/halfbridge/NOTICE "$r/usr/share/halfbridge/"
	ln -s /var/tmp "$r/tmp"
	ln -s /var/config "$r/etc/config"
	ln -s /var/etc/shadow "$r/etc/shadow"
	ln -s /var/etc/resolv.conf "$r/etc/resolv.conf"
	ln -s /var/etc/TZ "$r/etc/TZ"
	ln -s /var/etc/motd "$r/etc/motd"
	root_password "$r/etc/shadow.default"
	if [ "$VARIANT" = oem ]; then
		echo "$HW" >"$r/etc/nijika-hw"
		mkdir -p "$r/etc/nijika"; mkdir -m 700 "$r/etc/nijika/ssh"
		[ ! -f build/variant/authorized_keys ] ||
			install -m 600 build/variant/authorized_keys "$r/etc/nijika/ssh/authorized_keys"
	elif [ -d build/variant/rootfs ]; then
		cp -r build/variant/rootfs/. "$r/"
	fi
	chmod 755 "$r"/etc/init.d/*
	{ echo "version=$VERSION"
		echo "variant=$VARIANT"
		echo "board=$BOARD"
		echo "kernel=$LINUX_VERSION"
		echo "busybox=$BUSYBOX_VERSION"
		echo "dropbear=$DROPBEAR_VERSION"
		echo "ppp=$PPP_VERSION"
		echo "iptables=$IPTABLES_VERSION"
		echo "halfbridge=$HALFBRIDGE_VERSION"
		echo "toolchain=$TOOLCHAIN_VERSION"; } >"$r/etc/nijika-release"
	for f in "$r/bin/busybox" "$r"/sbin/{dropbear,omcid,nijika,pppd,pppoe-ctl,dhcp6c,iptables} "$r"/usr/libexec/halfbridge/nbdhcp{d.bin,6d}; do
		! "${CROSS}readelf" -l "$f" | grep -q INTERP || die "$f is not static"
	done
	rm -f build/rootfs.img
	run squashfs env -u SOURCE_DATE_EPOCH mksquashfs "$r" build/rootfs.img \
		-comp xz -b 262144 -all-root -no-xattrs -noappend \
		-mkfs-time "$SOURCE_DATE_EPOCH" -all-time "$SOURCE_DATE_EPOCH" \
		-p "dev/console c 600 0 0 5 1" -p "dev/null c 666 0 0 1 3"
}

# Test images have an empty root password, as OpenWrt has. ROOT_PW sets one. An image
# that is no test image must have one.
root_password() {
	local pw=${ROOT_PW:-} hash='' salt
	[ "$VARIANT" != oem ] || pw=${pw:-$FIRST_PW}
	if [ -n "$pw" ]; then
		# From the password, so the same password gives the same image.
		salt=$(printf 'nijika-luna %s' "$pw" | sha256sum | cut -c1-16)
		hash=$(printf '%s\n' "$pw" | openssl passwd -6 -salt "$salt" -stdin)
	fi
	printf 'root:%s:0:0:99999:7:::\n' "$hash" >"$1"
	chmod 600 "$1"
}

do_image() {
	local p=build/pack k r name bad=0
	say image
	grep -qx "variant=$VARIANT" build/rootfs/etc/nijika-release || die "build/rootfs is of the other variant: rootfs first"
	k=$(stat -c %s build/uImage); r=$(stat -c %s build/rootfs.img)
	{ printf '%-7s %8d of %8d bytes, %8d free\n' uImage "$k" $KERNEL_PART $((KERNEL_PART - k))
		printf '%-7s %8d of %8d bytes, %8d free\n' rootfs "$r" $ROOTFS_PART $((ROOTFS_PART - r))
	} | tee out/size.txt
	[ "$k" -le $KERNEL_PART ] || { echo "the kernel does not fit" >&2; bad=1; }
	[ "$r" -le $ROOTFS_PART ] || { echo "the rootfs does not fit" >&2; bad=1; }
	[ "$bad" = 0 ] || die "the image does not fit"
	isa_gate
	name=nijika-luna-$VARIANT-${VERSION#nijika-r*-}-$BOARD
	rm -rf "$p"; mkdir -p "$p"
	cp build/uImage "$p/uImage"
	cp build/rootfs.img "$p/rootfs"
	[ "$VARIANT" = oem ] || HW=
	sed "s/^hw=\$/hw=$HW/" image/fwu.sh >"$p/fwu.sh"
	grep -qx "hw=$HW" "$p/fwu.sh" || die "image/fwu.sh has no line hw="
	chmod 755 "$p/fwu.sh"
	echo "$name" >"$p/fwu_ver"
	(cd "$p" && md5sum fwu.sh fwu_ver rootfs uImage >md5.txt)
	rm -f out/nijika-luna-"$VARIANT"-*.image
	tar --format=gnu --sort=name --mtime="@$SOURCE_DATE_EPOCH" --owner=0 --group=0 \
		--numeric-owner --mode=go-w -cf "out/$name.image" -C "$p" \
		fwu.sh fwu_ver md5.txt rootfs uImage
	(cd out && find . -name 'nijika-luna-oem-*.image' -o -name 'nijika-luna-dev-*.image' | sort | sed 's|^\./||' | xargs sha256sum | tee SHA256SUMS)
}

isa_gate() { # test level 2: a hit stops the build
	run isa env OBJDUMP="${CROSS}objdump" READELF="${CROSS}readelf" \
		sh test/isa.sh build/rootfs build/vmlinux
	tail -1 build/logs/isa.log
}

in_root() {
	export PATH=/opt/nijika/bin:$PATH
	case $1 in
	kernel) mapfile -t overlay < <(find kernel/overlay -type f | sort)
		mapfile -t patches < <(kernel_patches)
		if fresh kernel kernel/config "${patches[@]}" \
				kernel/tables/* tools/switch-table.py "${overlay[@]}" sources.conf; then
			do_kernel; finished kernel
		fi ;;
	busybox) if fresh busybox packages/busybox/*.patch packages/busybox/config sources.conf; then
			do_busybox; finished busybox
		fi ;;
	dropbear) if fresh dropbear packages/dropbear/localoptions.h sources.conf; then
			do_dropbear; finished dropbear
		fi ;;
	ppp) if fresh ppp packages/ppp/*.patch packages/ppp/include/*.h \
				packages/ppp/include/sys/*.h sources.conf; then
			do_ppp; finished ppp
		fi ;;
	iptables) if fresh iptables sources.conf; then
			do_iptables; finished iptables
		fi ;;
	dhcp6c) if fresh dhcp6c src/dhcp6c/*.[ch]; then
			do_dhcp6c; finished dhcp6c
		fi ;;
	pppoectl) if fresh pppoectl src/pppoe-ctl/*.c; then
			do_pppoectl; finished pppoectl
		fi ;;
	halfbridge) if fresh halfbridge sources.conf; then
			do_halfbridge; finished halfbridge
		fi ;;
	omcid) if fresh omcid src/omcid/*.[ch] kernel/overlay/include/uapi/linux/nijika_bridge.h presets/*.tsv tools/presets.py; then
			do_omcid; finished omcid
		fi ;;
	cli) if fresh cli src/nijika/*.[ch] presets/ont.tsv tools/presets.py; then
			do_cli; finished cli
		fi ;;
	rootfs|image) "do_$1" ;;
	test1) say "test level 1"; sh test/host.sh ;;
	test2) say "test level 2"
		env CROSS="$CROSS" OBJDUMP="${CROSS}objdump" READELF="${CROSS}readelf" \
			sh test/isa_self.sh
		isa_gate ;;
	test4) say "test level 4"; bash test/system.sh ;;
	esac
}

if [ "${NIJIKA_IN_ROOT:-}" = 1 ]; then
	in_root "$1"
else
	[ $# -gt 0 ] || set -- toolchain packages rootfs image test
	on_pc "$@"
fi
