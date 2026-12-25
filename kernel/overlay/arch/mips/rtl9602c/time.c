// SPDX-FileCopyrightText: 2026 Andre Ziviani
// SPDX-License-Identifier: GPL-2.0-or-later
// Source: https://github.com/AndreZiviani/odi-oss, kernel/extra/arch/mips/rtl8686/time.c,
// commit 6aa8212479e2f3312003a5075f4791d95570694a.
// Changed for Nijika Luna, 2026-12-25: names, debug markers removed.
/*
 * Realtek RTL9602C system timer (TIMER0), ODI DFP-34X-2C2.
 *
 * Clockevents driver for TIMER0 (modern idiom: clockevents, not an
 * irqaction/setup_irq pair). TIMER0 has two modes. Periodic (control bit 24
 * set) auto-reloads every HZ-th of a second; that is how the kernel boots
 * and what it keeps if oneshot is not usable. Counter mode (bit 24 clear)
 * counts to DATA, raises the interrupt and stops, which is a oneshot
 * comparator: set_next_event() programs DATA as a delta in ticks. That
 * lets the kernel run high-resolution timers and a tickless idle.
 * Oneshot passed its self-test on hardware, and stays opt-in at boot all
 * the same: rtl9602c_oneshot_selftest() programs a short event and polls the
 * pending bit against TIMER1, and only when that works does the device
 * advertise CLOCK_EVT_FEAT_ONESHOT. Otherwise one warning is printed and
 * the tick stays periodic, exactly as before.
 *
 * The clocksource is TIMER1, a second block of the same layout, run as a
 * free-running 28-bit counter with no interrupt (the RLX5281 has no CP0
 * Count/Compare). Verified on hardware: it is the current clocksource and
 * keeps time exactly across a counter wrap. If TIMER1 does not count
 * at init, no clocksource is registered and timekeeping stays on the
 * kernel jiffies clocksource (~1/HZ resolution), advanced by the TIMER0
 * tick, and oneshot is not offered (the self-test needs TIMER1).
 *
 * The TIMER0_CTRL/TIMER0_PERIOD/TIMER0_IRQ layout used here is the RTL9602C one; other
 * chips of the same family place their timer registers differently and
 * are not supported.
 *
 * TIMER0_PERIOD scale: REG32(TIMER0_PERIOD) = MHz * (DIVISOR / HZ) -- MHz is the LX
 * bus clock in MHz (not Hz), and DIVISOR/HZ (1000/HZ, integral for every HZ
 * this port uses) is computed before the multiply. Computing
 * (lx_hz / HZ) * divisor with lx_hz in raw Hz overflows u32 by six orders
 * of magnitude (e.g. HZ=250, 180 MHz: 720,000,000,000, silently wrapped to
 * a nonsense count) -- TIMER0 never reaches that count, so no timer interrupt
 * arrives and calibrate_delay() hangs waiting on jiffies that never
 * advance. Keep the MHz-first, divisor/HZ-before-multiply grouping exactly.
 */
#include <linux/clockchips.h>
#include <linux/clocksource.h>
#include <linux/init.h>
#include <linux/interrupt.h>
#include <linux/io.h>
#include <linux/math64.h>
#include <linux/sched_clock.h>

#include <asm/mach-rtl9602c/regs.h>
#include <asm/time.h>

#include "rtl9602c.h"


static void __iomem *rtl9602c_timer0;

