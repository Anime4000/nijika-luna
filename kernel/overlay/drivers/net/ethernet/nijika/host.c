// SPDX-License-Identifier: GPL-2.0-only
// SPDX-FileCopyrightText: 2026 Anime4000, ryukura (https://github.com/ryukora)
/*
 * Host port: the SerDes to the SFP cage, and the detection of its mode. Facts and
 * register values: docs/hw/host-serdes.md. Rules: CLAUDE.md, "Host port".
 *
 * Each write of a mode stops our transmitter, and the host sees a link loss. So a mode
 * that is in sync is never written again, and a short loss of the signal writes nothing.
 */
#include <linux/init.h>
#include <linux/jiffies.h>
#include <linux/kernel.h>
#include <linux/moduleparam.h>
#include <linux/mutex.h>
#include <linux/proc_fs.h>
#include <linux/seq_file.h>
#include <linux/string.h>
#include <linux/workqueue.h>

#include "switch.h"

#define SERDES_MODE	0x214
#define  MODE_SEL	0x1f
#define  MODE_PARKED	0x1f
#define  MODE_PHY_SIDE	BIT(8)
#define  MODE_HOLD	BIT(13)
#define  MODE_OTHER	BIT(15)
#define  SERDES_SYNC	BIT(17)
#define  SERDES_SIGNAL	BIT(18)
#define PATCH_DONE	0x110
#define PORT_FORCED	0x180		/* the values of port 0 when they are forced */
#define  FORCED_1G_UP	0x16
#define PORT_STATE	0x198
#define  PORT_LINK	BIT(4)
#define PORT_FORCE	0x1b4		/* which values are forced */
#define  FORCE_ALL	0xfff
#define  FORCE_TX_PAUSE	BIT(6)		/* the switch may send PAUSE frames to the host */
#define RX_UNICAST	0x32220		/* frames from the host */
#define RX_MULTICAST	0x32228
#define RX_BROADCAST	0x3222c
#define TX_BYTES(port)	(0x32028 + 0x80 * (port))	/* two words, the low one first */
#define RX_BYTES(port)	(0x32200 + 0x80 * (port))
#define CHIP_SENSOR	0x138
#define  CHIP_SENSOR_ON	BIT(16)
#define CHIP_DEGREES	0x13c		/* bits 22:16 */
#define PCS_CTRL	0x21c00
#define  PCS_RESTART	BIT(9)
#define  PCS_OFF	BIT(11)
#define  PCS_AUTONEG	BIT(12)
#define TX_MODE		0x22e4c
#define INBAND		0x21808
#define  INBAND_OFF	BIT(8)
#define RX_PULSE	0x21500

enum { FIBER_1G = 1, SGMII_MAC = 3, HISGMII = 4, X2500 = 6, SGMII_FORCE = 7, LOCKED = 8 };

/* In ms */
#define TICK		100
#define TRY_TIME	10000	/* one mode. Sync can take 8 s */
#define TRY_LIMIT	20000	/* the same, with a signal that comes and goes */
#define RATE_TIME	5000	/* signal without sync: the host has another rate */
#define DARK_TIME	300000	/* no signal: then look for a host again */
#define FIXED_TIME	60000	/* a fixed mode that the host does not have */

/* Modes 2, 3, 5 and 7 are known from an image only. No write before a read on a unit
 * confirms them (docs/hw/host-serdes.md, "Open").
 */
#define USABLE	(BIT(FIBER_1G) | BIT(HISGMII) | BIT(X2500) | BIT(LOCKED))
static const u8 order[] = { FIBER_1G, HISGMII, SGMII_MAC, SGMII_FORCE };

static enum { SEARCH, STAY, FIXED, HANDS_OFF } phase;
static DEFINE_MUTEX(lock);
static struct delayed_work work;
static int setting;		/* 0 is auto */
static bool pause;		/* off: a stalled fibre would stop the host for as long */
static int mode, last_good, hint, synced;
static u32 tried;		/* modes of this round */
static u32 frames;		/* the counter when the mode was written */
static u32 now, entered, lit, bad_since, bad_sum;
static bool was_lit;
static unsigned int mode_writes;
static const char *reason = "start";

static bool is_2500(int m)
{
	return m >= HISGMII && m <= X2500;
}

