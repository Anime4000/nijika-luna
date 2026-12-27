/* SPDX-License-Identifier: GPL-2.0-only */
/* SPDX-FileCopyrightText: 2026 Anime4000, ryukura (https://github.com/ryukora) */
/* What the files of this directory call in one another. */
#ifndef __RTL9602C_H
#define __RTL9602C_H

#include <linux/init.h>

/* The bus clock of the UART and the timers */
extern unsigned int rtl9602c_lx_hz;

void rlx5281_cache_init(void);			/* cache.c */
void __init rtl9602c_irq_init(void);		/* irq.c */
void __init rtl9602c_clockevent_init(void);	/* time.c */

#endif
