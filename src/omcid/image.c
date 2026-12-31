// SPDX-License-Identifier: GPL-2.0-only
// SPDX-FileCopyrightText: 2026 Anime4000, ryukura (https://github.com/ryukora)
/*
 * An image that the OLT sends to this ONT, kept in RAM so that the user can download it. It is
 * for the ONT that this unit reports, so it is never written to the flash. The idea and the rule for
 * the memory are those of Peter-PON (omcid_sys_swdl.c, GPL-2.0-only), the code is not.
 *
 * <dir>/part while it comes, <dir>/image when size and CRC are right, <dir>/info for the pages.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <time.h>
#include <unistd.h>
#include "omcid.h"

enum { RESERVE_KB = 5 << 10, FLOOR_KB = 3 << 10, LOOK_EACH = 256 << 10 };
static FILE *part;
static const char *reason;	/* why there is no copy, NULL: there is one */
static const char *kind;	/* from the first bytes */
static u32 size, since_look;

static const char *path(const char *name)
{
	static char p[2][160];
	static int i;

	i ^= 1;
	/* A test has all of it beside its /proc */
	snprintf(p[i], sizeof(p[i]), "%s/%s", strcmp(proc_dir, "/proc") ? proc_dir : "/var/olt", name);
	return p[i];
}

static long available_kb(void)
{
	char file[128], line[128];
	long kb = -1;
	FILE *f;

	snprintf(file, sizeof(file), "%s/meminfo", proc_dir);
	f = fopen(file, "r");
	while (f && kb < 0 && fgets(line, sizeof(line), f))
		if (sscanf(line, "MemAvailable: %ld kB", &kb) != 1)
			kb = -1;
	if (f)
		fclose(f);
	return kb;
}

static void info(const char *state, u32 crc)
{
	struct timespec t;
	FILE *f = fopen(path("info.new"), "w");

	if (!f)
		return;
	clock_gettime(CLOCK_MONOTONIC, &t);
	fprintf(f, "state %s\nstored %d\nreason %s\nkind %s\nsize %u\ncrc %08x\nat %ld\n", state, !reason, reason ? reason : "-",
		kind ? kind : "-", size, crc, (long)t.tv_sec);
	if (!fclose(f))
		rename(path("info.new"), path("info"));
}

static void no_copy(const char *why)
{
	if (part)
		fclose(part);
	part = NULL;
	unlink(path("part"));
	reason = why;
}

/* A program that starts again has lost the first half. A complete image stays */
void image_init(void)
{
	if (!unlink(path("part")))
		unlink(path("info"));
}

void image_begin(u32 bytes)
{
	struct statvfs v;
	long kb;

	no_copy(NULL);
	/* The one before goes first: there is no room for two */
	unlink(path("image"));
	size = bytes;
	kind = NULL;
	since_look = 0;
	kb = available_kb();
	if (kb < 0 || kb < (long)(bytes >> 10) + RESERVE_KB || statvfs(path("."), &v) ||
	    (unsigned long long)v.f_bavail * v.f_frsize < bytes)
		reason = "memory";
	else if (!(part = fopen(path("part"), "w")))
		reason = "write";
	else
		fchmod(fileno(part), 0600);
	note("image of the OLT: %u bytes, %s", bytes, reason ? "no memory for a copy" : "a copy is kept in RAM");
	info("receiving", 0);
}

/* Not each download is a firmware: a Nokia OLT of Unifi sent the voice settings of its ONTs, as XML */
static const char *kind_of(const u8 *p, size_t n)
{
	static const char xml[] = "<?xml", voip[] = "<VoIPProfile";

	size_t i;

	if (n < sizeof(xml) || memcmp(p, xml, sizeof(xml) - 1)) {
		for (i = 0; i < n && ((p[i] >= 32 && p[i] < 127) || p[i] == '\n' || p[i] == '\r' || p[i] == '\t'); i++)
			;
		return n && i == n ? "text" : "other";
	}
	return memmem(p, n, voip, sizeof(voip) - 1) ? "voip" : "xml";
}

void image_data(const u8 *p, size_t n)
{
	if (!kind)
		kind = kind_of(p, n);
	if (!part)
		return;
	since_look += (u32)n;
	if (fwrite(p, 1, n, part) != n) {
		no_copy("write");
	} else if (since_look >= LOOK_EACH) {
		long kb = available_kb();

		since_look = 0;
		if (kb >= 0 && kb < FLOOR_KB) {
			note("image of the OLT: the copy is dropped, memory is short");
			no_copy("memory");
		}
	}
}

void image_finish(bool right, u32 crc)
{
	if (part) {
		FILE *f = part;

		part = NULL;
		if (fclose(f) || (right && rename(path("part"), path("image"))))
			reason = "write";
		if (!right || reason)
			no_copy(reason ? reason : "invalid");
	}
	info(right ? "complete" : "invalid", crc);
}

/* The OLT started again before the end */
void image_stop(void)
{
	no_copy("incomplete");
	info("incomplete", 0);
}