static u32 rate_group(int m)
{
	return is_2500(m) ? BIT(4) | BIT(5) | BIT(6) : BIT(1) | BIT(2) | BIT(3) | BIT(7);
}

static u32 rx_frames(void)
{
	return nj_switch_read(RX_UNICAST) + nj_switch_read(RX_MULTICAST) +
	       nj_switch_read(RX_BROADCAST);
}

/* What port 0 runs with. At 2.5G it gets no link from the SerDes: force it. Value before switch. */
static void write_port(void)
{
	bool fast = is_2500(mode);

	nj_switch_write(PORT_FORCED, (fast ? FORCED_1G_UP : 0) | (pause ? FORCE_TX_PAUSE : 0));
	nj_switch_write(PORT_FORCE, fast ? FORCE_ALL : FORCE_TX_PAUSE);
}

/* The whole sequence of a mode. It parks the lane, sets the analog part, then the mode. */
static void write_mode(int m, const char *why)
{
	bool fast = is_2500(m), pcs_off = m == HISGMII;
	u32 sel = m == HISGMII ? MODE_PHY_SIDE | 0x12 : m == X2500 ? 0x16 : 0x04;
	u32 amplitude = m == HISGMII ? 0x1564 : m == X2500 ? 0x1764 : 0x1264;

	nj_switch_update(SERDES_MODE, MODE_HOLD, MODE_HOLD);
	nj_switch_update(SERDES_MODE, MODE_OTHER | MODE_SEL, MODE_PARKED);
	nj_switch_update(PCS_CTRL, PCS_OFF, pcs_off ? PCS_OFF : 0);
	nj_switch_update(TX_MODE, 0xc000, fast ? 0x4000 : 0);
	nj_switch_write(0x21680, 0);
	nj_switch_write(0x2168c, 0x3001);
	nj_switch_write(0x21698, 0x68);
	nj_switch_write(0x215b8, 0x98c5);
	nj_switch_write(0x215b4, amplitude);
	nj_switch_write(0x215bc, 0x400f);
	nj_switch_write(0x215e4, 0xfc00);
	if (fast) {
		nj_switch_write(0x21700, 0x1800);
		nj_switch_write(0x2170c, 0x7b01);
		nj_switch_write(0x21718, 0x168);
	}
	nj_switch_update(SERDES_MODE, MODE_OTHER | MODE_HOLD | MODE_PHY_SIDE | MODE_SEL, sel);
	nj_switch_update(PATCH_DONE, BIT(0), BIT(0));
	if (fast) {
		nj_switch_write(RX_PULSE, 0x10);
		nj_switch_write(RX_PULSE, 0x30);
		nj_switch_write(RX_PULSE, 0);
	}
	nj_switch_update(INBAND, INBAND_OFF, m == HISGMII ? INBAND_OFF : 0);

	mode = m;
	write_port();
	if (m == X2500)
		nj_switch_update(PCS_CTRL, PCS_AUTONEG, 0);
	else
		nj_switch_update(PCS_CTRL, PCS_AUTONEG | PCS_RESTART, PCS_AUTONEG | PCS_RESTART);

	tried |= BIT(m);
	entered = lit = now;
	was_lit = false;
	bad_since = bad_sum = 0;
	frames = rx_frames();
	mode_writes++;
	reason = why;
	pr_info("nijika-host: mode %d, %s\n", m, why);
}

/* Not tried in this round, usable, and one that the detection knows: not mode 6 */
static bool can_try(int m)
{
	int i;

	for (i = 0; i < ARRAY_SIZE(order); i++)
		if (order[i] == m)
			return (USABLE & BIT(m)) && !(tried & BIT(m));
	return false;
}

static int next_mode(void)
{
	int i;

	if (can_try(last_good))
		return last_good;
	if (can_try(hint))
		return hint;
	for (i = 0; i < ARRAY_SIZE(order); i++)
		if (can_try(order[i]))
			return order[i];
	return 0;
}

static void stay(const char *why)
{
	phase = STAY;
	bad_since = 0;
	reason = why;
	pr_info("nijika-host: stay in mode %d, %s\n", mode, why);
}

static void try_next(const char *why)
{
	int m = next_mode();

	if (!m && synced) {
		/* A host that sends nothing. Its mode was in sync, so go back and stay. */
		if (mode != synced)
			write_mode(synced, "in sync before, the host sends nothing");
		stay("in sync, no frame yet");
		return;
	}
	if (!m) {
		tried = 0;
		m = next_mode();
	}
	phase = SEARCH;
	write_mode(m, why);
}

