// SPDX-License-Identifier: GPL-2.0-only
// SPDX-FileCopyrightText: 2026 Anime4000, ryukura (https://github.com/ryukora)
/*
 * Test of host.c with a model of the SerDes and of a host at the other end. Time is
 * simulated, one tick is 100 ms.
 */
#include "kernel.h"

char klog[4096];
int failures;

struct mutex { int held; };
#define DEFINE_MUTEX(m) struct mutex m
#define mutex_lock(m) do { CHECK(!(m)->held); (m)->held = 1; } while (0)
#define mutex_unlock(m) do { CHECK((m)->held); (m)->held = 0; } while (0)
struct work_struct { int x; };
struct delayed_work { int x; };
static bool scheduled;
static void (*work_fn)(struct work_struct *);
#define INIT_DELAYED_WORK(w, f) (work_fn = (f))
#define schedule_delayed_work(w, t) ((void)(w), scheduled = true)
#define msecs_to_jiffies(m) (m)
#define jiffies_to_msecs(j) (j)
static u32 jiffies;
struct kernel_param { int x; };
struct kernel_param_ops {
	int (*set)(const char *, const struct kernel_param *);
	int (*get)(char *, const struct kernel_param *);
};
#define module_param_cb(n, o, a, p) static const void *use_##n __attribute__((unused)) = o
static bool sysfs_streq(const char *a, const char *b) { return !strcmp(a, b); }
static int kstrtoint(const char *s, int base, int *v)
{ char *e; *v = strtol(s, &e, base); return *e || e == s ? -EINVAL : 0; }
struct seq_file { int x; };
#define seq_printf(s, ...) klog_add(__VA_ARGS__)
#define seq_puts(s, t) klog_add("%s", t)
#define proc_create_single(n, m, p, f) (void)(f)
#define device_initcall(f)
#define ARRAY_SIZE(a) (int)(sizeof(a) / sizeof((a)[0]))

#include "../../kernel/overlay/drivers/net/ethernet/nijika/host.c"

/* ---- the lane. The host has one mode, and it is in sync after some time. */
static u32 r[0x40000 / 4];
static struct { int mode; bool on, talks; u32 delay; } peer;
static bool lenient;		/* a 2.5G host that takes both 2.5G modes */
static u32 since, writes, count;	/* since: the mode or the host changed */

static int our_mode(void)
{
	u32 v = r[SERDES_MODE / 4];

	if ((v & 0x1f) == 0x04)
		return FIBER_1G;
	if ((v & 0x11f) == 0x112)
		return HISGMII;
	return (v & 0x1f) == 0x16 ? X2500 : 0;
}
static bool sync_now(void)
{
	return peer.on && our_mode() && is_2500(our_mode()) == is_2500(peer.mode) &&
	       jiffies - since >= peer.delay;
}
bool nj_switch_ready(void) { return true; }
u32 nj_switch_read(u32 off)
{
	switch (off) {
	case SERDES_MODE:
		return (r[off / 4] & ~(SERDES_SYNC | SERDES_SIGNAL)) |
		       (sync_now() ? SERDES_SYNC : 0) | (peer.on ? SERDES_SIGNAL : 0);
	case PORT_STATE:
		if (r[PORT_FORCE / 4] == FORCE_ALL)
			return r[PORT_FORCED / 4];
		return sync_now() && our_mode() == peer.mode ? PORT_LINK : 0;
	case RX_UNICAST:
		return count;
	case RX_MULTICAST: case RX_BROADCAST:
		return 0;
	}
	CHECK(off < sizeof(r));
	return r[off / 4];
}
void nj_switch_write(u32 off, u32 val)
{
	CHECK(off != PORT_STATE && off < 0x30000);
	r[off / 4] = val;
	since = jiffies;
	writes++;
}
void nj_switch_update(u32 off, u32 mask, u32 val)
{ nj_switch_write(off, (nj_switch_read(off) & ~mask & ~(SERDES_SYNC | SERDES_SIGNAL)) | (val & mask)); }

