/* SPDX-FileCopyrightText: 2026 Andre Ziviani */
/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Source: https://github.com/AndreZiviani/odi-oss, kernel/extra/arch/mips/include/asm/mach-rtl8686/irq.h, */
/* commit 6aa8212479e2f3312003a5075f4791d95570694a. */
/* Changed for Nijika Luna, 2026-12-25: names. */
/*
 * ODI DFP-34X-2C2 (Realtek RTL9602C) IRQ numbering.
 *
 * MIPS_CPU_IRQ_BASE..+7: the 8 CPU-level interrupt pins, handled by the
 * generic drivers/irqchip/irq-mips-cpu.c (CONFIG_IRQ_MIPS_CPU, selected by
 * MACH_RTL9602C) via mips_cpu_irq_init() in rtl9602c/board.c.
 *
 * RTL9602C_IRQ_BASE..+63: the board-level GIMR0/GIMR1 interrupt controller
 * (arch/mips/rtl9602c/irq.c), chained off CPU pins IP2-IP7 per the
 * routing table programmed into IRR0..IRR6 (RTL9602C_IRRn_VAL).
 */
#ifndef __ASM_MACH_RTL9602C_IRQ_H
#define __ASM_MACH_RTL9602C_IRQ_H

#define MIPS_CPU_IRQ_BASE	0

#define RTL9602C_IRQ_BASE	(MIPS_CPU_IRQ_BASE + 8)
#define RTL9602C_NR_IRQS	64

#define NR_IRQS		(RTL9602C_IRQ_BASE + RTL9602C_NR_IRQS)

/* The Linux irq of board source n (RTL9602C_IRQ_*, regs.h). */
#define RTL9602C_VIRQ(n)		(RTL9602C_IRQ_BASE + (n))

#endif /* __ASM_MACH_RTL9602C_IRQ_H */