static int rtl9602c_set_state_periodic(struct clock_event_device *evt)
{
	u32 intr = readl(rtl9602c_timer0 + (RTL9602C_TIMER0_IRQ - RTL9602C_TIMER0_PERIOD));

	/* Write the whole control word: enable, timer mode and the prescaler
	 * in the low bits. The clockevent core calls the shutdown callback
	 * when the device registers, so a read-modify-write here finds the
	 * prescaler already cleared and the counter never advances (observed
	 * on the device: TIMER0_CTRL reads 0x11000000, TIMER0_COUNT stuck at 0, where a
	 * running timer holds 0x110003e8).
	 */
	writel(RTL9602C_TIMER_EN | RTL9602C_TIMER_PERIODIC | RTL9602C_TIMER_PRESCALE,
	       rtl9602c_timer0 + (RTL9602C_TIMER0_CTRL - RTL9602C_TIMER0_PERIOD));
	/* OR the enable bit into the register instead of overwriting it --
	 * see the read-modify-write note on the ack in
	 * rtl9602c_timer_interrupt() below, same register, same reason.
	 */
	writel(intr | RTL9602C_TIMER_IRQ_EN, rtl9602c_timer0 + (RTL9602C_TIMER0_IRQ - RTL9602C_TIMER0_PERIOD));
	return 0;
}

static int rtl9602c_set_state_shutdown(struct clock_event_device *evt)
{
	u32 ctl = readl(rtl9602c_timer0 + (RTL9602C_TIMER0_CTRL - RTL9602C_TIMER0_PERIOD));

	/* Stop the counter only; keep the prescaler for the next start. */
	writel(ctl & ~RTL9602C_TIMER_EN, rtl9602c_timer0 + (RTL9602C_TIMER0_CTRL - RTL9602C_TIMER0_PERIOD));
	return 0;
}

/*
 * Oneshot. The tick rate in counter mode is the LX clock / 64, the same
 * divisor and so the same 3.125 MHz rate as the TIMER1 clocksource: 320 ns
 * per tick instead of the 5 us of the periodic divisor. The periodic divisor
 * is untouched; each state callback writes the whole control word, so
 * switching between the two modes switches the divisor with it.
 *
 * Because both timers tick at the same rate, TIMER1 doubles as a stopwatch
 * for the timer0 event (the elapsed time in ticks since arming is a plain
 * subtraction), which is what the lost-interrupt guard below uses.
 */
/* About 10 us at 3.125 MHz: more than the write sequence in
 * rtl9602c_program() takes, so the event is never already past by the time
 * the timer runs. It passed the boot self-test on hardware; a lost
 * interrupt near expiry has not been provoked on purpose, so raise it if
 * -ETIME retries ever show up.
 */
#define RTL9602C_TIMER0_MIN_DELTA	32
#define RTL9602C_TIMER0_MAX_DELTA	RTL9602C_TIMER_DATA_MASK

static u64 rtl9602c_timer1_read(struct clocksource *cs);

static unsigned long rtl9602c_tick_rate;	/* TIMER0 oneshot tick, Hz */

static int rtl9602c_set_state_oneshot(struct clock_event_device *evt)
{
	/* Counter stopped, stale pending cleared, interrupt enabled: the
	 * next set_next_event() arms it.
	 */
	writel(0, rtl9602c_timer0 + RTL9602C_TIMER_CTRL);
	writel(RTL9602C_TIMER_IRQ_EN | RTL9602C_TIMER_IRQ_PEND,
	       rtl9602c_timer0 + RTL9602C_TIMER_INT);
	return 0;
}

static int rtl9602c_set_state_oneshot_stopped(struct clock_event_device *evt)
{
	/* Nothing due (tickless idle with no timer pending). */
	writel(0, rtl9602c_timer0 + RTL9602C_TIMER_CTRL);
	return 0;
}

/*
 * Arm a counter-mode event delta ticks from now. Returns -ETIME when the
 * event may already have been missed, which makes the clockevent core
 * retry with a longer delta.
 *
 * Reprogramming a timer that is a few microseconds from expiry can lose
 * its interrupt on this timer family, because the match and the register
 * writes race. So the timer is never reprogrammed while running: the
 * counter is stopped first, the stale pending bit is cleared (a late
 * spurious interrupt would only make the core find nothing due), then DATA
 * and the control word are written. min_delta keeps the event further out
 * than that write sequence takes. As a backstop the elapsed time is read
 * from TIMER1: if a whole delta passed already and the pending bit is not
 * set, the interrupt is taken as lost and the caller is told so.
 */
