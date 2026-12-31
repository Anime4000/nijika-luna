// SPDX-License-Identifier: GPL-2.0-only
// SPDX-FileCopyrightText: 2026 Anime4000, ryukura (https://github.com/ryukora)
/*
 * Test of l34.c. The model has the tables of docs/hw/l34.md behind the command register, the
 * L2 table and the classifier rows. The words checked here are those that forwarded on a unit.
 */
#include "kernel.h"

char klog[4096];
static char out[16384];
static size_t len;
int failures;
typedef uint16_t u16;
#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))
struct seq_file { int i; };
#define seq_printf(s, ...) (len += (size_t)snprintf(out + len, sizeof(out) - len, __VA_ARGS__))
#define pr_err_ratelimited pr_err
#define proc_create_single(n, m, d, f) ((void)(f))
#define device_initcall(f) static int (*init)(void) = f
u32 readl(const void *a) { (void)a; return 0; }
void writel(u32 v, void *a) { (void)v; (void)a; }

static u32 table[16][128][5], in[5], data[5], command_reg, control = 0x64000020, master = 4;
static u32 classify_setup = 0x1009, parts[4], l2_words[3], l2_status, writes;
static struct { u32 w0, w1, port; bool valid; } l2[2048];
static int locked;
#define ROWS 96		/* of the access list */
#define USED_ROWS 10
static u32 acl_on, acl_pass = 0xf, acl_parts[ROWS], tmpl[7][2], acl[3][ROWS][5], window[8];
static u32 fail_type = 99, fail_entry;		/* this entry reads back wrong */
static bool stuck, l2_full;

static void l2_command(u32 v)
{
	u32 row = (l2_words[0] ^ l2_words[0] >> 11) & 0x3ff;

	CHECK(v == (1u << 31 | 1u << 3));
	if (l2_words[2] >> 13 & 1) {
		CHECK((l2_words[1] >> 30 & 1) && (l2_words[2] >> 9 & 1) && (l2_words[2] >> 3 & 7) == 1);
		if (l2_full) { l2_status = 0; return; }
	}
	l2[row].w0 = l2_words[0];
	l2[row].w1 = l2_words[1] & 0xffff;
	l2[row].port = l2_words[2] >> 1 & 3;
	l2[row].valid = l2_words[2] >> 13 & 1;
	l2_status = 1u << 12 | row;
}
u32 nj_switch_read(u32 off)
{
	if (off >= 0x800108 && off < 0x80011c)
		return data[(off - 0x800108) / 4];
	switch (off) {
	case 0x1106c: return master;
	case 0x800010: return control;
	case 0x800100: return command_reg;
	case 0x12004: return l2_status;
	case 0x1600c: return classify_setup;
	case 0x80002c: case 0x800200: return 0;
	}
	CHECK(!"a register that is not known");
	return 0;
}
void nj_switch_write(u32 off, u32 v)
{
	u32 type = v >> 16 & 0xf, entry = v & 0xffff;

	writes++;
	CHECK(locked == 1);
	if (off >= 0x80011c && off < 0x800130) {
		CHECK(!(command_reg >> 24));
		in[(off - 0x80011c) / 4] = v;
	} else if (off >= 0x12008 && off < 0x12014) {
		l2_words[(off - 0x12008) / 4] = v;
	} else if (off == 0x12000) {
		l2_command(v);
	} else if (off >= 0x15008 && off < 0x15040) {
		CHECK(!acl_on);
		tmpl[(off - 0x15008) / 8][off / 4 % 2 ? 1 : 0] = v;
	} else if (off >= 0x15048 && off < 0x15048 + 4 * ROWS) {
		acl_parts[(off - 0x15048) / 4] = v;
	} else if (off >= 0x23144 && off < 0x23164) {
		CHECK(!acl_on && off != 0x23150);	/* that one stops the engine */
		window[(off - 0x23144) / 4] = v;
	} else if (off >= 0x16038 && off < 0x16048) {
		parts[(off - 0x16038) / 4] = v;
	} else if (off == 0x800100) {
		CHECK(entry < 128 && !(command_reg >> 24));
		if (stuck) { command_reg = v; return; }
		if (v >> 24 & 1) {
			/* An entry never changes while the engine is on */
			CHECK(!(master & 1));
			memcpy(table[type][entry], in, type == 5 ? 20 : 16);
		} else {
			CHECK(type != 8 && type < 14);	/* these stop it too */
			memcpy(data, table[type][entry], 20);
			if (type == fail_type && entry == fail_entry)
				data[0] ^= 1;
		}
	} else {
		CHECK(!"a register that is not known");
	}
}
void nj_switch_update(u32 off, u32 mask, u32 val)
{
	u32 *r = off == 0x1106c ? &master : off == 0x800010 ? &control :
		 off == 0x1600c ? &classify_setup : off == 0x15040 ? &acl_on :
		 off == 0x15044 ? &acl_pass : NULL;

	writes++;
	CHECK(r && locked == 1);
	if (r)
		*r = (*r & ~mask) | (val & mask);
}
int nj_switch_wait(u32 off, u32 mask, u32 want, unsigned int delay, unsigned int us, u32 *last)
{
	u32 v = nj_switch_read(off);

	(void)delay; (void)us;
	if (last)
		*last = v;
	return (v & mask) == want ? 0 : -ETIMEDOUT;
}
bool nj_switch_ready(void) { return true; }
void nj_bridge_lock(void) { CHECK(!locked++); }
void nj_bridge_unlock(void) { locked--; }

