# SPDX-License-Identifier: GPL-2.0-only
# SPDX-FileCopyrightText: 2026 Anime4000, ryukura (https://github.com/ryukora)
#
# The build root: a pinned Debian with the host tools for the build and the
# tests. build.sh gives the arguments from sources.conf.
ARG ROOT_IMAGE
FROM ${ROOT_IMAGE}
ARG ROOT_SNAPSHOT
# apt checks the signature of the archive, so http is enough. The Release file
# of a snapshot is out of date by design.
RUN set -eu; \
	rm -f /etc/apt/sources.list.d/*; \
	s=http://snapshot.debian.org/archive; \
	k='[check-valid-until=no signed-by=/usr/share/keyrings/debian-archive-keyring.gpg]'; \
	{ echo "deb $k $s/debian/$ROOT_SNAPSHOT bookworm main"; \
	  echo "deb $k $s/debian/$ROOT_SNAPSHOT bookworm-updates main"; \
	  echo "deb $k $s/debian-security/$ROOT_SNAPSHOT bookworm-security main"; \
	} > /etc/apt/sources.list; \
	apt-get -o Acquire::Retries=5 update -qq; \
	apt-get -o Acquire::Retries=5 install -y -qq --no-install-recommends \
		build-essential bison flex perl python3 patch file bc cpio kmod \
		rsync xz-utils bzip2 \
		libgmp10 libmpfr6 libmpc3 libisl23 zlib1g libelf-dev libssl-dev \
		squashfs-tools u-boot-tools openssl shellcheck \
		openssh-client sshpass bubblewrap \
		qemu-user-static qemu-system-mips; \
	rm -rf /var/lib/apt/lists/*
