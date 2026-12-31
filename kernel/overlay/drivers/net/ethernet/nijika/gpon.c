// SPDX-FileCopyrightText: 2026 Andre Ziviani
// SPDX-License-Identifier: GPL-2.0-only
// Written for Nijika Luna. The timers, the order of the service and the check of the laser
// follow https://github.com/AndreZiviani/odi-oss, commit
// 6aa8212479e2f3312003a5075f4791d95570694a, odi_gpon.c, odi_board.c, odi_ddm.c and
// odi_gpon_ctr.c in kernel/extra/drivers/net/ethernet/odi (GPL-2.0-or-later). The kept O7 and the
// Dying_Gasp follow odi_gpon.c and odi_gpon_hw.c of commit a56b4e73.
/*
 * gpon.c -- start and stop of the PON, the laser, the interrupt, the timers, and the state
 * for the userspace. Facts: docs/hw/gpon.md.
 *
 * A PON is shared: a laser that lights outside its time slot stops all ONUs of the port. So
 * nothing starts by itself. The laser goes on last, and only when the laser driver chip is
 * known, the reset of the MAC is complete and its tables are clean.
 */
#include <linux/delay.h>
#include <linux/errno.h>
#include <linux/hex.h>
#include <linux/init.h>
#include <linux/interrupt.h>
#include <linux/io.h>
#include <linux/jiffies.h>
#include <linux/kernel.h>
#include <linux/math64.h>
#include <linux/moduleparam.h>
#include <linux/mutex.h>
#include <linux/notifier.h>
#include <linux/panic_notifier.h>
#include <linux/proc_fs.h>
#include <linux/reboot.h>
#include <linux/seq_file.h>
#include <linux/spinlock.h>
#include <linux/string.h>
#include <linux/timer.h>
#include <linux/umh.h>
#include <linux/workqueue.h>
#include <asm/mach-rtl9602c/irq.h>
#include <asm/mach-rtl9602c/regs.h>

#include "bridge.h"
#include "gpon_cam.h"
#include "gpon_drv.h"
#include "gpon_hw.h"
#include "gpon_init.h"
#include "i2c.h"
#include "switch.h"

#define SOC_BASE	0x18000000
#define SOC_SIZE	0x4000
#define GPIO_OUTPUT	0x3308		/* 1: the pin is an output */
#define GPIO_LEVEL	0x330c
#define  TX_OFF		BIT(13)		/* "transmitter off" of the module */
#define PIN_IS_GPIO	0x48
#define  MODULE_PINS	0x08082001

#define CHIP_IRQ_POLARITY	0x1d000
#define CHIP_IRQ_ENABLE		0x1d00c
#define CHIP_IRQ_PENDING	0x1d010
#define  CHIP_IRQ_GPON		BIT(10)
#define  CHIP_IRQ_ALL		0x7ffff
#define MAC_IRQ_ON		0x22	/* both framers */

/* The receiver, with the values of the recorded start */
#define RX_ENABLE	0x22500
#define  RX_OFF		0x10
#define  RX_ON		0x30
#define RX_LOSS		0x225b0
#define  LOSS_OFF	0x4848
#define  LOSS_ON	0xc848

#define SERIAL_SLOT	0x600		/* the MAC sends this one by itself */
#define SEND		BIT(0)

/* The laser driver that loads its calibration by itself: GN25L95 */
#define LASER_ID_PAGE	2
#define LASER_ID_BYTE	0xa0
#define LASER_ID	0x6a

/* In ms. TO1 and TO2 are the values of G.984.3 10.2.1. */
#define TO1		10000
#define TO2		100
#define LINE_POLL	100
#define COUNT_PERIOD	1000
#define RELOCK		1000	/* light but no frames: free the receiver, */
#define RELOCK_SLOW	10000	/* and after some tries less often */
#define RELOCK_FAST	6

/* tools/switch-table.py makes the tables */
enum { DO_REG, DO_SOC, DO_SERIAL, DO_RESET_END };
struct step {
	u32 what;	/* bits 31:28: one of these, below: where */
	u32 val;	/* DO_SERIAL: which two bytes, 0 to 3 */
};
#include "gpon_table.inc"

static DEFINE_MUTEX(control);		/* start, stop and the settings */
static DEFINE_SPINLOCK(lock);		/* all below, and the MAC */
static struct nj_gpon_fsm fsm;
static void __iomem *soc;
static bool serial_set, password_set;
static bool mac_started, on, laser_on;
static int laser_id = -1;
static struct nj_gpon_clean_report tables;
static struct timer_list to1_timer, to2_timer, line_timer, rei_timer, count_timer;
static u32 rei_period;
static u8 rei_number;
static u32 alarms;
static u64 state_since;
static bool wanted;			/* the setting. on is the state. */
/* Settings, read at a start of the PON or at a reboot */
static bool laser_unverified, dying_gasp, keep_disable, mcast_drop;
/* The OLT disabled this ONU and has not enabled it since. The userspace writes it before the
 * start, and a program of it keeps it on the flash (held_saved: what that program knows).
 */
static bool held, held_saved;
static u32 no_frames_since;
static bool rx_is_off;
static unsigned int relock_tries, relock_done, relock_count;
static unsigned int irqs, to1_count, to2_count, rei_count;

