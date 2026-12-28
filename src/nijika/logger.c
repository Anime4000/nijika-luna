// SPDX-License-Identifier: GPL-2.0-only
// SPDX-FileCopyrightText: 2026 Anime4000, ryukura (https://github.com/ryukora)
/*
 * PON Logger: "nijika logger" is a service that writes what happens on the line, one text line for each
 * event, to three files in RAM. The report is all of it and the state now, with the personal data
 * masked. It only reads: no register, no message to the OLT.
 *
 *     <number> <seconds>.<ms> <kind> <text>
 *
 * Kinds: pon, alarm, ploam, omci, optics, errors, bridge, lan, pppoe, logger. The model for the page is
 * the PON Logger of Peter-PON, whose files are not used.
 */
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/klog.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include "nijika.h"

/* The first file stays: it has the start. The other two change places when one is full. */
enum { PART = 96 * 1024 };
#define FIRST "/var/run/nijika/ponlog.first"
#define OLD "/var/run/nijika/ponlog.old"
#define NEW "/var/run/nijika/ponlog.new"

static volatile sig_atomic_t stop;
static void on_signal(int n) { (void)n; stop = 1; }
static unsigned long number;		/* of the last line */

static long long now_ms(void)
{
	struct timespec t;

	clock_gettime(CLOCK_BOOTTIME, &t);
	return t.tv_sec * 1000LL + t.tv_nsec / 1000000;
}

static off_t size_of(const char *path)
{
	struct stat s;

	return stat(in_root(path), &s) ? 0 : s.st_size;
}

static void event(long long ms, const char *kind, const char *format, ...) __attribute__((format(printf, 3, 4)));
static void event(long long ms, const char *kind, const char *format, ...)
{
	char text[400], line[480], from[512];
	const char *to = NEW;
	va_list a;
	size_t i;
	int fd, n;

	va_start(a, format);
	vsnprintf(text, sizeof(text), format, a);
	va_end(a);
	for (i = 0; text[i]; i++)	/* it can come from the OLT or a server */
		if ((unsigned char)text[i] < 32 || (unsigned char)text[i] > 126)
			text[i] = '_';
	n = snprintf(line, sizeof(line), "%lu %lld.%03lld %s %s\n", ++number, ms / 1000, ms % 1000, kind, text);
	if (access(in_root(NEW), F_OK) && size_of(FIRST) + n <= PART) {
		to = FIRST;
	} else if (size_of(NEW) + n > PART) {
		snprintf(from, sizeof(from), "%s", in_root(NEW));
		rename(from, in_root(OLD));
	}
	fd = open(in_root(to), O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0600);
	if (fd < 0)
		return;
	if (write(fd, line, (size_t)n) != n)
		number--;
	close(fd);
}

static unsigned long last_number(void)
{
	static const char *const files[] = { NEW, OLD, FIRST };
	unsigned long n = 0;
	size_t i;

	for (i = 0; i < 3 && !n; i++) {
		char *t = read_file(files[i], PART + 1024), *p = t ? strrchr(t, '\n') : NULL;

		if (p) {
			*p = 0;
			p = strrchr(t, '\n');
			n = strtoul(p ? p + 1 : t, NULL, 10);
		}
		free(t);
	}
	return n;
}

/* ---- PLOAM, names of ITU-T G.984.3, 9.2.3 and 9.2.4 */

static const char *ploam_name(bool sent, unsigned int type)
{
	static const char *const down[] = { NULL, "Upstream_Overhead", "Serial_Number_Mask", "Assign_ONU-ID", "Ranging_Time",
		"Deactivate_ONU-ID", "Disable_Serial_Number", "Configure_VP/VC", "Encrypted_Port-ID", "Request_Password",
		"Assign_Alloc-ID", "No_Message", "POPUP", "Request_Key", "Configure_Port-ID", "Physical_Equipment_Error",
		"Change_Power_Level", "PST", "BER_Interval", "Key_Switching_Time", "Extended_Burst_Length", "PON-ID" };
	static const char *const up[] = { NULL, "Serial_Number_ONU", "Password", "Dying_Gasp", "No_Message", "Encryption_Key",
		"Physical_Equipment_Error", "PST", "REI", "Acknowledge" };

	if (sent)
		return type && type < sizeof(up) / sizeof(up[0]) ? up[type] : "Unknown";
	return type && type < sizeof(down) / sizeof(down[0]) ? down[type] : "Unknown";
}

