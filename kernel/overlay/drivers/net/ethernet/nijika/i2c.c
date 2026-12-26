// SPDX-FileCopyrightText: 2026 Andre Ziviani
// SPDX-License-Identifier: GPL-2.0-or-later
// Source: https://github.com/AndreZiviani/odi-oss, kernel/extra/drivers/net/ethernet/odi/odi_i2c.c,
// commit 6aa8212479e2f3312003a5075f4791d95570694a.
// Changed for Nijika Luna, 2026-12-26: names, own access to the registers, no code for a build on the PC.
/*
 * i2c.c -- see i2c.h.
 */
#include <linux/errno.h>
#include <linux/mutex.h>
#include <linux/printk.h>
#include <linux/ratelimit.h>

#include "i2c.h"
#include "switch.h"

static DEFINE_MUTEX(nj_i2c_lock);

/* Waits for IN_PROGRESS to clear: 0, -ENXIO when the device did not
 * acknowledge, -ETIMEDOUT. *last_cmd is the last I2C_CMD value read, for
 * the failure log. One byte at the bus speed takes on the order of 100 us,
 * so the bound is time, not reads: NJ_I2C_POLL_US in steps of
 * NJ_I2C_POLL_DELAY_US.
 */
static int nj_i2c_poll_done(uint32_t *last_cmd)
{
	int rc = nj_switch_wait(NJ_I2C_CMD, NJ_I2C_CMD_IN_PROGRESS, 0,
			      NJ_I2C_POLL_DELAY_US, NJ_I2C_POLL_US, last_cmd);

	if (rc)
		return -ETIMEDOUT;
	return (*last_cmd & NJ_I2C_CMD_NOT_ACKED) ? -ENXIO : 0;
}

/* Starts the transaction already set up and waits for it; a failure is
 * logged, rate limited.
 */
static int nj_i2c_start(uint32_t sel, uint32_t addr, uint32_t cmd)
{
	uint32_t cmd_val;
	int rc;

	nj_switch_write(NJ_I2C_CMD, cmd);
	rc = nj_i2c_poll_done(&cmd_val);
	if (rc == -ENXIO)
		pr_info_ratelimited("nijika-i2c: nack sel=0x%08x addr=0x%08x cmd=0x%08x\n",
				    sel, addr, cmd_val);
	else if (rc)
		pr_info_ratelimited("nijika-i2c: poll timeout sel=0x%08x addr=0x%08x cmd=0x%08x\n",
				    sel, addr, cmd_val);
	return rc;
}

int nj_i2c_read_bytes(uint32_t sel, uint32_t addr, uint8_t *out, unsigned int n)
{
	unsigned int i;
	int rc = 0;

	if (n == 0)
		return 0;
	/* I2C_BYTE_ADDR is one byte wide on this bus (memory-address width
	 * code 0): a run past byte 255 has no next address to go to.
	 */
	if (addr > 0xffU || n > 0x100U - addr)
		return -EINVAL;

	/* Every byte is five steps on one controller, and the controller keeps
	 * no per-caller state: a second reader (the exporter DDM poll against
	 * an i2cdump on /dev/i2c-0, say) interleaved between them gets
	 * bytes meant for the other caller. nj_i2c_lock holds
	 * the whole run, all n bytes, so a multi-byte field is also read in
	 * one piece. Process context only: the poll busy-waits in udelay()
	 * steps under a mutex, never under a spinlock.
	 */
	mutex_lock(&nj_i2c_lock);
	for (i = 0; i < n; i++) {
		uint32_t a = addr + i;

		/* Setup writes, in the capture's own order: re-assert the
		 * device select, then the target byte address. The capture
		 * reads each register before writing it (the old value is
		 * never used for anything); reproduced here for the same
		 * transaction shape, discarded the same way.
		 */
		(void)nj_switch_read(NJ_I2C_MASTER_SETUP);
		nj_switch_write(NJ_I2C_MASTER_SETUP, sel);
		(void)nj_switch_read(NJ_I2C_BYTE_ADDR);
		nj_switch_write(NJ_I2C_BYTE_ADDR, a);

		/* Start: START set, WRITE clear -- a read. */
		rc = nj_i2c_start(sel, a, NJ_I2C_CMD_START);
		if (rc != 0)
			break;

		out[i] = (uint8_t)(nj_switch_read(NJ_I2C_READ_DATA) & 0xffU);
	}
	mutex_unlock(&nj_i2c_lock);
	return rc;
}

int nj_i2c_write_byte(uint32_t sel, uint32_t addr, uint8_t val)
{
	int rc;

	if (sel != NJ_I2C_SEL_A2 || addr != NJ_I2C_A2_PAGE_SELECT)
		return -EPERM;

	mutex_lock(&nj_i2c_lock);
	nj_switch_write(NJ_I2C_MASTER_SETUP, sel);
	nj_switch_write(NJ_I2C_WRITE_DATA, val);
	nj_switch_write(NJ_I2C_BYTE_ADDR, addr);
	/* Start: START and WRITE set. */
	rc = nj_i2c_start(sel, addr, NJ_I2C_CMD_START | NJ_I2C_CMD_WRITE);
	mutex_unlock(&nj_i2c_lock);
	return rc;
}
