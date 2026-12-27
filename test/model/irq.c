// SPDX-License-Identifier: GPL-2.0-only
// SPDX-FileCopyrightText: 2026 Anime4000, ryukura (https://github.com/ryukora)
/* Test of irq.c with a model of the interrupt controller. */
#include "kernel.h"

char klog[4096];
int failures;

typedef unsigned long irq_hw_number_t;
struct irq_data { irq_hw_number_t hwirq; };
struct irq_chip {
	const char *name;
	void (*irq_ack)(struct irq_data *);
	void (*irq_mask)(struct irq_data *);
	void (*irq_unmask)(struct irq_data *);
};
struct irq_desc { int x; };
struct irq_domain { int x; };
struct irq_domain_ops {
	int (*map)(struct irq_domain *, unsigned int, irq_hw_number_t);
	void *xlate;
};
#define irq_domain_xlate_onecell NULL
#define handle_level_irq NULL
#define irq_set_chip_and_handler(v, c, h) (void)(c)
#define irq_desc_get_chip(d) NULL
#define chained_irq_enter(c, d) ((void)(c), entered++)
#define chained_irq_exit(c, d) (entered--)
static int entered, seen[64], lines;
static void (*dispatch)(struct irq_desc *);
static struct irq_domain domain;
static struct irq_domain *irq_domain_create_legacy(void *f, int n, int first, int hw,
		const struct irq_domain_ops *o, void *d)
{ (void)f; (void)d; CHECK(n == 64 && first == 8 && hw == 0 && o->map); return &domain; }
static void generic_handle_domain_irq(struct irq_domain *d, unsigned int hw)
{ CHECK(d == &domain && entered == 1); seen[hw]++; }
static void irq_set_chained_handler(int irq, void (*h)(struct irq_desc *))
{ lines |= 1 << irq; dispatch = h; }

#include "../../kernel/overlay/arch/mips/rtl9602c/irq.c"

static u32 r[11];
void *ioremap(unsigned long phys, unsigned long size)
{ CHECK(phys == 0x18003000 && size == sizeof(r)); return r; }
u32 readl(const void *a) { return r[(const u32 *)a - r]; }
void writel(u32 v, void *a) { r[(u32 *)a - r] = v; }

/* The routing of one source, 4 bits each */
static unsigned int line(unsigned int s) { return r[4 + s / 8] >> (4 * (s % 8)) & 15; }

int main(void)
{
	struct irq_data timer = { 43 }, uart = { 49 }, nic = { 26 };
	int i, sum;

	r[0] = r[1] = ~0u;	/* U-Boot left all on */
	rtl9602c_irq_init();
	CHECK(r[0] == 0x80001000 && r[1] == 0);	/* the two sums only */
	CHECK(lines == 0xfc);
	/* The kernel has one handler for all lines, so a line of 0 or 1 would be lost */
	for (i = 0; i < 50; i++)
		CHECK(line(i) >= 2 && line(i) <= 7);

	rtl9602c_irq_unmask(&timer); rtl9602c_irq_unmask(&uart); rtl9602c_irq_unmask(&nic);
	CHECK(r[1] == (1u << 11 | 1u << 17) && r[0] == (0x80001000 | 1u << 26));
	r[2] = r[3] = ~0u;	/* all pending: only what is enabled gets a handler */
	dispatch(NULL);
	for (i = sum = 0; i < 64; i++)
		sum += seen[i];
	CHECK(sum == 3 && seen[43] == 1 && seen[49] == 1 && seen[26] == 1 && entered == 0);
	rtl9602c_irq_mask(&timer);
	dispatch(NULL);
	CHECK(seen[43] == 1 && seen[49] == 2 && r[1] == 1u << 17);
	return failures != 0;
}
