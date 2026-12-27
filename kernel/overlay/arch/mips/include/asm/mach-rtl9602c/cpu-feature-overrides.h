/* SPDX-License-Identifier: GPL-2.0-only */
/* SPDX-FileCopyrightText: 2026 Anime4000, ryukura (https://github.com/ryukora) */
/*
 * Fixed CPU features of the Lexra RLX5281. Facts: docs/hw/soc.md.
 *
 * An R3000 with ll and sc. Each 0 removes the code of a CPU that this is not.
 */
#ifndef __ASM_MACH_RTL9602C_CPU_FEATURE_OVERRIDES_H
#define __ASM_MACH_RTL9602C_CPU_FEATURE_OVERRIDES_H

#define cpu_has_tlb			1
#define cpu_has_3kex			1
#define cpu_has_llsc			1
#define cpu_has_nofpuex			1

/* The caches are not R3000 caches: no mainline cache code fits. */
#define cpu_has_3k_cache		0
#define cpu_has_4k_cache		0
#define cpu_dcache_line_size()		32
#define cpu_icache_line_size()		32
#define cpu_scache_line_size()		0

#define cpu_has_4kex			0
#define cpu_has_fpu			0
#define cpu_has_32fpr			0
#define cpu_has_counter			0
#define cpu_has_watch			0
#define cpu_has_divec			0
#define cpu_has_vce			0
#define cpu_has_cache_cdex_p		0
#define cpu_has_cache_cdex_s		0
#define cpu_has_prefetch		0
#define cpu_has_mcheck			0
#define cpu_has_ejtag			0
#define cpu_has_mips16			0
#define cpu_has_mips16e2		0
#define cpu_has_mdmx			0
#define cpu_has_mips3d			0
#define cpu_has_smartmips		0
#define cpu_has_rixi			0
#define cpu_has_rixiex			0
#define cpu_has_xpa			0
#define cpu_has_tlbinv			0
#define cpu_has_segments		0
#define cpu_has_eva			0
#define cpu_has_htw			0
#define cpu_has_maar			0
#define cpu_has_rw_llb			0
#define cpu_has_vtag_icache		0
#define cpu_has_ic_fills_f_dc		0
#define cpu_has_inclusive_pcaches	0
#define cpu_has_dc_aliases		0
#define cpu_has_pindexed_dcache		0
#define cpu_has_clo_clz			0
#define cpu_has_mips_2			0
#define cpu_has_mips_3			0
#define cpu_has_mips_4			0
#define cpu_has_mips_5			0
#define cpu_has_mips32r1		0
#define cpu_has_mips32r2		0
#define cpu_has_mips32r5		0
#define cpu_has_mips32r6		0
#define cpu_has_mips64r1		0
#define cpu_has_mips64r2		0
#define cpu_has_mips64r5		0
#define cpu_has_mips64r6		0
#define cpu_has_mips_r2_exec_hazard	0
#define cpu_has_dsp			0
#define cpu_has_dsp2			0
#define cpu_has_dsp3			0
#define cpu_has_mipsmt			0
#define cpu_has_vp			0
#define cpu_has_userlocal		0
#define cpu_has_perf_cntr_intr_bit	0
#define cpu_has_vz			0
#define cpu_has_msa			0
#define cpu_has_ufr			0
#define cpu_has_fre			0
#define cpu_has_cdmm			0

#endif
