// SPDX-License-Identifier: GPL-2.0-only
// SPDX-FileCopyrightText: 2026 Anime4000, ryukura (https://github.com/ryukora)
/*
 * The OMCI entities, from the file that omcid writes, and the VLANs that the OLT set up. ITU-T
 * G.988. The file is text of our own program, but its values are those of the OLT: each length
 * is checked.
 */
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include "nijika.h"

#define FILE_NAME "/var/run/omcid.mib"

enum { PPTP = 11, BRIDGE = 45, PORT = 47, FILTER = 84, MAPPER = 130, RULES = 171, TCONT = 262, IW = 266,
	GEM = 268, QUEUE = 277, MCAST_IW = 281, VEIP = 329 };
/* What goes to the page. ONU-G, OLT-G, accounts and texts are not in it. */
static const unsigned short shown[] = { PPTP, BRIDGE, PORT, 53, FILTER, MAPPER, RULES, TCONT, 264, IW, GEM,
	QUEUE, 278, 280, MCAST_IW, 309, 310, VEIP };

struct ent { unsigned int class, id, olt; const char *val; const char *rows; };	/* olt: attributes set by the OLT */
static struct ent *ents;
static int count;
static char *text;

/* omcid makes the file when it gets a signal. Its process number is in /proc. */
static void ask(void)
{
	static const char *const argv[] = { "killall", "-USR1", "omcid", NULL };
	struct stat before = { 0 }, now;
	int i, had;

	if (root_dir[0])
		return;
	had = !stat(FILE_NAME, &before);
	if (run_program(argv))
		return;
	for (i = 0; i < 20; i++) {
		struct timespec t = { 0, 50 * 1000000 };

		if (!stat(FILE_NAME, &now) && (!had || now.st_ino != before.st_ino))
			return;
		nanosleep(&t, NULL);
	}
}

bool mib_load(void)
{
	char *line, *next;
	int room = 0;

	ask();
	free(text);
	free(ents);
	ents = NULL;
	count = 0;
	text = read_file(FILE_NAME, 256 * 1024);
	for (line = text; line && *line; line = next) {
		unsigned int c, id, olt = 0;
		char *v, *set;

		next = strchr(line, '\n');
		if (next)
			*next++ = 0;
		if (*line == ' ' || sscanf(line, "%u/0x%x", &c, &id) != 2)
			continue;
		v = strchr(line, ':');
		if (!v)
			continue;
		*v = 0;
		set = strstr(line, " (set ");
		if (set)
			sscanf(set, " (set %4x)", &olt);
		if (count == room) {
			struct ent *e = realloc(ents, (size_t)(room += 128) * sizeof(*ents));

			if (!e)
				break;
			ents = e;
		}
		ents[count++] = (struct ent){ c, id, olt, v + 1, next && *next == ' ' ? next : NULL };
	}
	return count > 0;
}

static const struct ent *find(unsigned int class, unsigned int id)
{
	int i;

	for (i = 0; i < count; i++)
		if (ents[i].class == class && ents[i].id == id)
			return &ents[i];
	return NULL;
}

/* The hexadecimal digits of an attribute, counted from 1, and how many there are */
static const char *digits(const struct ent *e, int attr, size_t *n)
{
	const char *p = e ? e->val : "";

	for (;;) {
		p += strspn(p, " ");
		*n = strcspn(p, " ");
		if (!*n || !--attr)
			return p;
		p += *n;
	}
}

static unsigned int hex(const char *p, size_t n)
{
	char one[9] = "";

	memcpy(one, p, n > 8 ? 8 : n);
	return (unsigned int)strtoul(one, NULL, 16);
}

static unsigned int num(const struct ent *e, int attr)
{
	size_t n;
	const char *p = digits(e, attr, &n);

	return hex(p, n);
}

