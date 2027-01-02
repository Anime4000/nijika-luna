// SPDX-License-Identifier: GPL-2.0-only
// SPDX-FileCopyrightText: 2026 Anime4000, ryukura (https://github.com/ryukora)
/*
 * The two boot slots, the settings of U-Boot that choose one, and the write of an image.
 *
 * U-Boot has two copies of its settings, env and env2: CRC32 in big-endian, a byte that marks the
 * copy in use, then "key=value" texts. The one with the higher mark is used, env when both have the
 * same. Facts: docs/hw/flash.md. This writes to the copy that is not in use, reads it back, and only
 * then takes the mark of the other one away. So one good copy is there at each moment.
 *
 * Only three keys can be written: sw_tryactive, the slot of the next start only, sw_commit, the
 * slot of all later ones, which can only be the running one, and nijika_devopt, the agreement of
 * the user to the Developer Options, one time.
 *
 * The image is written by fwu.sh of this system. Nothing of an uploaded file is executed here.
 */
#include <errno.h>
#include <fcntl.h>
#include <mtd/mtd-user.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/ioctl.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include "nijika.h"

enum { ENV_SIZE = 8192, ENV_HEAD = 5, UIMAGE_HEAD = 64 };
#define LOCK "/var/run/nijika/flash.lock"
#define LOG "/var/run/nijika/flash.log"
#define SLOT_DIR "/var/run/nijika/slot"
#define WORK "/var/tmp/fw"

struct part { int number; unsigned long size; };

static uint32_t crc32(uint32_t crc, const unsigned char *p, size_t n)
{
	static uint32_t table[256];
	uint32_t i, k, c;

	if (!table[1])
		for (i = 0; i < 256; i++) {
			for (c = i, k = 0; k < 8; k++)
				c = c & 1 ? c >> 1 ^ 0xedb88320u : c >> 1;
			table[i] = c;
		}
	for (crc = ~crc; n--; p++)
		crc = table[(crc ^ *p) & 255] ^ crc >> 8;
	return ~crc;
}

