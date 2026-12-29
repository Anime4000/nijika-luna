// SPDX-License-Identifier: GPL-2.0-only
// SPDX-FileCopyrightText: 2026 Anime4000, ryukura (https://github.com/ryukora)
/*
 * NTP client, RFC 4330 (SNTP): "nijika ntp", started by /etc/init.d/ntp. The unit has no clock, it starts in 1970.
 *
 * It asks the servers of NTP_SERVER one after the other. With the PPPoE Half-Bridge on, the unit has no way to
 * the Internet of its own, so the router is asked at last.
 *
 * The first step is one of 56 years. The files of the Half-Bridge have the ends of the leases and of the IPv6 prefix as a time of
 * this clock, so they are moved first: a prefix that looks as ended would be taken from the router.
 */
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <syslog.h>
#include <time.h>
#include <unistd.h>
#include "nijika.h"

#define STATE "/var/run/nijika/ntp"
#define HB "/var/run/halfbridge/"
#define EPOCH 2208988800LL	/* from 1900 to 1970 */
#define EARLIEST 1767225600LL	/* 2026: a server that says less is wrong */
#define LATEST 4102444800LL	/* 2100 */
#define PORT 51123		/* our side, for the rule of the firewall */
enum { ROUND = 1800, RETRY = 15, RETRY_LAST = 300, START = 300 };	/* s. START: the time in which a way can still come up */

static volatile sig_atomic_t stop;
static void on_signal(int s) { (void)s; stop = 1; }

static uint32_t get32(const unsigned char *p) { return (uint32_t)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3]; }

/* Microseconds since 1970 of the 8 bytes of a time. The era that began in 2036 has the top bit 0 */
static long long stamp(const unsigned char *p)
{
	long long s = get32(p);

	if (!(p[0] & 0x80))
		s += 1LL << 32;
	return (s - EPOCH) * 1000000 + (long long)(((unsigned long long)get32(p + 4) * 1000000) >> 32);
}

/* An answer to our question. sent and got: this clock. NULL: good, and what to add to the clock */
const char *ntp_parse(const unsigned char *p, size_t n, const unsigned char *cookie, long long sent, long long got,
		      long long *add, int *stratum)
{
	long long in, out;

	if (n < 48 || (p[0] & 7) != 4)
		return "no answer of a server";
	if (memcmp(p + 24, cookie, 8))
		return "answer to another question";
	*stratum = p[1];
	if (p[0] >> 6 == 3 || !p[1] || p[1] > 15)
		return "server not synchronized";
	in = stamp(p + 32);
	out = stamp(p + 40);
	if (!get32(p + 40) || in / 1000000 < EARLIEST || out / 1000000 < EARLIEST || out / 1000000 > LATEST || out < in)
		return "invalid time";
	*add = ((in - sent) + (out - got)) / 2;
	return NULL;
}

static long long wall(void)
{
	struct timeval t;

	gettimeofday(&t, NULL);
	return (long long)t.tv_sec * 1000000 + t.tv_usec;
}

static const char *ask(const char *name, long long *add, int *stratum)
{
	struct addrinfo want = { .ai_family = AF_INET, .ai_socktype = SOCK_DGRAM }, *a = NULL;
	struct sockaddr_in here = { .sin_family = AF_INET, .sin_port = htons(PORT) }, from;
	unsigned char q[48] = { 0x23 }, r[128];	/* version 4, client */
	const char *error = "no reply";
	long long sent, end;
	int s, fd, on = 1;

	if (getaddrinfo(name, "123", &want, &a) || !a)
		return "name not found";
	/* Random, so only the server that got the question can answer */
	fd = open("/dev/urandom", O_RDONLY | O_CLOEXEC);
	if (fd < 0 || read(fd, q + 40, 8) != 8) {
		if (fd >= 0)
			close(fd);
		freeaddrinfo(a);
		return "random source failed";
	}
	close(fd);
	s = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
	if (s < 0 || setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on)) || bind(s, (struct sockaddr *)&here, sizeof(here)) ||
	    (sent = wall(), sendto(s, q, sizeof(q), 0, a->ai_addr, a->ai_addrlen)) != sizeof(q)) {
		error = errno == ENETUNREACH || errno == EHOSTUNREACH ? "no route" : strerror(errno);
		goto out;
	}
	for (end = uptime() + 3; !stop && uptime() < end;) {
		struct pollfd p = { .fd = s, .events = POLLIN };
		socklen_t len = sizeof(from);
		long long got;
		ssize_t n;

		if (poll(&p, 1, 1000) <= 0)
			continue;
		n = recvfrom(s, r, sizeof(r), 0, (struct sockaddr *)&from, &len);
		got = wall();
		if (n < 0 || from.sin_addr.s_addr != ((struct sockaddr_in *)(void *)a->ai_addr)->sin_addr.s_addr || from.sin_port != htons(123))
			continue;
		error = ntp_parse(r, (size_t)n, q + 40, sent, got, add, stratum);
		if (!error)
			break;
	}
out:
	if (s >= 0)
		close(s);
	freeaddrinfo(a);
	return error;
}

/* Adds seconds to each number of a file that is a time: "PREF=", "VALID=", "SINCE=" lines, also those of RA,
 * or the first word of a line, and up to four words with all. 0 is "no end".
 */
