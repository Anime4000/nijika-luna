// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: 2026 Anime4000, ryukura (https://github.com/ryukora)
/*
 * LLDP and MNDP: a router, a switch or WinBox lists this unit with its addresses, whatever subnet they are
 * in. For the user who does not know the address any more. nijika announce, on the host port only.
 *
 * LLDP: IEEE 802.1AB, to 01:80:c2:00:00:0e. MNDP: MikroTik Neighbor Discovery, a UDP broadcast to port 5678.
 * Both are whole frames for a packet socket, so no route and no matching subnet is needed.
 *
 * The frames are those of rtl9601-nijika-luna, nijika/announce.c, commit 41b89ad, by Anime4000. Changed: libc,
 * the service at the end, an answer to a request, a frame at once after a change.
 */
#include <arpa/inet.h>
#include <errno.h>
#include <linux/filter.h>
#include <net/ethernet.h>
#include <net/if.h>
#include <netinet/in.h>
#include <netpacket/packet.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>
#include "nijika.h"

enum { IP4_MAX = 6, FRAME_MAX = 1514, EVERY = 30, FIRST = 4, FIRST_EVERY = 3, LLDP_TTL = 120 };
#define CAP_BRIDGE 0x0004	/* 802.1AB, table 8-4 */

struct facts {
	unsigned char mac[6];
	unsigned long ifindex;
	char port[16], port_desc[64], name[64], platform[16], board[32], version[64], desc[200];
	unsigned char ip4[IP4_MAX][4];	/* the first one is the management address */
	int n_ip4;
	unsigned long uptime;
};

/* A writer over buf: once a put does not fit, `bad` sticks and the frame is
 * refused whole, never sent cut short. */
struct w {
	unsigned char *b;
	int n, max, bad;
};

static void put8(struct w *w, unsigned v)
{
	if (w->n + 1 > w->max) {
		w->bad = 1;
		return;
	}
	w->b[w->n++] = (unsigned char)v;
}

static void put16(struct w *w, unsigned v)
{
	put8(w, v >> 8);
	put8(w, v);
}

static void putn(struct w *w, const void *p, int n)
{
	const unsigned char *s = p;

	for (int i = 0; i < n; i++)
		put8(w, s[i]);
}

static void set16(struct w *w, int at, unsigned v)
{
	if (at + 2 <= w->n) {
		w->b[at] = (unsigned char)(v >> 8);
		w->b[at + 1] = (unsigned char)v;
	}
}

/* Ethernet frames shorter than 60 bytes (no FCS) are padded with zeros. */
static void pad60(struct w *w)
{
	while (!w->bad && w->n < 60)
		put8(w, 0);
}

/* ---- LLDP ------------------------------------------------------------------ */

static const unsigned char lldp_dst[6] = { 0x01, 0x80, 0xc2, 0x00, 0x00, 0x0e };

/* A TLV header: 7 bits of type, 9 of length. */
static void tlv(struct w *w, unsigned type, int len)
{
	if (len > 511) {
		w->bad = 1;
		return;
	}
	put16(w, (type << 9) | (unsigned)len);
}

/* A string TLV, cut at 255 bytes (the most 802.1AB allows for each of these). */
static void tlv_str(struct w *w, unsigned type, const char *s)
{
	int n = (int)strlen(s);

	if (n > 255)
		n = 255;
	tlv(w, type, n);
	putn(w, s, n);
}

static int lldp_frame(const struct facts *f, int ttl, unsigned char *buf, int max)
{
	struct w w = { buf, 0, max, 0 };
	int n;

	putn(&w, lldp_dst, 6);
	putn(&w, f->mac, 6);
	put16(&w, 0x88cc);

	/* Chassis ID, subtype 4: a MAC address. */
	tlv(&w, 1, 7);
	put8(&w, 4);
	putn(&w, f->mac, 6);

	/* Port ID, subtype 5: an interface name. */
	n = (int)strlen(f->port);
	if (n > 255)
		n = 255;
	tlv(&w, 2, 1 + n);
	put8(&w, 5);
	putn(&w, f->port, n);

	/* Time to live, seconds. */
	tlv(&w, 3, 2);
	put16(&w, (unsigned)ttl);

	if (f->port_desc[0])
		tlv_str(&w, 4, f->port_desc);
	if (f->name[0])
		tlv_str(&w, 5, f->name);
	if (f->desc[0])
		tlv_str(&w, 6, f->desc);

	/* System capabilities: what it can be, then what is on. */
	tlv(&w, 7, 4);
	put16(&w, CAP_BRIDGE);
	put16(&w, CAP_BRIDGE);

	/* One management address TLV per IPv4 address: address string length
	 * (subtype + 4), subtype 1 IPv4, the address, interface numbering
	 * subtype 2 (ifIndex), the ifIndex, an empty OID. */
	for (int i = 0; i < f->n_ip4 && i < IP4_MAX; i++) {
		tlv(&w, 8, 12);
		put8(&w, 5);
		put8(&w, 1);
		putn(&w, f->ip4[i], 4);
		put8(&w, 2);
		put16(&w, (unsigned)(f->ifindex >> 16));
		put16(&w, (unsigned)(f->ifindex & 0xffff));
		put8(&w, 0);
	}

	tlv(&w, 0, 0);   /* End of LLDPDU */
	pad60(&w);
	return w.bad ? -1 : w.n;
}