#include "../../kernel/overlay/drivers/net/ethernet/nijika/switch_dal.h"
static struct nj_sw_cf_entry rows[4];
int nj_table_write(enum nj_sw_table t, u32 index, const u32 *w, u32 n)
{
	CHECK(index < ROWS && !(master & 1) && n == (t == NJ_SW_TBL_ACL_ACTION ? 3 : 5));
	CHECK(!acl_on);
	memcpy(acl[t == NJ_SW_TBL_ACL_ONES ? 0 : t == NJ_SW_TBL_ACL_ZEROS ? 1 : 2][index], w, 4 * n);
	return 0;
}

/* The access list as docs/hw/l34.md says that the chip reads it. The first row that matches has
 * the decision: 2 with no port changes nothing, 1 sends to its ports only.
 */
struct frame { u32 port, type, vid, source; const u8 *to; u32 protocol, flags; const u8 *source6; u32 next; };
#define UNCHANGED 100	/* to the CPU as it came in */
static int list(struct frame f)
{
	u32 slot, code, val, row, i, one, zero, t;

	if (!(acl_on >> f.port & 1))
		return -1;
	for (row = 0; row < ROWS; row++) {
		const u32 *ones = acl[0][row], *zeros = acl[1][row];

		t = ones[4] & 7;
		if (!(ones[0] >> 16 & 1) || !(ones[4] >> (10 + f.port) & 1) || (zeros[4] >> (10 + f.port) & 1))
			continue;
		CHECK((zeros[4] & 7) == (~t & 7));
		for (slot = 0; slot < 8; slot++) {
			i = 16 + 16 * slot;
			one = ones[4 - i / 32] >> i % 32 & 0xffff;
			zero = zeros[4 - i / 32] >> i % 32 & 0xffff;
			code = tmpl[t][slot / 4] >> slot % 4 * 7 & 0x7f;
			val = code == 7 ? f.type : code == 9 ? f.vid : code == 0x10 ? f.source & 0xffff :
			      code == 0x11 ? f.source >> 16 : code == 0x14 ? f.protocol :
			      code >= 0x40 && window[code - 0x40] == (12 << 3 | 6) ? f.flags :
			      code >= 0x40 && window[code - 0x40] == (6 << 3 | 5) ? f.next << 8 | 64 :
			      code >= 0x40 && (window[code - 0x40] & 7) == 5 && f.source6 ?
			      (u32)f.source6[(window[code - 0x40] >> 3) - 8] << 8 | f.source6[(window[code - 0x40] >> 3) - 7] : code >= 1 && code <= 3 ?
			      (u32)f.to[6 - 2 * code] << 8 | f.to[7 - 2 * code] : 0;
			if ((val & one) != one || (val & zero))
				break;
		}
		if (slot < 8)
			continue;
		CHECK(acl_parts[row] == 0x10);
		val = acl[2][row][1];
		if ((val >> 9 & 3) == 3)
			return UNCHANGED;
		return (val >> 9 & 3) == 2 && !(val >> 5 & 0xf) ? -1 : (val >> 9 & 3) == 1 ? (int)(val >> 5 & 0xf) : -2;
	}
	return -1;
}
int nj_sw_cf_write(u32 row, const struct nj_sw_cf_entry *e, bool first)
{
	(void)first;
	CHECK(row < 4 && !(master & 1));
	rows[row] = *e;
	return 0;
}
int nj_sw_cf_del(u32 row, bool up)
{
	CHECK(row < 4 && (!rows[row].used || rows[row].is_us == up));
	memset(&rows[row], 0, sizeof(rows[row]));
	return 0;
}