static void ploam(bool skip)
{
	static unsigned long seen;	/* messages of the kernel up to here are written */
	char *t = read_file("/proc/nijika_pon_ploam", 16384), *p, *next;

	for (p = t; p && *p; p = next) {
		unsigned int s, ms, id, type, count, n;
		char way[10], b[10][3];

		next = strchr(p, '\n');
		if (next)
			*next++ = 0;
		if (sscanf(p, "%u.%u %9s id %u type 0x%x %2s %2s %2s %2s %2s %2s %2s %2s %2s %2s count %u last %*u.%*u number %u", &s, &ms, way,
			   &id, &type, b[0], b[1], b[2], b[3], b[4], b[5], b[6], b[7], b[8], b[9], &count, &n) != 17)
			continue;
		if (n < seen)
			continue;
		seen = n + 1UL;
		if (skip)	/* written before this program ended */
			continue;
		/* REI: an OLT can ask for one each second, and it has no errors to report most of the time */
		if (!strcmp(way, "sent") && type == 8 && !strcmp(b[0], "00") && !strcmp(b[1], "00") && !strcmp(b[2], "00") &&
		    !strcmp(b[3], "00"))
			continue;
		event(s * 1000LL + ms, "ploam", "%s %s ONU-ID %u: %s %s %s %s %s %s %s %s %s %s", strcmp(way, "sent") ? "Rx" : "Tx",
		      ploam_name(!strcmp(way, "sent"), type), id, b[0], b[1], b[2], b[3], b[4], b[5], b[6], b[7], b[8], b[9]);
	}
	free(t);
}

/* ---- state, light and errors */

static long value(const char *text, const char *key, long none)
{
	char v[32];

	return line_value(text, key, ' ', v, sizeof(v)) && v[0] ? atol(v) : none;
}

static void alarms(void)
{
	static long los = -1, lof = -1, link = -1;
	char *p = read_file("/proc/nijika_pon", 4096), *h = read_file("/proc/nijika_host", 1024);
	long l = value(p, "los", -1), f = value(p, "lof", -1), k = value(h, "link", -1);

	if (l >= 0 && l != los)
		event(now_ms(), "alarm", l ? "LOS" : "LOS cleared");
	if (f >= 0 && f != lof && !(lof < 0 && !f))
		event(now_ms(), "alarm", f ? "LOF" : "LOF cleared");
	if (k >= 0 && k != link)
		event(now_ms(), "lan", "LAN port link %s", k ? "up" : "down");
	if (l >= 0)
		los = l, lof = f;
	if (k >= 0)
		link = k;
	free(p);
	free(h);
}

/* ---- the capture, with the times of the PON Logger of Peter-PON. Light after 5 minutes without it, or the
 * first light, starts an attempt. Its capture is complete 20 minutes after the light when the ONU
 * reached O5, and 5 minutes after it when it never did. A short loss of O5 is part of the attempt. The 5 minutes without
 * light before it are the baseline.
 *
 * The recording ends with the capture: an OLT repeats some messages all day, and after 20 minutes there is
 * nothing new. A loss of light or of O5 starts it again, until 20 minutes after O5 is back. Without O5 it ends
 * after an hour. While it is stopped, the messages of the kernel, the light and the state are still followed.
 */
enum { DARK = 300000, NO_O5 = 300000, READY = 1200000, LIMIT = 3600000 };
#define CAPTURE "/var/run/nijika/ponlog.state"
static struct capture { long long light, o5, dark, lost, since; int attempt, highest, in_o5, baseline; } cap = { .dark = -1 };

