/* SPDX-FileCopyrightText: 2026 Andre Ziviani */
/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Source: https://github.com/AndreZiviani/odi-oss, kernel/extra/arch/mips/include/asm/mach-rtl8686/rtl8686regs.h, */
/* commit 6aa8212479e2f3312003a5075f4791d95570694a. */
/* Changed for Nijika Luna, 2026-12-25: names. */
/*
 * ODI DFP-34X-2C2 (Realtek RTL9602C) register map.
 *
 * Addresses are written as their KSEG1 (uncached) alias; RTL9602C_PHYS()
 * turns them into the physical address.
 */
#ifndef __ASM_MACH_RTL9602C_RTL9602CREGS_H
#define __ASM_MACH_RTL9602C_RTL9602CREGS_H

#define RTL9602C_PHYS(kseg1_addr)	((kseg1_addr) & 0x1fffffff)

/* UART0 -- 8250-compatible, one byte in bits 31:24 of each 32-bit word */
#define RTL9602C_UART0_BASE	RTL9602C_PHYS(0xB8002000)
#define RTL9602C_UART0_THR	(RTL9602C_UART0_BASE + 0x000)
#define RTL9602C_UART0_LSR	(RTL9602C_UART0_BASE + 0x014)
#define RTL9602C_UART0_LSR_THRE	BIT(5)

/* Board interrupt controller: GIMR/GISR pairs for 64 sources (bit N is
 * source N; N >= 32 in GIMR1/GISR1), and seven IRR registers that route
 * each source to a CPU pin IP2-IP7, 4 bits per source.
 */
#define RTL9602C_GIMR0		RTL9602C_PHYS(0xB8003000)
#define RTL9602C_GIMR1		RTL9602C_PHYS(0xB8003004)
#define RTL9602C_GISR0		RTL9602C_PHYS(0xB8003008)
#define RTL9602C_GISR1		RTL9602C_PHYS(0xB800300C)
#define RTL9602C_IRR0		RTL9602C_PHYS(0xB8003010)
#define RTL9602C_IRR1		RTL9602C_PHYS(0xB8003014)
#define RTL9602C_IRR2		RTL9602C_PHYS(0xB8003018)
#define RTL9602C_IRR3		RTL9602C_PHYS(0xB800301C)
#define RTL9602C_IRR4		RTL9602C_PHYS(0xB8003020)
#define RTL9602C_IRR5		RTL9602C_PHYS(0xB8003024)
#define RTL9602C_IRR6		RTL9602C_PHYS(0xB8003028)
#define RTL9602C_IRQREGS_SIZE	0x2C

/* Board IRQ sources 0-63; the Linux virq is RTL9602C_IRQ_BASE + source. */
#define RTL9602C_IRQ_UTMD	2
#define RTL9602C_IRQ_FLSH	3
#define RTL9602C_IRQ_SWITCH	8
#define RTL9602C_IRQ_GPIO1	10
#define RTL9602C_IRQ_PERIPHERAL	12
#define RTL9602C_IRQ_GMAC	26
#define RTL9602C_IRQ_TMO		31
#define RTL9602C_IRQ_WDT_PH1TO	39
#define RTL9602C_IRQ_TIMER0		43
#define RTL9602C_IRQ_TIMER1		44
#define RTL9602C_IRQ_UART0	49
#define RTL9602C_IRQ_UART1	50

/* The routing read back from the device: every source on IP2 except
 * UART0 (IP3) and TIMER0 (IP7). All six pins chain to the same dispatch
 * (irq.c), so the route does not change which handler runs.
 */
#define RTL9602C_IRR0_VAL	0x22222222u
#define RTL9602C_IRR1_VAL	0x22222222u
#define RTL9602C_IRR2_VAL	0x22222222u
#define RTL9602C_IRR3_VAL	0x22222222u
#define RTL9602C_IRR4_VAL	0x32222272u /* nibble7=UART0(3), nibble1=TIMER0(7) */
#define RTL9602C_IRR5_VAL	0x22222222u
#define RTL9602C_IRR6_VAL	0x00000022u

/* TIMER0, the system timer. Older chips of the family place their timer
 * elsewhere; only the RTL9602C layout is described.
 */