/* ---- the log. A line on the serial console takes 10 ms, and an answer to the OLT must
 * not wait for it. So the lines are printed later, with the time of the event.
 */
struct event {
	u32 ms;
	u8 from, to, onu_id;
	const char *cause;	/* a string that stays */
};
static struct event events[16];
static unsigned int events_in, events_out;

/* An OLT sends each message three times, and some of them each second for ever. The same one again in the
 * same stay in a state is counted, so the messages of an activation stay here.
 */
struct ploam_entry {
	u32 ms, last;
	u32 count;
	u32 stay;
	u8 sent;
	struct nj_gpon_ploam msg;
};
static struct ploam_entry ploams[64];
static u32 state_stay;		/* one more with each change of the state */
static unsigned int ploams_in;

static u32 now_ms(void)
{
	return jiffies_to_msecs(jiffies - INITIAL_JIFFIES);
}

static void save_held(void)
{
	static char *envp[] = { "PATH=/sbin:/bin:/usr/sbin:/usr/bin", NULL };
	char *argv[] = { "/usr/libexec/nijika/gpon-hold", NULL, NULL };
	unsigned long flags;
	bool now, change;

	spin_lock_irqsave(&lock, flags);
	now = held;
	change = held != held_saved;
	held_saved = now;
	spin_unlock_irqrestore(&lock, flags);
	if (!change)
		return;
	argv[1] = now ? "1" : "0";
	pr_info("nijika-gpon: %s\n", now ? "disabled by the OLT, kept until the OLT enables this ONU" :
		"enabled by the OLT");
	if (call_usermodehelper(argv[0], argv, envp, UMH_WAIT_EXEC))
		pr_warn("nijika-gpon: the disabled state is not stored\n");
}

static void log_work_fn(struct work_struct *w)
{
	struct event e;
	unsigned long flags;
	unsigned int done;

	save_held();
	spin_lock_irqsave(&lock, flags);
	done = relock_done;
	relock_done = 0;
	spin_unlock_irqrestore(&lock, flags);
	if (done)
		pr_info("nijika-gpon: frames again after %u tries to free the receiver\n", done);
	for (;;) {
		spin_lock_irqsave(&lock, flags);
		if (events_out == events_in) {
			spin_unlock_irqrestore(&lock, flags);
			return;
		}
		if (events_in - events_out > ARRAY_SIZE(events))
			events_out = events_in - ARRAY_SIZE(events);
		e = events[events_out++ % ARRAY_SIZE(events)];
		spin_unlock_irqrestore(&lock, flags);
		pr_info("nijika-gpon: %u.%03u O%u to O%u, %s, ONU-ID %u\n", e.ms / 1000,
			e.ms % 1000, e.from, e.to, e.cause, e.onu_id);
	}
}
static DECLARE_WORK(log_work, log_work_fn);

static void note_change(enum nj_gpon_state from, const char *cause)
{
	if (fsm.state == from)
		return;
	/* Only the OLT leads into O7, and out of it to O2. A stop leads to O1. */
	if (fsm.state == NJ_GPON_STATE_O7 && keep_disable)
		held = true;
	else if (from == NJ_GPON_STATE_O7 && fsm.state == NJ_GPON_STATE_O2)
		held = false;
	state_stay++;
	events[events_in++ % ARRAY_SIZE(events)] = (struct event){
		.ms = now_ms(), .from = from, .to = fsm.state, .onu_id = fsm.onu_id,
		.cause = cause,
	};
	state_since = get_jiffies_64();
	schedule_work(&log_work);
}

void nj_gpon_note_ploam(unsigned int dir, const struct nj_gpon_ploam *msg)
{
	u32 now = now_ms();
	unsigned int i;

	for (i = 1; i <= 8 && i <= ploams_in; i++) {
		struct ploam_entry *e = &ploams[(ploams_in - i) % ARRAY_SIZE(ploams)];

		if (e->stay != state_stay)
			break;
		if (e->sent == dir && e->msg.onu_id == msg->onu_id && e->msg.type == msg->type &&
		    !memcmp(e->msg.content, msg->content, sizeof(msg->content))) {
			e->count++;
			e->last = now;
			return;
		}
	}
	ploams[ploams_in++ % ARRAY_SIZE(ploams)] = (struct ploam_entry){
		.ms = now, .last = now, .count = 1, .stay = state_stay, .sent = dir, .msg = *msg,
	};
}

/* ---- the counters. Each is cleared by a read, so this is the only reader. */