static void search(const char *why, u32 skip)
{
	tried = skip;
	synced = 0;
	try_next(why);
}

static void step_search(bool sync, bool signal)
{
	if (signal && !was_lit) {	/* a host was plugged in: give it the whole time */
		was_lit = true;
		lit = now;
	}
	if (sync) {
		synced = mode;
		/* At 2.5G the link is forced, so only a frame proves the mode. */
		if (is_2500(mode) || mode == SGMII_FORCE ? rx_frames() != frames :
		    nj_switch_read(PORT_STATE) & PORT_LINK) {
			last_good = mode;
			stay("host found");
			return;
		}
	}
	if (now - lit < TRY_TIME && now - entered < TRY_LIMIT)
		return;
	if (signal && !sync) {
		tried |= rate_group(mode);
		try_next("signal at another rate");
	} else {
		try_next(sync ? "in sync, but no link or frame" : "no signal");
	}
}

static void step_stay(bool sync, bool signal)
{
	static bool dark;

	if (sync) {
		bad_since = 0;
		/* A host that was silent sends now: the mode is proven. */
		if (last_good != mode && rx_frames() != frames) {
			last_good = mode;
			reason = "host found";
		}
		return;
	}
	if (!bad_since || dark != !signal) {
		bad_since = now ?: 1;
		dark = !signal;
	}
	if (signal && now - bad_since >= RATE_TIME)
		search("the host changed its rate", rate_group(mode));
	else if (!signal && now - bad_since >= DARK_TIME)
		search("no signal for 5 minutes", 0);
}

static void step_fixed(bool sync, bool signal)
{
	bad_sum = sync ? 0 : bad_sum + (signal ? now - bad_since : 0);
	bad_since = now;
	if (bad_sum < FIXED_TIME)
		return;
	pr_warn("nijika-host: the host does not have the set mode %d, detection on\n", mode);
	search("the set mode has no sync", rate_group(mode));
}

static void step(void)
{
	u32 v = nj_switch_read(SERDES_MODE);
	bool sync = v & SERDES_SYNC, signal = v & (SERDES_SIGNAL | SERDES_SYNC);

	switch (phase) {
	case SEARCH: step_search(sync, signal); break;
	case STAY: step_stay(sync, signal); break;
	case FIXED: step_fixed(sync, signal); break;
	case HANDS_OFF: break;
	}
}

static void host_work(struct work_struct *w)
{
	mutex_lock(&lock);
	now = jiffies_to_msecs(jiffies);
	step();
	if (phase != HANDS_OFF)
		schedule_delayed_work(&work, msecs_to_jiffies(TICK));
	mutex_unlock(&lock);
}

/* 0 is auto, 1 to 7 a mode, 8 mode 4 without any later write. The same value again
 * writes nothing.
 */
static int apply_setting(int new)
{
	if (new < 0 || new > LOCKED || (new && !(USABLE & BIT(new))))
		return -EINVAL;
	if (new == setting)
		return 0;
	setting = new;
	if (!new) {
		/* The running mode is as good as any to begin with. */
		if (phase == FIXED || phase == HANDS_OFF)
			stay("detection on");
	} else {
		phase = new == LOCKED ? HANDS_OFF : FIXED;
		write_mode(new == LOCKED ? HISGMII : new, new == LOCKED ? "set, locked" : "set");
		bad_since = now;
	}
	return 0;
}

static int mode_set(const char *val, const struct kernel_param *kp)
{
	int new = 0, ret;

	if (!sysfs_streq(val, "auto")) {
		ret = kstrtoint(val, 10, &new);
		if (ret)
			return ret;
	}
	if (!nj_switch_ready())
		return -ENODEV;
	mutex_lock(&lock);
	now = jiffies_to_msecs(jiffies);
	ret = apply_setting(new);
	if (!ret && phase != HANDS_OFF)
		schedule_delayed_work(&work, msecs_to_jiffies(TICK));
	mutex_unlock(&lock);
	return ret;
}

static int mode_get(char *buf, const struct kernel_param *kp)
{
	return setting ? sprintf(buf, "%d\n", setting) : sprintf(buf, "auto\n");
}

