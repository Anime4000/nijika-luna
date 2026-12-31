// SPDX-License-Identifier: GPL-2.0-only
// SPDX-FileCopyrightText: 2026 Anime4000, ryukura (https://github.com/ryukora)
/*
 * omcid [-s settings] [-t trace] [-d device]
 *     answers the OLT. -t writes each message to a file, with all its content: it can have
 *     passwords and addresses.
 * omcid -r [-b] [-s settings] [-p directory]
 *     for tests: messages as hex lines from the standard input, the CRC is made here. The
 *     answers go to the standard output, the log to the standard error. -p replaces /proc.
 *     -b writes the bridge of the MIB at the end.
 * With OMCID_INJECT at the build, for tests on a unit and never in an image: SIGUSR2 takes the
 *     messages of the file -x as if the OLT had sent them. It does not see them.
 * omcid -r -m file
 *     for tests: writes the MIB of the messages to this file at the end.
 * SIGUSR1 writes the MIB to /var/run/omcid.mib and the bridge to /var/run/omcid.bridge, the MIB
 *     last. Each file is whole or not there.
 * SIGHUP reads the options of the OMCI again (onu_options), and the VLAN of the PPPoE client: from /var/run/nijika/scan_vlan while the
 *     scan runs, else from the settings.
 */
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <syslog.h>
#include <time.h>
#include <unistd.h>
#include "omcid.h"

enum { TRACE_MAX = 512 * 1024 };	/* /var is RAM */

static int device = -1;
static bool replay, print_bridge;
static struct nj_bridge bridge;
static FILE *trace;
static volatile sig_atomic_t want_dump, want_end, want_vlan;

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

static void send_msg(const u8 *msg, size_t len)
{
	if (replay) {
		hex(stdout, "", msg, len);
		return;
	}
	traced("> ", msg, len);
	if (write(device, msg, len) != (ssize_t)len)
		note("an answer was not sent: %s", strerror(errno));
}

static FILE *new_file(const char *file)
{
	int fd;
	FILE *f;

	unlink(file);
	fd = open(file, O_WRONLY | O_CREAT | O_EXCL, 0600);
	f = fd < 0 ? NULL : fdopen(fd, "w");
	if (!f)
		note("%s: %s", file, strerror(errno));
	return f;
}

static void finish_file(FILE *f, const char *file, const char *to)
{
	if (fclose(f) || rename(file, to))
		note("%s: %s", to, strerror(errno));
}