#include "../../kernel/overlay/drivers/net/ethernet/nijika/l34.c"

static const struct nj_l34_route good = {
	.session = 0x16, .mtu = 1500, .vlan = 500, .flow = 5,
	.own = { 0x02, 0x11, 0x22, 0x33, 0x44, 0x55 }, .server = { 0x02, 0, 0, 0, 0, 0x09 },
	.router = { 0x02, 0, 0, 0, 0, 0x55 }, .address = 0x64400002,
	.local = { { 0xc0a80101, 24 }, { 0xc6336401, 32 } }, .locals = 2,
};

/* Which row takes a frame with these bits 47:32, as a unit shows them. Else -1: the bridge has it. */
static int classified(u32 bits, bool up)
{
	int i;

	for (i = 0; i < 4; i++)
		if (rows[i].used && rows[i].is_us == up && (bits & rows[i].rule[0]) == rows[i].rule[0] &&
		    !(bits & rows[i].mask[0]))
			return i;
	return -1;
}

static bool word(u32 type, u32 entry, u32 nr, u32 want)
{
	if (table[type][entry][nr] == want)
		return true;
	fprintf(stderr, "table %u entry %u word %u: %08x, not %08x\n", type, entry, nr,
		table[type][entry][nr], want);
	return false;
}

static bool empty(void)
{
	static const u32 used[] = { 0, 1, 2, 3, 5 };
	unsigned int t, i, n;

	for (t = 0; t < 5; t++)
		for (i = 0; i < 128; i++)
			for (n = 0; n < 5; n++)
				if (table[used[t]][i][n]) {
					fprintf(stderr, "table %u entry %u is not empty\n", used[t], i);
					return false;
				}
	for (i = 0; i < 2048; i++)
		if (l2[i].valid)
			return false;
	for (i = 0; i < ROWS; i++)
		if (acl[0][i][0])
			return false;
	return !acl_on && !rows[2].used && !rows[3].used && !table[13][0][1] && !rows[0].used && !rows[1].used && !(master & 1) &&
	       !(classify_setup >> 17) && !nj_l34_is_on();
}

static void bad(struct nj_l34_route r)
{
	u32 before = writes;

	CHECK(nj_l34_set(&r) == -EINVAL && writes == before);
}

