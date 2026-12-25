/* SPDX-FileCopyrightText: 2026 Andre Ziviani */
/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Source: https://github.com/AndreZiviani/odi-oss, kernel/extra/arch/mips/include/asm/mach-rtl8686/rlx5281.h, */
/* commit 6aa8212479e2f3312003a5075f4791d95570694a. */
/* Changed for Nijika Luna, 2026-12-25: names, geometry and barrier added. */
/*
 * Realtek/Lexra RLX5281 CCTL: CP0 register 20, the whole-cache
 * writeback/invalidate register (see arch/mips/rtl9602c/cache.c's own
 * comment for how this differs from the per-line MIPS III `cache`
 * instruction that the rest of the cache code uses).
 *
 * One shared home for both consumers, instead of two independent
 * copies: kernel-entry-init.h (raw GAS, before head.S can trust the
 * caches) needs the "$20" register token for a plain `mtc0 rt, $20`;
 * cache.c's inline asm needs a plain immediate for its "i" constraint.
 * Both are the same CP0 register and the same reset bits.
 */
#ifndef __ASM_MACH_RTL9602C_RLX5281_H
#define __ASM_MACH_RTL9602C_RLX5281_H

#define RLX5281_CCTL_REG		20

#ifdef __ASSEMBLY__
#define CP0_RLX_CCTL			$20
#endif

#define RLX5281_CCTL_DCACHE_INV		0x001
#define RLX5281_CCTL_ICACHE_INV		0x002
#define RLX5281_CCTL_DCACHE_WB		0x100
#define RLX5281_CCTL_DCACHE_WB_INV	0x200

/* dcache writeback+invalidate, icache invalidate, in one CCTL write --
 * kernel_entry_setup's cold-reset cache invalidate (kernel-entry-init.h)
 * and rlx5281_cache_init()'s own reset (cache.c) both want exactly this.
 */
#define RLX_CCTL_CACHE_RESET		(RLX5281_CCTL_DCACHE_WB_INV | RLX5281_CCTL_ICACHE_INV)

/* Cache geometry, measured by ODI OSS (cpu-geometry.h). */
#define RTL9602C_DCACHE_SIZE		(32 << 10)
#define RTL9602C_ICACHE_SIZE		(64 << 10)
#define RTL9602C_DCACHE_LINE		32
#define RTL9602C_ICACHE_LINE		32

#ifndef __ASSEMBLY__
/*
 * Empty the write buffer. The kernel is built for an R3000, so wmb() and rmb()
 * emit nothing. This CPU has sync (rtl8686-barrier.h of ODI OSS).
 */
static __always_inline void rtl9602c_sync(void)
{
	__asm__ __volatile__(
		".set	push\n\t"
		".set	mips2\n\t"
		"sync\n\t"
		".set	pop"
		: : : "memory");
}
#endif

#endif /* __ASM_MACH_RTL9602C_RLX5281_H */