/* ---- MNDP ------------------------------------------------------------------ */

/* MNDP type numbers, as RouterOS sends them and the Wireshark dissector
 * (packet-mndp.c) names them. */
#define MNDP_MAC       1
#define MNDP_IDENTITY  5
#define MNDP_VERSION   7
#define MNDP_PLATFORM  8
#define MNDP_UPTIME    10
#define MNDP_SWID      11
#define MNDP_BOARD     12
#define MNDP_UNPACK    14
#define MNDP_IFNAME    16
#define MNDP_IPV4      17
#define MNDP_PORT      5678

/* An MNDP TLV: 16-bit type and length, big-endian, then the value. */
static void mtlv(struct w *w, unsigned type, const void *p, int n)
{
	put16(w, type);
	put16(w, (unsigned)n);
	putn(w, p, n);
}

static void mtlv_str(struct w *w, unsigned type, const char *s)
{
	int n = (int)strlen(s);

	if (n > 255)
		n = 255;
	mtlv(w, type, s, n);
}

/* The ones-complement sum of RFC 1071, over len bytes, added to sum. */
static unsigned long csum_add(unsigned long sum, const unsigned char *p, int len)
{
	for (int i = 0; i + 1 < len; i += 2)
		sum += ((unsigned)p[i] << 8) | p[i + 1];
	if (len & 1)
		sum += (unsigned)p[len - 1] << 8;
	return sum;
}

static unsigned csum_fold(unsigned long sum)
{
	while (sum >> 16)
		sum = (sum & 0xffff) + (sum >> 16);
	return (unsigned)(~sum & 0xffff);
}

static int mndp_frame(const struct facts *f, unsigned seq, unsigned char *buf, int max)
{
	static const unsigned char bcast[6] = { 0xff, 0xff, 0xff, 0xff, 0xff, 0xff };
	static const unsigned char any[4] = { 0, 0, 0, 0 };
	struct w w = { buf, 0, max, 0 };
	const unsigned char *src = f->n_ip4 > 0 ? f->ip4[0] : any;
	unsigned char up[4];
	unsigned char unpack = 0;
	int ip, udp, len;
	unsigned long sum;

	putn(&w, bcast, 6);
	putn(&w, f->mac, 6);
	put16(&w, 0x0800);

	/* IPv4: no options, TTL 64, UDP, from the primary address (0.0.0.0
	 * with none) to the limited broadcast. Lengths and checksum below. */
	ip = w.n;
	put8(&w, 0x45);
	put8(&w, 0);
	put16(&w, 0);                  /* total length */
	put16(&w, seq & 0xffff);       /* identification */
	put16(&w, 0x4000);             /* don't fragment */
	put8(&w, 64);
	put8(&w, 17);
	put16(&w, 0);                  /* header checksum */
	putn(&w, src, 4);
	put8(&w, 255); put8(&w, 255); put8(&w, 255); put8(&w, 255);

	udp = w.n;
	put16(&w, MNDP_PORT);
	put16(&w, MNDP_PORT);
	put16(&w, 0);                  /* length */
	put16(&w, 0);                  /* checksum */

	/* MNDP header: two bytes RouterOS sends as zero, then a sequence. */
	put16(&w, 0);
	put16(&w, seq & 0xffff);
	mtlv(&w, MNDP_MAC, f->mac, 6);
	mtlv_str(&w, MNDP_IDENTITY, f->name);
	mtlv_str(&w, MNDP_VERSION, f->version);
	mtlv_str(&w, MNDP_PLATFORM, f->platform);
	/* Uptime in seconds, little-endian: the one field MNDP does not send
	 * big-endian. */
	up[0] = (unsigned char)f->uptime;
	up[1] = (unsigned char)(f->uptime >> 8);
	up[2] = (unsigned char)(f->uptime >> 16);
	up[3] = (unsigned char)(f->uptime >> 24);
	mtlv(&w, MNDP_UPTIME, up, 4);
	mtlv_str(&w, MNDP_SWID, f->version);
	mtlv_str(&w, MNDP_BOARD, f->board);
	mtlv(&w, MNDP_UNPACK, &unpack, 1);
	mtlv_str(&w, MNDP_IFNAME, f->port);
	if (f->n_ip4 > 0)
		mtlv(&w, MNDP_IPV4, f->ip4[0], 4);
	if (w.bad)
		return -1;

	len = w.n - ip;
	set16(&w, ip + 2, (unsigned)len);
	set16(&w, ip + 10, csum_fold(csum_add(0, w.b + ip, 20)));

	len = w.n - udp;
	set16(&w, udp + 4, (unsigned)len);
	/* UDP checksum over the pseudo-header (addresses, protocol, length)
	 * and the datagram; a result of 0 is sent as 0xffff. */
	sum = csum_add(0, w.b + ip + 12, 8);
	sum += 17 + (unsigned)len;
	sum = csum_add(sum, w.b + udp, len);
	sum = csum_fold(sum);
	set16(&w, udp + 6, sum ? (unsigned)sum : 0xffff);

	pad60(&w);
	return w.bad ? -1 : w.n;
}

