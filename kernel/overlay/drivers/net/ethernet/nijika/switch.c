// SPDX-License-Identifier: GPL-2.0-only
// SPDX-FileCopyrightText: 2026 Anime4000, ryukura (https://github.com/ryukora)
/*
 * Switch core of the RTL9602C: access and start. Facts: docs/hw/switch.md.
 *
 * The start is the recorded register sequence of the stock firmware, taken from ODI
 * OSS (kernel/tables, with its notices). This file only plays it. It is built in, so
 * the host port works without the rootfs.
 */
#include <linux/delay.h>
#include <linux/errno.h>
#include <linux/init.h>
#include <linux/io.h>
#include <linux/iopoll.h>
#include <linux/kernel.h>

#include "switch.h"

#define SWITCH_BASE	0x1b000000
#define SWITCH_SIZE	0xf10000
#define SOC_BASE	0x18000000
#define SOC_SIZE	0x4000

/* One row of a table goes through these */
#define TABLE_CMD	0x12000
#define TABLE_START	BIT(31)
#define TABLE_ROW(n)	((n) << 9)
#define TABLE_BY_ROW	(1 << 4)
#define TABLE_WRITE	BIT(3)
#define TABLE_FIELDS	(TABLE_START | TABLE_ROW(0xfff) | (7 << 4) | TABLE_WRITE | 7)
#define TABLE_STATUS	0x12004
#define TABLE_BUSY	BIT(13)
#define TABLE_DATA(n)	(0x12008 + 4 * (n))

/* Kind of a table, and where its rows start */
#define KIND_VLAN	1
#define KIND_CLS_MATCH	4	/* rows 0 - 255 mask, 256 - 511 rule */
#define KIND_CLS_ACTION	5
#define VLAN_ROWS	4096
#define CLS_ROWS	256
#define VLAN_ROW_START	0xf0

#define L3_CONTROL	0x1106c
#define L3_ON		BIT(0)

/* Where a port may send to, 11 bits each. Ports 2 (PON) and 3 (CPU) are in one word. */
#define ISOLATION_2_3	0x27004
#define PON_TO_CPU	(0x7f0 | BIT(3))
#define CPU_TO_PON	(BIT(2) << 11)

/* Pages of 128 bytes in use at which the switch stops to take frames, and below which it goes
 * on. The recorded start has 256 less in each. The queue to the PON fills when a host sends at
 * 2.5 Gbit/s, and then a burst of 95 full frames lost some. docs/hw/bridge.md, "Bursts up".
 * A burst meets the last two, the others must stay above them.
 */
#define PAGES(on, off)	((on) << 16 | (off))
static const struct { u32 off, val; } limits[] = {
	{ 0x2311c, PAGES(0x330, 0x324) }, { 0x23120, PAGES(0x316, 0x307) },
	{ 0x230dc, PAGES(0x300, 0x2f4) }, { 0x230e4, PAGES(0x300, 0x2f4) },
	{ 0x230e0, PAGES(0x2e6, 0x2d7) }, { 0x230e8, PAGES(0x2e6, 0x2d7) },
};

/* tools/switch-table.py makes the table */
enum { DO_REG, DO_SOC, DO_VLAN_ROW, DO_VLAN_FILL, DO_CLS_FILL };
struct step {
	u32 what;	/* bits 31:28: one of these, below: where */
	u32 val;
};
static const struct step steps[] __initconst = {
#include "switch_table.inc"
};

static void __iomem *base;
static bool ready;

u32 nj_switch_read(u32 off)
{
	if (WARN_ON_ONCE(!base || off >= SWITCH_SIZE))
		return 0;
	return __raw_readl(base + off);
}

void nj_switch_write(u32 off, u32 val)
{
	if (WARN_ON_ONCE(!base || off >= SWITCH_SIZE))
		return;
	__raw_writel(val, base + off);
}