struct counter {
	const char *name;
	u32 where;	/* a register, or below 0x100: bank and number */
	u8 shift, bits;
};
#define DS_GEM(n)	(0x10 | (n))
#define US(n)		(0x20 | (n))
#define SUPERFRAME	0x701048
#define SUPERFRAME_MASK	0x3fffffffU
/* Fields of one register are next to each other. */
static const struct counter counters[] = {
	{ "ds_bip_blocks", 0x701180, 0, 32 },
	{ "ds_bip_bits", 0x701184, 0, 32 },
	{ "ds_fec_corrected_bits", 0x701188, 0, 32 },
	{ "ds_fec_corrected_bytes", 0x70118c, 0, 32 },
	{ "ds_fec_corrected_words", 0x701190, 0, 32 },
	{ "ds_fec_lost_words", 0x701194, 0, 32 },
	{ "ds_superframe_lost", 0x701198, 0, 16 },
	{ "ds_plend_failed", 0x701198, 16, 16 },
	{ "ds_ploam", 0x70119c, 0, 32 },
	{ "ds_ploam_crc_errors", 0x7011a0, 0, 16 },
	{ "ds_ploam_overflow", 0x7011a0, 16, 16 },
	{ "ds_bwmap_crc_errors", 0x7011a4, 0, 16 },
	{ "ds_bwmap_overflow", 0x7011a4, 16, 16 },
	{ "ds_serial_requests", 0x7011ac, 0, 16 },
	{ "ds_ranging_requests", 0x7011ac, 16, 16 },
	{ "ds_bwmap", 0x7011b0, 0, 32 },
	{ "ds_gem_lost", 0x7011b4, 0, 32 },
	{ "ds_gem_hec_corrected", 0x7011b8, 0, 32 },
	{ "ds_gem_idle", 0x7011bc, 0, 32 },	/* of 5 bytes, for all ONUs of the PON */
	{ "ds_gem_frames", 0x7011c4, 0, 32 },
	{ "ds_omci", DS_GEM(6), 0, 32 },
	{ "us_bursts", US(0), 0, 16 },
	{ "us_ploam", US(0), 16, 16 },
	{ "us_reports", US(1), 0, 16 },
	{ "us_gem_frames", US(1), 16, 16 },
	{ "us_ploam_empty", US(3), 0, 16 },
	{ "us_ploam_serial", US(3), 16, 16 },
	{ "us_gem_bytes", US(4), 0, 32 },
};
static u64 sums[ARRAY_SIZE(counters)];
static u64 bip_sent;
static u64 ds_frames;		/* of 125 us, counted with the idle GEM frames */
static u32 superframe;

static u32 read_counter(u32 where)
{
	bool upstream = where & 0x20;

	if (where >= 0x100)
		return nj_switch_read(where);
	nj_switch_write(upstream ? NJ_GPON_USF_MISC_SEL_OFF : NJ_GPON_DS_GEM_MISC_SEL_OFF,
			where & 0xf);
	return nj_switch_read(upstream ? NJ_GPON_USF_MISC_COUNT_OFF :
			      NJ_GPON_DS_GEM_MISC_COUNT_OFF);
}

static void count(void)
{
	u32 v = 0, where = 0, now = nj_switch_read(SUPERFRAME) & SUPERFRAME_MASK;
	int i;

	ds_frames += (now - superframe) & SUPERFRAME_MASK;
	superframe = now;
	for (i = 0; i < ARRAY_SIZE(counters); i++) {
		const struct counter *c = &counters[i];

		if (c->where != where) {
			where = c->where;
			v = read_counter(where);
		}
		sums[i] += v >> c->shift & (c->bits == 32 ? ~0u : (1u << c->bits) - 1);
	}
}

/* ---- the laser */

static void soc_update(u32 off, u32 mask, u32 val)
{
	__raw_writel((__raw_readl(soc + off) & ~mask) | val, soc + off);
}

/* The level goes first, so that the pin is not driven to the other level. */
static void laser_off(void)
{
	soc_update(GPIO_LEVEL, TX_OFF, TX_OFF);
	laser_on = false;
}

static void laser_light(void)
{
	soc_update(GPIO_LEVEL, TX_OFF, 0);
	soc_update(GPIO_OUTPUT, TX_OFF, TX_OFF);
	laser_on = true;
}

void nj_gpon_tx_disable(int disable)
{
	if (disable)
		laser_off();
	else if (on)
		laser_light();
}

static int select_page(u8 want)
{
	u8 page;
	int i, ret = nj_i2c_read_bytes(NJ_I2C_SEL_A2, NJ_I2C_A2_PAGE_SELECT, &page, 1);

	/* The module keeps this byte, so a write that changes nothing is not made. */
	if (ret || page == want)
		return ret;
	ret = nj_i2c_write_byte(NJ_I2C_SEL_A2, NJ_I2C_A2_PAGE_SELECT, want);
	/* After it the module may not answer for a while. */
	for (i = 0; !ret && i < 20; i++) {
		if (!nj_i2c_read_bytes(NJ_I2C_SEL_A2, NJ_I2C_A2_PAGE_SELECT, &page, 1) &&
		    page == want)
			return 0;
		msleep(10);
	}
	return ret ?: -EIO;
}

/* The ID of the laser driver chip, or an error. The page of the module is put back. */
static int read_laser_id(void)
{
	int try, ret = -EIO, back;
	u8 page, id;

	for (try = 0; try < 3; try++) {
		if (try)
			msleep(200);
		ret = nj_i2c_read_bytes(NJ_I2C_SEL_A2, NJ_I2C_A2_PAGE_SELECT, &page, 1);
		if (!ret)
			break;
	}
	if (ret)
		return ret;
	for (try = 0; try < 3; try++) {
		if (try)
			msleep(200);
		ret = select_page(LASER_ID_PAGE);
		if (!ret)
			ret = nj_i2c_read_bytes(NJ_I2C_SEL_A2, LASER_ID_BYTE, &id, 1);
		if (!ret)
			break;
	}
	back = select_page(page);
	if (back)
		pr_warn("nijika-gpon: the module is not back on page %u (%d)\n", page, back);
	return ret ?: id;
}

/* ---- timers, all with the lock held */

