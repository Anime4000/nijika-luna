// SPDX-License-Identifier: GPL-2.0-only
// SPDX-FileCopyrightText: 2026 Anime4000, ryukura (https://github.com/ryukora)
/*
 * Test of bridge.c with switch_tbl.c, switch_cf.c and switch_qos.c. The model has the tables
 * and the queue registers. classify() sends a frame through the rows as docs/hw/bridge.md
 * says that the switch does it, so the checks are about frames and not about words.
 */
#include "kernel.h"

char klog[4096];
int failures;
typedef uint16_t u16; typedef int16_t s16;
#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))
#define pr_err_ratelimited pr_err
#define GFP_KERNEL 0
#define kzalloc(n, g) calloc(1, n)
#define kfree free
#define swap(a, b) do { __typeof__(a) t_ = (a); (a) = (b); (b) = t_; } while (0)
#define DEFINE_MUTEX(x) int x
#define mutex_unlock(x) ((*(x))--)
#define mutex_lock(x) CHECK(!(*(x))++)
struct seq_file { int i; };
#define seq_printf(s, ...) klog_add(__VA_ARGS__)
#define proc_create_single(n, m, d, f) ((void)(f))
#define device_initcall(f) static int (*init)(void) = f
u32 readl(const void *a) { (void)a; return 0; }
void writel(u32 v, void *a) { (void)v; (void)a; }

static u32 r[0xf10000 / 4], rows[8][4096][5], writes, table_writes;
static bool stuck;
static u32 fail_after;
u32 nj_switch_read(u32 off)
{
	CHECK(off < sizeof(r) && off % 4 == 0 && (off < 0x26008 || off > 0x26010));
	return r[off / 4];
}
void nj_switch_write(u32 off, u32 v)
{
	static const u32 not_ours[] = { 0x214, 0x110, 0x180, 0x198, 0x1b4, 0x21c00, 0x22e4c, 0x21808,
		0x1106c, 0x15040 };
	static const u32 words[8] = { [1] = 1, [4] = 2, [5] = 3 };
	u32 i, kind = v & 7, row = v >> 9 & 0xfff;

	for (i = 0; i < ARRAY_SIZE(not_ours); i++)
		CHECK(off != not_ours[i]);
	CHECK(off < sizeof(r) && off % 4 == 0);
	CHECK(off < 0x700000 || off >= 0xf02000 || (off >= 0x706400 && off < 0x706500));
	/* OMCI: T-CONT 16 with its queue 64 and flow 64 */
	CHECK(off != 0xf023e0 && off != 0xf02144 && off != 0x706500 && off != 0xf02138);
	/* Only the way from the PON port to the CPU port, never back */
	if (off == 0x27004)
		CHECK(((r[off / 4] ^ v) & ~0x7f8u) == 0);
	writes++;
	if (off == 0xf023e4)
		CHECK(v & BIT(16));
	if (off == 0xf020e4)
		v &= ~BIT(0);
	if (off == 0x12000 && (v & BIT(31))) {
		CHECK((v & 0x78) == 0x18 && words[kind]);
		table_writes++;
		if (fail_after && !--fail_after)
			stuck = true;
		if (!stuck)
			for (i = 0; i < words[kind]; i++)
				rows[kind][row][i] = r[0x12008 / 4 + words[kind] - 1 - i];
	}
	r[off / 4] = v;
}
void nj_switch_update(u32 off, u32 m, u32 v) { nj_switch_write(off, (nj_switch_read(off) & ~m) | (v & m)); }
int nj_switch_wait(u32 off, u32 m, u32 want, unsigned int d, unsigned int t, u32 *last)
{
	(void)d; (void)t;
	if (last)
		*last = r[off / 4];
	return off == 0x12004 && stuck ? -ETIMEDOUT : (r[off / 4] & m) == want ? 0 : -ETIMEDOUT;
}
bool nj_switch_ready(void) { return true; }

#include "../../kernel/overlay/drivers/net/ethernet/nijika/switch_tbl.c"
#include "../../kernel/overlay/drivers/net/ethernet/nijika/switch_cf.c"
#include "../../kernel/overlay/drivers/net/ethernet/nijika/switch_qos.c"
#include "../../kernel/overlay/drivers/net/ethernet/nijika/bridge.c"