static int rtl9602c_program(unsigned long delta)
{
	void __iomem *t0 = rtl9602c_timer0;
	u32 start, elapsed;

	writel(0, t0 + RTL9602C_TIMER_CTRL);
	writel(RTL9602C_TIMER_IRQ_EN | RTL9602C_TIMER_IRQ_PEND, t0 + RTL9602C_TIMER_INT);
	writel(delta, t0 + RTL9602C_TIMER_DATA);
	start = rtl9602c_timer1_read(NULL);
	writel(RTL9602C_TIMER_EN | RTL9602C_TIMER0_ONESHOT_DIV, t0 + RTL9602C_TIMER_CTRL);

	elapsed = (rtl9602c_timer1_read(NULL) - start) & GENMASK(27, 0);
	if (elapsed >= delta && !(readl(t0 + RTL9602C_TIMER_INT) & RTL9602C_TIMER_IRQ_PEND))
		return -ETIME;
	return 0;
}

static int rtl9602c_set_next_event(unsigned long delta, struct clock_event_device *evt)
{
	return rtl9602c_program(delta);
}

static struct clock_event_device rtl9602c_clockevent = {
	.name		= "rtl9602c-timer0",
	.features	= CLOCK_EVT_FEAT_PERIODIC,
	.rating		= 100,
	.set_state_periodic	= rtl9602c_set_state_periodic,
	.set_state_shutdown	= rtl9602c_set_state_shutdown,
	.set_state_oneshot	= rtl9602c_set_state_oneshot,
	.set_state_oneshot_stopped = rtl9602c_set_state_oneshot_stopped,
	.set_next_event		= rtl9602c_set_next_event,
};

static irqreturn_t rtl9602c_timer_interrupt(int irq, void *dev_id)
{
	struct clock_event_device *cd = &rtl9602c_clockevent;
	u32 intr = readl(rtl9602c_timer0 + (RTL9602C_TIMER0_IRQ - RTL9602C_TIMER0_PERIOD));

	/*
	 * TCIE (enable, bit 20) and TCIP (pending, bit 16) live in the same
	 * register. Overwriting it with TCIP alone, as this ack used to,
	 * also writes 0 into the TCIE bit position -- silently disabling
	 * the timer interrupt right after the first tick it ever delivers.
	 * OR the ack bit in instead, so TCIE survives.
	 */
	writel(intr | RTL9602C_TIMER_IRQ_PEND, rtl9602c_timer0 + (RTL9602C_TIMER0_IRQ - RTL9602C_TIMER0_PERIOD));


	cd->event_handler(cd);
	return IRQ_HANDLED;
}

/*
 * TIMER1 clocksource: DATA = 0x0fffffff, CTRL = divisor | enable |
 * periodic, so it counts the LX clock / 64 and wraps in about 85.9 s. The
 * mask matches the 28-bit DATA field. Whether CNT counts up or down is
 * decided at init (rtl9602c_timer1_probe), and read inverts a down-counter.
 */
#define RTL9602C_TIMER1_MASK	GENMASK(27, 0)

static void __iomem *rtl9602c_timer1;
static bool rtl9602c_timer1_down;

static inline u32 rtl9602c_timer1_raw(void)
{
	return readl(rtl9602c_timer1 + RTL9602C_TIMER_CNT) & RTL9602C_TIMER1_MASK;
}

static u64 rtl9602c_timer1_read(struct clocksource *cs)
{
	u32 v = rtl9602c_timer1_raw();

	return rtl9602c_timer1_down ? RTL9602C_TIMER1_MASK - v : v;
}

static u64 notrace rtl9602c_timer1_sched_read(void)
{
	return rtl9602c_timer1_read(NULL);
}

static struct clocksource rtl9602c_clocksource = {
	.name	= "rtl9602c-timer1",
	.rating	= 300,
	.read	= rtl9602c_timer1_read,
	.mask	= CLOCKSOURCE_MASK(28),
	.flags	= CLOCK_SOURCE_IS_CONTINUOUS,
};