static void timer_wanted(struct timer_list *t, bool wanted, u32 ms)
{
	/* One that runs is not started again: it counts from the entry to the state. */
	if (!wanted)
		timer_delete(t);
	else if (!timer_pending(t))
		mod_timer(t, jiffies + msecs_to_jiffies(ms));
}

static void set_timers(void)
{
	enum nj_gpon_state s = fsm.state;
	/* A downstream frame is 125 us */
	u32 period = s == NJ_GPON_STATE_O5 ? nj_gpon_hw_get_ber_interval_frames() / 8 : 0;

	timer_wanted(&to1_timer, s == NJ_GPON_STATE_O3 || s == NJ_GPON_STATE_O4, TO1);
	timer_wanted(&to2_timer, s == NJ_GPON_STATE_O6, TO2);
	timer_wanted(&line_timer, on, LINE_POLL);
	timer_wanted(&count_timer, on, COUNT_PERIOD);
	if (period != rei_period)
		timer_delete(&rei_timer);
	rei_period = period;
	timer_wanted(&rei_timer, period, period);
}

/* LOS and LOF to the state machine */
static void check_line(void)
{
	struct nj_gpon_line_sample s;
	enum nj_gpon_state before = fsm.state;

	nj_gpon_line_sample(&fsm, on, &s);
	if (s.dark)
		return;
	alarms = s.alarms;
	if (s.fed)
		note_change(before, s.cause);
}

static void rx_on(void)
{
	nj_switch_write(RX_LOSS, LOSS_ON);
	nj_switch_write(RX_ENABLE, RX_ON);
	rx_is_off = false;
}

static void restart_fn(struct work_struct *w);
static DECLARE_DELAYED_WORK(restart_work, restart_fn);

/* After a fibre was plugged in, the receiver can stay without frames for ever, with good
 * light. Then it is turned off for one poll: first the receiver, then its loss detection, in
 * turn. When that does not help, the whole MAC is started again. It never gives up.
 */
static void free_receiver(void)
{
	u32 now = now_ms() | 1;
	bool lof = alarms & NJ_GPON_DSF_ALARM_STATE_LOF_NOW;
	bool los = alarms & NJ_GPON_DSF_ALARM_STATE_LOS_NOW;

	if (rx_is_off) {
		rx_on();
		no_frames_since = now;
		return;
	}
	if (!on || los || !lof || fsm.state != NJ_GPON_STATE_O1) {
		no_frames_since = 0;
		if (relock_tries && !lof && !los) {
			relock_done = relock_tries;
			relock_tries = 0;
			schedule_work(&log_work);
		}
		return;
	}
	if (!no_frames_since)
		no_frames_since = now;
	if (now - no_frames_since < (relock_tries < RELOCK_FAST ? RELOCK : RELOCK_SLOW))
		return;
	no_frames_since = now;
	relock_tries++;
	relock_count++;
	if (relock_tries % (RELOCK_FAST + 1) == 0) {
		schedule_delayed_work(&restart_work, 0);
		return;
	}
	rx_is_off = true;
	if (relock_tries & 1)
		nj_switch_write(RX_ENABLE, RX_OFF);
	else
		nj_switch_write(RX_LOSS, LOSS_OFF);
}

static void give_event(enum nj_gpon_event event)
{
	enum nj_gpon_state before = fsm.state;
	struct nj_gpon_fsm_cause cause;

	nj_gpon_fsm_cause(event, NULL, &cause);
	nj_gpon_fsm_handle_event(&fsm, nj_gpon_hw_ops(), NULL, event, NULL);
	note_change(before, cause.name);
}

static void to1_fn(struct timer_list *t)
{
	unsigned long flags;

	spin_lock_irqsave(&lock, flags);
	/* The timer can run while an interrupt just left the state. */
	if (!timer_pending(t) &&
	    (fsm.state == NJ_GPON_STATE_O3 || fsm.state == NJ_GPON_STATE_O4)) {
		to1_count++;
		give_event(NJ_GPON_EVENT_TO1_EXPIRE);
	}
	check_line();
	set_timers();
	spin_unlock_irqrestore(&lock, flags);
}

static void to2_fn(struct timer_list *t)
{
	unsigned long flags;

	spin_lock_irqsave(&lock, flags);
	if (!timer_pending(t) && fsm.state == NJ_GPON_STATE_O6) {
		to2_count++;
		give_event(NJ_GPON_EVENT_TO2_EXPIRE);
	}
	/* The light can be back already: then O1 goes to O2 now. */
	check_line();
	set_timers();
	spin_unlock_irqrestore(&lock, flags);
}

static void line_fn(struct timer_list *t)
{
	unsigned long flags;

	spin_lock_irqsave(&lock, flags);
	check_line();
	free_receiver();
	set_timers();
	spin_unlock_irqrestore(&lock, flags);
}

static void count_fn(struct timer_list *t)
{
	unsigned long flags;

	spin_lock_irqsave(&lock, flags);
	if (on)
		count();
	set_timers();
	spin_unlock_irqrestore(&lock, flags);
}