static void print_mib(FILE *f)
{
	const struct me *m;
	const struct row *r;
	int a;

	for (m = mib; m; m = m->next) {
		const struct class *c = m->class;

		fprintf(f, "%u/0x%04x %s", c->id, m->id, c->name);
		if (m->olt)
			fprintf(f, " (set %04x)", m->olt);
		fputc(':', f);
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
}

static void dump(void)
{
	FILE *f = new_file("/var/run/omcid.bridge.new");

	if (f) {
		plan_print(f, &bridge);
		finish_file(f, "/var/run/omcid.bridge.new", "/var/run/omcid.bridge");
	}
	/* The MIB is the last one: its reader waits for it */
	f = new_file("/var/run/omcid.stats.new");
	if (f) {
		omci_stats(f);
		finish_file(f, "/var/run/omcid.stats.new", "/var/run/omcid.stats");
	}
	f = new_file("/var/run/omcid.mib.new");
	if (f) {
		print_mib(f);
		finish_file(f, "/var/run/omcid.mib.new", "/var/run/omcid.mib");
	}
}

static int replay_all(void)
{
	char line[4096];

	while (fgets(line, sizeof(line), stdin)) {
		u8 msg[OMCI_MAX] = { 0 };
		size_t n = 0, len = OMCI_LEN;
		unsigned int v;

		if (line[0] == '#' || line[0] == '\n')
			continue;
		while (n < OMCI_MAX - 4 && sscanf(line + 2 * n, "%2x", &v) == 1)
			msg[n++] = (u8)v;
		if (n < 10 || (msg[3] != 0x0b && n < 40)) {
			fprintf(stderr, "short line\n");
			return 1;
		}
		if (msg[3] == 0x0b)	/* header with a length, content */
			len = omci_finish_ext(msg, n - 10);
		else
			omci_finish(msg);
		omci_input(msg, len, send_msg);
	}
	if (print_bridge) {
		plan_make(&bridge);
		plan_print(stdout, &bridge);
	}
	return 0;
}

static long now_ms(void)
{
	struct timespec t;

	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

/* After one second without a change in the MIB the kernel gets the bridge, and then each
 * second again: an Alloc-ID can come late, and after a loss of the PON the tables are empty.
 * Before the first reset by the OLT nothing goes to the kernel. After a restart of omcid the
 * MIB is empty, but the services in the switch still run. */
static void bridge_update(void)
{
	static u32 seen, made;
	static long changed_at, sent_at;
	static int last;
	long now = now_ms();
	int rc;

	if (mib_changes != seen) {
		seen = mib_changes;
		changed_at = now;
	}
	if (!seen || now - changed_at < 1000 || now - sent_at < 1000)
		return;
	sent_at = now;
	if (made != seen || last) {
		made = seen;
		plan_make(&bridge);
	}
	rc = ioctl(device, NJ_BRIDGE_SET, &bridge);
	if (rc < 0)
		rc = -errno;
	if (rc != last && rc != -EAGAIN)
		note("bridge: %s", rc < 0 ? strerror(-rc) : rc ? "waits for an Alloc-ID" : "complete");
	last = rc;
}

#ifdef OMCID_INJECT
static const char *inject_file;
static volatile sig_atomic_t want_inject;

static void inject_answer(const u8 *msg, size_t len)
{
	(void)len;
	note("inject: %u/0x%04x result %u", get16(msg + 4), get16(msg + 6), msg[8]);
}

static void inject(void)
{
	struct me *data = mib_find(2, 0);
	u8 sync = data ? *mib_val(data, 1) : 0;	/* the OLT compares it with its own count */
	FILE *f = fopen(inject_file, "r");
	char line[256];

	while (f && fgets(line, sizeof(line), f)) {
		u8 msg[OMCI_LEN] = { 0 };
		size_t n = 0;
		unsigned int v;

		while (n < 40 && sscanf(line + 2 * n, "%2x", &v) == 1)
			msg[n++] = (u8)v;
		if (n < 40)
			continue;
		omci_finish(msg);
		omci_input(msg, OMCI_LEN, inject_answer);
	}
	if (f)
		fclose(f);
	if (data)
		*mib_val(data, 1) = sync;
}
#endif

static void on_signal(int number)
{
	if (number == SIGUSR1)
		want_dump = 1;
	else if (number == SIGHUP)
		want_vlan = 1;
#ifdef OMCID_INJECT
	else if (number == SIGUSR2)
		want_inject = 1;
#endif
	else
		want_end = 1;
}

int main(int argc, char **argv)
{
	const char *settings = "/etc/config/nijika/settings", *path = "/dev/nijika_omci", *to = NULL, *mib_to = NULL, *stats_to = NULL;
	struct sigaction s = { .sa_handler = on_signal };
	int o;

	while ((o = getopt(argc, argv, "s:t:d:p:rbx:m:q:")) != -1) {
		switch (o) {
		case 's': settings = optarg; break;
		case 't': to = optarg; break;
		case 'd': path = optarg; break;
		case 'p': proc_dir = optarg; break;
		case 'r': replay = true; break;
		case 'b': print_bridge = true; break;
		case 'm': mib_to = optarg; break;
		case 'q': stats_to = optarg; break;
#ifdef OMCID_INJECT
		case 'x': inject_file = optarg; break;
#endif
		default: return 2;
		}
	}
	if (!replay)
		openlog("omcid", 0, LOG_DAEMON);
	classes_init();
	if (!onu_setup(settings))
		note("ONT_PRESET is not known, using %s", ont->name);
	onu_build();
	if (replay) {
		FILE *f;

		o = replay_all();
		f = mib_to ? fopen(mib_to, "w") : NULL;
		if (f) {
			print_mib(f);
			fclose(f);
		}
		f = stats_to ? fopen(stats_to, "w") : NULL;
		if (f) {
			omci_stats(f);
			fclose(f);
		}
		return o;
	}

	image_init();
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
	sigaction(SIGHUP, &s, NULL);
#ifdef OMCID_INJECT
	if (inject_file)
		sigaction(SIGUSR2, &s, NULL);
#endif
	sigaction(SIGTERM, &s, NULL);
	sigaction(SIGINT, &s, NULL);
	note("ONT %s, %s with %u LAN", ont->model, ont->hgu ? "HGU" : "SFU", ont->lan);

	while (!want_end) {
		struct pollfd p = { .fd = device, .events = POLLIN };
		u8 msg[1600];
		ssize_t n;

		if (want_dump) {
			want_dump = 0;
			dump();
		}
		if (want_vlan) {
			want_vlan = 0;
			onu_pppoe_vlan(settings);
			onu_options(settings);
			mib_changes++;	/* makes the bridge again */
		}
#ifdef OMCID_INJECT
		if (want_inject) {
			want_inject = 0;
			inject();
		}
#endif
		bridge_update();
		/* A quarter of a second is the longest that a signal just before the poll waits */
		if (poll(&p, 1, 250) <= 0)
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