static const char *capture_phase(const struct capture *c, long long now)
{
	if (!c->attempt)
		return c->dark >= 0 && now - c->dark < DARK ? "baseline" : "wait_fibre";
	if (c->o5)
		return now - c->light >= READY ? "ready" : "o5_settling";
	return now - c->light >= NO_O5 ? "no_o5" : c->dark >= 0 ? "wait_fibre" : "ranging";
}

/* since: the last change of light or O5 */
static bool capture_recording(const struct capture *c, long long now)
{
	return !c->attempt || now - c->since < (c->in_o5 ? READY : LIMIT);
}

/* True: something changed */
static bool capture_step(struct capture *c, long long now, bool light, int state)
{
	struct capture was = *c;

	if (!light) {
		if (c->dark < 0)
			c->dark = c->since = now;
	} else if (c->dark >= 0 || !c->attempt) {
		long long dark = c->dark < 0 ? 0 : now - c->dark;

		if (!c->attempt || dark >= DARK) {
			*c = (struct capture){ .light = now, .attempt = c->attempt + 1, .baseline = dark >= DARK };
		}
		c->dark = -1;
		c->since = now;
	}
	/* The first O5 soon after light: the recording ends with the capture */
	if (c->attempt && c->in_o5 != (state == 5) && (c->o5 || now - c->light >= NO_O5))
		c->since = now;
	if (c->attempt && light) {
		if (state > c->highest && state <= 5)
			c->highest = state;
		if (state == 5 && !c->o5)
			c->o5 = now;
	}
	if (c->in_o5 && state != 5)
		c->lost++;
	c->in_o5 = c->attempt && state == 5;
	return memcmp(&was, c, sizeof(was));
}

static bool state_changed;	/* told by the kernel: it can be shorter than the time between two looks */

/* True: record */
static bool capture(void)
{
	static const char *before;
	static bool recording = true;
	char *p = read_file("/proc/nijika_pon", 4096), v[16], text[256];
	long los = value(p, "los", -1);
	const char *phase;
	bool changed;

	if (los < 0 || !line_value(p, "state", ' ', v, sizeof(v)) || v[0] != 'O') {
		free(p);
		return recording;	/* the PON is off */
	}
	free(p);
	changed = capture_step(&cap, now_ms(), !los, atoi(v + 1));
	if (state_changed && !capture_recording(&cap, now_ms())) {
		cap.since = now_ms();
		changed = true;
	}
	state_changed = false;
	if (changed || !before) {
		snprintf(text, sizeof(text), "attempt %d\nlight %lld\no5 %lld\ndark %lld\nlost %lld\nsince %lld\nhighest %d\nin_o5 %d\nbaseline %d\n", cap.attempt,
			 cap.light, cap.o5, cap.dark, cap.lost, cap.since, cap.highest, cap.in_o5, cap.baseline);
		write_file(CAPTURE, text, 0600);
	}
	phase = capture_phase(&cap, now_ms());
	if (!before || strcmp(phase, before)) {
		if (!strcmp(phase, "ready"))
			event(now_ms(), "logger", "attempt %d: capture complete, 20 min after light", cap.attempt);
		else if (!strcmp(phase, "no_o5"))
			event(now_ms(), "logger", "attempt %d: capture complete, O5 not reached in 5 min, highest O%d", cap.attempt, cap.highest);
		else if (!strcmp(phase, "ranging"))
			event(now_ms(), "logger", "attempt %d: light%s", cap.attempt, cap.baseline ? ", after a baseline of 5 min without light" : "");
	}
	if (recording != capture_recording(&cap, now_ms())) {
		recording = !recording;
		if (recording || before)
			event(now_ms(), "logger", recording ? "recording started" : "recording stopped. It starts again with a loss of light or O5");
	}
	before = phase;
	return recording;
}