/* The error count of the downstream since the last message (G.984.3 9.2.4.8) */
static void rei_fn(struct timer_list *t)
{
	struct nj_gpon_ploam msg;
	unsigned long flags;

	spin_lock_irqsave(&lock, flags);
	check_line();
	if (on && fsm.state == NJ_GPON_STATE_O5) {
		count();
		rei_number = (rei_number + 1) & 0xf;
		nj_gpon_encode_rei(fsm.onu_id, min_t(u64, sums[0] - bip_sent, U32_MAX),
				   rei_number, &msg);
		bip_sent = sums[0];
		nj_gpon_hw_send_us_ploam(&msg);
		rei_count++;
	}
	set_timers();
	spin_unlock_irqrestore(&lock, flags);
}

/* ---- the interrupt */

void nj_gpon_note_message(enum nj_gpon_state prev, const struct nj_gpon_ploam *msg)
{
	struct nj_gpon_fsm_cause cause;

	nj_gpon_fsm_cause(NJ_GPON_EVENT_PLOAM_RX, msg, &cause);
	/* The errors before O5 are not for the first REI. */
	if (prev != fsm.state && fsm.state == NJ_GPON_STATE_O5) {
		count();
		bip_sent = sums[0];
	}
	note_change(prev, cause.name);
	set_timers();
}

static irqreturn_t chip_irq(int irq, void *unused)
{
	u32 pending;

	spin_lock(&lock);
	pending = nj_switch_read(CHIP_IRQ_ENABLE) & nj_switch_read(CHIP_IRQ_PENDING);
	if (pending & CHIP_IRQ_GPON) {
		irqs++;
		/* The line first: a message then meets the state that the light allows. */
		check_line();
		nj_gpon_isr_poll(&fsm, NULL);
		set_timers();
	}
	/* Each source that is left pending would come again at once. */
	if (pending)
		nj_switch_write(CHIP_IRQ_PENDING, pending);
	spin_unlock(&lock);
	return pending ? IRQ_HANDLED : IRQ_NONE;
}

/* ---- start and stop */

/* The recorded sequence. gpon_init.c does its part where the reset of the MAC ends. */
static int play(const struct step *s, size_t n, bool read_first)
{
	unsigned int polls;
	int ret = 0;

	for (; !ret && n; s++, n--) {
		u32 where = s->what & GENMASK(27, 0);
		u32 val = s->val;

		switch (s->what >> 28) {
		case DO_SOC:
			__raw_writel(val, soc + where);
			continue;
		case DO_SERIAL:
			val = fsm.serial_number[2 * val] << 8 | fsm.serial_number[2 * val + 1];
			break;
		}
		if (read_first)
			nj_switch_read(where);
		nj_switch_write(where, val);
		if (s->what >> 28 == DO_RESET_END) {
			ret = nj_gpon_init_reset_wait(&polls);
			if (!ret)
				ret = nj_gpon_init_clean_tables(&tables);
		}
	}
	return ret;
}

/* What the MAC answers to a request for the serial number */
static void write_serial(void)
{
	const u8 *s = fsm.serial_number;
	int i;

	nj_switch_write(NJ_GPON_USF_PLOAM_TX_CTL_OFF, SERIAL_SLOT);
	nj_switch_write(NJ_GPON_USF_PLOAM_TX_WORD(0),
			NJ_GPON_ONU_ID_BROADCAST << 8 | NJ_GPON_US_SERIAL_NUMBER_ONU);
	for (i = 0; i < 4; i++)
		nj_switch_write(NJ_GPON_USF_PLOAM_TX_WORD(1 + i), s[2 * i] << 8 | s[2 * i + 1]);
	nj_switch_write(NJ_GPON_USF_PLOAM_TX_WORD(5), 5);
	nj_switch_write(NJ_GPON_USF_PLOAM_TX_CTL_OFF, SERIAL_SLOT | SEND);
}

/* Without this the answers to the OLT stay in the switch, with no error anywhere */
static int start_omci_queue(void)
{
	int ret;

	nj_switch_update(NJ_PONQ_TCONT_ON, BIT(16), BIT(16));
	nj_switch_write(NJ_PONQ_DRAIN, 64 << 3 | BIT(2) | BIT(1));
	ret = nj_switch_wait(NJ_PONQ_DRAIN, NJ_PONQ_DRAIN_RUNS, 0, 1, 1000, NULL);
	nj_switch_write(NJ_PONQ_TCONT_QUEUES(16), BIT(0));
	return ret;
}

/* ---- for bridge.c */

static u32 mac_starts;

u32 nj_gpon_ready(void)
{
	unsigned long flags;
	u32 n;

	spin_lock_irqsave(&lock, flags);
	n = on && fsm.state == NJ_GPON_STATE_O5 ? mac_starts : 0;
	spin_unlock_irqrestore(&lock, flags);
	return n;
}

int nj_gpon_tcont(u16 alloc_id)
{
	unsigned long flags;
	int row;

	spin_lock_irqsave(&lock, flags);
	row = nj_gpon_hw_tcont(alloc_id);
	spin_unlock_irqrestore(&lock, flags);
	return row;
}

int nj_gpon_data_port(unsigned int row, u16 gem, u8 type)
{
	unsigned long flags;
	int rc = -ENODEV;

	spin_lock_irqsave(&lock, flags);
	if (mac_started)
		rc = nj_gpon_hw_data_port(row, gem, type);
	spin_unlock_irqrestore(&lock, flags);
	return rc;
}