static void run(u32 ms)
{
	u32 end = jiffies + ms;

	while ((int)(end - jiffies) > 0) {
		jiffies += 100;
		if (peer.on && peer.talks && sync_now() &&
		    (our_mode() == peer.mode || (lenient && is_2500(our_mode()))))
			count += 3;
		if (scheduled) {
			scheduled = false;
			work_fn(NULL);
		}
	}
}
static void plug(int m, bool talks, u32 delay)
{ peer.mode = m; peer.on = true; peer.talks = talks; peer.delay = delay; since = jiffies; }
static void unplug(void) { peer.on = false; since = jiffies; }
static void boot(void)
{
	memset(r, 0, sizeof(r));
	r[PCS_CTRL / 4] = 0x1140; r[INBAND / 4] = 0x70e0;
	setting = mode = last_good = hint = synced = 0; mode_writes = 0; count = 0;
	klog[0] = 0; scheduled = false; jiffies += 1000; since = jiffies;
	lock.held = 0;
	CHECK(host_init() == 0);
}
static bool good(int m) { return phase == STAY && mode == m && our_mode() == m && sync_now(); }
static int set(const char *v) { return mode_set(v, NULL); }

int main(void)
{
	u32 w, i;

	jiffies = -5000;	/* the time wraps in the first test */

	/* Each host, with the slowest sync that was seen */
	for (i = 0; i < 2; i++) {
		int m = i ? HISGMII : FIBER_1G;

		unplug(); boot();
		plug(m, true, 8000);
		run(40000);
		CHECK(good(m));
	}
	/* The registers of the two modes, docs/hw/host-serdes.md */
	CHECK((r[SERDES_MODE / 4] & 0xa11f) == 0x112 && r[INBAND / 4] == 0x71e0);
	CHECK((r[PCS_CTRL / 4] & 0x1840) == 0x1840 && r[0x215b4 / 4] == 0x1564);
	CHECK(r[PORT_FORCED / 4] == 0x16 && r[PORT_FORCE / 4] == 0xfff);

	/* Another rate and back, without a boot */
	plug(FIBER_1G, true, 3000); run(40000);
	CHECK(good(FIBER_1G));
	CHECK((r[SERDES_MODE / 4] & 0xa11f) == 0x4 && r[INBAND / 4] == 0x70e0);
	CHECK(!(r[PCS_CTRL / 4] & PCS_OFF) && r[0x215b4 / 4] == 0x1264);
	CHECK(r[PORT_FORCED / 4] == 0 && r[PORT_FORCE / 4] == 0x40);
	plug(HISGMII, true, 3000); run(40000);
	CHECK(good(HISGMII));

	/* 20 short losses: same mode, nothing written */
	w = writes;
	for (i = 0; i < 20; i++) {
		unplug(); run(2000);
		plug(HISGMII, true, 1000); run(5000);
	}
	CHECK(good(HISGMII) && writes == w);
	/* A host that is off for 4 minutes: also nothing. After 5 minutes a new round. */
	unplug(); run(240000);
	CHECK(writes == w);
	run(70000);
	CHECK(writes > w && phase == SEARCH);
	/* The host comes back at any time */
	for (i = 0; i < 40; i++) {
		run(1300);
		plug(i & 1 ? FIBER_1G : HISGMII, true, 8000);
		run(40000);
		CHECK(good(i & 1 ? FIBER_1G : HISGMII));
		unplug(); run(301000 + 700 * i);
	}

	/* No host at the boot, then one after 15 minutes */
	unplug(); boot(); run(900000);
	plug(HISGMII, true, 8000); run(40000);
	CHECK(good(HISGMII));

	/* A 2.5G host that sends nothing: the round ends in its mode, and then no change */
	unplug(); boot(); plug(HISGMII, false, 1000); run(60000);
	CHECK(good(HISGMII));
	w = writes; run(600000);
	CHECK(good(HISGMII) && writes == w && last_good == 0);
	/* When it sends at last, the mode is noted as good, still without a write */
	peer.talks = true; run(2000);
	CHECK(good(HISGMII) && writes == w && last_good == HISGMII);

	/* The same value again, and auto while it is auto, write nothing */
	CHECK(set("auto") == 0 && writes == w);
	/* A fixed mode that the host does not have */
	CHECK(set("1") == 0 && phase == FIXED && our_mode() == FIBER_1G);
	run(50000);
	CHECK(phase == FIXED);
	run(50000);
	CHECK(good(HISGMII) && strstr(klog, "does not have the set mode 1"));
	/* The time without a signal does not count */
	CHECK(set("6") == 0 && our_mode() == X2500);
	CHECK((r[SERDES_MODE / 4] & 0xa11f) == 0x16 && !(r[PCS_CTRL / 4] & PCS_AUTONEG));
	unplug(); run(400000);
	CHECK(phase == FIXED && mode == X2500);

	/* Mode 8 writes once, whatever the host does */
	plug(HISGMII, true, 1000);
	CHECK(set("8") == 0 && our_mode() == HISGMII);
	w = writes;
	CHECK(set("8") == 0);
	unplug(); run(400000); plug(FIBER_1G, true, 0); run(400000);
	CHECK(writes == w && phase == HANDS_OFF);
	/* Out of it only by the user */
	CHECK(set("auto") == 0 && writes == w); run(60000);
	CHECK(good(FIBER_1G));

	/* The start value of the last boot or of the stock firmware never changes the result.
	 * Mode 6 can be in sync with the same host, but it is used only when it is set.
	 */
	lenient = true;
	for (i = 0; i <= 7; i++) {
		char v[2] = { '0' + i };

		unplug(); boot();
		CHECK(hint_set(v, NULL) == 0);
		plug(HISGMII, true, 1000); run(40000);
		CHECK(good(HISGMII));
	}
	lenient = false;
	unplug(); boot(); plug(FIBER_1G, true, 1000); run(40000);

	/* Bytes of the ports, and the chip */
	r[0x32200 / 4] = 0xfffffff0; r[0x32204 / 4] = 1; r[0x32128 / 4] = 7;
	klog[0] = 0; show_ports(NULL, NULL);
	CHECK(!strcmp(klog, "host_rx_bytes 8589934576\nhost_tx_bytes 0\npon_rx_bytes 0\npon_tx_bytes 7\n"));
	r[0x138 / 4] = 0x34ad7; r[0x13c / 4] = 65 << 16 | 0x1234;
	klog[0] = 0; show_ports(NULL, NULL);
	CHECK(strstr(klog, "chip_mc 65000\n"));

	/* What is not verified is refused, and so is nonsense */
	w = writes;
	CHECK(set("3") == -EINVAL && set("7") == -EINVAL && set("9") == -EINVAL);
	CHECK(set("-1") == -EINVAL && set("x") == -EINVAL && writes == w);
	CHECK(hint_set("4", NULL) == 0 && hint_set("8", NULL) == -EINVAL && writes == w);
	/* PAUSE to the host: only when asked, in each mode, and the SerDes is not written */
	CHECK(pause_set("2", NULL) == -EINVAL && pause_set("x", NULL) == -EINVAL);
	i = r[SERDES_MODE / 4];
	CHECK(pause_set("1", NULL) == 0 && r[PORT_FORCED / 4] == 0x40 && r[PORT_FORCE / 4] == 0x40);
	plug(HISGMII, true, 1000); run(40000);
	CHECK(good(HISGMII) && r[PORT_FORCED / 4] == 0x56 && r[PORT_FORCE / 4] == 0xfff);
	w = mode_writes;
	CHECK(pause_set("0", NULL) == 0 && r[PORT_FORCED / 4] == 0x16); run(2000);
	CHECK(good(HISGMII) && mode_writes == w);
	plug(FIBER_1G, true, 1000); run(40000);
	CHECK(r[PORT_FORCED / 4] == 0 && r[PORT_FORCE / 4] == 0x40 && r[SERDES_MODE / 4] == i);
	w = writes;
	CHECK(pause_set("0", NULL) == 0 && writes == w);
	klog[0] = 0; show(NULL, NULL);
	CHECK(strstr(klog, "mode 1\nstate stay\nsync 1\nsignal 1\nlink 1\n"));
	return failures != 0;
}