/*
 * Check that TIMER1 moves and which way. A bounded poll of the register
 * itself (up to 1000 reads), not udelay(): plat_time_init() runs before
 * calibrate_delay(), so udelay() has no calibrated loop count here. A
 * 3.125 MHz counter advances every 320 ns, far less than one MMIO read.
 * Returns true and sets rtl9602c_timer1_down when it counts. A step of more
 * than half the range means it went backwards.
 */
static bool __init rtl9602c_timer1_probe(void)
{
	u32 first = rtl9602c_timer1_raw();
	int i;

	for (i = 0; i < 1000; i++) {
		u32 step = (rtl9602c_timer1_raw() - first) & RTL9602C_TIMER1_MASK;

		if (!step)
			continue;
		rtl9602c_timer1_down = step > RTL9602C_TIMER1_MASK / 2;
		return true;
	}
	return false;
}

static void __init rtl9602c_clocksource_init(unsigned int lx_hz)
{
	unsigned long rate = lx_hz / RTL9602C_TIMER1_DIV;

	rtl9602c_timer1 = ioremap(RTL9602C_TIMER1_BASE, RTL9602C_TIMER_BLOCK_SIZE);
	if (!rtl9602c_timer1) {
		pr_warn("rtl9602c-timer1: ioremap failed, no clocksource\n");
		return;
	}

	/* Counter off, interrupt off, then reload value and the whole
	 * control word in one write (see the note in
	 * rtl9602c_set_state_periodic()).
	 */
	writel(0, rtl9602c_timer1 + RTL9602C_TIMER_CTRL);
	writel(0, rtl9602c_timer1 + RTL9602C_TIMER_INT);
	writel(RTL9602C_TIMER1_MASK, rtl9602c_timer1 + RTL9602C_TIMER_DATA);
	writel(RTL9602C_TIMER_EN | RTL9602C_TIMER_PERIODIC | RTL9602C_TIMER1_DIV,
	       rtl9602c_timer1 + RTL9602C_TIMER_CTRL);

	if (!rtl9602c_timer1_probe()) {
		pr_warn("rtl9602c-timer1: counter does not move, no clocksource (jiffies stays)\n");
		writel(0, rtl9602c_timer1 + RTL9602C_TIMER_CTRL);
		iounmap(rtl9602c_timer1);
		rtl9602c_timer1 = NULL;
		return;
	}

	sched_clock_register(rtl9602c_timer1_sched_read, 28, rate);
	clocksource_register_hz(&rtl9602c_clocksource, rate);
	pr_info("rtl9602c-timer1: clocksource at %lu Hz, counts %s\n", rate,
		rtl9602c_timer1_down ? "down" : "up");
}

/*
 * Boot-time check that counter mode really fires. Programs a 1 ms event
 * through the same path set_next_event() uses, then a minimum-delta one,
 * and polls the pending bit, timing the wait on TIMER1. The poll is bounded
 * twice, by 20 ms of TIMER1 time and by a read count, because udelay() is
 * not calibrated yet and TIMER1 itself could stall. Runs with interrupts
 * off (plat_time_init). Leaves TIMER0 stopped, interrupt off, pending
 * cleared. Returns true when both events fired within the bound.
 */
static bool __init rtl9602c_oneshot_selftest(void)
{
	unsigned long limit = rtl9602c_tick_rate / 50;	/* 20 ms */
	unsigned long delta[2] = { rtl9602c_tick_rate / 1000, RTL9602C_TIMER0_MIN_DELTA };
	u32 first_us = 0;
	bool ok = true;
	int n;

	for (n = 0; n < 2 && ok; n++) {
		u32 start, elapsed = 0;
		int reads;

		ok = false;
		start = rtl9602c_timer1_read(NULL);
		/* A -ETIME only means the event was judged missed; the
		 * pending bit below is the real test.
		 */
		rtl9602c_program(delta[n]);
		for (reads = 0; reads < 200000; reads++) {
			elapsed = (rtl9602c_timer1_read(NULL) - start) & GENMASK(27, 0);
			if (readl(rtl9602c_timer0 + RTL9602C_TIMER_INT) & RTL9602C_TIMER_IRQ_PEND) {
				ok = true;
				break;
			}
			if (elapsed > limit)
				break;
		}
		if (!n)
			first_us = div_u64((u64)elapsed * 1000000, rtl9602c_tick_rate);
	}

	writel(0, rtl9602c_timer0 + RTL9602C_TIMER_CTRL);
	writel(RTL9602C_TIMER_IRQ_PEND, rtl9602c_timer0 + RTL9602C_TIMER_INT);
	if (ok)
		pr_info("rtl9602c-timer0: oneshot self-test passed (1000 us event fired after %u us)\n",
			first_us);
	return ok;
}