static int prepare_module(void)
{
	int ret;

	nj_switch_write(PIN_IS_GPIO, MODULE_PINS);
	play(module_steps, ARRAY_SIZE(module_steps), true);
	ret = read_laser_id();
	laser_id = ret;
	if (ret != LASER_ID && laser_unverified) {
		pr_warn("nijika-gpon: laser driver not verified (%d), started by BOSA_LASER_UNVERIFIED\n", ret);
		return 0;
	}
	if (ret < 0) {
		pr_err("nijika-gpon: no answer from the laser driver (%d), PON stays off\n", ret);
		return ret;
	}
	if (ret != LASER_ID) {
		pr_err("nijika-gpon: laser driver 0x%02x is not known, PON stays off\n", ret);
		return -ENODEV;
	}
	return 0;
}

static int start(void)
{
	unsigned long flags;
	enum nj_gpon_state before;
	bool first = !mac_started;
	int ret = 0;

	if (!serial_set) {
		pr_err("nijika-gpon: no serial number, PON stays off\n");
		return -EINVAL;
	}
	if (laser_id != LASER_ID)
		ret = prepare_module();
	if (ret)
		return ret;

	spin_lock_irqsave(&lock, flags);
	before = fsm.state;
	if (!mac_started) {
		nj_gpon_hw_reset();
		play(mac_steps, ARRAY_SIZE(mac_steps), true);
		ret = start_omci_queue();
		if (!ret)
			ret = play(start_steps, ARRAY_SIZE(start_steps), false);
		if (ret) {
			/* No interrupt of a MAC in an unknown state */
			nj_switch_write(NJ_GPON_PONMAC_IRQ_ENABLE_OFF, 0);
			goto out;
		}
		nj_switch_limits();
		if (mcast_drop)
			nj_gpon_hw_drop_multicast();
		nj_switch_write(NJ_GPON_PONMAC_IRQ_ENABLE_OFF, MAC_IRQ_ON);
		mac_started = true;
		mac_starts++;
		count();	/* what was in the counters before is not ours */
		memset(sums, 0, sizeof(sums));
		ds_frames = 0;
		bip_sent = 0;
	}
	write_serial();
	on = true;
	nj_gpon_verb_activate(&fsm, held);
	if (!held)
		laser_light();
	note_change(before, "start");
	check_line();
	set_timers();
	nj_switch_update(CHIP_IRQ_ENABLE, CHIP_IRQ_GPON, CHIP_IRQ_GPON);
out:
	spin_unlock_irqrestore(&lock, flags);
	if (ret)
		pr_err("nijika-gpon: the MAC is not ready (%d), PON stays off\n", ret);
	else if (!first)
		pr_info("nijika-gpon: started again\n");
	else
		pr_info("nijika-gpon: started, tables had %u GEM ports, %u Alloc-IDs, %u groups\n",
			tables.before.gem, tables.before.alloc, tables.before.mcast);
	return ret;
}

static void stop(const char *cause)
{
	enum nj_gpon_state before;
	unsigned long flags;

	spin_lock_irqsave(&lock, flags);
	if (on) {
		before = fsm.state;
		laser_off();
		on = false;
		nj_switch_update(CHIP_IRQ_ENABLE, CHIP_IRQ_GPON, 0);
		if (rx_is_off)
			rx_on();
		no_frames_since = 0;
		nj_gpon_verb_deactivate(&fsm);
		nj_switch_write(NJ_MAX_FRAME_1, 0);
		note_change(before, cause);
		set_timers();
	}
	spin_unlock_irqrestore(&lock, flags);
}

/* All of the MAC again, with the laser off until it is ready. */
static void restart_fn(struct work_struct *w)
{
	mutex_lock(&control);
	if (wanted) {
		stop("receiver");
		mac_started = false;
		if (start())
			schedule_delayed_work(&restart_work, msecs_to_jiffies(60000));
	}
	mutex_unlock(&control);
}

/* ---- settings: /sys/module/nijika_gpon/parameters */

static int on_set(const char *val, const struct kernel_param *kp)
{
	bool want;
	int ret = kstrtobool(val, &want);

	if (ret)
		return ret;
	if (!nj_switch_ready() || !soc)
		return -ENODEV;
	mutex_lock(&control);
	if (want && !on)
		ret = start();
	else if (!want)
		stop("stop");
	wanted = want && !ret;
	mutex_unlock(&control);
	return ret;
}

static int on_get(char *buf, const struct kernel_param *kp)
{
	return sprintf(buf, "%d\n", on);
}

/* 4 letters and 8 hex digits. Only while the PON is off. */
static int serial_param_set(const char *val, const struct kernel_param *kp)
{
	size_t n = strcspn(val, "\n");
	u8 sn[8];
	int ret = -EBUSY;

	if (n != 12 || hex2bin(sn + 4, val + 4, 4))
		return -EINVAL;
	memcpy(sn, val, 4);
	mutex_lock(&control);
	if (!on) {
		nj_gpon_fsm_set_serial_number(&fsm, sn);
		serial_set = true;
		ret = 0;
	}
	mutex_unlock(&control);
	return ret;
}