/* The rows of a table are the lines after the entity. The line ends are zeros by now. */
static const char *row_next(const struct ent *e, const char *row)
{
	const char *end = e + 1 < ents + count ? e[1].val : NULL;

	if (!row)
		return e->rows;
	row += strlen(row) + 1;
	return *row == ' ' && (!end || row < end) ? row : NULL;
}

/* The VLANs of one row of an extended VLAN table: those it adds, or the ones it lets pass */
static int row_vids(const char *row, uint16_t vid[4])
{
	const char *p;
	unsigned int w[4], i;
	int n = 0;

	row += strspn(row, " ");
	if (strncmp(row, "6 ", 2))
		return 0;
	p = row + 2;
	if (strlen(p) < 32)
		return 0;
	for (i = 0; i < 4; i++)
		w[i] = hex(p + 8 * i, 8);
	for (i = 2; i < 4; i++)		/* priority 15: adds no tag */
		if ((w[i] >> 16 & 15) != 15 && (w[i] >> 3 & 0x1fff) < 4095)
			vid[n++] = (uint16_t)(w[i] >> 3 & 0x1fff);
	if (!n && !(w[2] >> 30))
		for (i = 0; i < 2; i++)
			if ((w[i] >> 28) != 15 && (w[i] >> 15 & 0x1fff) < 4095)
				vid[n++] = (uint16_t)(w[i] >> 15 & 0x1fff);
	return n;
}

static bool in_filter(const struct ent *f, unsigned int vid)
{
	size_t n;
	const char *p = digits(f, 1, &n);
	unsigned int i, used = num(f, 3);

	for (i = 0; i < used && i < 12 && 4 * i + 4 <= n; i++)
		if ((hex(p + 4 * i, 4) & 0xfff) == vid)
			return true;
	return false;
}

static int add(uint16_t *to, int n, int room, unsigned int vid)
{
	int i;

	if (!vid || vid > 4094 || n == room)
		return n;
	for (i = 0; i < n && to[i] < vid; i++)
		;
	if (i < n && to[i] == vid)
		return n;
	memmove(to + i + 1, to + i, (size_t)(n - i) * sizeof(*to));
	to[i] = (uint16_t)vid;
	return n + 1;
}

int mib_vlans(uint16_t *to, int room)
{
	int i, k, n = 0;

	for (i = 0; i < count; i++) {
		const struct ent *e = &ents[i];
		const char *row = NULL;
		size_t l;

		if (e->class == FILTER) {
			const char *p = digits(e, 1, &l);
			unsigned int used = num(e, 3), j;

			for (j = 0; j < used && j < 12 && 4 * j + 4 <= l; j++)
				n = add(to, n, room, hex(p + 4 * j, 4) & 0xfff);
		}
		while (e->class == RULES && (row = row_next(e, row))) {
			uint16_t v[4];

			for (k = row_vids(row, v); k > 0; k--)
				n = add(to, n, room, v[k - 1]);
		}
	}
	return n;
}

/* The OLT names no VLAN and the bridge takes each frame with a tag */
static bool all_pass(void)
{
	char *b = read_file("/var/run/omcid.bridge", 32768);
	bool yes = b && strstr(b, "rule up tag yes vid -1 pri -1 keep flow ");
	uint16_t v[1];

	free(b);
	return yes && !mib_vlans(v, 1);
}

int mib_scan_vlans(uint16_t *to, int room)
{
	static const uint16_t usual[] = { 500, 400, 209 };	/* Unifi: Internet, VoIP, TR-069 */
	int i, k, n = mib_vlans(to, room);
	char set[16];

	if (n || !all_pass())
		return n;
	if (n < room && setting_get("PPPOE_VLAN", set, sizeof(set)) && atoi(set) > 0)
		to[n++] = (uint16_t)atoi(set);
	for (i = 0; i < 3 && n < room; i++) {
		for (k = 0; k < n && to[k] != usual[i]; k++)
			;
		if (k == n)
			to[n++] = usual[i];
	}
	return n;
}

static bool is_uni(const struct ent *port)
{
	return num(port, 3) == 1 || num(port, 3) == 11;
}

