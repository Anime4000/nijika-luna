// SPDX-License-Identifier: GPL-2.0-only
// SPDX-FileCopyrightText: 2026 Anime4000, ryukura (https://github.com/ryukora)
/*
 * Lab tool for the routing engine: one table entry, classifier row, address or register for
 * each line written to /proc/nijika_l34_lab. Only for a test kernel, NIJIKA_L34_LAB is off in
 * the image. Facts: docs/hw/l34.md
 *
 *   t <type> <entry> <word 0> [...]	entry of an engine table, up to 5 words
 *   u <type> <entry>	reads 5 words of one
 *   c <row> <up: 0 or 1> <rule 2 words> <mask 2 words> <action 3 words>	first word on top
 *   l <MAC> <port>	static address in the L2 table
 *   r <offset> <mask> <value>	one of the registers below
 *   g <offset>		reads one of them
 *   a <entry> <ones 5 words> <zeros 5 words> <action 3 words>	ACL, first word on top
 * A read of the file gives the last result.
 */
#include <linux/errno.h>
#include <linux/etherdevice.h>
#include <linux/init.h>
#include <linux/kernel.h>
#include <linux/mutex.h>
#include <linux/proc_fs.h>
#include <linux/seq_file.h>
#include <linux/string.h>
#include <linux/uaccess.h>

#include "switch.h"
#include "switch_dal.h"

#define L34_COMMAND	0x800100
#define L34_WRITE	(1U << 24)
#define L34_BUSY	(3U << 24)
#define L34_DATA_OUT	0x80011c
#define L34_READ	(1U << 25)
#define L34_DATA_IN	0x800108

static DEFINE_MUTEX(lock);
static char last[128];

static bool known(u32 off)
{
	static const u32 regs[] = { 0x01106c, 0x800010, 0x80002c, 0x800104, 0x800200,
				    0x1600c, 0x1300c, 0x13010, 0x27000, 0x27004, 0x17000,
				    0x15040, 0x15044 };
	unsigned int i;

	for (i = 0; i < ARRAY_SIZE(regs); i++)
		if (off == regs[i])
			return true;
	return !(off % 4) && ((off >= 0x16038 && off < 0x16138) || (off >= 0x800204 && off < 0x800294) ||
			      (off >= 0x15008 && off < 0x15040) || (off >= 0x15048 && off < 0x15068) ||
			      (off >= 0x23144 && off < 0x23164) || (off >= 0x32600 && off < 0x32680) ||
			      /* buffers, docs/hw/bridge.md */
			      (off >= 0x230dc && off <= 0x230f4) || off == 0x2311c || off == 0x198 || off == 0x23120 ||
			      (off >= 0x2d038 && off < 0x2d0b8) || (off >= 0xf02450 && off <= 0xf02458) ||
			      off == 0xf020e0 || off == 0xf020e8 || off == 0xf020ec);
}

static int table(u32 type, u32 entry, const u32 *w, int words)
{
	int i;

	if (type > 15 || entry > 4095 || words < 1)
		return -EINVAL;
	if (nj_switch_wait(L34_COMMAND, L34_BUSY, 0, 1, 2000, NULL))
		return -EBUSY;
	for (i = 0; i < words; i++)
		nj_switch_write(L34_DATA_OUT + 4U * (u32)i, w[i]);
	nj_switch_write(L34_COMMAND, L34_WRITE | type << 16 | entry);
	if (!nj_switch_wait(L34_COMMAND, L34_WRITE, 0, 1, 2000, NULL))
		return 0;
	nj_switch_write(L34_COMMAND, 0);
	return -ETIMEDOUT;
}

static int table_read(u32 type, u32 entry)
{
	u32 w[5];
	int i;

	if (type > 15 || entry > 4095)
		return -EINVAL;
	if (nj_switch_wait(L34_COMMAND, L34_BUSY, 0, 1, 2000, NULL))
		return -EBUSY;
	nj_switch_write(L34_COMMAND, L34_READ | type << 16 | entry);
	if (nj_switch_wait(L34_COMMAND, L34_READ, 0, 1, 2000, NULL)) {
		nj_switch_write(L34_COMMAND, 0);	/* a table that does not exist */
		return -ETIMEDOUT;
	}
	for (i = 0; i < 5; i++)
		w[i] = nj_switch_read(L34_DATA_IN + 4U * (u32)i);
	snprintf(last, sizeof(last), "%08x %08x %08x %08x %08x\n", w[0], w[1], w[2], w[3], w[4]);
	return 0;
}

