// SPDX-License-Identifier: GPL-2.0-only
// SPDX-FileCopyrightText: 2026 Anime4000, ryukura (https://github.com/ryukora)
/*
 * dhcp6c <interface> <MAC address> <file>
 *
 * Asks the DHCPv6 server on a PPP interface for a prefix and keeps it (RFC 8415). The prefix, the
 * ends of its lifetimes in seconds since 1970 and the name servers are in the file, for the
 * adapter nijika-luna of pppoe-half-bridge:
 *
 *	PD=<prefix>/<length>
 *	PREF=<end of the preferred lifetime>
 *	VALID=<end of the valid lifetime>
 *	DNS=<address> <address>
 *
 * Without a prefix there is no file. The DUID is made from the MAC address, so the server knows
 * this unit after a restart. SIGTERM gives the prefix back. The program ends when the interface
 * goes, init starts it again.
 */
#include <arpa/inet.h>
#include <errno.h>
#include <net/if.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/random.h>
#include <sys/socket.h>
#include <syslog.h>
#include <time.h>
#include <unistd.h>

#include "dhcp6c.h"

#define IAID		1
#define NEVER		0xffffffffU
#define HINT_LEN	56
#ifdef DHCP6C_TEST	/* file number 3 is the server, and a second lasts 20 ms */
#define SECOND		20
#elif !defined(SECOND)	/* a test build against a real server can have a shorter one */
#define SECOND		1000
#endif

/* RFC 8415, 7.6, in seconds: first and longest wait, number of tries */
static const struct { uint32_t irt, mrt, mrc; } timing[] = {
	[SOLICIT] = { 1, 3600, 0 }, [REQUEST] = { 1, 30, 10 }, [RENEW] = { 10, 600, 0 },
	[REBIND] = { 10, 600, 0 }, [RELEASE] = { 1, 0, 2 },
};

static const char *ifname, *path;
static unsigned int ifindex;
static int fd;
static volatile sig_atomic_t stop;
static struct duid me;
static struct answer lease, best;	/* pd.len 0: none */
static int64_t bound;			/* when the lease was given, in ms */
static uint8_t state;			/* the message that is sent, 0: the lease runs */
static uint32_t xid, tries;
static int64_t started, sent, wait_ms;

