// SPDX-License-Identifier: GPL-2.0-only
// SPDX-FileCopyrightText: 2026 Anime4000, ryukura (https://github.com/ryukora)
/*
 * Two frames that pppd has no function for. docs/half-bridge.md
 *
 *   pppoe-ctl padt <interface> <MAC of the server> <session>
 *	Ends a session that a power cut left open at the server (RFC 2516, 5.5).
 *   pppoe-ctl echo <interface> <MAC of the server> <session> <MTU>
 *	An LCP Echo-Request (RFC 1661, 5.8) that fills the MTU, in a session of pppd. Three
 *	times, one second each. 0: the whole of it came back. 1: it did not.
 *
 * The session is the hexadecimal number of /proc/net/pppoe. With - as the interface the frame
 * is printed and not sent, for the tests.
 */
#include <arpa/inet.h>
#include <net/ethernet.h>
#include <net/if.h>
#include <netpacket/packet.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#define TYPE_DISCOVERY	0x8863
#define TYPE_SESSION	0x8864
#define CODE_PADT	0xa7
#define PPP_LCP		0xc021
#define LCP_ECHO_REQ	9
#define LCP_ECHO_REPLY	10
#define ECHO_ID		0xe7
#define HEAD		(14 + 6)	/* Ethernet and PPPoE */
#define MTU_MAX		1500

static unsigned char frame[HEAD + 2 + MTU_MAX], in[2048];

static void put16(unsigned char *p, unsigned int v)
{
	p[0] = (unsigned char)(v >> 8);
	p[1] = (unsigned char)v;
}

static unsigned int get16(const unsigned char *p)
{
	return (unsigned int)p[0] << 8 | p[1];
}

/* The frame without its source address, and its length */
static size_t build(const unsigned char *server, unsigned int session, unsigned int mtu)
{
	unsigned int payload = mtu ? mtu + 2 : 0;

	memcpy(frame, server, 6);
	put16(frame + 12, mtu ? TYPE_SESSION : TYPE_DISCOVERY);
	frame[14] = 0x11;	/* version 1, type 1 */
	frame[15] = mtu ? 0 : CODE_PADT;
	put16(frame + 16, session);
	put16(frame + 18, payload);
	if (mtu) {
		put16(frame + HEAD, PPP_LCP);
		frame[HEAD + 2] = LCP_ECHO_REQ;
		frame[HEAD + 3] = ECHO_ID;
		put16(frame + HEAD + 4, mtu);
		/* Magic number 0: this program did not negotiate one. The data stays 0. */
	}
	return HEAD + payload;
}

static int is_reply(const unsigned char *f, size_t len, unsigned int session, unsigned int mtu)
{
	return len >= HEAD + 2 + mtu && get16(f + 12) == TYPE_SESSION && f[15] == 0 &&
	       get16(f + 16) == session && get16(f + HEAD) == PPP_LCP &&
	       f[HEAD + 2] == LCP_ECHO_REPLY && f[HEAD + 3] == ECHO_ID &&
	       get16(f + HEAD + 4) == mtu;
}

static long now_ms(void)
{
	struct timespec t;

	clock_gettime(CLOCK_MONOTONIC, &t);
	return (long)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

static int wait_reply(int fd, const unsigned char *server, unsigned int session, unsigned int mtu)
{
	long end = now_ms() + 1000, left;

	while ((left = end - now_ms()) > 0) {
		struct pollfd p = { .fd = fd, .events = POLLIN };
		ssize_t n;

		if (poll(&p, 1, (int)left) <= 0)
			continue;
		n = recv(fd, in, sizeof(in), 0);
		if (n > 0 && is_reply(in, (size_t)n, session, mtu) && !memcmp(in + 6, server, 6))
			return 1;
	}
	return 0;
}

int main(int argc, char **argv)
{
	struct sockaddr_ll to = { .sll_family = AF_PACKET };
	struct ifreq ifr = { 0 };
	unsigned char server[6];
	unsigned int session, mtu = 0;
	char *end;
	size_t len, i;
	int fd, echo;

	echo = argc == 6 && !strcmp(argv[1], "echo");
	if (!echo && !(argc == 5 && !strcmp(argv[1], "padt")))
		goto usage;
	if (sscanf(argv[3], "%2hhx:%2hhx:%2hhx:%2hhx:%2hhx:%2hhx", &server[0], &server[1],
		   &server[2], &server[3], &server[4], &server[5]) != 6 || server[0] & 1)
		goto usage;
	session = (unsigned int)strtoul(argv[4], &end, 16);
	if (*end || !session || session > 0xffff)
		goto usage;
	if (echo) {
		mtu = (unsigned int)strtoul(argv[5], &end, 10);
		if (*end || mtu < 8 || mtu > MTU_MAX)
			goto usage;
	}
	len = build(server, session, mtu);
	if (!strcmp(argv[2], "-")) {
		for (i = 0; i < len; i++)
			printf("%02x", frame[i]);
		putchar('\n');
		return 0;
	}

	fd = socket(AF_PACKET, SOCK_RAW, htons(echo ? TYPE_SESSION : TYPE_DISCOVERY));
	strncpy(ifr.ifr_name, argv[2], IFNAMSIZ - 1);
	if (fd < 0 || ioctl(fd, SIOCGIFHWADDR, &ifr)) {
		perror(argv[2]);
		return 2;
	}
	memcpy(frame + 6, ifr.ifr_hwaddr.sa_data, 6);
	to.sll_ifindex = (int)if_nametoindex(argv[2]);
	to.sll_protocol = htons(echo ? TYPE_SESSION : TYPE_DISCOVERY);
	to.sll_halen = 6;
	memcpy(to.sll_addr, server, 6);
	if (bind(fd, (struct sockaddr *)&to, sizeof(to))) {
		perror("bind");
		return 2;
	}
	for (i = 0; i < (echo ? 3 : 1); i++) {
		if (sendto(fd, frame, len, 0, (struct sockaddr *)&to, sizeof(to)) < 0) {
			perror("send");
			return 2;
		}
		if (echo && wait_reply(fd, server, session, mtu))
			return 0;
	}
	return echo ? 1 : 0;
usage:
	fprintf(stderr, "usage: pppoe-ctl padt <interface> <MAC> <session>\n"
			"       pppoe-ctl echo <interface> <MAC> <session> <MTU>\n");
	return 2;
}