static void move(const char *file, long long add, bool all)
{
	char *t = read_file(file, 65536), *p, *next;
	struct out o = { 0 };

	for (p = t; p && *p; p = next) {
		char *v, *end;
		int left = all ? 4 : 1;

		next = strchr(p, '\n');
		if (next)
			*next++ = 0;
		if (!strncmp(p, "PREF=", 5) || !strncmp(p, "RAPREF=", 7) || !strncmp(p, "RAVALID=", 8) || !strncmp(p, "VALID=", 6) || !strncmp(p, "SINCE=", 6)) {
			v = strchr(p, '=') + 1;
			put(&o, "%.*s", (int)(v - p), p);
			p = v;
		}
		for (; left; left--) {
			long long n = strtoll(p, &end, 10);

			if (end == p || (*end && *end != ' ') || *p < '0' || *p > '9')
				break;
			put(&o, "%lld%s", n ? n + add : 0, *end ? " " : "");
			p = *end ? end + 1 : end;
		}
		put(&o, "%s\n", p);
	}
	if (t && !o.failed && o.p)
		write_file(file, o.p, 0600);
	free(o.p);
	free(t);
}

void ntp_move(long long seconds)
{
	static const char *const files[] = { HB "leases", HB "leases6", HB "keep6", HB "state", "/var/run/nijika/prefix" };
	static const char *const reread[] = { "killall", "-HUP", "nbdhcp6d", NULL };
	size_t i;

	for (i = 0; i < sizeof(files) / sizeof(files[0]); i++)
		move(files[i], seconds, false);
	move(HB "lifetimes6", seconds, true);
	if (!root_dir[0]) {
		run_program(reread);
		usleep(300000);
	}
}

static bool set_clock(long long add)
{
	struct timeval t;
	long long to;

	if (add > -500000 && add < 500000) {	/* slowly, no time comes twice */
		t.tv_sec = add / 1000000;
		t.tv_usec = add % 1000000;
		return !adjtime(&t, NULL);
	}
	if (add > 60000000 || add < -60000000)
		ntp_move(add / 1000000);
	to = wall() + add;
	t.tv_sec = to / 1000000;
	t.tv_usec = to % 1000000;
	return !settimeofday(&t, NULL);
}

#ifdef NIJIKA_TEST
const char *ntp_ask(const char *name, char *to, size_t room)
{
	long long add = 0;
	int stratum = 0;
	const char *error = ask(name, &add, &stratum);

	snprintf(to, room, "%s: %lld us, stratum %d", error ? error : "good", add, stratum);
	return to;
}
#endif

static bool one(const char *name, bool *said)
{
	const char *error;
	struct out o = { 0 };
	long long add = 0;
	int stratum = 0;

	error = ask(name, &add, &stratum);
	if (!error && !set_clock(add))
		error = strerror(errno);
	if (error) {
		if (!*said)
			syslog(LOG_WARNING, "%s: %s", name, error);
		return false;
	}
	if (add > 500000 || add < -500000)
		syslog(LOG_NOTICE, "time from %s, stratum %d", name, stratum);
	put(&o, "server %s\nstratum %d\noffset_ms %lld\nat %lld\n", name, stratum, add / 1000, uptime());
	write_file(STATE, o.p, 0644);
	free(o.p);
	*said = false;
	return true;
}

int ntp_main(void)
{
	static const char *const open_way[] = { "/usr/libexec/nijika/ntp-open", NULL };
	struct sigaction sa = { .sa_handler = on_signal };
	int wait = RETRY;
	bool said = false;

	sigaction(SIGTERM, &sa, NULL);
	sigaction(SIGINT, &sa, NULL);
	openlog("ntp", 0, LOG_DAEMON);
	while (!stop) {
		char v[256], hb[8], router[64], *name;
		bool good = false;

		setting_get("NTP_SERVER", v, sizeof(v));
		if (setting_get("HALF_BRIDGE", hb, sizeof(hb)) && !strcmp(hb, "on"))
			run_program(open_way);
		else
			hb[0] = 0;
		for (name = strtok(v, " "); name && !good && !stop; name = strtok(NULL, " "))
			good = one(name, &said);
		if (!good && hb[0] && !stop) {
			char *s = read_file(HB "state", 16384);

			if (line_value(s, "WANIP", '=', router, sizeof(router)) && router[0])
				good = one(router, &said);
			free(s);
		}
		said = !good;	/* one line for a fault, not one for each try */
		wait = good ? ROUND : uptime() < START ? RETRY : wait == ROUND || wait * 2 > RETRY_LAST ? RETRY_LAST : wait * 2;
		for (int i = 0; i < wait && !stop; i++)
			sleep(1);
	}
	return 0;
}

void time_json(struct out *o)
{
	char *s = read_file(STATE, 512), v[64], zone[16], text[32];
	time_t t = time(NULL);
	struct tm tm;

	setting_get("NTP", v, sizeof(v));
	setting_get("TIMEZONE", zone, sizeof(zone));
	put(o, "\"time\":{\"ntp\":%s,", strcmp(v, "off") ? "true" : "false");
	/* Before the first answer the clock counts from 1970 */
	put_key(o, "now", t > EARLIEST && localtime_r(&t, &tm) && strftime(text, sizeof(text), "%Y-%m-%d %H:%M:%S", &tm) ? text : NULL);
	put(o, ",");
	put_key(o, "zone", zone);
	put(o, ",");
	put_key(o, "server", line_value(s, "server", ' ', v, sizeof(v)) ? v : NULL);
	put(o, ",\"stratum\":%s", line_value(s, "stratum", ' ', v, sizeof(v)) ? v : "null");
	put(o, ",\"offset_ms\":%s", line_value(s, "offset_ms", ' ', v, sizeof(v)) ? v : "null");
	put(o, ",\"age\":%lld}", line_value(s, "at", ' ', v, sizeof(v)) && atoll(v) <= uptime() ? uptime() - atoll(v) : -1);
	free(s);
}