/* 1 to 10 characters, or 20 hex digits, or 0x and up to 20 hex digits. Empty: none. */
static int password_param_set(const char *val, const struct kernel_param *kp)
{
	size_t n = strcspn(val, "\n");
	bool hex = n > 2 && val[0] == '0' && (val[1] == 'x' || val[1] == 'X');
	u8 pw[10] = { 0 };
	int ret = -EBUSY;

	if (hex) {
		val += 2;
		n -= 2;
	}
	if (hex || n == 20) {
		if (n % 2 || n > 20 || hex2bin(pw, val, n / 2))
			return -EINVAL;
	} else {
		if (n > 10)
			return -EINVAL;
		memcpy(pw, val, n);
	}
	mutex_lock(&control);
	if (!on) {
		nj_gpon_fsm_set_password(&fsm, pw);
		password_set = n;
		ret = 0;
	}
	mutex_unlock(&control);
	memzero_explicit(pw, sizeof(pw));
	return ret;
}

static const struct kernel_param_ops on_ops = { .set = on_set, .get = on_get };
static const struct kernel_param_ops serial_ops = { .set = serial_param_set };
static const struct kernel_param_ops password_ops = { .set = password_param_set };
#undef MODULE_PARAM_PREFIX
#define MODULE_PARAM_PREFIX "nijika_gpon."
module_param_cb(on, &on_ops, NULL, 0644);
module_param_cb(serial, &serial_ops, NULL, 0200);
module_param_cb(password, &password_ops, NULL, 0200);
module_param(laser_unverified, bool, 0600);
module_param(dying_gasp, bool, 0600);
module_param(keep_disable, bool, 0600);
module_param(mcast_drop, bool, 0600);
module_param(held, bool, 0600);

/* ---- state, for root only */

static int show_state(struct seq_file *s, void *unused)
{
	struct nj_gpon_ranging_dbg r;
	unsigned int rx, tx, n, i;
	unsigned long flags;
	uint16_t ids[32];
	struct nj_gpon_fsm f;
	u32 alarm_word, seconds;

	spin_lock_irqsave(&lock, flags);
	f = fsm;
	alarm_word = alarms;
	seconds = div_u64(get_jiffies_64() - state_since, HZ);
	nj_gpon_get_ranging_dbg(&r);
	nj_gpon_get_ploam_counts(&rx, &tx);
	n = nj_gpon_get_alloc_ids(ids, ARRAY_SIZE(ids));
	spin_unlock_irqrestore(&lock, flags);

	seq_printf(s, "on %d\nstate O%d\nstate_seconds %u\nlaser %d\n", on, f.state, seconds,
		   laser_on);
	if (laser_id >= 0)
		seq_printf(s, "laser_driver 0x%02x\n", laser_id);
	seq_printf(s, "held %d\n", held);
	if (serial_set)
		seq_printf(s, "serial %.4s%4phN\n", f.serial_number, f.serial_number + 4);
	seq_printf(s, "password %s\n", password_set ? "set" : "none");
	if (on)
		seq_printf(s, "los %d\nlof %d\n", !!(alarm_word & NJ_GPON_DSF_ALARM_STATE_LOS_NOW),
			   !!(alarm_word & NJ_GPON_DSF_ALARM_STATE_LOF_NOW));
	if (f.state >= NJ_GPON_STATE_O4 && f.state <= NJ_GPON_STATE_O6)
		seq_printf(s, "onu_id %u\n", f.onu_id);
	if (r.valid)
		seq_printf(s, "delay_bits %u\ndelay_written %u %u\n", r.eqd_bits, r.multframe,
			   r.inframe);
	seq_puts(s, "alloc_ids");
	for (i = 0; i < n; i++)
		seq_printf(s, " %u", ids[i]);
	seq_printf(s, "\nploam_received %u\nploam_sent %u\nploam_not_sent %u\n", rx, tx,
		   nj_gpon_get_ploam_us_dropped());
	seq_printf(s, "receiver_tries %u\n", relock_count);
	seq_printf(s, "interrupts %u\nto1 %u\nto2 %u\nrei %u\ndeactivated %u\n", irqs, to1_count,
		   to2_count, rei_count, f.deact_directed);
	return 0;
}

static int show_counters(struct seq_file *s, void *unused)
{
	unsigned long flags;
	u64 copy[ARRAY_SIZE(sums)], frames;
	int i;

	spin_lock_irqsave(&lock, flags);
	if (on)
		count();
	memcpy(copy, sums, sizeof(copy));
	frames = ds_frames;
	spin_unlock_irqrestore(&lock, flags);
	seq_printf(s, "ds_frames %llu\nds_fec %d\n", frames,
		   !!(nj_switch_read(NJ_GPON_DSF_ALARM_STATE_OFF) & NJ_GPON_DSF_ALARM_STATE_FEC_NOW));
	for (i = 0; i < ARRAY_SIZE(counters); i++)
		seq_printf(s, "%s %llu\n", counters[i].name, copy[i]);
	return 0;
}

static int show_ploam(struct seq_file *s, void *unused)
{
	static struct ploam_entry copy[ARRAY_SIZE(ploams)];
	static DEFINE_MUTEX(copy_lock);
	char text[NJ_GPON_PLOAM_RING_CONTENT_CHARS];
	unsigned int i, end;
	unsigned long flags;

	mutex_lock(&copy_lock);
	spin_lock_irqsave(&lock, flags);
	memcpy(copy, ploams, sizeof(copy));
	end = ploams_in;
	spin_unlock_irqrestore(&lock, flags);
	for (i = end > ARRAY_SIZE(copy) ? end - ARRAY_SIZE(copy) : 0; i != end; i++) {
		const struct ploam_entry *e = &copy[i % ARRAY_SIZE(copy)];

		nj_gpon_ploam_ring_content(e->sent, e->msg.type, e->msg.content, text);
		seq_printf(s, "%u.%03u %s id %u type 0x%02x %s count %u last %u.%03u number %u\n",
			   e->ms / 1000, e->ms % 1000, e->sent ? "sent" : "received", e->msg.onu_id,
			   e->msg.type, text, e->count, e->last / 1000, e->last % 1000, i);
	}
	mutex_unlock(&copy_lock);
	return 0;
}