/* One GEM port of a way, with the priorities that take it */
static void gem_json(struct out *o, unsigned int iw, unsigned int pbits, bool multicast, bool *first)
{
	const struct ent *w = find(multicast ? MCAST_IW : IW, iw), *g = w ? find(GEM, num(w, 1)) : NULL;
	const struct ent *t = g ? find(TCONT, num(g, 2)) : NULL;

	if (!g)
		return;
	put(o, "%s{\"gem\":%u,\"alloc\":", *first ? "" : ",", num(g, 1));
	if (t && num(g, 3) != 2 && num(t, 1) < 4096)
		put(o, "%u", num(t, 1));
	else
		put(o, "null");
	put(o, ",\"pbits\":%u,\"down_only\":%s}", pbits, num(g, 3) == 2 ? "true" : "false");
	*first = false;
}

static void gems_json(struct out *o, const struct ent *port)
{
	unsigned int type = num(port, 3), to = num(port, 4), i, k, done = 0;
	const struct ent *m = type == 3 ? find(MAPPER, to) : NULL;
	bool first = true;

	put(o, "[");
	if (type == 5 || type == 6)
		gem_json(o, to, 255, type == 6, &first);
	for (i = 0; m && i < 8; i++) {
		unsigned int iw = num(m, 2 + (int)i), bits = 0;

		if (done & 1u << i || iw == 0xffff)
			continue;
		for (k = i; k < 8; k++)
			if (num(m, 2 + (int)k) == iw)
				bits |= 1u << k;
		done |= bits;
		gem_json(o, iw, bits, false, &first);
	}
	put(o, "]");
}

/* Whether the rules of a UNI have this VLAN */
static bool in_rules(const struct ent *uni_port, unsigned int vid)
{
	unsigned int type = num(uni_port, 3) == 1 ? 2 : 10, to = num(uni_port, 4);
	int i, k;

	for (i = 0; i < count; i++) {
		const struct ent *e = &ents[i];
		const char *row = NULL;

		if (e->class != RULES)
			continue;
		if (!(num(e, 1) == type && num(e, 7) == to) && !(num(e, 1) == 0 && num(e, 7) == uni_port->id))
			continue;
		while ((row = row_next(e, row))) {
			uint16_t v[4];

			for (k = row_vids(row, v); k > 0; k--)
				if (v[k - 1] == vid)
					return true;
		}
	}
	return false;
}

static void ways_json(struct out *o, unsigned int vid)
{
	int i, j;
	bool first = true;

	put(o, "[");
	for (i = 0; i < count; i++) {
		const struct ent *u = &ents[i];

		if (u->class != PORT || !is_uni(u))
			continue;
		for (j = 0; j < count; j++) {
			const struct ent *a = &ents[j], *f;

			if (a->class != PORT || is_uni(a) || num(a, 1) != num(u, 1))
				continue;
			f = find(FILTER, a->id);
			if (f ? !in_filter(f, vid) : !in_rules(u, vid))
				continue;
			put(o, "%s{\"uni\":\"%s\",\"uni_id\":%u,\"bridge\":%u,\"port\":%u,\"rule\":%s,\"gems\":",
			    first ? "" : ",", num(u, 3) == 1 ? "PPTP" : "VEIP", num(u, 4), num(u, 1), a->id,
			    in_rules(u, vid) ? "true" : "false");
			gems_json(o, a);
			put(o, "}");
			first = false;
		}
	}
	put(o, "]");
}

static bool gem_up(unsigned int iw)
{
	const struct ent *w = find(IW, iw), *g = w ? find(GEM, num(w, 1)) : NULL;

	return g && num(g, 3) != 2;
}

/* Whether a port to the PON has a GEM port upstream. The one for multicast has none */
static bool port_up(const struct ent *port)
{
	const struct ent *m = num(port, 3) == 3 ? find(MAPPER, num(port, 4)) : NULL;
	int i;

	for (i = 0; m && i < 8; i++)
		if (gem_up(num(m, 2 + i)))
			return true;
	return num(port, 3) == 5 && gem_up(num(port, 4));
}

