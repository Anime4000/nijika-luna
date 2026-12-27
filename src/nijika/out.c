// SPDX-License-Identifier: GPL-2.0-only
// SPDX-FileCopyrightText: 2026 Anime4000, ryukura (https://github.com/ryukora)
/* Text that grows, JSON, and small files */
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include "nijika.h"

enum { OUT_MAX = 512 * 1024 };	/* the unit has 32 MB */
const char *root_dir = "";

static bool grow(struct out *o, size_t more)
{
	size_t room = o->room ? o->room : 1024;
	char *p;

	if (o->failed)
		return false;
	while (room < o->n + more + 1)
		room *= 2;
	if (room == o->room)
		return true;
	p = room > OUT_MAX ? NULL : realloc(o->p, room);
	if (!p) {
		o->failed = true;
		return false;
	}
	o->p = p;
	o->room = room;
	return true;
}

void put_bytes(struct out *o, const char *p, size_t n)
{
	if (!grow(o, n))
		return;
	memcpy(o->p + o->n, p, n);
	o->n += n;
	o->p[o->n] = 0;
}

void put(struct out *o, const char *format, ...)
{
	va_list a;
	int n;

	va_start(a, format);
	n = vsnprintf(NULL, 0, format, a);
	va_end(a);
	if (n < 0 || !grow(o, (size_t)n))
		return;
	va_start(a, format);
	vsnprintf(o->p + o->n, (size_t)n + 1, format, a);
	va_end(a);
	o->n += (size_t)n;
}

/* Text of the OLT, of a server or of a file can have any byte: all but printable ASCII goes
 * out as an escape.
 */
void put_json(struct out *o, const char *t)
{
	put_bytes(o, "\"", 1);
	for (; *t; t++) {
		unsigned char c = (unsigned char)*t;

		if (c < 32 || c > 126 || c == '"' || c == '\\' || c == '<' || c == '&')
			put(o, "\\u%04x", c);
		else
			put_bytes(o, t, 1);
	}
	put_bytes(o, "\"", 1);
}

void put_key(struct out *o, const char *key, const char *text)
{
	put(o, "\"%s\":", key);
	if (text)
		put_json(o, text);
	else
		put_bytes(o, "null", 4);
}

const char *in_root(const char *path)
{
	static char full[512];

	snprintf(full, sizeof(full), "%s%s", root_dir, path);
	return full;
}

char *read_file(const char *path, size_t most)
{
	int fd = open(in_root(path), O_RDONLY | O_CLOEXEC);
	size_t n = 0, room = 4096;
	char *p, *q;
	ssize_t got;

	if (fd < 0)
		return NULL;
	p = malloc(room + 2);
	while (p && n < most) {
		if (n == room) {
			q = realloc(p, room * 2 + 2);
			if (!q)
				break;
			p = q;
			room *= 2;
		}
		got = read(fd, p + n, (room < most ? room : most) - n);
		if (got < 0 && errno == EINTR)
			continue;
		if (got <= 0)
			break;
		n += (size_t)got;
	}
	close(fd);
	if (p)
		p[n] = p[n + 1] = 0;	/* two: a reader of lines may look behind the last one */
	return p;
}

bool write_file(const char *path, const char *text, unsigned int mode)
{
	char to[512], tmp[520];
	size_t n = strlen(text);
	bool ok;
	int fd;

	snprintf(to, sizeof(to), "%s", in_root(path));
	snprintf(tmp, sizeof(tmp), "%s.new", to);
	unlink(tmp);
	fd = open(tmp, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, mode);
	if (fd < 0)
		return false;
	ok = write(fd, text, n) == (ssize_t)n && !fsync(fd);
	ok = !close(fd) && ok && !rename(tmp, to);
	if (!ok)
		unlink(tmp);
	return ok;
}

bool line_value(const char *t, const char *key, char gap, char *to, size_t room)
{
	size_t k = strlen(key), n;

	to[0] = 0;
	for (; t && *t; t = strchr(t, '\n') ? strchr(t, '\n') + 1 : NULL) {
		if (strncmp(t, key, k) || t[k] != gap)
			continue;
		t += k + 1;
		n = strcspn(t, "\r\n");
		if (n >= room)
			n = room - 1;
		memcpy(to, t, n);
		to[n] = 0;
		return true;
	}
	return false;
}

long long uptime(void)
{
	char *t = read_file("/proc/uptime", 64);
	long long s = t ? atoll(t) : 0;

	free(t);
	return s;
}

int wait_for(pid_t pid)
{
	int status;

	while (waitpid(pid, &status, 0) < 0)
		if (errno != EINTR)
			return -1;
	return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

int run_program(const char *const argv[])
{
	pid_t pid = fork();

	if (!pid) {
		int fd = open("/dev/null", O_RDWR);

		dup2(fd, 0);
		dup2(fd, 1);
		dup2(fd, 2);
		execvp(argv[0], (char *const *)(uintptr_t)argv);
		_exit(127);
	}
	return pid < 0 ? -1 : wait_for(pid);
}
