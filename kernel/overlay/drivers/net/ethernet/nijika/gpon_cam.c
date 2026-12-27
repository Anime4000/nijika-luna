// SPDX-License-Identifier: GPL-2.0-only
// SPDX-FileCopyrightText: 2026 Anime4000, ryukura (https://github.com/ryukora)
/* The tables of the GPON MAC, see docs/hw/gpon.md, "Tables for GEM ports and Alloc-IDs". */
#include <linux/errno.h>

#include "gpon_cam.h"
#include "switch.h"

#define CAM_OP(op)	((op) << 8)
#define CAM_USED	BIT(13)
#define CAM_DONE	BIT(14)
#define CAM_START	BIT(15)

int nj_cam(u32 cam, enum nj_cam_op op, u32 row, u32 value, bool *used)
{
	u32 control = CAM_OP(op) | row, status;
	int ret;

	nj_switch_write(cam, control);
	if (op == NJ_CAM_WRITE)
		nj_switch_write(cam + NJ_CAM_TO_WRITE, value);
	nj_switch_write(cam, control | CAM_START);
	ret = nj_switch_wait(cam, CAM_DONE, CAM_DONE, 1, 1000, &status);
	if (used)
		*used = !ret && (status & CAM_USED);
	return ret;
}

u32 nj_cam_value(u32 cam)
{
	return nj_switch_read(cam + NJ_CAM_WAS_READ);
}