/* The engine picks the place from the MAC address. Static, used by ARP, valid. */
static int address(const u8 *mac, u32 port)
{
	u32 w[3], status;
	int rc;

	w[0] = (u32)mac[2] << 24 | (u32)mac[3] << 16 | (u32)mac[4] << 8 | mac[5];
	w[1] = (u32)mac[0] << 8 | mac[1] | 1U << 30;
	w[2] = port << 1 | 1U << 3 | 1U << 9 | 1U << 13;
	for (rc = 0; rc < 3; rc++)
		nj_switch_write(NJ_SW_TABLE_WRITE_WORD(rc), w[rc]);
	nj_switch_write(NJ_SW_TABLE_CMD_OFF, NJ_SW_TABLE_CMD_START | NJ_SW_TABLE_CMD_IS_WRITE);
	rc = nj_switch_wait(NJ_SW_TABLE_STATUS_OFF, NJ_SW_TABLE_STATUS_IN_PROGRESS, 0, 1, 2000,
			    &status);
	if (rc)
		return rc;
	snprintf(last, sizeof(last), "status 0x%08x index %u\n", status,
		 (status & 0x3ff) | (status & 1U << 10));
	return status & 1U << 12 ? 0 : -ENOSPC;
}

static int row(u32 nr, u32 up, const u32 *w)
{
	struct nj_sw_cf_entry e = {
		.rule = { w[0], w[1] }, .mask = { w[2], w[3] }, .action = { w[4], w[5], w[6] },
		.used = 1, .is_us = !!up,
	};

	if (nr > NJ_SW_CF_LAST_ROW)
		return -EINVAL;
	return w[0] | w[1] ? nj_sw_cf_write(nr, &e, true) : nj_sw_cf_del(nr, !!up);
}

static int acl(u32 entry, const u32 *w)
{
	static const u32 none[5];
	int rc;

	if (entry > 7)
		return -EINVAL;
	rc = nj_table_write(NJ_SW_TBL_ACL_ONES, entry, none, 5);
	if (!rc)
		rc = nj_table_write(NJ_SW_TBL_ACL_ACTION, entry, w + 10, 3);
	if (!rc)
		rc = nj_table_write(NJ_SW_TBL_ACL_ZEROS, entry, w + 5, 5);
	return rc ? rc : nj_table_write(NJ_SW_TBL_ACL_ONES, entry, w, 5);
}

static int run(const char *s)
{
	u32 a, b, w[13];
	u8 mac[ETH_ALEN];
	int n;

	if (sscanf(s, "u %u %u", &a, &b) == 2)
		return table_read(a, b);
	n = sscanf(s, "t %u %u %x %x %x %x %x", &a, &b, &w[0], &w[1], &w[2], &w[3], &w[4]);
	if (n > 2)
		return table(a, b, w, n - 2);
	if (sscanf(s, "c %u %u %x %x %x %x %x %x %x", &a, &b, &w[0], &w[1], &w[2], &w[3], &w[4],
		   &w[5], &w[6]) == 9)
		return row(a, b, w);
	if (sscanf(s, "a %u %x %x %x %x %x %x %x %x %x %x %x %x %x", &a, &w[0], &w[1], &w[2], &w[3],
		   &w[4], &w[5], &w[6], &w[7], &w[8], &w[9], &w[10], &w[11], &w[12]) == 14)
		return acl(a, w);
	if (sscanf(s, "l %hhx:%hhx:%hhx:%hhx:%hhx:%hhx %u", &mac[0], &mac[1], &mac[2], &mac[3],
		   &mac[4], &mac[5], &a) == 7 && a < 4)
		return address(mac, a);
	if (sscanf(s, "r %x %x %x", &a, &w[0], &w[1]) == 3 && known(a)) {
		nj_switch_update(a, w[0], w[1]);
		snprintf(last, sizeof(last), "0x%08x\n", nj_switch_read(a));
		return 0;
	}
	if (sscanf(s, "g %x", &a) == 1 && known(a)) {
		snprintf(last, sizeof(last), "0x%08x\n", nj_switch_read(a));
		return 0;
	}
	return -EINVAL;
}

static ssize_t lab_write(struct file *f, const char __user *from, size_t n, loff_t *pos)
{
	char line[160];
	int rc;

	if (n >= sizeof(line))
		return -EINVAL;
	if (copy_from_user(line, from, n))
		return -EFAULT;
	line[n] = 0;
	mutex_lock(&lock);
	strscpy(last, "done\n", sizeof(last));
	rc = run(line);
	if (rc)
		snprintf(last, sizeof(last), "error %d\n", rc);
	mutex_unlock(&lock);
	return rc ? rc : (ssize_t)n;
}

static int lab_show(struct seq_file *s, void *v)
{
	seq_puts(s, last);
	return 0;
}

static int lab_open(struct inode *i, struct file *f)
{
	return single_open(f, lab_show, NULL);
}

static const struct proc_ops lab_ops = {
	.proc_open = lab_open,
	.proc_read = seq_read,
	.proc_lseek = seq_lseek,
	.proc_release = single_release,
	.proc_write = lab_write,
};

static int __init lab_init(void)
{
	if (!nj_switch_ready())
		return -ENODEV;
	pr_warn("nijika-l34: the lab tool is in this kernel\n");
	proc_create("nijika_l34_lab", 0600, NULL, &lab_ops);
	return 0;
}
device_initcall(lab_init);
