/* SPDX-License-Identifier: GPL-2.0-only */
/* SPDX-FileCopyrightText: 2026 Anime4000, ryukura (https://github.com/ryukora) */
/*
 * What the drivers use of the kernel, for a build with the compiler of the PC. Each
 * driver test includes the driver as a source file and gives readl() and writel(),
 * which are the model of the hardware.
 */
#ifndef MODEL_KERNEL_H
#define MODEL_KERNEL_H
#include <errno.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>

typedef uint8_t u8; typedef uint32_t u32; typedef unsigned long long u64; typedef long long s64;
typedef uint8_t __u8; typedef uint16_t __u16; typedef int16_t __s16; typedef int8_t __s8;
#define _IOW(t, n, s) (0x80000000u | (unsigned int)sizeof(s) << 16 | (t) << 8 | (n))
#define __iomem
#define __init
#define notrace
#define asmlinkage
#define ENOTSUPP 524
#define BIT(n) (1u << (n))
#define GENMASK(h, l) ((~0u >> (31 - (h))) & (~0u << (l)))
#define FIELD_PREP(m, v) (((u32)(v) << __builtin_ctz(m)) & (m))
#define min_t(t, a, b) ((t)(a) < (t)(b) ? (t)(a) : (t)(b))
#define SZ_4K 0x1000u
#define SZ_128K 0x20000u
#define SZ_256K 0x40000u
#define HZ 250

extern char klog[4096];
static inline void klog_add(const char *f, ...)
{
	size_t n = strlen(klog);
	va_list a;

	va_start(a, f);
	vsnprintf(klog + n, sizeof(klog) - n, f, a);
	va_end(a);
}
#define pr_info(...) klog_add(__VA_ARGS__)
#define pr_warn(...) klog_add(__VA_ARGS__)
#define pr_err(...) klog_add(__VA_ARGS__)
#define panic(...) do { fprintf(stderr, __VA_ARGS__); abort(); } while (0)

u32 readl(const void *a);
void writel(u32 v, void *a);
void *ioremap(unsigned long phys, unsigned long size);
static inline void iounmap(void *p) { (void)p; }

/* The test result */
extern int failures;
#define CHECK(c) do { if (!(c)) { failures++; \
	fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)
#endif