#define RTL9602C_TIMER_BASE		RTL9602C_PHYS(0xB8003200)
#define RTL9602C_TIMER0_PERIOD	(RTL9602C_TIMER_BASE + 0x00)
#define RTL9602C_TIMER0_CTRL		(RTL9602C_TIMER_BASE + 0x08)
#define RTL9602C_TIMER0_IRQ		(RTL9602C_TIMER_BASE + 0x0C)
#define RTL9602C_TIMER_EN		BIT(28)
#define RTL9602C_TIMER_PERIODIC	BIT(24)
#define RTL9602C_TIMER_IRQ_EN		BIT(20)
#define RTL9602C_TIMER_IRQ_PEND		BIT(16)
#define RTL9602C_TIMER_PRESCALE	1000

/* TIMER1: same per-timer block layout as TIMER0, 0x10 bytes further on.
 * Used as a free-running clocksource, no interrupt (time.c). DATA is the
 * 28-bit reload value, CNT the live count, CTRL the enable/mode/divisor
 * word, INT the interrupt enable and pending bits.
 */
#define RTL9602C_TIMER1_BASE		(RTL9602C_TIMER_BASE + 0x10)
#define RTL9602C_TIMER_DATA		0x00
#define RTL9602C_TIMER_CNT		0x04
#define RTL9602C_TIMER_CTRL		0x08
#define RTL9602C_TIMER_INT		0x0C
#define RTL9602C_TIMER_BLOCK_SIZE	0x10
#define RTL9602C_TIMER1_DIV		64

/* TIMER0 in counter mode (RTL9602C_TIMER_PERIODIC clear): counts DATA ticks
 * from the enable write, raises the interrupt and stops. DATA is 28 bits.
 * The divisor is the low 16 bits of CTRL; oneshot uses the same /64 as
 * TIMER1 (3.125 MHz at the 200 MHz LX clock), so the two timers share a
 * rate. The periodic tick keeps RTL9602C_TIMER_PRESCALE.
 */
#define RTL9602C_TIMER0_ONESHOT_DIV	RTL9602C_TIMER1_DIV
#define RTL9602C_TIMER_DATA_MASK		0x0fffffffu

/* SPI NOR flash: the memory-mapped read window, valid once
 * rtl9602c-spiflash.c has configured it (not CFI). U-Boot boots the slots
 * with bootm 0x94080000 and 0x94440000, k0 and k1 in this window.
 */
#define RTL9602C_NOR_BASE	RTL9602C_PHYS(0xB4000000)
#define RTL9602C_NOR_SIZE	(32 * 1024 * 1024)

/* The SPI controller behind it: window configuration and the command
 * engine that erases and programs. The timing register at +0x00 is set
 * by the boot ROM and U-Boot and is not touched.
 */
#define RTL9602C_SF_BASE		RTL9602C_PHYS(0xB8001200)
#define RTL9602C_SF_MAPCFG	0x04	/* read-window configuration */
#define RTL9602C_SF_CMDCTL	0x08	/* command engine control and status */
#define RTL9602C_SF_CMDDATA	0x0C	/* command engine data */
#define RTL9602C_SF_REGS_SIZE	0x10

/* The CPU-port NIC; board code only stops it. Its DMA
 * engine is not reset with the CPU and the loader leaves it running (read
 * at prom_init() on ISP1: RUN 0x400f3330, RUN1 0x30000000, a 16-entry RX
 * ring at KSEG1 0xa1c2dc00). Zero in both RUN registers stops RX and TX
 * DMA.
 */
#define RTL9602C_NIC_BASE	RTL9602C_PHYS(0xB8012000)
#define RTL9602C_NIC_RUN		0x1434
#define RTL9602C_NIC_RUN1	0x1438

/* The LX bus clock, source of UART0 and TIMER0. Measured: a HZ=100 tick
 * takes prescaler 1000 and TIMER0_PERIOD 2000, i.e. 200 MHz, and UART0
 * keeps its baud rate on the same clock.
 */
#define RTL9602C_LX_HZ		200000000u

/* Kick, status and control of the watchdog: drivers/watchdog/rtl9602c_wdt.c */
#define RTL9602C_WDT_BASE		RTL9602C_PHYS(0xB8003260)

#endif /* __ASM_MACH_RTL9602C_RTL9602CREGS_H */