/* The kinds of UNI that have a VLAN, after the type of their bridge port. The filter of the port to the PON
 * decides, or without one the rules of the UNI. A UNI that has the VLAN by the multicast GEM port only counts
 * when there is no other one */
static void unis(unsigned int vid, bool *pptp, bool *veip)
{
	bool all[2] = { false, false }, up[2] = { false, false };
	int i, k;

	for (i = 0; i < count; i++) {
		const struct ent *u = &ents[i];

		if (u->class != PORT || !is_uni(u))
			continue;
		for (k = 0; k < count; k++) {
			const struct ent *a = &ents[k], *f;

			if (a->class != PORT || is_uni(a) || num(a, 1) != num(u, 1))
				continue;
			f = find(FILTER, a->id);
			if (f ? !in_filter(f, vid) : !in_rules(u, vid))
				continue;
			all[num(u, 3) != 1] = true;
			up[num(u, 3) != 1] |= port_up(a);
		}
	}
	*pptp = up[0] || (!up[1] && all[0]);
	*veip = up[1] || (!up[0] && all[1]);
}

/* The private classes that omcid reports: "private HWTC on 350 353". Null: omcid did not say */
static void private_json(struct out *o)
{
	char *t = read_file("/var/run/omcid.stats", 16384), v[512], vendor[5], state[4];
	const char *p;
	char *end;
	int at = 0;
	bool first = true;

	put(o, "\"private_me\":");
	if (!line_value(t, "private", ' ', v, sizeof(v)) || sscanf(v, "%4[A-Za-z0-9] %3[a-z]%n", vendor, state, &at) != 2) {
		put(o, "null,");
		free(t);
		return;
	}
	put(o, "{");
	put_key(o, "vendor", vendor);
	put(o, ",\"enabled\":%s,\"classes\":[", strcmp(state, "on") ? "false" : "true");
	for (p = v + at; *p; p = end) {
		unsigned long id = strtoul(p, &end, 10);

		if (end == p)
			break;
		put(o, "%s%lu", first ? "" : ",", id);
		first = false;
	}
	put(o, "]},");
	free(t);
}

