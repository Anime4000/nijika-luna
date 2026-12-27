// SPDX-License-Identifier: GPL-2.0-only
// SPDX-FileCopyrightText: 2026 Anime4000, ryukura (https://github.com/ryukora)
/*
 * Looks for a PPPoE server on each VLAN that the OLT set up: a PADI goes out, and the answer PADO
 * has the name of the server (RFC 2516). No login.
 *
 * One VLAN after the other is opened to the CPU, for discovery only, beside the one of the session.
 * That one is searched on its own device. The session and the bridge stay as they are.
 */
#include <errno.h>
#include <fcntl.h>
#include <net/ethernet.h>
#include <net/if.h>
#include <netpacket/packet.h>
#include <arpa/inet.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>
#include "nijika.h"

#define RESULT "/var/run/nijika/scan"
#define BORROW "/var/run/nijika/scan_vlan"
#define LOCK "/var/run/nijika/scan.lock"
enum { DISCOVERY = 0x8863, PADI = 9, PADO = 7, T_SERVICE = 0x101, T_AC = 0x102, T_UNIQ = 0x103, UNIQ = 8 };

static volatile sig_atomic_t stop;
static void on_signal(int n) { (void)n; stop = 1; }

static unsigned int get16(const unsigned char *p) { return (unsigned int)p[0] << 8 | p[1]; }

static void name(char *to, size_t room, const unsigned char *p, size_t n)
{
	size_t i;

	for (i = 0; i < n && i + 1 < room; i++)
		to[i] = p[i] > 32 && p[i] < 127 ? (char)p[i] : '_';
	to[i] = 0;
}

bool pado_parse(const unsigned char *p, size_t n, const unsigned char *uniq, char *ac, char *service, size_t room)
{
	size_t len, at;
	bool ours = false;

	ac[0] = service[0] = 0;
	if (n < 20 || get16(p + 12) != DISCOVERY || p[14] != 0x11 || p[15] != PADO || get16(p + 16))
		return false;
	len = get16(p + 18);
	if (len > n - 20)
		return false;
	for (at = 20; at + 4 <= 20 + len; ) {
		unsigned int tag = get16(p + at), l = get16(p + at + 2);

		at += 4;
		if (!tag)
			break;
		if (l > 20 + len - at)
			return false;
		if (tag == T_AC && !ac[0])
			name(ac, room, p + at, l);
		if (tag == T_SERVICE && !service[0])
			name(service, room, p + at, l);
		if (tag == T_UNIQ && l == UNIQ && !memcmp(p + at, uniq, UNIQ))
			ours = true;
		at += l;
	}
	return ours;
}

/* The VLAN of the session of this unit: its device is there, and stays. 0: none */
static unsigned int session_vlan(void)
{
	char v[16], dev[40];

	if (!setting_get("HALF_BRIDGE", v, sizeof(v)) || strcmp(v, "on") || !setting_get("PPPOE_VLAN", v, sizeof(v)))
		return 0;
	snprintf(dev, sizeof(dev), "/sys/class/net/pon0.%u", (unsigned int)atoi(v));
	return access(in_root(dev), F_OK) ? 0 : (unsigned int)atoi(v);
}

bool scan_running(void)
{
	int fd = open(in_root(LOCK), O_RDWR | O_CLOEXEC);
	bool busy = fd >= 0 && flock(fd, LOCK_EX | LOCK_NB);

	if (fd >= 0)
		close(fd);
	return busy;
}

static void hup(void)
{
	static const char *const argv[] = { "killall", "-HUP", "omcid", NULL };

	run_program(argv);
}

static void nap(int ms)
{
	struct timespec t = { ms / 1000, ms % 1000 * 1000000L };

	nanosleep(&t, NULL);
}

/* The VLAN device, as the PPPoE service makes it. False: the way did not open. */
static bool open_vlan(unsigned int vid, char *dev, size_t room)
{
	char id[8], text[24];
	const char *const add[] = { "ip", "link", "add", "link", "pon0", "name", dev, "type", "vlan", "id", id, NULL };
	const char *const up[] = { "ip", "link", "set", dev, "up", NULL };
	const char *const base[] = { "ip", "link", "set", "pon0", "up", NULL };
	int i;

	snprintf(dev, room, "scan.%u", vid);
	snprintf(id, sizeof(id), "%u", vid);
	snprintf(text, sizeof(text), "VLAN=%u\n", vid);
	if (!write_file(BORROW, text, 0600))
		return false;
	hup();
	for (i = 0; i < 25 && !stop; i++) {
		char *p = read_file("/proc/nijika_pon0", 512), v[16];
		bool there = line_value(p, "scan", ' ', v, sizeof(v)) && (unsigned int)atoi(v) == vid;

		free(p);
		if (there)
			return !run_program(base) && !run_program(add) && !run_program(up);
		nap(200);
	}
	return false;
}

static void close_vlan(const char *dev)
{
	const char *const del[] = { "ip", "link", "del", dev, NULL };

	run_program(del);
}

