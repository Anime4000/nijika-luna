// SPDX-License-Identifier: GPL-2.0-only
// SPDX-FileCopyrightText: 2026 Anime4000, ryukura (https://github.com/ryukora)
/*
 * Board setup for the Realtek RTL9602C. Facts: docs/hw/soc.md, most of them found
 * by ODI OSS (commit 6aa82124, Andre Ziviani), whose board file does the same steps.
 */
#include <linux/init.h>
#include <linux/io.h>
#include <linux/memblock.h>
#include <linux/platform_device.h>
#include <linux/serial_8250.h>
#include <linux/sizes.h>
#include <linux/string.h>

#include <asm/bootinfo.h>
#include <asm/cacheflush.h>
#include <asm/idle.h>
#include <asm/irq_cpu.h>
#include <asm/setup.h>
#include <asm/time.h>
#include <asm/wbflush.h>

#include <asm/mach-rtl9602c/regs.h>
#include <asm/mach-rtl9602c/rlx5281.h>

#include "rtl9602c.h"

#define RAM_SIZE	SZ_32M

/* Packet buffers of the PON, each with one page before it */
#define PON_BUF_DOWN	0x016ff000
#define PON_BUF_UP	0x01eff000
#define PON_BUF_SIZE	(SZ_1M + SZ_4K)

unsigned int rtl9602c_lx_hz = RTL9602C_LX_HZ;

static void __iomem *reg(unsigned long phys)
{
	return (void __iomem *)CKSEG1ADDR(phys);
}

/* mb() and each readl() and writel() call this */
static void rlx5281_wbflush(void)
{
	rtl9602c_sync();
}

void (*__wbflush)(void) = rlx5281_wbflush;

const char *get_system_type(void)
{
	return "Realtek RTL9602C";
}

void __init prom_init(void)
{
	char **argv = (char **)fw_arg1;
	int i;

	/* U-Boot leaves the receive DMA of the CPU port on. It writes to pages that
	 * this kernel gives out, so it stops first.
	 */
	__raw_writel(0, reg(RTL9602C_NIC_BASE + RTL9602C_NIC_RUN));
	__raw_writel(0, reg(RTL9602C_NIC_BASE + RTL9602C_NIC_RUN1));

	/* The first argument is not an option */
	for (i = 1; i < fw_arg0; i++) {
		if (i > 1)
			strlcat(arcs_cmdline, " ", COMMAND_LINE_SIZE);
		strlcat(arcs_cmdline, argv[i], COMMAND_LINE_SIZE);
	}
}

/*
 * Console before the serial driver. Each UART register is one byte in bits 31:24 of
 * its word, which is the byte at the word address. After one wait without an answer
 * there is no more wait: such a UART must not use up the time of the watchdog.
 */
void prom_putchar(char c)
{
	static bool dead;
	int i;

	for (i = 0; !dead; i++) {
		if (__raw_readb(reg(RTL9602C_UART0_LSR)) & RTL9602C_UART0_LSR_THRE)
			break;
		dead = i > 1000000;
	}
	__raw_writeb(c, reg(RTL9602C_UART0_THR));
}

/* Called before the init code is freed: no line of it may stay in the cache */
void prom_free_prom_memory(void)
{
	flush_icache_all();
}

void __init plat_mem_setup(void)
{
	memblock_add(0, RAM_SIZE);
	memblock_reserve(PON_BUF_DOWN, PON_BUF_SIZE);
	memblock_reserve(PON_BUF_UP, PON_BUF_SIZE);

	/* Before cpu_cache_init() of the kernel, which knows no cache of this CPU */
	rlx5281_cache_init();
}

void __init arch_init_irq(void)
{
	mips_cpu_irq_init();
	rtl9602c_irq_init();
}

/*
 * The Lexra SLEEP instruction stops the CPU until an interrupt. One that comes
 * between the enable and SLEEP is taken before it, and then only the next one
 * ends the sleep. The tick is periodic, so that is at most 4 ms.
 */
static void __cpuidle rtl9602c_sleep(void)
{
	raw_local_irq_enable();
	asm volatile(".set push; .set noreorder; .word 0x42000038; nop; nop; .set pop");
	raw_local_irq_disable();
}

void __init plat_time_init(void)
{
	cpu_wait = rtl9602c_sleep;
	/* Has the clock of the log too: lines before this show 0.000000 */
	rtl9602c_clockevent_init();
}

static struct plat_serial8250_port uart_data[] = {
	{
		.mapbase	= RTL9602C_UART0_BASE,
		.irq		= RTL9602C_VIRQ(RTL9602C_IRQ_UART0),
		.uartclk	= RTL9602C_LX_HZ,
		.regshift	= 2,
		.iotype		= UPIO_MEM,	/* bytes, see prom_putchar() */
		.flags		= UPF_SKIP_TEST | UPF_IOREMAP | UPF_FIXED_TYPE,
		.type		= PORT_16550A,
	},
	{ },
};

static struct platform_device uart = {
	.name			= "serial8250",
	.id			= PLAT8250_DEV_PLATFORM,
	.dev.platform_data	= uart_data,
};

static struct resource wdt_regs = DEFINE_RES_MEM(RTL9602C_WDT_BASE, 0xc);

static int __init rtl9602c_devices(void)
{
	platform_device_register(&uart);
	platform_device_register_simple("rtl9602c-wdt", -1, &wdt_regs, 1);
	return 0;
}
device_initcall(rtl9602c_devices);