static int64_t now_ms(void)
{
	struct timespec t;

	clock_gettime(CLOCK_MONOTONIC, &t);
	return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

static uint32_t rnd(void)
{
	uint32_t v = 0;

	if (getrandom(&v, sizeof(v), GRND_NONBLOCK) != sizeof(v))
		v = (uint32_t)now_ms() * 2654435761U ^ (uint32_t)getpid();
	return v;
}

/* v and up to 10 percent more or less, RFC 8415, 15 */
static int64_t about(int64_t v)
{
	return v + v * ((int64_t)(rnd() % 2001) - 1000) / 10000;
}

static void on_signal(int s)
{
	(void)s;
	stop = 1;
}

static void send_now(void)
{
	struct sockaddr_in6 to = { .sin6_family = AF_INET6, .sin6_port = htons(547),
				   .sin6_scope_id = ifindex };
	static const struct prefix hint = { .len = HINT_LEN };
	uint8_t m[MSG_MAX];
	int64_t e = (now_ms() - started) * 100 / SECOND;
	const struct prefix *pd = lease.pd.len ? &lease.pd : best.pd.len ? &best.pd : &hint;
	const struct duid *server = state == REQUEST ? &best.server :
				    state == RENEW || state == RELEASE ? &lease.server : NULL;
	size_t n = msg_build(m, state, xid, &me, server, IAID, state == SOLICIT ? &hint : pd,
			     (uint16_t)(tries ? e > 0xffff ? 0xffff : e : 0));

#ifdef DHCP6C_TEST
	(void)to;
	if (send(fd, m, n, 0) < 0)
		stop = 1;
#else
	inet_pton(AF_INET6, "ff02::1:2", &to.sin6_addr);
	if (sendto(fd, m, n, 0, (struct sockaddr *)&to, sizeof(to)) < 0 && !tries)
		syslog(LOG_WARNING, "send on %s: %s", ifname, strerror(errno));
#endif
	sent = now_ms();
	if (!tries)
		wait_ms = about((int64_t)timing[state].irt * SECOND);
	else
		wait_ms = wait_ms + about(wait_ms);
	if (timing[state].mrt && wait_ms > (int64_t)timing[state].mrt * SECOND)
		wait_ms = about((int64_t)timing[state].mrt * SECOND);
	tries++;
}

static void enter(uint8_t type)
{
	state = type;
	xid = rnd() & 0xffffff;
	tries = 0;
	started = now_ms();
	if (type == SOLICIT)
		memset(&best, 0, sizeof(best));
	if (type)
		send_now();
}

static void write_file(void)
{
	char tmp[256], text[INET6_ADDRSTRLEN];
	time_t t = time(NULL);
	unsigned int i;
	FILE *f;

	if (!lease.pd.len) {
		unlink(path);
		return;
	}
	snprintf(tmp, sizeof(tmp), "%s.new", path);
	f = fopen(tmp, "w");
	if (!f) {
		syslog(LOG_ERR, "%s: %s", tmp, strerror(errno));
		return;
	}
	inet_ntop(AF_INET6, &lease.pd.addr, text, sizeof(text));
	/* No end: ten years */
	fprintf(f, "PD=%s/%u\nPREF=%lld\nVALID=%lld\nDNS=", text, lease.pd.len,
		(long long)t + (lease.pd.preferred == NEVER ? 315360000 : lease.pd.preferred),
		(long long)t + (lease.pd.valid == NEVER ? 315360000 : lease.pd.valid));
	for (i = 0; i < lease.dns_count; i++)
		fprintf(f, "%s%s", i ? " " : "", inet_ntop(AF_INET6, &lease.dns[i], text, sizeof(text)));
	fputc('\n', f);
	if (fclose(f) || rename(tmp, path))
		syslog(LOG_ERR, "%s: %s", path, strerror(errno));
}

static void lose(const char *why)
{
	if (lease.pd.len)
		syslog(LOG_NOTICE, "the prefix is gone: %s", why);
	memset(&lease, 0, sizeof(lease));
	write_file();
}

static void take(const struct answer *a)
{
	int same = lease.pd.len == a->pd.len && !memcmp(&lease.pd.addr, &a->pd.addr, 16);
	char text[INET6_ADDRSTRLEN];
	struct answer old;

	old = lease;
	lease = *a;
	/* A renewal may leave them out. Without them the server for the router starts again. */
	if (same && !lease.dns_count) {
		memcpy(lease.dns, old.dns, sizeof(lease.dns));
		lease.dns_count = old.dns_count;
	}
	bound = now_ms();
	/* RFC 8415, 14.2: the client decides when the server does not */
	if (!lease.t1 || !lease.t2 || lease.t2 > lease.pd.valid) {
		lease.t1 = lease.pd.preferred == NEVER ? NEVER : lease.pd.preferred / 2;
		lease.t2 = lease.pd.preferred == NEVER ? NEVER :
			   (uint32_t)((uint64_t)lease.pd.preferred * 4 / 5);
		if (!lease.pd.preferred) {
			lease.t1 = lease.pd.valid / 2;
			lease.t2 = (uint32_t)((uint64_t)lease.pd.valid * 4 / 5);
		}
	}
	write_file();
	if (!same)
		syslog(LOG_NOTICE, "prefix %s/%u, valid for %u s, renewal after %u s",
		       inet_ntop(AF_INET6, &lease.pd.addr, text, sizeof(text)), lease.pd.len,
		       lease.pd.valid, lease.t1);
	state = 0;
}

static void receive(void)
{
	struct sockaddr_in6 from = { 0 };
	socklen_t l = sizeof(from);
	uint8_t m[1500];
	struct answer a;
	ssize_t n = recvfrom(fd, m, sizeof(m), MSG_DONTWAIT, (struct sockaddr *)&from, &l);

	if (n <= 0 || !state || msg_parse(m, (size_t)n, xid, &me, IAID, &a))
		return;
#ifndef DHCP6C_TEST
	if (!IN6_IS_ADDR_LINKLOCAL(&from.sin6_addr))
		return;
#endif
	if (state == SOLICIT) {
		if (a.type != ADVERTISE || a.status != ST_SUCCESS || !a.pd.len)
			return;
		if (!best.pd.len || a.preference > best.preference)
			best = a;
		/* The first second is for the choice of a server */
		if (a.preference == 255 || tries > 1)
			enter(REQUEST);
		return;
	}
	if (a.type != REPLY)
		return;
	if (state == RELEASE) {
		state = 0;
		return;
	}
	if (a.status == ST_SUCCESS && a.pd.len) {
		take(&a);
	} else if (a.status == ST_NO_BINDING && state != REQUEST) {
		best = lease;		/* the server forgot it: ask for the same one */
		best.server = a.server;
		enter(REQUEST);
	} else if (a.status == ST_NO_PREFIX || a.status == ST_NO_BINDING || a.status == ST_SUCCESS) {
		if (state == REQUEST) {
			lose("the server has none");
			enter(SOLICIT);
			wait_ms = 30 * SECOND;	/* no hurry: it just said no */
		} else if (a.status == ST_SUCCESS && a.ended) {
			lose("the server ended it");
			enter(SOLICIT);
		}
	}
}

/* What the clock brings. The time until the next thing, in ms */
static int64_t clock_work(void)
{
	int64_t t = now_ms(), age = t - bound, left, next = 3600 * (int64_t)SECOND;

	if (lease.pd.len && lease.pd.valid != NEVER) {
		left = (int64_t)lease.pd.valid * SECOND - age;
		if (left <= 0) {
			lose("its lifetime ended");
			enter(SOLICIT);
			t = now_ms();
		} else {
			next = left;
		}
	}
	if (lease.pd.len && lease.t2 != NEVER) {
		if (state != REBIND && state != REQUEST && age >= (int64_t)lease.t2 * SECOND)
			enter(REBIND);
		else if (!state && age >= (int64_t)lease.t1 * SECOND)
			enter(RENEW);
		left = (int64_t)(age < (int64_t)lease.t1 * SECOND ? lease.t1 : lease.t2) * SECOND - age;
		if (left > 0 && left < next)
			next = left;
	}
	if (state) {
		left = sent + wait_ms - t;
		if (left <= 0) {
			if (state == SOLICIT && best.pd.len)
				enter(REQUEST);
			else if (timing[state].mrc && tries >= timing[state].mrc)
				enter(lease.pd.len ? REBIND : SOLICIT);
			else
				send_now();
			left = sent + wait_ms - now_ms();
		}
		if (left < next)
			next = left;
	}
	return next < 1 ? 1 : next;
}

static int make_socket(void)
{
#ifdef DHCP6C_TEST
	return 3;
#else
	struct sockaddr_in6 a = { .sin6_family = AF_INET6, .sin6_port = htons(546) };
	int s = socket(AF_INET6, SOCK_DGRAM | SOCK_CLOEXEC, 0), on = 1;

	if (s < 0 || setsockopt(s, IPPROTO_IPV6, IPV6_V6ONLY, &on, sizeof(on)) ||
	    setsockopt(s, SOL_SOCKET, SO_BINDTODEVICE, ifname, (socklen_t)strlen(ifname) + 1) ||
	    setsockopt(s, IPPROTO_IPV6, IPV6_MULTICAST_IF, &ifindex, sizeof(ifindex)) ||
	    bind(s, (struct sockaddr *)&a, sizeof(a)))
		return -1;
	return s;
#endif
}

int main(int argc, char **argv)
{
	struct sigaction act = { .sa_handler = on_signal };
	uint8_t *m = me.b + 4;

	if (argc != 4 || sscanf(argv[2], "%2hhx:%2hhx:%2hhx:%2hhx:%2hhx:%2hhx", &m[0], &m[1], &m[2],
				&m[3], &m[4], &m[5]) != 6) {
		fprintf(stderr, "usage: dhcp6c <interface> <MAC address> <file>\n");
		return 2;
	}
	ifname = argv[1];
	path = argv[3];
	/* DUID-LL, RFC 8415, 11.4: type 3, Ethernet */
	me.len = 10;
	me.b[1] = 3;
	me.b[3] = 1;
	openlog("dhcp6c", 0, LOG_DAEMON);
	sigaction(SIGTERM, &act, NULL);
	sigaction(SIGINT, &act, NULL);
	ifindex = if_nametoindex(ifname);
	fd = make_socket();
	unlink(path);
	if (fd < 0) {
		syslog(LOG_ERR, "%s: %s", ifname, strerror(errno));
		return 1;
	}
	enter(SOLICIT);
	while (!stop) {
		struct pollfd p = { .fd = fd, .events = POLLIN };
		int64_t next = clock_work();

		/* The interface of the next session has another number */
#ifndef DHCP6C_TEST
		if (if_nametoindex(ifname) != ifindex) {
			lose("the session ended");
			return 0;
		}
#endif
		if (poll(&p, 1, (int)(next < 2 * SECOND ? next : 2 * SECOND)) > 0) {
			if (p.revents & (POLLERR | POLLNVAL | POLLHUP) && !(p.revents & POLLIN))
				usleep(100000);
			receive();
		}
	}
	if (lease.pd.len) {	/* two tries, one second each */
		int64_t end = now_ms() + 2 * SECOND;

		enter(RELEASE);
		while (state && now_ms() < end) {
			struct pollfd p = { .fd = fd, .events = POLLIN };

			if (poll(&p, 1, SECOND / 4) > 0)
				receive();
			else if (tries < 2 && now_ms() - sent >= SECOND)
				send_now();
		}
		lose("given back");
	}
	return 0;
}