void vlans_json(struct out *o)
{
	uint16_t v[64];
	int i, n = mib_vlans(v, 64);
	char *b = read_file("/var/run/omcid.bridge", 32768), *p, *next, at[16];
	bool on = setting_get("HALF_BRIDGE", at, sizeof(at)) && !strcmp(at, "on"), first = true;
	unsigned int flow, olt;
	char vendor[5];

	if (!setting_get("PPPOE_VLAN", at, sizeof(at)) || !on)
		at[0] = 0;
	put(o, "{\"have\":%s,\"half_bridge_vlan\":%s,\"vlans\":[", count ? "true" : "false", at[0] ? at : "null");
	for (i = 0; i < n; i++) {
		bool pptp, veip;

		unis(v[i], &pptp, &veip);
		put(o, "%s{\"vid\":%u,\"unis\":[%s%s%s],\"ways\":", i ? "," : "", v[i], pptp ? "\"PPTP\"" : "",
		    pptp && veip ? "," : "", veip ? "\"VEIP\"" : "");
		ways_json(o, v[i]);
		put(o, "}");
	}
	put(o, "],\"rules\":[");
	for (p = b; p && *p; p = next) {
		next = strchr(p, '\n');
		if (next)
			*next++ = 0;
		if (strncmp(p, "rule ", 5))
			continue;
		put(o, "%s", first ? "" : ",");
		put_json(o, p + 5);
		first = false;
	}
	/* The GEM port of each upstream flow. The rules name the flows. */
	put(o, "],\"up_gems\":[");
	free(b);
	b = read_file("/var/run/omcid.bridge", 32768);
	first = true;
	for (p = b; p && *p; p = strchr(p, '\n') ? strchr(p, '\n') + 1 : NULL)
		if (sscanf(p, "up %d gem %u", &i, &flow) == 2) {
			put(o, "%s%u", first ? "" : ",", flow);
			first = false;
		}
	/* The upstream P-bit of a VLAN, and who wants it: "setting", "OLT" or the name of an ISP */
	put(o, "],\"marks\":[");
	first = true;
	for (p = b; p && *p; p = strchr(p, '\n') ? strchr(p, '\n') + 1 : NULL) {
		char from[24];

		if (sscanf(p, "mark %u %d %23[A-Za-z]", &flow, &i, from) == 3) {
			put(o, "%s[%u,%d,", first ? "" : ",", flow, i);
			put_json(o, from);
			put(o, "]");
			first = false;
		}
	}
	put(o, "],");
	i = -1;
	p = b ? strstr(b, "cpu vlan ") : NULL;
	if (p && sscanf(p, "cpu vlan %u flow %d", &flow, &i) == 2)
		put(o, "\"cpu_flow\":%d,", i);
	put(o, "\"lan\":%s,", line_value(b, "lan", ' ', at, sizeof(at)) ? at : "null");
	/* Attribute 1 of OLT-G is the vendor, 4 letters. Masked or not sent: zeros */
	olt = num(find(131, 0), 1);
	for (i = 0; i < 4; i++)
		vendor[i] = (char)(olt >> (24 - 8 * i));
	vendor[4] = 0;
	put_key(o, "olt", olt ? vendor : NULL);
	put(o, ",");
	private_json(o);
	put(o, "\"all_pass\":%s,\"scan_vlans\":[", all_pass() ? "true" : "false");
	n = mib_scan_vlans(v, 64);
	for (i = 0; i < n; i++)
		put(o, "%s%u", i ? "," : "", v[i]);
	put(o, "],\"scan\":");
	scan_json(o);
	put(o, "}");
	free(b);
}

void vlans_print(void)
{
	uint16_t v[64];
	int i, n = mib_vlans(v, 64);

	if (!n)
		puts(all_pass() ? "No VLAN configured by OLT, all VLANs are forwarded" : "No VLAN configured by OLT");
	for (i = 0; i < n; i++) {
		bool pptp, veip;

		unis(v[i], &pptp, &veip);
		printf("%4u  %s%s%s\n", v[i], pptp ? "PPTP" : "", pptp && veip ? " " : "", veip ? "VEIP" : pptp ? "" : "-");
	}
}

/* [class, id, [attributes], [[attribute, row], ...]] for each entity */
void mib_json(struct out *o)
{
	bool first = true;
	unsigned int k;
	int i;

	put(o, "{\"entities\":[");
	for (i = 0; i < count; i++) {
		const struct ent *e = &ents[i];
		const char *p = e->val, *row = NULL;
		bool some = false;

		for (k = 0; k < sizeof(shown) / sizeof(shown[0]) && shown[k] != e->class; k++)
			;
		if (k == sizeof(shown) / sizeof(shown[0]))
			continue;
		put(o, "%s[%u,%u,[", first ? "" : ",", e->class, e->id);
		first = false;
		while (*(p += strspn(p, " "))) {
			size_t n = strcspn(p, " ");

			/* Only digits go out: a table, or a damaged file, gives an empty text */
			put(o, "%s\"%.*s\"", some ? "," : "", strspn(p, "0123456789abcdef") == n ? (int)n : 0, p);
			some = true;
			p += n;
		}
		put(o, "],[");
		for (some = false; (row = row_next(e, row)); some = true) {
			const char *h = row + strspn(row, " ");
			int attr = atoi(h);

			h += strcspn(h, " ");
			h += strspn(h, " ");
			put(o, "%s[%d,\"%.*s\"]", some ? "," : "", attr, (int)strspn(h, "0123456789abcdef"), h);
		}
		put(o, "],%u]", e->olt);
	}
	put(o, "]}");
}
