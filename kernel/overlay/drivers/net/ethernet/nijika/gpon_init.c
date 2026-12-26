// SPDX-FileCopyrightText: 2026 Andre Ziviani
// SPDX-License-Identifier: GPL-2.0-or-later
// Source: https://github.com/AndreZiviani/odi-oss, kernel/extra/drivers/net/ethernet/odi/odi_gpon_init.c,
// commit 6aa8212479e2f3312003a5075f4791d95570694a.
// Changed for Nijika Luna, 2026-12-26: names, own access to the registers and tables
// (switch.h, gpon_cam.h). The recorded table is played by gpon.c. Out: the self-test words and
// the values of the rows in the log.
/*
 * gpon_init.c -- the end of the MAC reset, and the clean of the MAC tables. After a power cut
 * they have random rows, after a reset those of the last session. Such a row answers the
 * grants of another ONU, so no activation goes on without a clean.
 *
 * Runs with the lock of gpon.c held: no sleep.
 */
#include <linux/delay.h>
#include <linux/errno.h>

#include "gpon_cam.h"
#include "gpon_hw.h"
#include "gpon_init.h"
#include "switch.h"

/* A counted loop: the number of reads says how long the reset takes. */
int nj_gpon_init_reset_wait(unsigned int *polls)
{
	unsigned int n;

	for (n = 0; n < NJ_GPON_INIT_RESET_POLLS; n++) {
		if (nj_switch_read(NJ_GPON_PONMAC_RESET_OFF) & NJ_GPON_PONMAC_RESET_RESET_COMPLETE) {
			*polls = n;
			return 0;
		}
		udelay(1);
	}
	*polls = n;
	return -ETIMEDOUT;
}

/* Rows in use of one table. A request that is not done ends the walk: the block does not
 * answer, and each further row would cost the whole limit.
 */
static int cam_count(u32 cam, unsigned int rows, unsigned int *count)
{
	unsigned int row;
	bool used;
	int rc;

	*count = 0;
	for (row = 0; row < rows; row++) {
		rc = nj_cam(cam, NJ_CAM_READ, row, 0, &used);
		if (rc)
			return rc;
		*count += used;
	}
	return 0;
}

static int tables_count(struct nj_gpon_table_count *c)
{
	unsigned int row;
	int rc = cam_count(NJ_CAM_GEM, NJ_CAM_GEM_ROWS, &c->gem);

	if (!rc)
		rc = cam_count(NJ_CAM_ALLOC, NJ_CAM_ALLOC_ROWS, &c->alloc);
	if (!rc)
		rc = cam_count(NJ_CAM_MCAST, NJ_CAM_MCAST_ROWS, &c->mcast);
	c->type = 0;
	for (row = 0; row < NJ_CAM_GEM_ROWS; row++)
		c->type += nj_switch_read(NJ_GEM_TYPE(row)) != 0;
	return rc;
}

static int cam_clear(u32 cam, unsigned int rows)
{
	unsigned int row;
	int rc = 0;

	for (row = 0; !rc && row < rows; row++)
		rc = nj_cam(cam, NJ_CAM_CLEAR, row, 0, NULL);
	return rc;
}

static int tables_clear(void)
{
	unsigned int row;
	int rc;

	for (row = 0; row < NJ_CAM_GEM_ROWS; row++)
		nj_switch_write(NJ_GEM_TYPE(row), 0);
	rc = cam_clear(NJ_CAM_GEM, NJ_CAM_GEM_ROWS);
	if (!rc)
		rc = cam_clear(NJ_CAM_ALLOC, NJ_CAM_ALLOC_ROWS);
	if (!rc)
		rc = cam_clear(NJ_CAM_MCAST, NJ_CAM_MCAST_ROWS);
	return rc;
}

int nj_gpon_init_clean_tables(struct nj_gpon_clean_report *r)
{
	const struct nj_gpon_table_count *a = &r->after;
	int rc = tables_count(&r->before);

	for (r->passes = 0; !rc && r->passes < 2;) {
		r->passes++;
		rc = tables_clear();
		if (!rc)
			rc = tables_count(&r->after);
		if (!rc && !(a->gem | a->alloc | a->mcast | a->type))
			return 0;
	}
	return rc ?: -EIO;
}