/* One line for each server */
static int ask(const char *dev, unsigned int vid, struct out *o)
{
	unsigned char f[60] = { 0 }, in[1600], uniq[UNIQ], seen[8][6];
	struct ifreq r = { 0 };
	struct sockaddr_ll to = { .sll_family = AF_PACKET, .sll_protocol = htons(DISCOVERY) };
	int s = socket(AF_PACKET, SOCK_RAW | SOCK_CLOEXEC, htons(DISCOVERY)), found = 0, i, k;
	int rnd = open("/dev/urandom", O_RDONLY | O_CLOEXEC);

	if (rnd < 0 || read(rnd, uniq, UNIQ) != UNIQ)
		memset(uniq, 0x4e, UNIQ);
	if (rnd >= 0)
		close(rnd);
	snprintf(r.ifr_name, sizeof(r.ifr_name), "%s", dev);
	to.sll_ifindex = (int)if_nametoindex(dev);
	if (s < 0 || ioctl(s, SIOCGIFHWADDR, &r) || bind(s, (struct sockaddr *)&to, sizeof(to))) {
		if (s >= 0)
			close(s);
		return -1;
	}
	memset(f, 0xff, 6);
	memcpy(f + 6, r.ifr_hwaddr.sa_data, 6);
	/* PADI: any service, and our mark that comes back */
	memcpy(f + 12, "\x88\x63\x11\x09\0\0\0\x10\x01\x01\0\0\x01\x03\0\x08", 16);
	memcpy(f + 28, uniq, UNIQ);
	for (i = 0; i < 3 && !stop && found < 8; i++) {
		struct timespec a, b;
		long left = 1000;

		if (send(s, f, sizeof(f), 0) < 0)
			break;
		clock_gettime(CLOCK_MONOTONIC, &a);
		while (left > 0 && !stop) {
			struct pollfd p = { .fd = s, .events = POLLIN };
			char ac[80], service[80];
			ssize_t n;

			if (poll(&p, 1, (int)left) > 0 && (n = recv(s, in, sizeof(in), 0)) > 0 && found < 8 &&
			    pado_parse(in, (size_t)n, uniq, ac, service, sizeof(ac))) {
				for (k = 0; k < found && memcmp(seen[k], in + 6, 6); k++)
					;
				if (k == found) {
					memcpy(seen[found++], in + 6, 6);
					put(o, "%u server %s %s\n", vid, ac[0] ? ac : "-", service[0] ? service : "-");
				}
			}
			clock_gettime(CLOCK_MONOTONIC, &b);
			left = 1000 - ((b.tv_sec - a.tv_sec) * 1000 + (b.tv_nsec - a.tv_nsec) / 1000000);
		}
		if (found)
			break;	/* the others answered in the same second */
	}
	close(s);
	return found;
}

/* The VLANs to try, when they are the same twice: it sends them one after the other */
static int wait_vlans(uint16_t *v, int room)
{
	uint16_t before[64];
	int n = 0, was = -1;

	while (!stop) {
		n = mib_load() ? mib_scan_vlans(v, room) : 0;
		if (n && n == was && !memcmp(before, v, (size_t)n * sizeof(*v)))
			return n;
		was = n;
		memcpy(before, v, (size_t)n * sizeof(*v));
		nap(5000);
	}
	return 0;
}

int scan_run(bool once)
{
	struct sigaction sa = { .sa_handler = on_signal };
	struct out o = { 0 };
	uint16_t v[64];
	char dev[16];
	int n, i, found, lock;

	sigaction(SIGTERM, &sa, NULL);
	sigaction(SIGINT, &sa, NULL);
	lock = open(in_root(LOCK), O_RDWR | O_CREAT | O_CLOEXEC, 0600);
	if (lock < 0 || flock(lock, LOCK_EX | LOCK_NB)) {
		fprintf(stderr, "discovery already running\n");
		return 1;
	}
	n = once ? wait_vlans(v, 64) : mib_load() ? mib_scan_vlans(v, 64) : 0;
	if (!n) {
		fprintf(stderr, "no VLAN configured by OLT\n");
		return 1;
	}
	put(&o, "time %lld\n", uptime());
	for (i = 0; i < n && !stop; i++) {
		if (v[i] == session_vlan()) {	/* discovery goes beside the session, on its own device */
			snprintf(dev, sizeof(dev), "pon0.%u", v[i]);
			found = ask(dev, v[i], &o);
			if (found <= 0)
				put(&o, "%u %s\n", v[i], found ? "closed" : "none");
			continue;
		}
		if (!open_vlan(v[i], dev, sizeof(dev))) {
			put(&o, "%u closed\n", v[i]);
		} else {
			found = ask(dev, v[i], &o);
			if (found <= 0)
				put(&o, "%u %s\n", v[i], found ? "closed" : "none");
		}
		close_vlan(dev);
	}
	/* Closed again, also after a signal */
	unlink(in_root(BORROW));
	hup();
	if (!o.failed)
		write_file(RESULT, o.p, 0600);
	fputs(o.p ? o.p : "", stdout);
	free(o.p);
	return stop ? 1 : 0;
}

void scan_json(struct out *o)
{
	char *t = read_file(RESULT, 8192), *p, *next;
	bool first = true;
	long long at = 0;

	put(o, "{\"running\":%s,", scan_running() ? "true" : "false");
	put(o, "\"results\":[");
	for (p = t; p && *p; p = next) {
		char what[16] = "", ac[80] = "", service[80] = "";
		unsigned int vid;

		next = strchr(p, '\n');
		if (next)
			*next++ = 0;
		if (sscanf(p, "time %lld", &at) == 1)
			continue;
		if (sscanf(p, "%u %15s %79s %79s", &vid, what, ac, service) < 2)
			continue;
		put(o, "%s{\"vid\":%u,\"answer\":\"%s\",", first ? "" : ",", vid,
		    !strcmp(what, "server") ? "server" : !strcmp(what, "none") ? "none" : "closed");
		put_key(o, "name", ac[0] && strcmp(ac, "-") ? ac : NULL);
		put(o, ",");
		put_key(o, "service", service[0] && strcmp(service, "-") ? service : NULL);
		put(o, "}");
		first = false;
	}
	put(o, "],\"seconds_ago\":");
	if (t && uptime() >= at)
		put(o, "%lld}", uptime() - at);
	else
		put(o, "null}");
	free(t);
}
