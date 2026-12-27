// SPDX-License-Identifier: GPL-2.0-only
// SPDX-FileCopyrightText: 2026 Anime4000, ryukura (https://github.com/ryukora)
/* Test of time.c with a model of timer 0 and timer 1. */
#include "kernel.h"

char klog[4096];
int failures;

struct clock_event_device {
	const char *name; u32 features; int rating, irq; const void *cpumask;
	int (*set_state_periodic)(struct clock_event_device *);
	int (*set_state_shutdown)(struct clock_event_device *);
	int (*set_state_oneshot)(struct clock_event_device *);
	int (*set_state_oneshot_stopped)(struct clock_event_device *);
	int (*set_next_event)(unsigned long, struct clock_event_device *);
	void (*event_handler)(struct clock_event_device *);
};
#define CLOCK_EVT_FEAT_PERIODIC 1
#define CLOCK_EVT_FEAT_ONESHOT 2
struct clocksource {
	const char *name; int rating; u64 (*read)(struct clocksource *); u64 mask; u32 flags;
};
#define CLOCKSOURCE_MASK(n) ((1ull << (n)) - 1)
#define CLOCK_SOURCE_IS_CONTINUOUS 1
typedef int irqreturn_t;
#define IRQ_HANDLED 1
#define IRQF_TIMER 1
#define IRQF_PERCPU 2
#define cpumask_of(n) NULL
#define div_u64(a, b) ((a) / (b))

static unsigned long clock_rate, sched_rate, event_rate;
static int sched_bits, handler_irq, events;
static u64 (*sched_read)(void);
static irqreturn_t (*handler)(int, void *);
static void clocksource_register_hz(struct clocksource *c, u32 hz) { (void)c; clock_rate = hz; }
static void sched_clock_register(u64 (*r)(void), int bits, unsigned long hz)
{ sched_read = r; sched_bits = bits; sched_rate = hz; }
static void clockevents_config_and_register(struct clock_event_device *d, u32 hz,
					    unsigned long lo, unsigned long hi)
{ CHECK(lo >= 32 && hi == 0x0fffffff && (d->features & CLOCK_EVT_FEAT_ONESHOT)); event_rate = hz; }
static void clockevents_register_device(struct clock_event_device *d)
{ CHECK(!(d->features & CLOCK_EVT_FEAT_ONESHOT)); }
static int request_irq(int irq, irqreturn_t (*h)(int, void *), int fl, const char *n, void *d)
{ (void)fl; (void)n; (void)d; handler_irq = irq; handler = h; return 0; }

#define __ASM_MACH_RTL9602C_IRQ_H
#define RTL9602C_IRQ_BASE 8
unsigned int rtl9602c_lx_hz = 200000000;
#include "../../kernel/overlay/arch/mips/rtl9602c/time.c"

/* ---- two timers, one register access costs two steps of 320 ns */
static u32 t[8];
static u64 now, started;
static bool frozen, down, dead;

void *ioremap(unsigned long phys, unsigned long size)
{
	(void)size;
	CHECK(phys == 0x18003200 || phys == 0x18003210);
	return phys == 0x18003200 ? t : t + 4;
}
u32 readl(const void *a)
{
	unsigned int r = (const u32 *)a - t;

	now += 2;
	if (r == 5) {
		u32 v = frozen ? 7 : now & 0x0fffffff;
		CHECK(t[6] == 0x11000040 && t[4] == 0x0fffffff);
		return down ? 0x0fffffff - v : v;
	}
	/* Counter mode: once at the end value */
	if (r == 3 && !dead && (t[2] & 0x11000000) == 0x10000000 && now - started >= t[0])
		t[3] |= 0x10000;
	return t[r];
}
void writel(u32 v, void *a)
{
	unsigned int r = (u32 *)a - t;

	now += 2;
	if (r == 2)
		started = now;
	if (r % 4 == 3)		/* bit 16: write 1 to clear */
		v = (v & ~0x10000u) | (t[r] & ~v & 0x10000);
	t[r] = v;
}
static void event(struct clock_event_device *d) { (void)d; events++; }

static void boot(bool f, bool d, bool x, u64 at)
{
	memset(t, 0, sizeof(t));
	klog[0] = 0; frozen = f; down = d; dead = x; now = at;
	clock_rate = sched_rate = event_rate = 0; sched_read = NULL; handler = NULL; events = 0;
	rtl9602c_clockevent.features = CLOCK_EVT_FEAT_PERIODIC;
	rtl9602c_timer1_down = false;
	rtl9602c_clockevent_init();
	rtl9602c_clockevent.event_handler = event;
	/* The tick: 250 Hz from 200 MHz / 1000 */
	CHECK(t[0] == 800 && t[2] == 0x110003e8 && (t[3] & 0x100000));
	CHECK(handler_irq == 8 + 43 && handler);
}

int main(void)
{
	int d;
	u64 a, b;

	for (d = 0; d < 2; d++) {
		/* The second one starts just before the counter wraps */
		boot(false, d, false, d ? 0x0ffffff0 : 100);
		CHECK(clock_rate == 3125000 && sched_rate == 3125000 && sched_bits == 28);
		CHECK(event_rate == 3125000);
		a = sched_read(); b = sched_read();
		CHECK(((b - a) & 0x0fffffff) == 2);
	}
	/* A tick is taken, cleared, and the next one can come */
	t[3] |= 0x10000;
	CHECK(handler(0, NULL) == IRQ_HANDLED && events == 1 && t[3] == 0x100000);

	/* An event of 1000 steps */
	rtl9602c_clockevent.set_state_oneshot(&rtl9602c_clockevent);
	CHECK(rtl9602c_clockevent.set_next_event(1000, &rtl9602c_clockevent) == 0);
	CHECK(!(readl(t + 3) & 0x10000));
	now += 1000;
	CHECK(readl(t + 3) & 0x10000);

	/* Timer 1 does not count: no clock, the tick stays */
	boot(true, false, false, 100);
	CHECK(!clock_rate && !sched_rate && strstr(klog, "does not move"));
	/* Timer 0 gives no event: the clock is there, no oneshot */
	boot(false, false, true, 100);
	CHECK(clock_rate == 3125000 && !event_rate && strstr(klog, "self-test failed"));
	return failures != 0;
}