static u32 cpu_role;
static u32 cpu_control;
static u32 scan_role, role_calls;
void nj_ponnet_role(u16 vlan, u8 flow, u8 control)
{
	/* The device takes frames only while all else is ready */
	if (vlan)
		CHECK(r[0x27004 / 4] & 8);
	cpu_role = vlan ? (u32)flow << 16 | vlan : 0;
	cpu_control = control;
	role_calls++;
}

void nj_ponnet_scan(u16 vlan, u8 flow)
{
	if (vlan)
		CHECK(r[0x27004 / 4] & 8);
	scan_role = vlan ? (u32)flow << 16 | vlan : 0;
}

/* gpon.c */
static u32 mac = 1, ports;
static struct { u16 gem; u8 type; } cam[64];
static int tconts[] = { 257, -1, 300, -1, -1, -1, -1, -1, -1, 400 };
u32 nj_gpon_ready(void) { return mac; }
int nj_gpon_tcont(u16 a)
{
	int i;

	for (i = 0; i < (int)ARRAY_SIZE(tconts); i++)
		if (tconts[i] == a)
			return i;
	return -1;
}
int nj_gpon_data_port(unsigned int row, u16 gem, u8 type)
{
	unsigned int i;

	CHECK(row < 64);
	ports++;
	cam[row].gem = gem;
	cam[row].type = type;
	for (i = 0; i < 64; i++)
		CHECK(i == row || !type || !cam[i].type || cam[i].gem != gem);
	return 0;
}

/* ---- the switch as the page describes it */

struct fr { bool down; int stag, ctag, vid, pri; u16 type; };	/* stag, ctag: has one */
struct res { bool hit; int flow, to, ctag, vid, pri, stag; };

static struct res classify(struct fr f)
{
	struct res x = { 0 };
	u32 key = (f.down ? BIT(31) : 0) | (f.ctag ? (u32)f.vid << 11 | (u32)f.pri << 8 : 0) |
		  (f.stag ? BIT(4) : 0) | (f.ctag ? BIT(3) : 0);	/* port 0 */
	u32 row, layout1 = 256 - (r[0x1600c / 4] >> 5 & 0xff);

	x.ctag = f.ctag; x.vid = f.vid; x.pri = f.pri; x.stag = f.stag; x.flow = -1;
	for (row = 0; row < 256; row++) {
		u32 *rule = rows[4][256 + row], *mask = rows[4][row], *a = rows[5][row];

		if (!(rule[0] & BIT(16)))
			continue;
		CHECK(!(rule[1] & mask[1]));
		if ((key & rule[1]) != rule[1] || (~key & mask[1]) != mask[1])
			continue;
		if (row >= layout1 && ((f.type & rule[0] & 0xffff) != (rule[0] & 0xffff) ||
				       (~f.type & mask[0] & 0xffff) != (mask[0] & 0xffff)))
			continue;
		CHECK(row >= layout1 || !((rule[0] | mask[0]) & 0xffff));
		x.hit = true;
		switch (a[1] >> 1 & 3) {
		case 1:
			if (a[1] >> 18 & 7)
				x.vid = a[1] >> 3 & 0xfff;
			if (a[1] >> 21 & 7)
				x.pri = a[1] >> 15 & 7;
			x.ctag = 1;
			break;
		case 2: x.ctag = 0; break;
		}
		if ((a[2] & 7) == 3)
			x.stag = 0;
		if (f.down)
			x.to = (a[1] & 1) << 1 | a[2] >> 31, x.to = x.to == 3 ? (int)(a[2] >> 27 & 15) : -1;
		else if (a[2] & BIT(23))
			x.flow = a[2] >> 24 & 0x7f;
		return x;
	}
	return x;
}
static int queue_of(int flow)
{
	if (!(r[0xf0213c / 4 + flow / 32] >> (flow % 32) & 1))
		return -1;
	return r[0xf020f8 / 4 + flow / 4] >> (flow % 4 * 7) & 0x7f;
}
/* The T-CONT that serves a queue: on, and the queue in its mask */
static int tcont_of(int queue)
{
	int t, found = -1;

	for (t = queue / 32 * 8; t < queue / 32 * 8 + 8; t++)
		if ((r[0xf023a0 / 4 + t] >> (queue % 32) & 1) && (r[0xf023e4 / 4] >> t & 1)) {
			CHECK(found < 0);
			found = t;
		}
	return found;
}

