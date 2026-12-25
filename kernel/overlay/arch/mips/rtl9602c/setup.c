// SPDX-License-Identifier: GPL-2.0-only
/*
 * Board setup for the Realtek RTL9602C. Facts: docs/hw/soc.md.
 *
 * This is a stub: memory and arguments only (CONFIG_NIJIKA_BOARD_STUB). It has
 * no cache, interrupt, timer and flash driver, so the kernel cannot boot.
 */
#include <linux/init.h>
#include <linux/memblock.h>
#include <linux/panic.h>
#include <linux/sizes.h>
#include <linux/string.h>

#include <asm/bootinfo.h>
#include <asm/irq.h>
#include <asm/time.h>
#include <asm/wbflush.h>

#define RAM_SIZE	SZ_32M

/* Packet buffers of the PON, each with one page before it. */
#define PON_BUF_DOWN	0x016ff000
#define PON_BUF_UP	0x01eff000
#define PON_BUF_SIZE	(SZ_1M + SZ_4K)

const char *get_system_type(void)
{
	return "Realtek RTL9602C";
}

/* U-Boot gives argc and argv. The first argument is not an option. */
void __init prom_init(void)
{
	char **argv = (char **)fw_arg1;
	int i;

	for (i = 1; i < fw_arg0; i++) {
		if (i > 1)
			strlcat(arcs_cmdline, " ", COMMAND_LINE_SIZE);
		strlcat(arcs_cmdline, argv[i], COMMAND_LINE_SIZE);
	}
}

/* sync empties the write buffer of this CPU. */
static void rlx5281_wbflush(void)
{
	asm volatile(".set push; .set mips2; sync; .set pop" : : : "memory");
}

void (*__wbflush)(void) = rlx5281_wbflush;

void __init plat_mem_setup(void)
{
	memblock_add(0, RAM_SIZE);
	memblock_reserve(PON_BUF_DOWN, PON_BUF_SIZE);
	memblock_reserve(PON_BUF_UP, PON_BUF_SIZE);
}

asmlinkage void plat_irq_dispatch(void)
{
	spurious_interrupt();
}

void __init arch_init_irq(void)
{
	panic("rtl9602c: no interrupt driver, this kernel is a build test");
}

void __init plat_time_init(void)
{
	panic("rtl9602c: no timer driver, this kernel is a build test");
}