/* ---- the service */

static volatile sig_atomic_t stop;
static void on_signal(int n) { (void)n; stop = 1; }

static void add_ip(struct facts *f, struct in_addr a)
{
	int i;

	for (i = 0; i < f->n_ip4; i++)
		if (!memcmp(f->ip4[i], &a, 4))
			return;
	if (f->n_ip4 < IP4_MAX)
		memcpy(f->ip4[f->n_ip4++], &a, 4);
}

/* No serial number and nothing of the PON or of the PPPoE session: anybody on the cable reads it */
static bool facts_read(struct facts *f, const char *dev)
{
	char *h = read_file("/etc/hostname", 64), *r = read_file("/etc/nijika-release", 2048), v[64];
	struct ifreq list[16];
	struct ifconf all = { .ifc_len = sizeof(list), .ifc_req = list };
	struct in_addr own;
	struct ifreq q = { 0 };
	int s, i;

	memset(f, 0, sizeof(*f));
	snprintf(f->port, sizeof(f->port), "%s", dev);
	snprintf(f->port_desc, sizeof(f->port_desc), "LAN Port");
	snprintf(f->name, sizeof(f->name), "%.*s", h ? (int)strcspn(h, "\r\n") : 0, h ? h : "");
	snprintf(f->platform, sizeof(f->platform), "Nijika Luna");
	line_value(r, "version", '=', f->version, sizeof(f->version));
	line_value(r, "board", '=', v, sizeof(v));
	for (s = 0; v[s]; s++)
		v[s] = v[s] >= 'a' && v[s] <= 'z' ? (char)(v[s] - 32) : v[s];
	snprintf(f->board, sizeof(f->board), "%.12s GPON SFP", v);
	snprintf(f->desc, sizeof(f->desc), "Nijika Luna %s, %s (RTL9601D)", f->version, f->board);
	f->uptime = (unsigned long)uptime();
	free(h);
	free(r);
	/* First the address of the settings, when the port has it */
	setting_get("LAN_IP", v, sizeof(v));
	if (inet_pton(AF_INET, v, &own) != 1)
		own.s_addr = 0;
	if (root_dir[0]) {	/* a test */
		memcpy(f->mac, "\x02\0\0\0\0\1", 6);
		f->ifindex = 2;
		add_ip(f, own);
		return true;
	}
	s = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
	snprintf(q.ifr_name, sizeof(q.ifr_name), "%s", dev);
	/* Each address of each device is one entry */
	if (s < 0 || ioctl(s, SIOCGIFHWADDR, &q) || ioctl(s, SIOCGIFCONF, &all)) {
		if (s >= 0)
			close(s);
		return false;
	}
	close(s);
	memcpy(f->mac, q.ifr_hwaddr.sa_data, 6);
	f->ifindex = if_nametoindex(dev);
	for (s = 0; s < 2; s++)
		for (i = 0; i < all.ifc_len / (int)sizeof(list[0]); i++) {
			struct in_addr ip = ((struct sockaddr_in *)(void *)&list[i].ifr_addr)->sin_addr;

			if (!strncmp(list[i].ifr_name, dev, IFNAMSIZ) && (s || ip.s_addr == own.s_addr))
				add_ip(f, ip);
		}
	return true;
}

static bool carrier(const char *dev)
{
	char path[64], *t;
	bool up;

	snprintf(path, sizeof(path), "/sys/class/net/%s/carrier", dev);
	t = read_file(path, 8);
	up = t && t[0] == '1';
	free(t);
	return up;
}

static void print_hex(const char *what, const unsigned char *b, int n)
{
	int i;

	printf("%s ", what);
	for (i = 0; i < n; i++)
		printf("%02x", b[i]);
	putchar('\n');
}