void __init rtl9602c_clockevent_init(void)
{
	unsigned int lx_hz = rtl9602c_lx_hz;
	unsigned int divisor = RTL9602C_TIMER_PRESCALE;
	unsigned int irq = RTL9602C_IRQ_BASE + RTL9602C_IRQ_TIMER0;
	bool oneshot = false;
	int ret;

	rtl9602c_timer0 = ioremap(RTL9602C_TIMER0_PERIOD, RTL9602C_TIMER0_IRQ - RTL9602C_TIMER0_PERIOD + 4);
	if (!rtl9602c_timer0)
		panic("rtl9602c-timer: ioremap failed");

	/* ack + disable before reprogramming. */
	if (readl(rtl9602c_timer0 + (RTL9602C_TIMER0_IRQ - RTL9602C_TIMER0_PERIOD)) & RTL9602C_TIMER_IRQ_PEND)
		writel(RTL9602C_TIMER_IRQ_PEND, rtl9602c_timer0 + (RTL9602C_TIMER0_IRQ - RTL9602C_TIMER0_PERIOD));
	writel(0, rtl9602c_timer0 + (RTL9602C_TIMER0_CTRL - RTL9602C_TIMER0_PERIOD));

	/* The clocksource comes first: the oneshot self-test times itself
	 * against TIMER1.
	 */
	rtl9602c_clocksource_init(lx_hz);

	if (rtl9602c_timer1) {
		rtl9602c_tick_rate = lx_hz / RTL9602C_TIMER0_ONESHOT_DIV;
		oneshot = rtl9602c_oneshot_selftest();
		if (!oneshot)
			pr_warn("rtl9602c-timer0: oneshot self-test failed, staying periodic\n");
	} else {
		pr_warn("rtl9602c-timer0: no TIMER1 to time a oneshot self-test, staying periodic\n");
	}

	writel(divisor, rtl9602c_timer0 + (RTL9602C_TIMER0_CTRL - RTL9602C_TIMER0_PERIOD));
	/* MHz first, then (divisor/HZ) -- see the file header for why this
	 * is not (lx_hz / HZ) * divisor.
	 */
	writel((lx_hz / 1000000) * (divisor / HZ),
	       rtl9602c_timer0 + (RTL9602C_TIMER0_PERIOD - RTL9602C_TIMER0_PERIOD));

	rtl9602c_clockevent.cpumask = cpumask_of(0);
	rtl9602c_clockevent.irq = irq;
	if (oneshot) {
		/* Periodic is kept; the core switches to oneshot itself
		 * once the clocksource is high-resolution capable.
		 */
		rtl9602c_clockevent.features |= CLOCK_EVT_FEAT_ONESHOT;
		clockevents_config_and_register(&rtl9602c_clockevent, rtl9602c_tick_rate,
						RTL9602C_TIMER0_MIN_DELTA,
						RTL9602C_TIMER0_MAX_DELTA);
	} else {
		/* Periodic only: no delta conversion is ever used, so
		 * mult/shift stay zero, as in other periodic-only drivers.
		 */
		clockevents_register_device(&rtl9602c_clockevent);
	}

	ret = request_irq(irq, rtl9602c_timer_interrupt, IRQF_TIMER | IRQF_PERCPU,
			   "rtl9602c-timer0", NULL);
	if (ret)
		panic("rtl9602c-timer: request_irq failed (%d)", ret);

	rtl9602c_set_state_periodic(&rtl9602c_clockevent);
}
