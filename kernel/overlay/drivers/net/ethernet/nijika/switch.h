/* SPDX-License-Identifier: GPL-2.0-only */
/* SPDX-FileCopyrightText: 2026 Anime4000, ryukura (https://github.com/ryukora) */
/* The switch core, for the drivers of this directory. */
#ifndef NIJIKA_SWITCH_H
#define NIJIKA_SWITCH_H

#include <linux/types.h>

/* A register by its offset in the switch core. 0 before the switch is mapped. */
u32 nj_switch_read(u32 off);
void nj_switch_write(u32 off, u32 val);
/* The bits of mask become those of val */
void nj_switch_update(u32 off, u32 mask, u32 val);
/* Reads off each delay_us until the bits of mask are want: 0, or -ETIMEDOUT. last, when
 * given, gets the last value. Works with interrupts off.
 */
int nj_switch_wait(u32 off, u32 mask, u32 want, unsigned int delay_us,
		   unsigned int timeout_us, u32 *last);
/* False when the start of the switch failed: no register may be used then */
bool nj_switch_ready(void);
/* The buffer limits. The recorded start of the GPON MAC writes two of them again, so gpon.c
 * calls this after it.
 */
void nj_switch_limits(void);

#endif