static uint32_t be32(const unsigned char *p)
{
	return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

static bool part_find(const char *name, struct part *to)
{
	char *t = read_file("/proc/mtd", 4096), *line, want[40];
	bool found = false;

	snprintf(want, sizeof(want), " \"%s\"", name);
	for (line = t; line && *line && !found; line = strchr(line, '\n') ? strchr(line, '\n') + 1 : NULL) {
		char one[128];

		snprintf(one, sizeof(one), "%.*s", (int)strcspn(line, "\n"), line);
		found = sscanf(one, "mtd%d: %lx", &to->number, &to->size) == 2 && strstr(one, want);
	}
	free(t);
	return found;
}

static int part_open(const char *name, int how, struct part *p)
{
	char dev[32];

	if (!part_find(name, p))
		return -1;
	snprintf(dev, sizeof(dev), "/dev/mtd%d", p->number);
	return open(in_root(dev), how | O_CLOEXEC);
}

static bool read_at(int fd, off_t at, void *to, size_t n)
{
	size_t done = 0;

	while (done < n) {
		ssize_t got = pread(fd, (char *)to + done, n - done, at + (off_t)done);

		if (got < 0 && errno == EINTR)
			continue;
		if (got <= 0)
			return false;
		done += (size_t)got;
	}
	return true;
}

static bool write_at(int fd, off_t at, const void *from, size_t n)
{
	size_t done = 0;

	while (done < n) {
		ssize_t got = pwrite(fd, (const char *)from + done, n - done, at + (off_t)done);

		if (got < 0 && errno == EINTR)
			continue;
		if (got <= 0)
			return false;
		done += (size_t)got;
	}
	return true;
}

/* ---- the settings of U-Boot */

static unsigned char env[2][ENV_SIZE];
static bool env_good[2];
static int env_used = -1;		/* -1: no copy is right */

static const char *const env_name[] = { "env", "env2" };

static void env_load(void)
{
	int i;

	for (i = 0; i < 2; i++) {
		struct part p;
		int fd = part_open(env_name[i], O_RDONLY, &p);

		env_good[i] = fd >= 0 && p.size == ENV_SIZE && read_at(fd, 0, env[i], ENV_SIZE) &&
			      be32(env[i]) == crc32(0, env[i] + ENV_HEAD, ENV_SIZE - ENV_HEAD);
		if (fd >= 0)
			close(fd);
	}
	env_used = env_good[0] && env_good[1] ? env[1][4] > env[0][4] : env_good[0] ? 0 : env_good[1] ? 1 : -1;
}

static bool env_get(const char *key, char *to, size_t room)
{
	const unsigned char *b = env_used < 0 ? NULL : env[env_used], *end = b ? b + ENV_SIZE : NULL, *p;
	size_t k = strlen(key);

	to[0] = 0;
	for (p = b ? b + ENV_HEAD : NULL; p && p < end && *p; ) {
		const unsigned char *stop = memchr(p, 0, (size_t)(end - p));

		if (!stop)
			break;
		if ((size_t)(stop - p) > k && !memcmp(p, key, k) && p[k] == '=') {
			snprintf(to, room, "%s", (const char *)p + k + 1);
			return true;
		}
		p = stop + 1;
	}
	return false;
}

/* The tests end the program after a number of steps, as a power cut does */
static void step(void)
{
#ifdef NIJIKA_TEST
	static int left = -1;

	if (left < 0)
		left = getenv("NIJIKA_CUT") ? atoi(getenv("NIJIKA_CUT")) : 1000;
	if (!left--)
		_exit(99);
#endif
}

static bool erase(int fd, unsigned long size)
{
	unsigned char blank[256];
	struct mtd_info_user info;
	struct erase_info_user e;
	struct stat s;
	unsigned long at;

	if (fstat(fd, &s))
		return false;
	if (!S_ISCHR(s.st_mode)) {	/* a file of the tests */
		memset(blank, 0xff, sizeof(blank));
		for (at = 0; at < size; at += sizeof(blank)) {
			if (at == 4096)
				step();
			if (!write_at(fd, (off_t)at, blank, sizeof(blank)))
				return false;
		}
		return true;
	}
	if (ioctl(fd, MEMGETINFO, &info) || info.size != size || !info.erasesize)
		return false;
	for (at = 0; at < size; at += info.erasesize) {
		e.start = (uint32_t)at;
		e.length = info.erasesize;
		if (ioctl(fd, MEMERASE, &e))
			return false;
	}
	return true;
}

/* NULL: written and read back */
static const char *env_set(const char *key, const char *value)
{
	static unsigned char b[ENV_SIZE], back[ENV_SIZE];
	const unsigned char *p, *end;
	size_t at = ENV_HEAD, k = strlen(key), n;
	unsigned char none = 0;
	uint32_t crc;
	struct part part;
	int to, fd;
	bool ok;

	env_load();
	if (env_used < 0)
		return "U-Boot environment invalid";
	to = !env_used;
	memset(b, 0, sizeof(b));
	/* All other texts as they are, this one at the end */
	end = env[env_used] + ENV_SIZE;
	for (p = env[env_used] + ENV_HEAD; p < end && *p; p += n + 1) {
		const unsigned char *stop = memchr(p, 0, (size_t)(end - p));

		if (!stop)
			return "U-Boot environment invalid";
		n = (size_t)(stop - p);
		if (n > k && !memcmp(p, key, k) && p[k] == '=')
			continue;
		memcpy(b + at, p, n + 1);
		at += n + 1;
	}
	n = k + 1 + strlen(value) + 1;
	if (at + n + 1 > ENV_SIZE)
		return "U-Boot environment full";
	sprintf((char *)b + at, "%s=%s", key, value);
	crc = crc32(0, b + ENV_HEAD, ENV_SIZE - ENV_HEAD);
	b[0] = (unsigned char)(crc >> 24);
	b[1] = (unsigned char)(crc >> 16);
	b[2] = (unsigned char)(crc >> 8);
	b[3] = (unsigned char)crc;
	b[4] = 1;
	fd = part_open(env_name[to], O_RDWR, &part);
	if (fd < 0)
		return "U-Boot environment not writable";
	ok = part.size == ENV_SIZE;
	step();
	ok = ok && erase(fd, ENV_SIZE);
	step();
	ok = ok && write_at(fd, 0, b, ENV_SIZE / 2);
	step();
	ok = ok && write_at(fd, ENV_SIZE / 2, b + ENV_SIZE / 2, ENV_SIZE / 2) &&
	     read_at(fd, 0, back, ENV_SIZE) && !memcmp(b, back, ENV_SIZE);
	close(fd);
	if (!ok)
		return "U-Boot environment write failed, previous copy in use";
	step();
	/* A flash can turn a one into a zero without an erase */
	fd = part_open(env_name[env_used], O_RDWR, &part);
	if (env[env_used][4])
		ok = fd >= 0 && write_at(fd, 4, &none, 1);
	if (fd >= 0)
		close(fd);
	step();
	env_load();
	return ok && env_used == to ? NULL : "U-Boot environment write failed";
}

/* ---- slots */

static int running(void)
{
	char *c = read_file("/proc/cmdline", 2048), *p, *last = NULL;
	struct part r[2];
	int n;

	for (p = c; p && (p = strstr(p, "root=31:")); p += 8)
		last = p + 8;
	n = last ? atoi(last) : -1;
	free(c);
	if (n < 0 || !part_find("r0", &r[0]) || !part_find("r1", &r[1]))
		return -1;
	return n == r[0].number ? 0 : n == r[1].number ? 1 : -1;
}

/* 0 or 1, else -1 */
static int env_slot(const char *key)
{
	char v[16];

	return env_get(key, v, sizeof(v)) && (!strcmp(v, "0") || !strcmp(v, "1")) ? v[0] - '0' : -1;
}

struct slot { bool head; char name[33], version[64]; uint32_t crc, date; unsigned long kernel, rootfs, kernel_room, rootfs_room; };

/* The version that an image of this firmware has in its rootfs. Else none: the rootfs of the stock
 * firmware cannot be read by this kernel.
 */
static void slot_version(int n, bool runs, struct slot *s)
{
	static struct { uint32_t crc; char version[64]; } seen[2];
	char name[4] = { 'r', (char)('0' + n), 0 }, dev[32], *t;
	bool mounted = false;
	struct part p;

	if (runs) {
		t = read_file("/etc/nijika-release", 2048);
		line_value(t, "version", '=', s->version, sizeof(s->version));
		free(t);
		return;
	}
	if (seen[n].crc == s->crc) {
		memcpy(s->version, seen[n].version, sizeof(s->version));
		return;
	}
	if (!root_dir[0]) {
		if (!part_find(name, &p))
			return;
		snprintf(dev, sizeof(dev), "/dev/mtdblock%d", p.number);
		mkdir("/var/run/nijika", 0755);
		mkdir(SLOT_DIR, 0700);
		mounted = !mount(dev, SLOT_DIR, "squashfs", MS_RDONLY | MS_NOSUID | MS_NODEV | MS_NOEXEC, NULL);
	}
	t = mounted || root_dir[0] ? read_file(SLOT_DIR "/etc/nijika-release", 2048) : NULL;
	line_value(t, "version", '=', s->version, sizeof(s->version));
	free(t);
	if (mounted)
		umount(SLOT_DIR);
	seen[n].crc = s->crc;
	memcpy(seen[n].version, s->version, sizeof(s->version));
}

static bool slot_read(int n, struct slot *s)
{
	char k[4] = { 'k', (char)('0' + n), 0 }, r[4] = { 'r', (char)('0' + n), 0 };
	unsigned char h[UIMAGE_HEAD], q[48], *z = h + 4;
	struct part p;
	int fd = part_open(k, O_RDONLY, &p);

	memset(s, 0, sizeof(*s));
	if (fd < 0)
		return false;
	s->kernel_room = p.size;
	if (read_at(fd, 0, h, sizeof(h)) && be32(h) == 0x27051956) {
		uint32_t crc = be32(z);

		memset(z, 0, 4);
		s->head = crc32(0, h, sizeof(h)) == crc && be32(h + 12) + UIMAGE_HEAD <= p.size;
		s->crc = crc;
		s->date = be32(h + 8);
		s->kernel = s->head ? be32(h + 12) + UIMAGE_HEAD : 0;
		memcpy(s->name, h + 32, 32);
	}
	close(fd);
	fd = part_open(r, O_RDONLY, &p);
	if (fd < 0)
		return false;
	s->rootfs_room = p.size;
	if (read_at(fd, 0, q, sizeof(q)) && !memcmp(q, "hsqs", 4)) {
		s->rootfs = (unsigned long)q[40] | (unsigned long)q[41] << 8 | (unsigned long)q[42] << 16 | (unsigned long)q[43] << 24;
		if (s->rootfs > p.size)
			s->rootfs = 0;
	}
	close(fd);
	return true;
}

/* As U-Boot does it: the checksum of all of the kernel. And a rootfs that is not erased */
static bool slot_starts(int n)
{
	char k[4] = { 'k', (char)('0' + n), 0 }, r[4] = { 'r', (char)('0' + n), 0 };
	unsigned char b[4096];
	unsigned long at, left;
	uint32_t crc = 0, want;
	struct part p;
	struct slot s;
	bool ok;
	int fd;

	if (!slot_read(n, &s) || !s.head)
		return false;
	fd = part_open(k, O_RDONLY, &p);
	ok = fd >= 0 && read_at(fd, 0, b, UIMAGE_HEAD);
	want = be32(b + 24);
	for (at = UIMAGE_HEAD, left = s.kernel - UIMAGE_HEAD; ok && left; ) {
		size_t part = left < sizeof(b) ? left : sizeof(b);

		ok = read_at(fd, (off_t)at, b, part);
		crc = crc32(crc, b, part);
		at += part;
		left -= part;
	}
	if (fd >= 0)
		close(fd);
	if (!ok || crc != want)
		return false;
	fd = part_open(r, O_RDONLY, &p);
	ok = fd >= 0 && read_at(fd, 0, b, 4) && be32(b) != 0xffffffff;
	if (fd >= 0)
		close(fd);
	return ok;
}

/* ---- one job at a time */

/* A question about the state holds the lock for a moment. So work asks for it for 2 s */
static int take(bool work)
{
	int fd, i;

	mkdir(in_root("/var/run/nijika"), 0755);
	fd = open(in_root(LOCK), O_RDWR | O_CREAT | O_CLOEXEC, 0600);
	for (i = work ? 40 : 1; fd >= 0 && flock(fd, LOCK_EX | LOCK_NB); usleep(50000))
		if (!--i) {
			close(fd);
			return -1;
		}
	return fd;
}

bool flash_busy(void)
{
	int fd = take(false);

	if (fd < 0)
		return true;
	close(fd);
	return false;
}

/* Why an image cannot be written now. NULL: it can */
const char *flash_refused(void)
{
	int run = running();

	env_load();
	if (run < 0)
		return "running slot unknown";
	if (env_used < 0)
		return "U-Boot environment invalid";
	if (env_slot("sw_commit") != run)
		return "running slot is not committed";
	if (flash_busy())
		return "flash operation in progress";
	return NULL;
}

/* The other slot at the next start. When that one is committed, a start without a trial does it */
const char *flash_switch(void)
{
	int run = running(), other = !run, fd;
	const char *error = NULL;

	if (run < 0)
		return "running slot unknown";
	fd = take(true);
	if (fd < 0)
		return "flash operation in progress";
	env_load();
	if (!slot_starts(other))
		error = "no valid image in the other slot";
	else if (env_slot("sw_commit") == other)
		error = env_slot("sw_tryactive") < 0 ? NULL : env_set("sw_tryactive", "2");
	else
		error = env_set("sw_tryactive", other ? "1" : "0");
	close(fd);
	return error;
}

const char *flash_commit(void)
{
	int run = running(), fd;
	const char *error = NULL;

	if (run < 0)
		return "running slot unknown";
	fd = take(true);
	if (fd < 0)
		return "flash operation in progress";
	env_load();
	if (!slot_starts(run))
		error = "no valid image in the running slot";
	else if (env_used < 0 || env_slot("sw_commit") != run)
		error = env_set("sw_commit", run ? "1" : "0");
	close(fd);
	return error;
}

/* "2027-01-02,nijika-r161-270102-0123abc": when, and with which version. Outside of the settings, so
 * it is still there when those are gone */
#define AGREED "nijika_devopt"

bool agreement_read(char *to, size_t room)
{
	env_load();
	return env_get(AGREED, to, room) && to[0];
}

const char *agreement_record(void)
{
	char *t = read_file("/etc/nijika-release", 2048), v[64], text[96], day[16] = "unknown";
	const char *error = NULL;
	time_t now = time(NULL);
	struct tm tm;
	int fd = take(true);

	if (!line_value(t, "version", '=', v, sizeof(v)) || v[strspn(v, "abcdefghijklmnopqrstuvwxyz0123456789-.")])
		snprintf(v, sizeof(v), "unknown");
	free(t);
	if (fd < 0)
		return "flash operation in progress";
	/* Before the first answer of an NTP server the clock is in 1970 */
	if (now > 1767225600 && gmtime_r(&now, &tm))
		strftime(day, sizeof(day), "%Y-%m-%d", &tm);
	env_load();
	if (env_used < 0 || !env_get(AGREED, text, sizeof(text))) {
		snprintf(text, sizeof(text), "%s,%s", day, v);
		error = env_set(AGREED, text);
	}
	close(fd);
	return error;
}

/* Checks the file, or writes it to the slot that does not run. The output goes to the log and ends
 * with the line "status <number>".
 */
int flash_job(const char *file, bool write)
{
	static char slot[2];
	const char *const unpack[] = { "tar", "-xf", file, "md5.txt", NULL };
	int run = running(), lock = take(true), log, status;
	char dir[512];
	pid_t pid;

	if (lock < 0 || run < 0)
		return 1;
	slot[0] = run ? '0' : '1';
	snprintf(dir, sizeof(dir), "%s", in_root(WORK));
	log = open(in_root(LOG), O_WRONLY | O_CREAT | O_TRUNC | O_APPEND | O_CLOEXEC, 0600);
	mkdir(dir, 0700);
	if (log < 0 || chdir(dir))
		return 1;
	unlink("md5.txt");
	status = run_program(unpack);
	if (status) {
		dprintf(log, "fwu: not a firmware image. Nothing was written.\n");
	} else {
		pid = fork();
		if (!pid) {
			char script[512];

			snprintf(script, sizeof(script), "%s", in_root("/usr/libexec/nijika/fwu.sh"));
			if (!root_dir[0]) {
				setenv("PATH", "/sbin:/bin:/usr/sbin:/usr/bin", 1);
			} else {	/* the files of a test, and its own nv and flash_eraseall */
				char path[600];

				setenv("MTD", in_root("/proc/mtd"), 1);
				setenv("CMDLINE", in_root("/proc/cmdline"), 1);
				setenv("DEV", in_root("/dev"), 1);
				snprintf(path, sizeof(path), "%s:/usr/bin:/bin", in_root("/bin"));
				setenv("PATH", path, 1);
			}
			dup2(log, 1);
			dup2(log, 2);
			execlp("sh", "sh", script, slot, file, write ? "write" : "check", (char *)NULL);
			_exit(127);
		}
		status = pid < 0 ? 1 : wait_for(pid);
	}
	unlink("md5.txt");
	if (write || status)
		unlink(file);
	dprintf(log, "%s %d\n", write ? "written" : "checked", status);
	close(log);
	close(lock);
	return status;
}

/* ---- output */

/* The job takes the lock, makes the log, writes its last line and only then gives the lock back. So
 * the log is read after a look at the lock, and again when it had no end and nobody was at work.
 */
static void job_json(struct out *o)
{
	bool busy = flash_busy(), first = true, end = false;
	char *t = read_file(LOG, 16384), *p, *next;
	const char *state = "none";
	int status = 0;

	if (t && !busy && !strstr(t, "\nchecked ") && !strstr(t, "\nwritten ")) {
		busy = flash_busy();
		free(t);
		t = read_file(LOG, 16384);
	}
	put(o, "{\"lines\":[");
	for (p = t; p && *p; p = next) {
		next = strchr(p, '\n');
		if (next)
			*next++ = 0;
		if (sscanf(p, "written %d", &status) == 1) {
			state = status ? "failed" : "written";
			end = true;
		} else if (sscanf(p, "checked %d", &status) == 1) {
			state = status ? "refused" : "checked";
			end = true;
		} else if (!strncmp(p, "fwu: ", 5)) {	/* not the progress of the erase */
			put(o, first ? "" : ",");
			put_json(o, p + 5);
			first = false;
		}
	}
	/* No last line and nobody at work: the program was ended */
	put(o, "],\"state\":\"%s\"}", !end && busy ? "running" : t && !end ? "failed" : state);
	free(t);
}

/* null: the OLT sent none since the start */
void olt_image_json(struct out *o)
{
	char *t = read_file(OLT_INFO, 512), v[32];
	struct timespec now;
	struct stat s;

	if (!t) {
		put(o, "null");
		return;
	}
	clock_gettime(CLOCK_MONOTONIC, &now);
	put(o, "{");
	put_key(o, "state", line_value(t, "state", ' ', v, sizeof(v)) ? v : NULL);
	/* What the file says counts, also after a delete */
	put(o, ",\"stored\":%s,", !stat(in_root(OLT_IMAGE), &s) ? "true" : "false");
	put_key(o, "reason", line_value(t, "reason", ' ', v, sizeof(v)) && strcmp(v, "-") ? v : NULL);
	put(o, ",");
	put_key(o, "kind", line_value(t, "kind", ' ', v, sizeof(v)) && strcmp(v, "-") ? v : NULL);
	put(o, ",\"size\":%lu,", line_value(t, "size", ' ', v, sizeof(v)) ? strtoul(v, NULL, 10) : 0);
	put_key(o, "crc", line_value(t, "crc", ' ', v, sizeof(v)) ? v : NULL);
	put(o, ",\"age\":%ld}", line_value(t, "at", ' ', v, sizeof(v)) ? (long)now.tv_sec - atol(v) : 0);
	free(t);
}

void flash_json(struct out *o)
{
	static const char *const names[] = { "boot", "env", "env2", "config", "k0", "r0", "k1", "r1" };
	bool busy = flash_busy(), first = true;
	const char *no = flash_refused();
	unsigned long at = 0;
	int run = running(), next, commit;
	struct part p;
	struct slot s;
	size_t i;

	commit = env_slot("sw_commit");
	next = env_slot("sw_tryactive");
	put(o, "{\"running\":%d,\"committed\":%d,\"next\":%d,", run, commit, next);
	put_key(o, "refused", no);
	/* /etc/init.d/commit */
	put(o, ",\"auto_commit\":%s,\"slots\":[", image_oem() ? "true" : "false");
	for (i = 0; i < 2; i++) {
		if (!slot_read((int)i, &s))
			continue;
		if (s.head && (!busy || (int)i == run))
			slot_version((int)i, (int)i == run, &s);
		put(o, "%s{\"slot\":%d,\"valid\":%s,", first ? "" : ",", (int)i, s.head ? "true" : "false");
		put_key(o, "version", s.version[0] ? s.version : NULL);
		put(o, ",");
		put_key(o, "kernel", s.head ? s.name : NULL);
		put(o, ",\"date\":%lu,\"kernel_size\":%lu,\"rootfs_size\":%lu,\"kernel_room\":%lu,\"rootfs_room\":%lu}",
		    (unsigned long)s.date, s.kernel, s.rootfs, s.kernel_room, s.rootfs_room);
		first = false;
	}
	put(o, "],\"partitions\":[");
	first = true;
	for (i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
		if (!part_find(names[i], &p))
			continue;
		put(o, "%s{\"name\":\"%s\",\"offset\":%lu,\"size\":%lu}", first ? "" : ",", names[i], at, p.size);
		at += p.size;		/* they follow each other */
		first = false;
	}
	put(o, "],\"job\":");
	job_json(o);
	put(o, "}");
}

int flash_print(void)
{
	int run = running(), i;
	struct slot s;

	env_load();
	for (i = 0; i < 2; i++) {
		if (!slot_read(i, &s)) {
			fprintf(stderr, "partition table of an M110 not found\n");
			return 1;
		}
		if (s.head)
			slot_version(i, i == run, &s);
		printf("Slot %d  %-34s%s%s%s\n", i, !s.head ? "no valid image" : s.version[0] ? s.version : s.name,
		       i == run ? " running" : "", i == env_slot("sw_commit") ? " committed" : "",
		       i == env_slot("sw_tryactive") ? " next" : "");
	}
	return 0;
}

/* The command nv of the stock firmware, as far as fwu.sh and a person need it */
int nv_main(int argc, char **argv)
{
	char v[256];
	const char *error;

	if (argc == 3 && !strcmp(argv[1], "getenv")) {
		env_load();
		if (env_used < 0) {
			fprintf(stderr, "U-Boot environment invalid\n");
			return 1;
		}
		if (env_get(argv[2], v, sizeof(v)))
			printf("%s=%s\n", argv[2], v);
		return 0;
	}
	if (argc == 4 && !strcmp(argv[1], "setenv") && !strcmp(argv[2], "sw_tryactive") && strlen(argv[3]) == 1 &&
	    strchr("012", argv[3][0])) {
		int fd = take(true);

		error = fd < 0 ? "flash operation in progress" : env_set("sw_tryactive", argv[3]);
		if (fd >= 0)
			close(fd);
		if (error)
			fprintf(stderr, "%s\n", error);
		return !!error;
	}
	puts("Usage: nv getenv <KEY>\n       nv setenv sw_tryactive <0|1|2>   2: none\n"
	     "Commit of the running slot: nijika flash commit");
	return 2;
}