static bool capture_load(struct capture *c)
{
	char *t = read_file(CAPTURE, 512), v[32];
	bool have = line_value(t, "attempt", ' ', v, sizeof(v));

#define GET(name, to) do { if (line_value(t, name, ' ', v, sizeof(v))) to = atoll(v); } while (0)
	memset(c, 0, sizeof(*c));
	c->dark = -1;
	if (have) {
		c->attempt = atoi(v);
		GET("light", c->light);
		GET("o5", c->o5);
		GET("dark", c->dark);
		GET("lost", c->lost);
		GET("since", c->since);
		line_value(t, "highest", ' ', v, sizeof(v)), c->highest = atoi(v);
		line_value(t, "in_o5", ' ', v, sizeof(v)), c->in_o5 = atoi(v);
		line_value(t, "baseline", ' ', v, sizeof(v)), c->baseline = atoi(v);
	}
#undef GET
	free(t);
	return have;
}

/* Times in ms. ready_in: null when nothing is awaited */
void capture_json(struct out *o)
{
	long long now = now_ms(), ready;
	struct capture c;

	if (!capture_load(&c)) {
		put(o, "{\"phase\":null}");
		return;
	}
	ready = !c.attempt ? -1 : c.light + (c.o5 ? READY : NO_O5) - now;
	put(o, "{\"phase\":\"%s\",\"now\":%lld,\"attempt\":%d,\"light\":%lld,\"o5\":", capture_phase(&c, now), now, c.attempt, c.light);
	put(o, c.o5 ? "%lld" : "null", c.o5);
	put(o, ",\"dark\":");
	put(o, c.dark >= 0 ? "%lld" : "null", c.dark);
	put(o, ",\"lost\":%lld,\"highest\":%d,\"baseline\":%s,\"recording\":%s,\"ready_in\":", c.lost, c.highest, c.baseline ? "true" : "false",
	    capture_recording(&c, now) ? "true" : "false");
	put(o, ready > 0 ? "%lld}" : "null}", ready);
}

#ifdef NIJIKA_TEST
void logger_fill(int n)
{
	number = last_number();
	while (n--)
		event(n, "logger", "line with some text to fill the files, %d", n);
}

/* "<seconds> <light> <state>" lines: the phase after each, and if it records */
int capture_test(void)
{
	struct capture c = { .dark = -1 };
	int s, light, state;

	while (scanf("%d %d %d", &s, &light, &state) == 3) {
		capture_step(&c, s * 1000LL, light, state);
		printf("%s %d %lld %s\n", capture_phase(&c, s * 1000LL), c.attempt, c.lost, capture_recording(&c, s * 1000LL) ? "on" : "off");
	}
	return 0;
}
#endif

/* With each step of 0.5 dB, else every 5 minutes */
static void optics(void)
{
	static double rx = 99, tx = 99;
	static long long at;
	char *l = read_file("/proc/nijika_optics", 1024), a[16], b[16];
	long r = value(l, "rx_nw", -1), t = value(l, "tx_nw", -1);
	bool light = dbm(r, a, sizeof(a)), laser = dbm(t, b, sizeof(b));
	double nr = light ? atof(a) : -99, nt = laser ? atof(b) : -99;

	if (r >= 0 && (fabs(nr - rx) >= 0.5 || fabs(nt - tx) >= 0.5 || now_ms() - at > 300000)) {
		event(now_ms(), "optics", "Rx %s%s, Tx %s%s, bias %.1f mA, %.1f C", light ? a : "no light", light ? " dBm" : "",
		      laser ? b : "off", laser ? " dBm" : "", (double)value(l, "bias_ua", 0) / 1000, (double)value(l, "temperature_mc", 0) / 1000);
		rx = nr;
		tx = nt;
		at = now_ms();
	}
	free(l);
}