/* A value of the module, 16 bits in two transactions: when the first byte is another one
 * after them, the module changed the value between the two.
 */
static int read_value(u32 byte, u16 *v)
{
	u8 b[2], again;
	int ret, try;

	for (try = 0; try < 3; try++) {
		ret = nj_i2c_read_bytes(NJ_I2C_SEL_A2, byte, b, 2);
		if (!ret)
			ret = nj_i2c_read_bytes(NJ_I2C_SEL_A2, byte, &again, 1);
		if (ret || again == b[0])
			break;
	}
	*v = b[0] << 8 | b[1];
	return ret;
}

static int show_optics(struct seq_file *s, void *unused)
{
	static const struct {
		const char *name;
		u32 byte, scale;
	} values[] = {
		{ "supply_uv", 98, 100 },
		{ "bias_ua", 100, 2 },
		{ "tx_nw", 102, 100 },
		{ "rx_nw", 104, 100 },
	};
	u16 v;
	int i, ret = -ENODEV;

	mutex_lock(&control);
	if (laser_id >= 0) {
		ret = read_value(96, &v);
		if (!ret)
			seq_printf(s, "temperature_mc %d\n", (s16)v * 1000 / 256);
		for (i = 0; !ret && i < ARRAY_SIZE(values); i++) {
			ret = read_value(values[i].byte, &v);
			if (!ret)
				seq_printf(s, "%s %u\n", values[i].name, v * values[i].scale);
		}
	}
	mutex_unlock(&control);
	return ret;
}

/* ---- */

static int laser_off_notify(struct notifier_block *nb, unsigned long action, void *data)
{
	laser_off();
	return NOTIFY_DONE;
}

/* Dying_Gasp (G.984.3 9.2.4.3): at least three times, each with a time to leave. Only here: one
 * without a restart after it makes an OLT activate the ONU again, as ODI OSS reports.
 */
static void send_dying_gasp(void)
{
	struct nj_gpon_ploam msg;
	unsigned long flags;
	int i, ret = 0;

	for (i = 0; !ret && i < 3; i++) {
		spin_lock_irqsave(&lock, flags);
		ret = -ENOTCONN;
		if (on && (fsm.state == NJ_GPON_STATE_O4 || fsm.state == NJ_GPON_STATE_O5)) {
			nj_gpon_encode_dying_gasp(fsm.onu_id, &msg);
			ret = nj_gpon_hw_push_us_ploam(&msg);
		}
		spin_unlock_irqrestore(&lock, flags);
		if (!ret)
			ret = nj_gpon_hw_us_ploam_left(50000);
	}
	pr_info("nijika-gpon: Dying_Gasp sent %d times\n", ret ? i - 1 : i);
}

static int reboot_notify(struct notifier_block *nb, unsigned long action, void *data)
{
	if (dying_gasp)
		send_dying_gasp();
	return laser_off_notify(nb, action, data);
}
static struct notifier_block reboot_nb = { .notifier_call = reboot_notify };
static struct notifier_block panic_nb = { .notifier_call = laser_off_notify };

static int __init gpon_init(void)
{
	int ret;

	if (!nj_switch_ready())
		return -ENODEV;
	soc = ioremap(SOC_BASE, SOC_SIZE);
	if (!soc)
		return -ENOMEM;
	/* A pin that is still an output from the last system must not light the laser. */
	laser_off();
	nj_gpon_fsm_init(&fsm);
	state_since = get_jiffies_64();
	timer_setup(&to1_timer, to1_fn, 0);
	timer_setup(&to2_timer, to2_fn, 0);
	timer_setup(&line_timer, line_fn, 0);
	timer_setup(&count_timer, count_fn, 0);
	timer_setup(&rei_timer, rei_fn, 0);

	nj_switch_write(CHIP_IRQ_POLARITY, 0);
	nj_switch_write(CHIP_IRQ_ENABLE, 0);
	nj_switch_write(CHIP_IRQ_PENDING, CHIP_IRQ_ALL);
	ret = request_irq(RTL9602C_VIRQ(RTL9602C_IRQ_SWITCH), chip_irq, 0, "nijika-gpon", &fsm);
	if (ret) {
		pr_err("nijika-gpon: no interrupt (%d)\n", ret);
		iounmap(soc);
		soc = NULL;
		return ret;
	}
	register_reboot_notifier(&reboot_nb);
	atomic_notifier_chain_register(&panic_notifier_list, &panic_nb);
	proc_create_single("nijika_pon", 0400, NULL, show_state);
	proc_create_single("nijika_pon_counters", 0400, NULL, show_counters);
	proc_create_single("nijika_pon_ploam", 0400, NULL, show_ploam);
	proc_create_single("nijika_optics", 0400, NULL, show_optics);
	return 0;
}
device_initcall(gpon_init);