/* The mode to try first, from the last boot. It never disturbs a mode that works. */
static int hint_set(const char *val, const struct kernel_param *kp)
{
	int new, ret = kstrtoint(val, 10, &new);

	if (ret || new < 0 || new > 7)
		return ret ?: -EINVAL;
	mutex_lock(&lock);
	hint = new;
	mutex_unlock(&lock);
	return 0;
}

/* Writes the port only, not the SerDes: the link stays, also in mode 8 */
static int pause_set(const char *val, const struct kernel_param *kp)
{
	int new, ret = kstrtoint(val, 10, &new);

	if (ret || new < 0 || new > 1)
		return ret ?: -EINVAL;
	if (!nj_switch_ready())
		return -ENODEV;
	mutex_lock(&lock);
	if (pause != new) {
		pause = new;
		if (mode)
			write_port();
	}
	mutex_unlock(&lock);
	return 0;
}

static int pause_get(char *buf, const struct kernel_param *kp)
{
	return sprintf(buf, "%d\n", pause);
}

static const struct kernel_param_ops pause_ops = { .set = pause_set, .get = pause_get };
static const struct kernel_param_ops mode_ops = { .set = mode_set, .get = mode_get };
static const struct kernel_param_ops hint_ops = { .set = hint_set };
#undef MODULE_PARAM_PREFIX
#define MODULE_PARAM_PREFIX "nijika_host."
module_param_cb(mode, &mode_ops, NULL, 0644);
module_param_cb(first, &hint_ops, NULL, 0200);
module_param_cb(pause, &pause_ops, NULL, 0644);

static int show(struct seq_file *s, void *unused)
{
	static const char * const names[] = { "search", "stay", "fixed", "locked" };
	u32 v = nj_switch_read(SERDES_MODE);

	mutex_lock(&lock);
	if (setting)
		seq_printf(s, "set %d\n", setting);
	else
		seq_puts(s, "set auto\n");
	seq_printf(s, "mode %d\nstate %s\nsync %d\nsignal %d\nlink %d\nframes %u\ngood %d\n",
		   mode, names[phase], !!(v & SERDES_SYNC), !!(v & SERDES_SIGNAL),
		   !!(nj_switch_read(PORT_STATE) & PORT_LINK), rx_frames(), last_good);
	seq_printf(s, "pause %d\n", pause);
	seq_printf(s, "writes %u\nchanged %u\nreason %s\n", mode_writes,
		   ((u32)jiffies_to_msecs(jiffies) - entered) / 1000, reason);
	mutex_unlock(&lock);
	return 0;
}

/* Bytes of the host port and of the PON port, and the temperature of the chip. Read only. */
static u64 bytes(u32 off)
{
	u32 high, low, again = nj_switch_read(off + 4);

	do {	/* the low word can wrap between the two reads */
		high = again;
		low = nj_switch_read(off);
		again = nj_switch_read(off + 4);
	} while (high != again);
	return (u64)high << 32 | low;
}

static int show_ports(struct seq_file *s, void *unused)
{
	static const struct { const char *name; int port; } ports[] = { { "host", 0 }, { "pon", 2 } };
	int i;

	for (i = 0; i < ARRAY_SIZE(ports); i++) {
		seq_printf(s, "%s_rx_bytes %llu\n", ports[i].name, bytes(RX_BYTES(ports[i].port)));
		seq_printf(s, "%s_tx_bytes %llu\n", ports[i].name, bytes(TX_BYTES(ports[i].port)));
	}
	if (nj_switch_read(CHIP_SENSOR) & CHIP_SENSOR_ON)
		seq_printf(s, "chip_mc %u\n", (nj_switch_read(CHIP_DEGREES) >> 16 & 0x7f) * 1000);
	return 0;
}

static int __init host_init(void)
{
	if (!nj_switch_ready())
		return -ENODEV;
	INIT_DELAYED_WORK(&work, host_work);
	now = jiffies_to_msecs(jiffies);
	mutex_lock(&lock);
	search("start", 0);
	mutex_unlock(&lock);
	schedule_delayed_work(&work, msecs_to_jiffies(TICK));
	proc_create_single("nijika_host", 0444, NULL, show);
	proc_create_single("nijika_ports", 0444, NULL, show_ports);
	return 0;
}
device_initcall(host_init);