static void errors(void)
{
	static const char *const names[][2] = {
		{ "ds_bip_bits", "BIP" }, { "ds_fec_corrected_words", "FEC corrected" }, { "ds_fec_lost_words", "FEC uncorrected" },
		{ "ds_superframe_lost", "superframe lost" }, { "ds_plend_failed", "PLend" }, { "ds_ploam_crc_errors", "PLOAM CRC" },
		{ "ds_bwmap_crc_errors", "BWmap CRC" }, { "ds_gem_lost", "GEM delineation lost" } };
	static long long before[sizeof(names) / sizeof(names[0])];
	static bool have;
	char *c = read_file("/proc/nijika_pon_counters", 4096), v[32], text[300] = "";
	size_t i, n = 0;

	for (i = 0; c && i < sizeof(names) / sizeof(names[0]); i++) {
		long long now = line_value(c, names[i][0], ' ', v, sizeof(v)) ? atoll(v) : 0;

		if (have && now > before[i])
			n += (size_t)snprintf(text + n, sizeof(text) - n, "%s%s +%lld", n ? ", " : "", names[i][1], now - before[i]);
		before[i] = now;
	}
	if (n)
		event(now_ms(), "errors", "%s", text);
	have = have || c;
	free(c);
}

/* ---- messages of the kernel and of the services */

static void kernel_line(const char *p)
{
	static const char *const kinds[][2] = { { "nijika-gpon: ", "pon" }, { "nijika-bridge: ", "bridge" }, { "nijika-host: ", "lan" },
		{ "nijika-l34: ", "pppoe" }, { "nijika-eeprom: ", "lan" } };
	unsigned long long us;
	const char *text = strchr(p, ';');
	size_t i;

	if (!text || sscanf(p, "%*u,%*u,%llu", &us) != 1)
		return;
	for (i = 0; i < sizeof(kinds) / sizeof(kinds[0]); i++) {
		size_t n = strlen(kinds[i][0]);
		unsigned int s, ms, skip = 0;

		if (strncmp(text + 1, kinds[i][0], n))
			continue;
		text += 1 + n;
		/* A change of the state has its own time, before that of the message */
		if (sscanf(text, "%u.%3u O%n", &s, &ms, (int *)&skip) == 2 && skip) {
			state_changed = true;
			event(s * 1000LL + ms, kinds[i][1], "%.*s", (int)strcspn(text + skip - 1, "\n"), text + skip - 1);
		} else {
			event((long long)(us / 1000), kinds[i][1], "%.*s", (int)strcspn(text, "\n"), text);
		}
		return;
	}
}

/* "Jan  1 00:00:04 host daemon.info omcid: text" */
static void service_line(const char *p)
{
	static const char *const kinds[][2] = { { "omcid", "omci" }, { "pppd", "pppoe" }, { "pppoe", "pppoe" }, { "dhcp6c", "pppoe" },
		{ "halfbridge", "pppoe" }, { "nbdhcpd", "pppoe" }, { "nbdhcp6d", "pppoe" }, { "offload", "pppoe" }, { "scan", "pppoe" } };
	char name[24];
	size_t i;
	int at = 0;

	if (sscanf(p, "%*s %*s %*s %*s %*s %23[^:[ ]%n", name, &at) != 1 || !at || !(p = strstr(p + at, ": ")))
		return;
	for (i = 0; i < sizeof(kinds) / sizeof(kinds[0]); i++)
		if (!strcmp(name, kinds[i][0]))
			event(now_ms(), kinds[i][1], "%s%s%s", strcmp(kinds[i][1], "omci") ? name : "", strcmp(kinds[i][1], "omci") ? ": " : "", p + 2);
}

static pid_t follow(int *fd)
{
	int p[2];
	pid_t pid;

	*fd = -1;
	if (pipe(p))
		return -1;
	pid = fork();
	if (!pid) {
		dup2(p[1], 1);
		close(p[0]);
		close(p[1]);
		execlp("logread", "logread", "-f", (char *)NULL);
		_exit(127);
	}
	close(p[1]);
	fcntl(p[0], F_SETFD, FD_CLOEXEC);
	if (pid < 0)
		close(p[0]);
	else
		*fd = p[0];
	return pid;
}