#define UP(...) classify((struct fr){ .down = false, __VA_ARGS__ })
#define DOWN(...) classify((struct fr){ .down = true, __VA_ARGS__ })
#define KEEP_ALL .vid = -1, .pri = -1

int main(void)
{
	static struct nj_bridge lab = {
		.queues = 1, .ups = 1, .downs = 2, .rules = 4,
		.queue = { { 257, 0 } }, .up = { { 257, 0 } }, .down = { { 257, 0 }, { 4095, 1 } },
		.rule = {
			{ .ctag = NJ_TAG_NO, KEEP_ALL }, { .down = 1, .ctag = NJ_TAG_NO, KEEP_ALL },
			{ .ctag = NJ_TAG_YES, .stag = NJ_TAG_ANY, KEEP_ALL },
			{ .down = 1, .ctag = NJ_TAG_YES, .stag = NJ_TAG_ANY, KEEP_ALL } },
	};
	static struct nj_bridge vlan = {
		.queues = 3, .ups = 2, .downs = 2, .rules = 7,
		.queue = { { 300, 4 }, { 300, 0 }, { 400, 0 } },
		.up = { { 1001, 1 }, { 1002, 2 } }, .down = { { 1001, 0 }, { 1002, 0 } },
		.rule = {
			{ .ctag = NJ_TAG_NO, KEEP_ALL, .c_op = NJ_OP_SET, .c_vid = 500, .c_pri = 0 },
			{ .down = 1, .ctag = NJ_TAG_YES, .vid = 500, .pri = -1, .c_op = NJ_OP_REMOVE },
			{ .ctag = NJ_TAG_YES, .vid = 7, .pri = 5, .c_op = NJ_OP_SET, .c_vid = 400,
			  .c_pri = -1, .up = 1 },
			{ .down = 1, .ctag = NJ_TAG_YES, .vid = 400, .pri = -1, .c_op = NJ_OP_SET,
			  .c_vid = 7, .c_pri = 5 },
			{ .ctag = NJ_TAG_NO, KEEP_ALL, .ethertype = 0x8863, .c_op = NJ_OP_SET,
			  .c_vid = 9, .c_pri = 1 },
			{ .ctag = NJ_TAG_YES, .vid = 209, .pri = -1, .up = 1 },
			{ .down = 1, .ctag = NJ_TAG_YES, .vid = 209, .pri = -1 } },
	};
	struct nj_bridge b;
	struct res x;
	u32 n, i;

	init();
	/* As the start of the switch leaves it: random rows were cleared, layout 2 from row 128 */
	r[0x1600c / 4] = 0x1000;
	r[0xf02458 / 4] = 0x960082;
	r[0xf023e4 / 4] = BIT(16);
	r[0x17000 / 4] = 0x600bb8;

	mac = 0;
	CHECK(nj_bridge_set(&lab) == -EAGAIN && writes == 0);
	mac = 1;

	/* ---- everything as it is, one GEM port */
	CHECK(nj_bridge_set(&lab) == 0);
	CHECK((r[0x1600c / 4] & 0x1fff) == 0x1009 && r[0x13008 / 4] == 0x18 && r[0x17000 / 4] == 0x400bb8);
	x = UP(0);
	CHECK(x.hit && x.flow == 0 && !x.ctag);
	CHECK(queue_of(0) >= 0 && tcont_of(queue_of(0)) == 0 && r[0x706400 / 4] == 257);
	for (i = 0; i < 4096; i += 13) {
		x = UP(.ctag = 1, .vid = i, .pri = i & 7);
		CHECK(x.flow == 0 && x.ctag && x.vid == (int)i && x.pri == (int)(i & 7));
		x = DOWN(.ctag = 1, .vid = i, .pri = i & 7);
		CHECK(x.to == 1 && x.ctag && x.vid == (int)i);
		if (i >= 2 && i < 4095)
			CHECK(rows[1][i][0] == 0x05);
	}
	x = DOWN(0);
	CHECK(x.to == 1 && !x.ctag);
	CHECK(cam[0].gem == 257 && cam[0].type == 2 && cam[1].gem == 4095 && cam[1].type == 3);
	CHECK(r[0xf02454 / 4] == (7904 << 16 | 7744));
	CHECK((r[0xf0229c / 4 + queue_of(0)] & 0x3ffff) == 0x3ffff);

	/* The same again writes nothing */
	n = writes;
	CHECK(nj_bridge_set(&lab) == 0 && writes == n && ports == 2);

	/* ---- another one: tags, two T-CONTs, an EtherType */
	CHECK(nj_bridge_set(&vlan) == 0);
	x = UP(.type = 0x0800);
	CHECK(x.flow == 0 && x.ctag && x.vid == 500 && x.pri == 0);
	x = DOWN(.ctag = 1, .vid = 500, .pri = 3);
	CHECK(x.to == 1 && !x.ctag);
	x = UP(.ctag = 1, .vid = 7, .pri = 5);
	CHECK(x.flow == 1 && x.vid == 400 && x.pri == 5);
	CHECK(UP(.ctag = 1, .vid = 7, .pri = 4).flow == -1);
	x = DOWN(.ctag = 1, .vid = 400, .pri = 1);
	CHECK(x.to == 1 && x.vid == 7 && x.pri == 5);
	x = UP(.ctag = 1, .vid = 209, .pri = 2);
	CHECK(x.flow == 1 && x.vid == 209 && x.pri == 2);
	CHECK(UP(.ctag = 1, .vid = 10, .pri = 0).flow == -1);
	CHECK(rows[1][500][0] == 0x15 && rows[1][209][0] == 0x05 && rows[1][10][0] == 0);
	CHECK(tcont_of(queue_of(0)) == 2 && tcont_of(queue_of(1)) == 9 && queue_of(1) >= 32);
	CHECK((r[0xf023e8 / 4] & 3) == 1 && (r[0xf023f8 / 4] & 0xfffff) == (4 | 1 << 10));
	CHECK(queue_of(0) == 1 && !(r[0xf023e4 / 4] & 1));
	CHECK(r[0xf02454 / 4] == ((7904 - 150) << 16 | (7744 - 150)));

	/* The EtherType rule stands before the general one: it must be found */
	b = vlan;
	b.rule[0] = vlan.rule[4]; b.rule[4] = vlan.rule[0];
	CHECK(nj_bridge_set(&b) == 0);
	x = UP(.type = 0x8863);
	CHECK(x.vid == 9 && x.pri == 1);
	CHECK(UP(.type = 0x8864).vid == 500 && UP(.type = 0x0800).vid == 500);

	/* One rule more: only its row and its VLAN are written */
	b.rule[b.rules++] = (struct nj_rule){ .ctag = NJ_TAG_YES, .vid = 77, .pri = -1 };
	n = table_writes;
	CHECK(nj_bridge_set(&b) == 0 && table_writes == n + 4);
	CHECK(UP(.ctag = 1, .vid = 77).flow == 0);

	/* ---- an Alloc-ID that did not come yet: the rest works */
	tconts[9] = -1;
	CHECK(nj_bridge_set(&vlan) == 1);
	CHECK(queue_of(1) == -1 && UP(0).flow == 0 && UP(.ctag = 1, .vid = 209).flow == -1);
	CHECK(!(r[0xf023e4 / 4] & BIT(9)));
	tconts[4] = 400;
	CHECK(nj_bridge_set(&vlan) == 0 && tcont_of(queue_of(1)) == 4);
	CHECK(UP(.ctag = 1, .vid = 209).flow == 1);

	/* ---- the MAC started again: GEM ports are gone, rules are not */
	memset(cam, 0, sizeof(cam));
	r[0x706400 / 4] = r[0x706404 / 4] = 0;
	mac = 2;
	n = table_writes;
	CHECK(nj_bridge_set(&vlan) == 0 && table_writes == n);
	CHECK(cam[0].gem == 1001 && cam[1].gem == 1002 && r[0x706400 / 4] == 1001 &&
	      r[0x706404 / 4] == 1002 && queue_of(1) >= 0);

	/* ---- a write fails in the middle, the next call repairs it */
	fail_after = 20;
	CHECK(nj_bridge_set(&lab) == -ETIMEDOUT);
	stuck = false;
	CHECK(nj_bridge_set(&lab) == 0);
	CHECK(UP(.ctag = 1, .vid = 10).flow == 0 && UP(0).flow == 0 && !UP(0).ctag);
	CHECK(DOWN(.ctag = 1, .vid = 500).ctag && rows[1][500][0] == 0x05 && rows[1][10][0] == 0x05);
	for (i = 64; i < 255; i++)
		CHECK((i > 64 && i < 69) == !!(rows[4][256 + i][0] & BIT(16)));
	CHECK(cam[0].gem == 257 && !cam[2].type && queue_of(1) == -1);

	/* ---- nothing: all off, the OMCI queue stays on */
	memset(&b, 0, sizeof(b));
	CHECK(nj_bridge_set(&b) == 0);
	CHECK(UP(0).flow == -1 && UP(.ctag = 1, .vid = 10).flow == -1 && queue_of(0) == -1);
	CHECK(!cam[0].type && !cam[1].type && r[0xf023e4 / 4] == BIT(16));
	CHECK(rows[1][10][0] == 0 && rows[1][0][0] == 0xff);

	/* ---- one VID is discarded, any other passes */
	b = lab;
	b.rule[4] = b.rule[3]; b.rule[3] = b.rule[2]; b.rules = 5;
	b.rule[2] = (struct nj_rule){ .ctag = NJ_TAG_YES, .vid = 600, .pri = -1, .up = NJ_NO_FLOW };
	CHECK(nj_bridge_set(&b) == 0);
	x = UP(.ctag = 1, .vid = 600, .pri = 3);
	CHECK(x.hit && x.flow == -1 && UP(.ctag = 1, .vid = 601).flow == 0 && UP(0).flow == 0);

	/* ---- PPPoE on the unit: one VLAN to the CPU, the others as before */
	CHECK(!(r[0x27004 / 4] & 8) && !cpu_role);
	b = lab;
	b.cpu_vlan = 500; b.cpu_up = 0;
	CHECK(nj_bridge_set(&b) == 0 && cpu_role == 500 && (r[0x27004 / 4] & 0x7f8) == 0x7f8);
	/* LCP: the same GEM port and T-CONT, a strict queue that goes before the one of the data */
	CHECK(cpu_control == 31 && queue_of(0) == 0 && queue_of(31) == 1);
	CHECK(r[0x706400 / 4 + 31] == r[0x706400 / 4] && tcont_of(1) == tcont_of(0));
	CHECK(!(r[0xf023e8 / 4] >> 1 & 1));
	x = DOWN(.ctag = 1, .vid = 500, .pri = 6);
	CHECK(x.to == 8 && x.ctag && x.vid == 500);
	CHECK(DOWN(.ctag = 1, .vid = 501).to == 1);
	CHECK(DOWN(0).to == 0 && UP(0).flow == -1);	/* no tag: the router and this unit only */
	CHECK(UP(.ctag = 1, .vid = 500).flow == -1 && UP(.ctag = 1, .vid = 400).flow == 0);
	CHECK(rows[1][500][0] == 0x3f80d && rows[1][400][0] == 0x05);
	tconts[0] = -1;		/* its flow is off: closed again */
	CHECK(nj_bridge_set(&b) == 1 && !cpu_role && !(r[0x27004 / 4] & 8));
	tconts[0] = 257;
	CHECK(nj_bridge_set(&b) == 0 && cpu_role == 500);
	CHECK(nj_bridge_set(&lab) == 0 && !cpu_role && !(r[0x27004 / 4] & 8) && queue_of(31) == -1);
	CHECK(DOWN(.ctag = 1, .vid = 500).to == 1 && UP(.ctag = 1, .vid = 500).flow == 0);
	CHECK(DOWN(0).to == 1 && UP(0).flow == 0);

	/* ---- a search on another VLAN, beside the session: its role and the other rules stay */
	b = lab; b.cpu_vlan = 500; b.cpu_up = 0;
	CHECK(nj_bridge_set(&b) == 0 && cpu_role == 500);
	{
		u32 calls_before = role_calls, before;

		b.scan_vlan = 400; b.scan_up = 0; before = writes;
		CHECK(nj_bridge_set(&b) == 0 && scan_role == 400 && cpu_role == 500 && role_calls == calls_before);
		CHECK(writes - before < 60);	/* one rule and one VLAN */
		CHECK(DOWN(.ctag = 1, .vid = 400).to == 9 && DOWN(.ctag = 1, .vid = 400).ctag);	/* the host port has it too */
		CHECK(DOWN(.ctag = 1, .vid = 500, .pri = 6).to == 8 && DOWN(.ctag = 1, .vid = 501).to == 1 && DOWN(0).to == 0);
		CHECK(UP(.ctag = 1, .vid = 400).flow == 0 && rows[1][400][0] == 0x3f80d);
		b.scan_vlan = 209;
		CHECK(nj_bridge_set(&b) == 0 && scan_role == 209 && role_calls == calls_before);
		CHECK(DOWN(.ctag = 1, .vid = 400).to == 1 && DOWN(.ctag = 1, .vid = 209).to == 9 && rows[1][400][0] == 0x05);
		b.scan_vlan = 0;
		CHECK(nj_bridge_set(&b) == 0 && !scan_role && cpu_role == 500 && role_calls == calls_before && (r[0x27004 / 4] & 8));
		CHECK(DOWN(.ctag = 1, .vid = 209).to == 1);
	}
	/* The end of the session leaves the way open for the search, and the search closes it */
	b.scan_vlan = 209; CHECK(nj_bridge_set(&b) == 0);
	b.cpu_vlan = 0; CHECK(nj_bridge_set(&b) == 0 && !cpu_role && scan_role == 209 && (r[0x27004 / 4] & 8));
	CHECK(nj_bridge_set(&lab) == 0 && !scan_role && !(r[0x27004 / 4] & 8));
	/* A rule that takes the tag away: the host port must not get the frame with it */
	b = lab; b.scan_vlan = 209;
	memmove(&b.rule[1], &b.rule[0], b.rules * sizeof(b.rule[0])); b.rules++;
	b.rule[0] = (struct nj_rule){ .down = 1, .ctag = NJ_TAG_YES, .vid = 209, .pri = -1, .c_op = NJ_OP_REMOVE };
	CHECK(nj_bridge_set(&b) == 0 && DOWN(.ctag = 1, .vid = 209).to == 8);
	b.scan_vlan = 0; CHECK(nj_bridge_set(&b) == 0);
	x = DOWN(.ctag = 1, .vid = 209);
	CHECK(x.to == 1 && !x.ctag);
	CHECK(nj_bridge_set(&lab) == 0);

	/* ---- lists that make no sense do nothing */
	n = writes;
	b = lab; b.rules = NJ_BRIDGE_RULES + 1; CHECK(nj_bridge_set(&b) == -EINVAL);
	b = lab; b.cpu_vlan = 500; b.cpu_up = 1; CHECK(nj_bridge_set(&b) == -EINVAL);
	b = lab; b.scan_vlan = 500; b.scan_up = 1; CHECK(nj_bridge_set(&b) == -EINVAL);
	b = lab; b.cpu_vlan = b.scan_vlan = 500; CHECK(nj_bridge_set(&b) == -EINVAL);
	b = lab; b.rule[0].up = 1; CHECK(nj_bridge_set(&b) == -EINVAL);
	b = lab; b.up[0].queue = 1; CHECK(nj_bridge_set(&b) == -EINVAL);
	b = lab; b.up[0].gem = 4096; CHECK(nj_bridge_set(&b) == -EINVAL);
	b = vlan; b.rule[0].c_vid = 4095; CHECK(nj_bridge_set(&b) == -EINVAL);
	b = vlan; b.rule[4].ctag = NJ_TAG_YES; CHECK(nj_bridge_set(&b) == -EINVAL);
	CHECK(writes == n);

	klog[0] = 0;
	CHECK(nj_bridge_set(&vlan) == 0);
	klog[0] = 0;
	bridge_show(NULL, NULL);
	CHECK(strstr(klog, "up 1 gem 1002 queue 2\n") && strstr(klog, "vlan 500 0x15\n"));
	return failures != 0;
}
