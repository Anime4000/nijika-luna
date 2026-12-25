/* SPDX-FileCopyrightText: 2026 Andre Ziviani */
/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Source: https://github.com/AndreZiviani/odi-oss, kernel/extra/arch/mips/include/asm/mach-rtl8686/kernel-entry-init.h, */
/* commit 6aa8212479e2f3312003a5075f4791d95570694a. */
/* Changed for Nijika Luna, 2026-12-25: names, debug markers removed. */
/*
 * ODI DFP-34X-2C2 (Realtek RTL9602C), RLX5281 kernel entry.
 *
 * At cold reset, before head.S can trust the caches or jump anywhere
 * else, three things measured on this core have to happen in order:
 *
 *   1. Raise CU3 in CP0 Status. The CCTL register below is gated by
 *      it; without this step the writes to it are silently ignored.
 *   2. Disable both on-chip TCM banks, so they do not shadow ordinary
 *      DRAM addresses. CCTL (CP0 register 20) has two independent
 *      sub-registers reachable through the sel field, and both carry
 *      the same bank-disable bits, so both selects need the write.
 *   3. Invalidate both caches through CCTL: dcache writeback plus
 *      invalidate, and icache invalidate, in one write.
 *
 * Our own implementation, written from hardware behaviour measured on
 * this core.
 */
#ifndef __ASM_MACH_RTL9602C_KERNEL_ENTRY_INIT_H
#define __ASM_MACH_RTL9602C_KERNEL_ENTRY_INIT_H

#include <asm/mach-rtl9602c/rlx5281.h>

#define RLX_STATUS_CU3		0x80000000
#define RLX_CCTL_TCM_BANK0_OFF	0x020
#define RLX_CCTL_TCM_BANK1_OFF	0x800

	.macro	kernel_entry_setup
	.set	push
	.set	mips32
	.set	noreorder

	mfc0	t0, CP0_STATUS
	nop
	li	t1, RLX_STATUS_CU3
	or	t0, t0, t1
	mtc0	t0, CP0_STATUS
	nop
	nop

	mtc0	zero, CP0_RLX_CCTL
	nop
	nop
	li	t0, RLX_CCTL_TCM_BANK0_OFF
	mtc0	t0, CP0_RLX_CCTL
	nop
	nop

	mtc0	zero, CP0_RLX_CCTL
	nop
	nop
	li	t0, RLX_CCTL_TCM_BANK1_OFF
	mtc0	t0, CP0_RLX_CCTL
	nop
	nop

	mtc0	zero, CP0_RLX_CCTL, 1
	nop
	nop
	li	t0, RLX_CCTL_TCM_BANK0_OFF
	mtc0	t0, CP0_RLX_CCTL, 1
	nop
	nop

	mtc0	zero, CP0_RLX_CCTL, 1
	nop
	nop
	li	t0, RLX_CCTL_TCM_BANK1_OFF
	mtc0	t0, CP0_RLX_CCTL, 1
	nop
	nop

	mtc0	zero, CP0_RLX_CCTL
	nop
	nop
	li	t0, RLX_CCTL_CACHE_RESET
	mtc0	t0, CP0_RLX_CCTL
	nop
	nop

	.set	pop
	.endm

	/*
	 * This device is single core; nothing to bring up here.
	 */
	.macro	smp_slave_setup
	.endm

#endif /* __ASM_MACH_RTL9602C_KERNEL_ENTRY_INIT_H */