void nj_switch_update(u32 off, u32 mask, u32 val)
{
	nj_switch_write(off, (nj_switch_read(off) & ~mask) | (val & mask));
}

int nj_switch_wait(u32 off, u32 mask, u32 want, unsigned int delay_us,
		   unsigned int timeout_us, u32 *last)
{
	u32 v;
	int ret = read_poll_timeout_atomic(nj_switch_read, v, (v & mask) == want,
					   delay_us, timeout_us, false, off);

	if (last)
		*last = v;
	return ret;
}

bool nj_switch_ready(void)
{
	return ready;
}

/* The words of a row go in from the last one to the first one. All rows here have the
 * same value in each word, or one word.
 */
static int __init table_write(u32 kind, u32 row, u32 val, int words)
{
	u32 status;
	int i;

	for (i = 0; i < words; i++)
		nj_switch_write(TABLE_DATA(i), val);
	nj_switch_update(TABLE_CMD, TABLE_FIELDS,
			 TABLE_START | TABLE_ROW(row) | TABLE_BY_ROW | TABLE_WRITE | kind);
	return read_poll_timeout_atomic(nj_switch_read, status, !(status & TABLE_BUSY),
					1, 1000, false, TABLE_STATUS);
}

static int __init vlan_fill(u32 first, u32 count)
{
	int ret = 0;

	for (; !ret && count && first < VLAN_ROWS; first++, count--)
		ret = table_write(KIND_VLAN, first, VLAN_ROW_START, 1);
	return ret;
}

static int __init cls_fill(bool actions)
{
	int ret = 0, row;

	for (row = 0; !ret && row < CLS_ROWS; row++) {
		ret = table_write(KIND_CLS_MATCH, CLS_ROWS + row, 0, 2);
		if (!ret)
			ret = table_write(KIND_CLS_MATCH, row, 0, 2);
		if (!ret && actions)
			ret = table_write(KIND_CLS_ACTION, row, 0, 3);
	}
	return ret;
}

static int __init play(void __iomem *soc)
{
	const struct step *s;
	int ret = 0;

	for (s = steps; !ret && s < steps + ARRAY_SIZE(steps); s++) {
		u32 where = s->what & GENMASK(27, 0);

		switch (s->what >> 28) {
		case DO_REG:
			/* The stock firmware reads each register before it writes it */
			nj_switch_read(where);
			nj_switch_write(where, s->val);
			break;
		case DO_SOC:
			__raw_writel(s->val, soc + where);
			break;
		case DO_VLAN_ROW:
			ret = table_write(KIND_VLAN, where, s->val, 1);
			break;
		case DO_VLAN_FILL:
			ret = vlan_fill(where, s->val);
			break;
		case DO_CLS_FILL:
			ret = cls_fill(where);
			break;
		}
	}
	return ret;
}

void nj_switch_limits(void)
{
	unsigned int i;

	for (i = 0; i < ARRAY_SIZE(limits); i++)
		nj_switch_write(limits[i].off, limits[i].val);
}

static int __init switch_init(void)
{
	void __iomem *soc = ioremap(SOC_BASE, SOC_SIZE);
	int ret;

	base = ioremap(SWITCH_BASE, SWITCH_SIZE);
	if (!base || !soc)
		return -ENOMEM;
	ret = play(soc);
	if (ret) {
		pr_err("nijika-switch: a table row was not written (%d), no network\n", ret);
		return ret;
	}
	nj_switch_limits();
	/* The tables of the routing engine have no defined content, so it is off. */
	nj_switch_update(L3_CONTROL, L3_ON, 0);
	/* Nothing from the fibre comes to the CPU, and no broadcast of the CPU goes to
	 * the fibre. OMCI does not go this way.
	 */
	nj_switch_update(ISOLATION_2_3, PON_TO_CPU | CPU_TO_PON, 0);
	ready = true;
	pr_info("nijika-switch: started, %zu steps\n", ARRAY_SIZE(steps));
	return 0;
}
device_initcall(switch_init);
