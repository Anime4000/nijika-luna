// SPDX-License-Identifier: GPL-2.0-only
/*
 * omcid [-s settings] [-t trace] [-d device]
 *     answers the OLT. -t writes each message to a file, with all its content: it can have
 *     passwords and addresses.
 * omcid -r [-s settings] [-p directory]
 *     for tests: messages as hex lines from the standard input, the CRC is made here. The
 *     answers go to the standard output, the log to the standard error. -p replaces /proc.
 * SIGUSR1 writes the MIB to /var/run/omcid.mib.
 */
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <syslog.h>
#include <unistd.h>
#include "omcid.h"

enum { TRACE_MAX = 512 * 1024 };	/* /var is RAM */

static int device = -1;
static bool replay;
static FILE *trace;
static volatile sig_atomic_t want_dump, want_end;

void note(const char *format, ...)
{
	va_list a;

	va_start(a, format);
	if (replay) {
		vfprintf(stderr, format, a);
		fputc('\n', stderr);
	} else {
		vsyslog(LOG_INFO, format, a);
	}
	va_end(a);
}

void onu_reboot(void)
{
	note("reboot by the OLT");
	if (!replay) {
		sleep(1);	/* the answer goes out */
		kill(1, SIGTERM);
	}
}

static void hex(FILE *f, const char *before, const u8 *p, size_t n)
{
	fputs(before, f);
	while (n--)
		fprintf(f, "%02x", *p++);
	fputc('\n', f);
}

static void traced(const char *way, const u8 *p, size_t n)
{
	if (!trace)
		return;
	hex(trace, way, p, n);
	fflush(trace);
	if (ftell(trace) > TRACE_MAX) {
		note("the trace is full");
		fclose(trace);
		trace = NULL;
	}
}

static void send_msg(const u8 *msg)
{
	if (replay) {
		hex(stdout, "", msg, OMCI_LEN);
		return;
	}
	traced("> ", msg, OMCI_LEN);
	if (write(device, msg, OMCI_LEN) != OMCI_LEN)
		note("an answer was not sent: %s", strerror(errno));
}

static void dump(const char *file)
{
	int fd, a;
	const struct me *m;
	const struct row *r;
	FILE *f;

	unlink(file);
	fd = open(file, O_WRONLY | O_CREAT | O_EXCL, 0600);
	f = fd < 0 ? NULL : fdopen(fd, "w");
	if (!f) {
		note("%s: %s", file, strerror(errno));
		return;
	}
	for (m = mib; m; m = m->next) {
		const struct class *c = m->class;

		fprintf(f, "%u/0x%04x %s:", c->id, m->id, c->name);
		for (a = 1; a <= c->attrs; a++) {
			int i;

			fputc(' ', f);
			if (c->flags[a] & A_TABLE) {
				fputs("table", f);
				continue;
			}
			for (i = 0; i < c->size[a]; i++)
				fprintf(f, "%02x", m->val[c->at[a] + i]);
		}
		fputc('\n', f);
		for (r = m->rows; r; r = r->next) {
			fprintf(f, "  %u ", r->attr);
			hex(f, "", r->data, c->size[r->attr]);
		}
	}
	fclose(f);
}

static int replay_all(void)
{
	char line[4096];

	while (fgets(line, sizeof(line), stdin)) {
		u8 msg[OMCI_LEN] = { 0 };
		size_t n = 0;
		unsigned int v;

		if (line[0] == '#' || line[0] == '\n')
			continue;
		while (n < OMCI_LEN && sscanf(line + 2 * n, "%2x", &v) == 1)
			msg[n++] = (u8)v;
		if (n < 40) {
			fprintf(stderr, "short line\n");
			return 1;
		}
		omci_finish(msg);
		omci_input(msg, OMCI_LEN, send_msg);
	}
	return 0;
}

static void on_signal(int number)
{
	if (number == SIGUSR1)
		want_dump = 1;
	else
		want_end = 1;
}

int main(int argc, char **argv)
{
	const char *settings = "/etc/config/nijika/settings", *path = "/dev/nijika_omci", *to = NULL;
	struct sigaction s = { .sa_handler = on_signal };
	int o;

	while ((o = getopt(argc, argv, "s:t:d:p:r")) != -1) {
		switch (o) {
		case 's': settings = optarg; break;
		case 't': to = optarg; break;
		case 'd': path = optarg; break;
		case 'p': proc_dir = optarg; break;
		case 'r': replay = true; break;
		default: return 2;
		}
	}
	if (!replay)
		openlog("omcid", 0, LOG_DAEMON);
	classes_init();
	if (!onu_setup(settings))
		note("ONT_PRESET is not known, using %s", ont->name);
	onu_build();
	if (replay)
		return replay_all();

	device = open(path, O_RDWR | O_CLOEXEC);
	if (device < 0) {
		note("%s: %s", path, strerror(errno));
		return 1;
	}
	if (to) {
		umask(077);
		trace = fopen(to, "w");
	}
	sigaction(SIGUSR1, &s, NULL);
	sigaction(SIGTERM, &s, NULL);
	sigaction(SIGINT, &s, NULL);
	note("ONT %s, %s with %u LAN", ont->model, ont->hgu ? "HGU" : "SFU", ont->lan);

	while (!want_end) {
		struct pollfd p = { .fd = device, .events = POLLIN };
		u8 msg[1600];
		ssize_t n;

		if (want_dump) {
			want_dump = 0;
			dump("/var/run/omcid.mib");
		}
		/* A second is the longest that a signal just before the poll waits */
		if (poll(&p, 1, 1000) <= 0)
			continue;
		n = read(device, msg, sizeof(msg));
		if (n < 0 && errno != EINTR && errno != EAGAIN) {
			note("read: %s", strerror(errno));
			return 1;
		}
		if (n <= 0)
			continue;
		traced("< ", msg, (size_t)n);
		omci_input(msg, (size_t)n, send_msg);
	}
	return 0;
}