int logger_main(bool once)
{
	struct sigaction sa = { .sa_handler = on_signal };
	char line[2048], part[2048];
	size_t have = 0;
	int kmsg, services = -1;
	bool recording;
	unsigned int turn;
	long long next;
	pid_t pid = -1;

	sigaction(SIGTERM, &sa, NULL);
	sigaction(SIGINT, &sa, NULL);
	mkdir(in_root("/var/run/nijika"), 0755);
	number = last_number();
	capture_load(&cap);
	kmsg = open(in_root("/dev/kmsg"), O_RDONLY | O_NONBLOCK | O_CLOEXEC);
	if (number) {		/* this program ended and is here again: what is there was written before */
		event(now_ms(), "logger", "restarted");
		ploam(true);
		if (!root_dir[0] && kmsg >= 0)
			lseek(kmsg, 0, SEEK_END);
	} else {
		event(now_ms(), "logger", "started");
	}
	for (turn = 0, next = now_ms(); !stop; ) {
		struct pollfd p[2] = { { .fd = kmsg, .events = POLLIN }, { .fd = services, .events = POLLIN } };
		long long left = next - now_ms();
		ssize_t n;

		if (left > 0 && poll(p, 2, (int)left) > 0) {
			/* One message for each read of the kernel */
			while (p[0].revents && ((n = read(kmsg, line, sizeof(line) - 1)) > 0 || (n < 0 && errno == EPIPE)))
				if (n > 0) {
					line[n] = 0;
					kernel_line(line);
				}
			if (p[1].revents) {
				char *s, *e;

				n = read(services, part + have, sizeof(part) - 1 - have);
				if (n <= 0) {
					close(services);
					services = -1;
					n = 0;
				}
				have += (size_t)n;
				part[have] = 0;
				for (s = part; (e = strchr(s, '\n')); s = e + 1) {
					*e = 0;
					service_line(s);
				}
				have -= (size_t)(s - part);
				memmove(part, s, have);
				if (have == sizeof(part) - 1)
					have = 0;
			}
			continue;
		}
		next = now_ms() + 1000;
		alarms();
		recording = capture();
		if (recording) {
			ploam(false);	/* after a stop also what came shortly before: the reason of a loss */
			if (!(turn % 5))
				optics();
			if (!(turn % 10))
				errors();
		} else if (pid > 0) {
			kill(pid, SIGTERM);
			waitpid(pid, NULL, 0);
			pid = -1;
			if (services >= 0)
				close(services);
			services = -1;
			have = 0;
		}
		/* Each 10 s: syslogd was not there yet, or it started again */
		if (recording && services < 0 && !root_dir[0] && (pid < 0 || turn % 10 == 9)) {
			if (pid > 0)
				waitpid(pid, NULL, 0);
			pid = follow(&services);
		}
		turn++;
#ifdef NIJIKA_TEST
		if (once && root_dir[0]) {	/* the files of a test in the place of the devices */
			FILE *f = fopen(in_root("/var/log/kmsg"), "r");

			while (f && fgets(line, sizeof(line), f))
				kernel_line(line);
			if (f)
				fclose(f);
			f = fopen(in_root("/var/log/messages"), "r");
			while (f && fgets(line, sizeof(line), f)) {
				line[strcspn(line, "\n")] = 0;
				service_line(line);
			}
			if (f)
				fclose(f);
		}
#endif
		if (once)
			break;
	}
	if (pid > 0)
		kill(pid, SIGTERM);
	if (kmsg >= 0)
		close(kmsg);
	return 0;
}

/* The lines after this number, 0 for all */
void logger_lines(struct out *o, unsigned long after)
{
	static const char *const files[] = { FIRST, OLD, NEW };
	size_t i;

	for (i = 0; i < 3; i++) {
		char *t = read_file(files[i], PART + 1024), *p, *next;

		for (p = t; p && *p; p = next) {
			next = strchr(p, '\n');
			next = next ? next + 1 : p + strlen(p);
			if (strtoul(p, NULL, 10) <= after)
				continue;
			put_bytes(o, p, strlen(p));	/* the rest of the file: they are in order */
			break;
		}
		free(t);
	}
}

/* ---- report */

static bool in_word(char c) { return isalnum((unsigned char)c); }

/* An address of a private range tells nothing about the user */
static bool private_ip(unsigned int a, unsigned int b)
{
	return a == 10 || a == 127 || a == 0 || a >= 224 || (a == 192 && b == 168) || (a == 172 && b >= 16 && b < 32) || (a == 100 && b >= 64 && b < 128) ||
	       (a == 198 && b == 51);
}