int main(void)
{
	u32 n_writes;
	struct nj_l34_route r = good;
	struct seq_file s;
	unsigned int i;

	for (i = 0; i < 128; i++)
		table[13][i][0] = table[13][i][1] = 0x123 + i;	/* the power-on */
	for (i = 0; i < ROWS; i++)
		acl[0][i][0] = 1u << 16, acl[0][i][4] = 1u << 10;	/* in use: takes each frame of the host port */
	CHECK(init() == 0);
	show_control(&s, NULL);
	CHECK(strstr(out, "control 0x64000020\n") && writes == 0);

	nj_bridge_lock();
	nj_l34_off();
	CHECK(writes == 0);		/* it was not on */
	r.mtu = 1501; bad(r); r = good;
	r.vlan = 0; bad(r); r = good;
	r.session = 0; bad(r); r = good;
	r.router[0] = 1; bad(r); r = good;
	r.local[1].address = r.address; bad(r); r = good;
	r.locals = 5; bad(r); r = good;
	r.local[0].prefix = 0; bad(r); r = good;
	r.bits6 = 56; r.prefix6[0] = 0xfe; bad(r); r = good;
	r.bits6 = 65; bad(r); r = good;
	r.bits6 = 8; bad(r); r = good;
	r.wan6[0].bits = 64; r.wan6[0].address[0] = 0x20; bad(r);	/* without a prefix */
	r.bits6 = 56; r.prefix6[0] = 0x20; r.wan6[0].bits = 129; bad(r);
	r.wan6[0].bits = 64; r.wan6[0].address[0] = 0xff; bad(r); r = good;

	/* The bridge: only the question for the link-local address of this unit goes to the CPU */
	{
		static const u8 mine[6] = { 0x33, 0x33, 0xff, 0x33, 0x44, 0x55 }, other[6] = { 0x33, 0x33, 0xff, 0x33, 0x44, 0x56 };
		static const u8 nodes[6] = { 0x33, 0x33, 0, 0, 0, 1 }, next[6] = { 2, 0x11, 0x22, 0x33, 0x44, 0x56 };
		const u8 *to[] = { other, nodes, good.own, good.router };

		nj_l34_host(good.own);
		CHECK(acl_on == 1 && acl_pass == 0xf && !nj_l34_is_on());
		for (i = USED_ROWS; i < ROWS; i++)
			CHECK(!acl[0][i][0]);		/* nothing of the power-on */
		CHECK(list((struct frame){ .type = 0x86dd, .to = mine }) == UNCHANGED);
		CHECK(list((struct frame){ .type = 0x86dd, .to = mine, .vid = 500 }) == -1);
		CHECK(list((struct frame){ .port = 2, .type = 0x86dd, .to = mine }) == -1);
		for (i = 0; i < ARRAY_SIZE(to); i++)
			CHECK(list((struct frame){ .type = 0x86dd, .to = to[i] }) == -1 &&
			      list((struct frame){ .type = 0x800, .source = 0xc0a80102, .to = to[i] }) == -1);
		n_writes = writes;
		nj_l34_host(good.own);
		CHECK(writes == n_writes);		/* no change, no write */
		nj_l34_host(next);
		CHECK(list((struct frame){ .type = 0x86dd, .to = mine }) == -1 && list((struct frame){ .type = 0x86dd, .to = other }) == UNCHANGED);
		nj_l34_host(good.own);
		/* The client takes all without a tag, and gives the row back. So does a session of the engine */
		nj_l34_client(true);
		CHECK(list((struct frame){ .type = 0x86dd, .to = mine }) == 8 && list((struct frame){ .type = 0x86dd, .to = nodes }) == 8);
		CHECK(nj_l34_set(&good) == 0 && list((struct frame){ .type = 0x86dd, .to = mine }) == 8);
		nj_l34_host(next);			/* the engine is on: later */
		nj_l34_off();
		CHECK(list((struct frame){ .type = 0x86dd, .to = nodes }) == 8);
		nj_l34_client(false);
		CHECK(list((struct frame){ .type = 0x86dd, .to = other }) == UNCHANGED && list((struct frame){ .type = 0x86dd, .to = nodes }) == -1);
		nj_l34_host(NULL);
		CHECK(empty());
	}

	/* The client without the engine: all without a tag to the CPU, tagged frames stay */
	{
		static const u8 v6[6] = { 0x33, 0x33, 0, 1, 0, 2 };

		nj_l34_client(true);
		CHECK(acl_on == 1 && !nj_l34_is_on() && !(master & 1));
		CHECK(list((struct frame){ 0, 0x86dd, 0, 0, v6, 0, 0, NULL, 0 }) == 8);
		CHECK(list((struct frame){ 0, 0x800, 0, 0x64400002, good.own, 0, 0, NULL, 0 }) == 8);
		CHECK(list((struct frame){ 0, 0x86dd, 400, 0, v6, 0, 0, NULL, 0 }) == -1);
		CHECK(nj_l34_set(&good) == 0 && list((struct frame){ 0, 0x86dd, 0, 0, v6, 0, 0, NULL, 0 }) == 8);
		CHECK(list((struct frame){ 0, 0x800, 0, 0x64400002, good.own, 0, 0, NULL, 0 }) == -1);
		nj_l34_off();
		CHECK(acl_on == 1 && list((struct frame){ 0, 0x800, 0, 0x64400002, good.own, 0, 0, NULL, 0 }) == 8);
		nj_l34_client(false);
		CHECK(empty());
	}

	CHECK(nj_l34_set(&good) == 0 && nj_l34_is_on());
	CHECK(master == 5 && control == 0x04001e20 && classify_setup == 0x1e1009);
	CHECK(parts[0] == 0x3f && parts[1] == 0x3f);
	CHECK(word(1, 0, 0, 0x16));
	/* The two halves of the default route, the router, 192.168.1.1, its subnet, 198.51.100.1 */
	CHECK(word(0, 0, 0, 0) && word(0, 0, 1, 0x20e0));
	CHECK(word(0, 2, 0, 0x80000000) && word(0, 2, 1, 0x20e0));
	CHECK(word(0, 1, 0, 0x64400002) && word(0, 1, 1, 0x2bf));
	CHECK(word(0, 3, 0, 0xc0a80101) && word(0, 3, 1, 0x33f));
	CHECK(word(0, 4, 0, 0xc0a80100) && word(0, 4, 1, 0x337));
	CHECK(word(0, 5, 0, 0xc6336401) && word(0, 5, 1, 0x23f));
	/* VLAN 500 with its tag and MTU 1500, and the host port */
	CHECK(word(3, 0, 0, 0x688aa3e9) && word(3, 0, 1, 0xe0422446) && word(3, 0, 2, 0x40bb9) &&
	      word(3, 0, 3, 0x80000));
	CHECK(word(3, 1, 0, 0x688aa001) && word(3, 1, 2, 0x40bb9) && word(3, 1, 3, 0));
	/* Next hop and ARP name the rows of the two addresses in the L2 table */
	i = table[2][0][0] >> 8 & 0x7ff;
	CHECK((table[2][0][0] & ~(0x7ffu << 8)) == 0x100001 && l2[i].valid && l2[i].w0 == 9 && l2[i].port == 2);
	i = table[13][0][1] >> 1;
	CHECK(word(13, 0, 0, 0x64400002) && (table[13][0][1] & 1) && l2[i].valid && l2[i].w0 == 0x55 &&
	      l2[i].port == 0 && l2[i].w1 == 0x200);
	for (i = 1; i < 128; i++)
		CHECK(!table[13][i][0] && !table[13][i][1]);
	CHECK(rows[0].is_us && rows[0].rule[0] == 0x400 && !rows[0].rule[1] && rows[0].mask[0] == 0xf100 &&
	      rows[0].mask[1] == 0x80000008 && !rows[0].action[1] && rows[0].action[2] == 0x05800000);
	CHECK(!rows[1].is_us && rows[1].rule[0] == 0xc00 && rows[1].rule[1] == 0x80000000 &&
	      rows[1].mask[0] == 0xf000 && !rows[1].mask[1] && rows[1].action[1] == 5 &&
	      rows[1].action[2] == 0x88000004);

	/* Only the router's own address goes on to the engine, all else without a tag to the CPU */
	{
		static const u8 all[6] = { 0xff, 0xff, 0xff, 0xff, 0xff, 0xff };

		CHECK(acl_on == 1 && acl_pass == 0xf);
		CHECK(list((struct frame){ 0, 0x800, 0, 0x64400002, good.own, 0, 0, NULL, 0 }) == -1);
		CHECK(list((struct frame){ 0, 0x800, 0, 0x64400003, good.own, 0, 0, NULL, 0 }) == 8);
		CHECK(list((struct frame){ 0, 0x800, 0, 0xc0a80102, good.own, 0, 0, NULL, 0 }) == 8);
		CHECK(list((struct frame){ 0, 0x800, 0, 0x64400002, all, 0, 0, NULL, 0 }) == 8);
		CHECK(list((struct frame){ 0, 0x800, 0, 0x64400002, good.server, 0, 0, NULL, 0 }) == 8);
		CHECK(list((struct frame){ 0, 0x806, 0, 0, good.own, 0, 0, NULL, 0 }) == 8);
		CHECK(list((struct frame){ 0, 0x86dd, 0, 0, all, 0, 0, NULL, 0 }) == 8);
		CHECK(list((struct frame){ 0, 0x800, 400, 0, all, 0, 0, NULL, 0 }) == -1);	/* the bridge */
		CHECK(list((struct frame){ 2, 0x800, 0, 0, all, 0, 0, NULL, 0 }) == -1);
		/* 1500 bytes: the first packet of TCP stays in the engine */
		CHECK(list((struct frame){ 0, 0x800, 0, 0x64400002, good.own, 6, 0xa002, NULL, 0 }) == -1);
		CHECK(list((struct frame){ 2, 0x8864, 500, 1, good.own, 6, 0xa012, NULL, 0 }) == -1);
		r = good;
		r.mtu = 1492;
		CHECK(nj_l34_set(&r) == 0 && acl_on == 5);
		CHECK(list((struct frame){ 0, 0x800, 0, 0x64400002, good.own, 6, 0xa002, NULL, 0 }) == UNCHANGED);
		CHECK(list((struct frame){ 2, 0x8864, 500, 1, good.own, 6, 0xa012, NULL, 0 }) == UNCHANGED);
		CHECK(list((struct frame){ 0, 0x800, 0, 0x64400002, good.own, 6, 0x5010, NULL, 0 }) == -1);
		CHECK(list((struct frame){ 2, 0x8864, 500, 1, good.own, 6, 0x5018, NULL, 0 }) == -1);
		CHECK(list((struct frame){ 0, 0x800, 0, 0x64400002, good.own, 17, 0xffff, NULL, 0 }) == -1);
		CHECK(list((struct frame){ 0, 0x800, 0, 0x64400003, good.own, 6, 0x5010, NULL, 0 }) == 8);
		/* TCP in the bridge */
		CHECK(list((struct frame){ 0, 0x800, 400, 1, all, 6, 0xa002, NULL, 0 }) == -1);
		CHECK(list((struct frame){ 2, 0x800, 400, 1, all, 6, 0xa012, NULL, 0 }) == -1);
		CHECK(list((struct frame){ 2, 0x800, 0, 1, all, 6, 0xa012, NULL, 0 }) == -1);
		r = good;
		CHECK(nj_l34_set(&r) == 0 && acl_on == 1);
	}

	/* Without a prefix IPv6 stays with the CPU */
	CHECK(!rows[2].used && !rows[3].used && !table[5][0][4] && !table[2][1][0]);
	/* 2001:db8:12:3400::/56 */
	{
		static const u8 in6[16] = { 0x20, 1, 0xd, 0xb8, 0, 0x12, 0x34, 0x56, 1 };
		static const u8 out6[16] = { 0x20, 1, 0xd, 0xb8, 0, 0x12, 0x35, 0x56, 1 };
		static const u8 other6[16] = { 0x20, 1, 0xd, 0xb8, 0, 0x12, 0x35, 0x57, 1 };
		static const u8 near6[16] = { 0xfe, 0x80 }, many[6] = { 0x33, 0x33, 0, 0, 0, 1 };

		memcpy(r.prefix6, in6, 7);
		r.bits6 = 56;
		CHECK(nj_l34_set(&r) == 0);
		CHECK(word(5, 0, 0, 0) && word(5, 0, 3, 0) && word(5, 0, 4, 0xf000));
		CHECK(word(5, 1, 3, 0x20010db8) && word(5, 1, 2, 0x00123400) && word(5, 1, 0, 0) &&
		      word(5, 1, 4, 0x7138));
		CHECK(word(5, 2, 3, 0xfe800000) && word(5, 2, 4, 0x400a));
		CHECK(word(5, 3, 3, 0xff000000) && word(5, 3, 4, 0x4008));
		CHECK(word(3, 0, 3, 0x180000) && word(3, 1, 3, 0x100000));
		CHECK(!table[5][4][4] && !table[5][5][4]);
		/* The address of the router: a /64 and a single one, which goes to the router */
		memcpy(r.wan6[0].address, out6, 8);
		r.wan6[0].bits = 64;
		memcpy(r.wan6[1].address, out6, 16);
		r.wan6[1].bits = 128;
		CHECK(nj_l34_set(&r) == 0);
		CHECK(word(5, 4, 3, 0x20010db8) && word(5, 4, 2, 0x00123556) && word(5, 4, 1, 0) && word(5, 4, 4, 0x4040));
		CHECK(word(5, 5, 3, 0x20010db8) && word(5, 5, 1, 0x01000000) && word(5, 5, 4, 0x7180));
		CHECK(table[2][1][0] == (2 | table[13][0][1] >> 1 << 8));
		CHECK(acl_on == 1);
		CHECK(list((struct frame){ .type = 0x86dd, .to = good.own, .source6 = in6, .next = 17 }) == -1);
		CHECK(list((struct frame){ .type = 0x86dd, .to = good.own, .source6 = in6, .next = 6, .flags = 2 }) == -1);
		/* The address of the router beside its prefix goes to the engine too. Any other one to the CPU as it
		 * came: after the engine it has the PPPoE header
		 */
		CHECK(list((struct frame){ .type = 0x86dd, .to = good.own, .source6 = out6, .next = 58 }) == -1);
		CHECK(list((struct frame){ .type = 0x86dd, .to = good.own, .source6 = other6, .next = 58 }) == UNCHANGED);
		CHECK(list((struct frame){ .type = 0x86dd, .to = good.own, .source6 = near6 }) == UNCHANGED);
		memset(r.wan6, 0, sizeof(r.wan6));
		CHECK(nj_l34_set(&r) == 0);
		CHECK(list((struct frame){ .type = 0x86dd, .to = good.own, .source6 = out6, .next = 58 }) == UNCHANGED);
		CHECK(!table[5][4][4] && !table[5][5][4]);
		memcpy(r.wan6[0].address, out6, 8);
		r.wan6[0].bits = 64;
		memcpy(r.wan6[1].address, out6, 16);
		r.wan6[1].bits = 128;
		CHECK(nj_l34_set(&r) == 0);
		CHECK(list((struct frame){ .type = 0x86dd, .to = many, .source6 = in6 }) == 8);
		CHECK(list((struct frame){ .type = 0x800, .source = 0x64400002, .to = good.own }) == -1);
		/* Routed frames, and broadcast and advertisement of the PON side, which are not */
		CHECK(classified(0x47f, true) == 0 && classified(0x27f, true) == 2 && classified(0xf27f, true) == -1);
		CHECK(classified(0xc00, false) == 1 && classified(0xa00, false) == 3);
		CHECK(classified(0x500, false) == -1 && classified(0x300, false) == -1);
		/* 1492 bytes for IPv6 only: TCP of IPv4 stays in the engine from its first packet on */
		r.mtu6 = 1492;
		CHECK(nj_l34_set(&r) == 0 && acl_on == 5 && nj_l34_is_on());
		CHECK(list((struct frame){ .type = 0x86dd, .to = good.own, .source6 = in6, .next = 6, .flags = 0xa002 }) == UNCHANGED);
		CHECK(list((struct frame){ .port = 2, .type = 0x8864, .vid = 500, .to = good.own, .next = 6, .flags = 0xa012 }) == UNCHANGED);
		CHECK(list((struct frame){ .type = 0x86dd, .to = good.own, .source6 = in6, .next = 6, .flags = 0x5010 }) == -1);
		CHECK(list((struct frame){ 0, 0x800, 0, 0x64400002, good.own, 6, 0xa002, NULL, 0 }) == -1);
		CHECK(list((struct frame){ 2, 0x8864, 500, 1, good.own, 6, 0xa012, NULL, 0 }) == -1);
		r.mtu6 = 1501; bad(r);
		r.mtu6 = 1279; bad(r);
		r.mtu6 = 0;
		CHECK(nj_l34_set(&r) == 0 && acl_on == 1);
		/* 1492 bytes: the first packet of TCP goes over the CPU, for IPv6 too */
		r.mtu = 1492;
		CHECK(nj_l34_set(&r) == 0 && acl_on == 5);
		CHECK(list((struct frame){ .type = 0x86dd, .to = good.own, .source6 = in6, .next = 6, .flags = 0xa002 }) == UNCHANGED);
		CHECK(list((struct frame){ .port = 2, .type = 0x8864, .vid = 500, .to = good.own, .next = 6, .flags = 0xa012 }) == UNCHANGED);
		CHECK(list((struct frame){ .type = 0x86dd, .to = good.own, .source6 = in6, .next = 6, .flags = 0x5010 }) == -1);
		CHECK(list((struct frame){ .type = 0x86dd, .to = good.own, .source6 = in6, .next = 17, .flags = 0xffff }) == -1);
		CHECK(list((struct frame){ .port = 2, .type = 0x8864, .vid = 500, .to = good.own, .next = 17, .flags = 2 }) == -1);
		for (i = 0; i < 6; i++) {
			fail_type = 5;
			fail_entry = i;
			CHECK(nj_l34_set(&r) == -EIO && !(master & 1) && !rows[2].used && !rows[3].used);
		}
		fail_type = 99;
		CHECK(nj_l34_set(&r) == 0);
		nj_l34_off();
		CHECK(empty());
		r = good;
	}

	/* Fragments: the engine, until it is told otherwise. A change takes one write, with the engine on */
	CHECK(nj_l34_set(&r) == 0 && !(control >> 23 & 1) && nj_l34_has_fragments());
	{
		u32 before = control, n = writes;

		nj_l34_fragments(false);
		CHECK(control == (before | 1u << 23) && nj_l34_is_on() && (master & 1));
		nj_l34_fragments(true);
		CHECK(control == before);
		nj_l34_fragments(false);
		CHECK(writes <= n + 3);
	}
	CHECK(nj_l34_set(&r) == 0 && control >> 23 & 1);	/* the next session has it too */
	nj_l34_off();
	n_writes = writes;
	nj_l34_fragments(true);
	CHECK(writes == n_writes);		/* off: nothing to write */
	CHECK(nj_l34_set(&r) == 0 && !(control >> 23 & 1));

	/* Another session and router: nothing of the old one stays */
	r.session = 0x17;
	r.router[5] = 0x66;
	CHECK(nj_l34_set(&r) == 0 && nj_l34_is_on() && word(1, 0, 0, 0x17));
	for (i = 0, len = 0; i < 2048; i++)
		len += l2[i].valid;
	CHECK(len == 2);
	nj_l34_off();
	CHECK(empty());

	/* An error at any place leaves the engine off and empty */
	for (i = 0; i < 6; i++) {
		static const struct { u32 type, entry; } at[] = {
			{ 1, 0 }, { 2, 0 }, { 13, 0 }, { 0, 5 }, { 3, 0 }, { 3, 1 } };

		fail_type = at[i].type;
		fail_entry = at[i].entry;
		CHECK(nj_l34_set(&good) == -EIO && !nj_l34_is_on() && !(master & 1));
		fail_type = 99;
		CHECK(!rows[0].used && !rows[1].used);
	}
	l2_full = true;
	CHECK(nj_l34_set(&good) == -ENOSPC && empty());
	l2_full = false;
	CHECK(nj_l34_set(&good) == 0);
	stuck = true;			/* the engine does not answer any more */
	CHECK(nj_l34_set(&good) < 0 && !nj_l34_is_on() && !(master & 1));
	stuck = false;
	command_reg = 0;
	CHECK(nj_l34_set(&good) == 0);
	nj_l34_off();
	CHECK(empty());
	nj_bridge_unlock();
	len = 0;
	show_tables(&s, NULL);
	CHECK(strstr(out, "interface 15 00000000 00000000 00000000 00000000\n") && !locked);
	return !!failures;
}