/* dev: the host port. print: the frames as text, nothing is sent */
int announce(const char *dev, bool print)
{
	struct sockaddr_ll to = { .sll_family = AF_PACKET, .sll_halen = 6 };
	/* UDP to the port of MNDP, an IPv4 header without options. The rest does not wake this program */
	static struct sock_filter only[] = {
		BPF_STMT(BPF_LD | BPF_B | BPF_ABS, 0), BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, 0x45, 0, 5),
		BPF_STMT(BPF_LD | BPF_B | BPF_ABS, 9), BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, IPPROTO_UDP, 0, 3),
		BPF_STMT(BPF_LD | BPF_H | BPF_ABS, 22), BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, MNDP_PORT, 0, 1),
		BPF_STMT(BPF_RET | BPF_K, FRAME_MAX), BPF_STMT(BPF_RET | BPF_K, 0) };
	struct sock_fprog filter = { sizeof(only) / sizeof(only[0]), only };
	struct sockaddr_ll at = { .sll_family = AF_PACKET, .sll_protocol = htons(ETHERTYPE_IP), .sll_ifindex = (int)if_nametoindex(dev) };
	struct sigaction sa = { .sa_handler = on_signal };
	unsigned char b[FRAME_MAX];
	struct facts f, was;
	long long next = 0, answered = -10;
	unsigned int seq = 0;
	bool link = false, on = false, asked = false;
	int out, in, n, burst = 0;

	if (print) {
		if (!facts_read(&f, dev))
			return 1;
		n = lldp_frame(&f, LLDP_TTL, b, sizeof(b));
		if (n > 0)
			print_hex("lldp", b, n);
		n = mndp_frame(&f, 1, b, sizeof(b));
		if (n > 0)
			print_hex("mndp", b, n);
		return 0;
	}
	sigaction(SIGTERM, &sa, NULL);
	sigaction(SIGINT, &sa, NULL);
	memset(&was, 0, sizeof(was));
	out = socket(AF_PACKET, SOCK_RAW | SOCK_CLOEXEC, 0);	/* 0: takes no frame */
	/* A request of WinBox or a router is a broadcast to the same port. Below the firewall of the Half-Bridge,
	 * which drops it, and also from another subnet. The filter comes before the first frame. */
	in = socket(AF_PACKET, SOCK_DGRAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
	if (out < 0 || in < 0 || setsockopt(in, SOL_SOCKET, SO_ATTACH_FILTER, &filter, sizeof(filter)) ||
	    bind(in, (struct sockaddr *)&at, sizeof(at))) {
		perror("announce");
		return 1;
	}
	while (!stop) {
		struct pollfd p = { .fd = in, .events = POLLIN };
		long long now = uptime();
		char v[16];
		bool up;

		if (poll(&p, 1, 1000) > 0) {
			while ((n = (int)recv(in, b, sizeof(b), 0)) >= 0) {
				int len = n < 28 ? 0 : (b[24] << 8 | b[25]) - 8;	/* a short frame has zeros after it */

				/* A request has the header only. The frames of other neighbours are longer */
				asked = asked || (len >= 4 && len < 12);
			}
			now = uptime();
		}
		setting_get("NEIGHBOR", v, sizeof(v));
		up = carrier(dev);
		if (!strcmp(v, "off") || !up || !facts_read(&f, dev)) {
			link = up;
			on = asked = false;
			continue;
		}
		/* At once: the link came, it was turned on, another address, or a request. Not more than one in 2 s */
		if (!on || !link || memcmp(f.ip4, was.ip4, sizeof(f.ip4)) || memcmp(f.mac, was.mac, 6)) {
			next = 0;
			/* The other side can need some seconds after its link came: a media converter, a bridge */
			burst = FIRST;
		}
		if (asked && now - answered >= 2)
			next = 0;
		asked = asked && next;
		link = on = true;
		if (now < next)
			continue;
		was = f;
		next = now + (burst > 1 ? FIRST_EVERY : EVERY);
		burst -= burst > 0;
		answered = now;
		to.sll_ifindex = (int)f.ifindex;
		n = lldp_frame(&f, LLDP_TTL, b, sizeof(b));
		memcpy(to.sll_addr, b, 6);
		if (n > 0 && sendto(out, b, (size_t)n, 0, (struct sockaddr *)&to, sizeof(to)) < 0)
			next = now + 5;
		n = mndp_frame(&f, ++seq, b, sizeof(b));
		memcpy(to.sll_addr, b, 6);
		if (n > 0 && sendto(out, b, (size_t)n, 0, (struct sockaddr *)&to, sizeof(to)) < 0)
			next = now + 5;
	}
	/* LLDP: a time to live of 0 takes the entry away */
	if (on && facts_read(&f, dev) && (n = lldp_frame(&f, 0, b, sizeof(b))) > 0) {
		memcpy(to.sll_addr, b, 6);
		sendto(out, b, (size_t)n, 0, (struct sockaddr *)&to, sizeof(to));
	}
	return 0;
}