/* The length of an IPv4 address at p, 0 for none */
static size_t ipv4(const char *p, unsigned int v[4])
{
	const char *from = p;
	int i;

	for (i = 0; i < 4; i++) {
		int n = 0;

		if (i && *p++ != '.')
			return 0;
		for (v[i] = 0; *p >= '0' && *p <= '9' && n < 4; n++)
			v[i] = v[i] * 10 + (unsigned int)(*p++ - '0');
		if (!n || v[i] > 255)
			return 0;
	}
	return in_word(*p) ? 0 : (size_t)(p - from);
}

/* MAC addresses without their last half, public IPv4 and all IPv6 addresses, and the given texts. The
 * CPU is slow: most bytes must need one look only.
 */
void report_mask(struct out *o, const char *t, char *const secret[], int n)
{
	static const char hex[] = "0123456789abcdefABCDEF:";
	const char *p = t, *from = t, *to;
	bool begins[256] = { false };	/* one of the texts can begin with this byte */
	size_t len, k, keep;
	int i, colons;

	for (i = 0; i < n; i++)
		if (strlen(secret[i]) >= 4) {
			begins[(unsigned char)tolower((unsigned char)secret[i][0])] = true;
			begins[(unsigned char)toupper((unsigned char)secret[i][0])] = true;
		}
	while (*p) {
		unsigned int v[4];

		if (begins[(unsigned char)*p]) {
			for (i = 0; i < n; i++)
				if (strlen(secret[i]) >= 4 && !strncasecmp(p, secret[i], strlen(secret[i])))
					break;
			if (i < n) {
				put_bytes(o, from, (size_t)(p - from));
				put_bytes(o, "<masked>", 8);
				from = p += strlen(secret[i]);
				continue;
			}
		}
		/* An address begins where a word begins */
		if ((!isxdigit((unsigned char)*p) && *p != ':') || (p != t && (in_word(p[-1]) || p[-1] == ':' || p[-1] == '.'))) {
			p++;
			continue;
		}
		len = strspn(p, hex);
		for (colons = 0, keep = 0, to = NULL, k = 0; k < len; k++)
			colons += p[k] == ':';
		if (len == 17 && colons == 5 && p[2] == ':' && p[5] == ':' && p[8] == ':' && p[11] == ':' && !in_word(p[len])) {
			keep = 9;
			to = "xx:xx:xx";
		} else if (colons >= 7 || (colons >= 2 && len > 7 && !in_word(p[len]) && strstr(p, "::") && strstr(p, "::") < p + len)) {
			to = "<ipv6>";
		} else if (!colons && *p <= '9' && (len = ipv4(p, v)) && !private_ip(v[0], v[1])) {
			to = "x.x.x.x";
		}
		if (to) {
			put_bytes(o, from, (size_t)(p - from) + keep);
			put_bytes(o, to, strlen(to));
			from = p += len;
		} else {
			p++;
		}
	}
	put_bytes(o, from, (size_t)(p - from));
}

static void section(struct out *o, const char *title) { put(o, "\n======== %s\n", title); }

static void file_section(struct out *o, const char *path)
{
	char *t = read_file(path, 32768);

	section(o, path);
	if (t)
		put_bytes(o, t, strlen(t));
	else
		put(o, "not available\n");
	free(t);
}

static void output_section(struct out *o, const char *title, const char *const argv[])
{
	char b[4096];
	int p[2];
	ssize_t n;
	pid_t pid;

	section(o, title);
	if (root_dir[0] || pipe(p))
		return;
	pid = fork();
	if (!pid) {
		dup2(p[1], 1);
		close(p[0]);
		close(p[1]);
		execvp(argv[0], (char *const *)(uintptr_t)argv);
		_exit(127);
	}
	close(p[1]);
	while (pid > 0 && (n = read(p[0], b, sizeof(b))) > 0)
		put_bytes(o, b, (size_t)n);
	close(p[0]);
	if (pid > 0)
		wait_for(pid);
}

