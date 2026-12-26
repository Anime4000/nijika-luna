// SPDX-License-Identifier: GPL-2.0-only
/*
 * The routing engine of the switch: a view of its registers and tables. docs/hw/l34.md
 *
 * This file only reads. The engine stays off, as switch.c leaves it. A read of a table needs
 * the command register, which changes no table. The facts are from openwrt-rtl960xc.
 */
#include <linux/errno.h>
#include <linux/init.h>
#include <linux/kernel.h>
#include <linux/mutex.h>
#include <linux/proc_fs.h>
#include <linux/seq_file.h>

#include "switch.h"

#define L34_MASTER	0x01106c
#define L34_CONTROL	0x800010
#define L34_BINDING	0x80002c
#define L34_COMMAND	0x800100
#define L34_READ	(1U << 25)
#define L34_WRITE	(1U << 24)
#define L34_TABLE(t)	((u32)(t) << 16)
#define L34_DATA_IN	0x800108
#define L34_LOG		0x800200
#define WORDS_MAX	4

static DEFINE_MUTEX(lock);

static const struct { const char *name; u8 type, entries, words; } tables[] = {
	{ "route", 0, 16, 2 },
	{ "session", 1, 8, 1 },
	{ "nexthop", 2, 16, 1 },
	{ "interface", 3, 16, 4 },
	{ "arp", 13, 128, 2 },
};

/* The data words belong to the running command, so wait for the end of any before */
static int l34_read(u8 type, u16 entry, u32 *w, unsigned int words)
{
	unsigned int i;

	if (nj_switch_wait(L34_COMMAND, L34_READ | L34_WRITE, 0, 1, 2000, NULL))
		return -EBUSY;
	nj_switch_write(L34_COMMAND, L34_READ | L34_TABLE(type) | entry);
	if (nj_switch_wait(L34_COMMAND, L34_READ, 0, 1, 2000, NULL))
		return -ETIMEDOUT;
	for (i = 0; i < words; i++)
		w[i] = nj_switch_read(L34_DATA_IN + 4 * i);
	return 0;
}

static int show_control(struct seq_file *s, void *v)
{
	seq_printf(s, "master 0x%08x\n", nj_switch_read(L34_MASTER));
	seq_printf(s, "control 0x%08x\n", nj_switch_read(L34_CONTROL));
	seq_printf(s, "binding 0x%08x\n", nj_switch_read(L34_BINDING));
	seq_printf(s, "command 0x%08x\n", nj_switch_read(L34_COMMAND));
	seq_printf(s, "log 0x%08x\n", nj_switch_read(L34_LOG));
	return 0;
}

static int show_tables(struct seq_file *s, void *v)
{
	u32 w[WORDS_MAX];
	unsigned int t, i, n;
	int ret = 0;

	mutex_lock(&lock);
	for (t = 0; t < ARRAY_SIZE(tables) && !ret; t++) {
		for (i = 0; i < tables[t].entries && !ret; i++) {
			ret = l34_read(tables[t].type, (u16)i, w, tables[t].words);
			if (ret)
				break;
			seq_printf(s, "%s %u", tables[t].name, i);
			for (n = 0; n < tables[t].words; n++)
				seq_printf(s, " %08x", w[n]);
			seq_printf(s, "\n");
		}
	}
	mutex_unlock(&lock);
	if (ret)
		seq_printf(s, "no answer (%d)\n", ret);
	return 0;
}

static int __init l34_init(void)
{
	if (!nj_switch_ready())
		return -ENODEV;
	proc_create_single("nijika_l34", 0400, NULL, show_control);
	proc_create_single("nijika_l34_tables", 0400, NULL, show_tables);
	return 0;
}
device_initcall(l34_init);