void report(struct out *o)
{
	static const char *const logread[] = { "logread", NULL };
	static const char *const secrets[] = { "GPON_SN", "GPON_PLOAM_PASSWD", "LOID", "LOID_PASSWD", "PPPOE_USER", "PPPOE_PASSWORD" };
	char *secret[12], v[256], *p = read_file("/proc/nijika_pon", 4096), *k;
	const struct setting *s;
	struct out r = { 0 };
	int n = 0, size;
	size_t i;

	put(&r, "Nijika Luna PON report\n\n"
		"Masked: serial number, PLOAM password, LOID, PPPoE account, last half of MAC addresses, public IPv4 and all IPv6\n"
		"addresses. Never recorded: passwords and encryption keys. Times are seconds since the start of the device.\n"
		"Capture: complete with the phase ready (20 min after light with O5) or no_o5 (5 min after light without O5).\n"
		"The recording stops with a complete capture, 1 h after light without O5, and starts again with a loss of light or O5.\n"
		"Events: <number> <time> <kind> <text>. PLOAM: ITU-T G.984.3, OMCI: G.988, class/instance and result code.\n");
	section(&r, "Capture");
	capture_json(&r);
	put(&r, "\n");
	file_section(&r, "/etc/nijika-release");
	file_section(&r, "/proc/uptime");
	file_section(&r, "/proc/nijika_pon");
	file_section(&r, "/proc/nijika_optics");
	file_section(&r, "/proc/nijika_pon_counters");
	section(&r, "PON Logger");
	logger_lines(&r, 0);
	file_section(&r, "/proc/nijika_pon_ploam");
	file_section(&r, "/proc/nijika_omci");
	mib_load();
	file_section(&r, "/var/run/omcid.bridge");
	section(&r, "OMCI entities, [class, instance, [attributes], [[attribute, row]]]");
	mib_json(&r);
	section(&r, "VLANs");
	vlans_json(&r);
	put(&r, "\n");
	file_section(&r, "/proc/nijika_bridge");
	file_section(&r, "/proc/nijika_host");
	file_section(&r, "/proc/nijika_ports");
	file_section(&r, "/proc/nijika_l34_route");
	section(&r, "Settings");
	for (s = settings; s->key; s++) {
		bool set = setting_get(s->key, v, sizeof(v));

		/* By name, not by content: a short value is not masked below */
		for (i = 0; i < sizeof(secrets) / sizeof(secrets[0]) && strcmp(secrets[i], s->key); i++)
			;
		put(&r, "%s=%s%s\n", s->key, i < sizeof(secrets) / sizeof(secrets[0]) ? (set ? "(set)" : "") : v, set ? "" : " (default)");
	}
	section(&r, "Kernel log");
	size = root_dir[0] ? 0 : 65536;
	k = size ? malloc((size_t)size + 1) : NULL;
	size = k ? klogctl(3, k, size) : 0;
	if (size > 0)
		put_bytes(&r, k, (size_t)size);
	free(k);
	output_section(&r, "System log", logread);
	put_bytes(&r, "", 1);
	for (i = 0; i < sizeof(secrets) / sizeof(secrets[0]); i++)
		if (setting_get(secrets[i], v, sizeof(v)) && strlen(v) >= 4)
			secret[n++] = strdup(v);
	/* The serial number, also as in the PLOAM messages: 4 letters, 4 bytes */
	if (line_value(p, "serial", ' ', v, sizeof(v)) && strlen(v) == 12) {
		char spaced[40];

		secret[n++] = strdup(v);
		snprintf(spaced, sizeof(spaced), "%.2s %.2s %.2s %.2s", v + 4, v + 6, v + 8, v + 10);
		secret[n++] = strdup(spaced);
		secret[n++] = strdup(v + 4);
	}
	if (!r.failed && r.p)
		report_mask(o, r.p, secret, n);
	else
		o->failed = true;
	while (n--)
		free(secret[n]);
	free(r.p);
	free(p);
}
