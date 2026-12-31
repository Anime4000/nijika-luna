// SPDX-License-Identifier: GPL-2.0-only
// SPDX-FileCopyrightText: 2026 Anime4000, ryukura (https://github.com/ryukora)
/*
 * Test of the GPON driver, all of its files, with a model of the MAC, the optical module and
 * the laser line. Time is simulated. test/fixtures/gpon-activation.txt has the writes of the
 * stock firmware for the same messages.
 */
#include "kernel.h"

char klog[4096];
int failures;

typedef uint16_t u16; typedef int16_t s16;
#undef GENMASK
#define GENMASK(h, l) ((~0u >> (31 - (h))) & (~0u << (l)))
#define ARRAY_SIZE(a) (int)(sizeof(a) / sizeof((a)[0]))
#define U32_MAX 0xffffffffu
#define div_u64(a, b) ((a) / (b))
#define device_initcall(f)
#define pr_warn_ratelimited(...) klog_add(__VA_ARGS__)
#define pr_info_ratelimited(...) klog_add(__VA_ARGS__)
#define pr_warn_once(...) klog_add(__VA_ARGS__)
#define rng_is_initialized() true
#define memzero_explicit(p, n) memset(p, 0, n)
#define udelay(n)
static void msleep(unsigned int ms);

struct mutex { int held; };
#define DEFINE_MUTEX(m) struct mutex m
#define mutex_lock(m) do { CHECK(!(m)->held); (m)->held = 1; } while (0)
#define mutex_unlock(m) do { CHECK((m)->held); (m)->held = 0; } while (0)
static int spin;		/* there is one spinlock */
#define DEFINE_SPINLOCK(l) int l
#define spin_lock(l) do { CHECK(!spin); spin = 1; (void)(l); } while (0)
#define spin_unlock(l) do { CHECK(spin); spin = 0; (void)(l); } while (0)
#define spin_lock_irqsave(l, f) do { (f) = 0; spin_lock(l); } while (0)
#define spin_unlock_irqrestore(l, f) do { (void)(f); spin_unlock(l); } while (0)

/* One jiffy is 1 ms here. */
#undef HZ
#define HZ 1000
static u64 jiffies;
#define INITIAL_JIFFIES 0
#define msecs_to_jiffies(m) (m)
#define jiffies_to_msecs(j) ((u32)(j))
#define get_jiffies_64() jiffies
struct timer_list { u64 at; void (*fn)(struct timer_list *); struct timer_list *next; };
static struct timer_list *timers;
#define timer_setup(t, f, x) ((t)->fn = (f), (t)->next = timers, timers = (t))
#define timer_pending(t) ((t)->at != 0)
#define timer_delete(t) ((t)->at = 0)
#define mod_timer(t, j) ((t)->at = (j))

struct work_struct { void (*fn)(struct work_struct *); };
#define DECLARE_WORK(w, f) struct work_struct w = { f }
struct delayed_work { u64 at; void (*fn)(struct work_struct *); };
#define DECLARE_DELAYED_WORK(w, f) struct delayed_work w = { 0, f }
#define schedule_delayed_work(w, t) ((w)->at = jiffies + (t) + 1)
static struct work_struct *queued;
#define schedule_work(w) (queued = (w))
typedef int irqreturn_t;
enum { IRQ_NONE, IRQ_HANDLED };
static int irq_line;
static irqreturn_t (*irq_fn)(int, void *);
#define request_irq(n, f, x, name, d) (irq_line = (n), irq_fn = (f), 0)
struct notifier_block { int (*notifier_call)(struct notifier_block *, unsigned long, void *); };
#define NOTIFY_DONE 0
#define register_reboot_notifier(n) (void)(n)
#define atomic_notifier_chain_register(l, n) (void)(n)
struct kernel_param { int x; };
struct kernel_param_ops {
	int (*set)(const char *, const struct kernel_param *);
	int (*get)(char *, const struct kernel_param *);
};
#define module_param(n, t, p) static const void *use_##n __attribute__((unused)) = &n
#define UMH_WAIT_EXEC 1
static char stored[8];		/* what the program on the flash side was told */
static int call_usermodehelper(const char *p, char **a, char **e, int wait)
{
	(void)e; (void)wait;
	CHECK(!spin && !strcmp(p, "/usr/libexec/nijika/gpon-hold"));
	snprintf(stored, sizeof(stored), "%s", a[1]);
	return 0;
}
#define module_param_cb(n, o, a, p) static const void *use_##n __attribute__((unused)) = o
static int kstrtobool(const char *s, bool *v)
{ *v = *s == '1'; return *s == '0' || *s == '1' ? 0 : -EINVAL; }
static int hex2bin(u8 *d, const char *s, size_t n)
{
	unsigned int b;

	for (; n; n--, s += 2) {
		if (strspn(s, "0123456789abcdefABCDEF") < 2 || sscanf(s, "%2x", &b) != 1)
			return -EINVAL;
		*d++ = b;
	}
	return 0;
}
struct seq_file { int x; };
static char seq[8192];
#define seq_printf(s, f, ...) snprintf(seq + strlen(seq), sizeof(seq) - strlen(seq), f, ##__VA_ARGS__)
#define seq_puts(s, t) seq_printf(s, "%s", t)
#define proc_create_single(n, m, p, f) do { CHECK((m) == 0400); (void)(f); } while (0)
static u8 next_key;
static void get_random_bytes(void *p, size_t n) { memset(p, ++next_key, n); }

/* ---- the model */
static u32 soc_regs[0x4000 / 4], r[0xf10000 / 4];
void *ioremap(unsigned long phys, unsigned long size)
{ CHECK(phys == 0x18000000 && size == sizeof(soc_regs)); return soc_regs; }
u32 readl(const void *a) { (void)a; return 0; }
void writel(u32 v, void *a) { (void)v; (void)a; }

#define PIN BIT(13)
static bool lit(void)
{ return (soc_regs[0x3308 / 4] & PIN) && !(soc_regs[0x330c / 4] & PIN); }
static bool mac_ok;		/* the reset is complete and no table row is left */
static u32 __raw_readl(const void *a) { return *(const u32 *)a; }
static void __raw_writel(u32 v, void *a)
{
	u32 off = ((u32 *)a - soc_regs) * 4;

	CHECK(off == 0x3308 || off == 0x330c || off == 0x3324 || off == 0x3328);
	*(u32 *)a = v;
	CHECK(!lit() || mac_ok);
}

static struct cam { u32 rows, used[256], value[256]; } gem, alloc, mcast;
static struct cam *cam_of(u32 off)
{ return off == 0x701100 ? &gem : off == 0x7010c0 ? &alloc : off == 0x704084 ? &mcast : NULL; }
static u32 rx_cure;
static bool cam_stuck, cam_silent, reset_stuck;
static u32 rows_in_use(void)
{
	u32 i, n = 0;

	for (i = 0; i < 256; i++)
		n += gem.used[i] + alloc.used[i] + mcast.used[i];
	return n;
}
static u32 reset_reads;

/* PLOAM: the queue to the driver, and what it sent */
static struct { u16 w[6]; } rx[64], tx[256];
static u32 rx_in, rx_out, tx_n;
static bool ploam_leaves = true;
static u32 serial_slot[6];	/* what the MAC sends for a serial number request */

/* The module: two addresses, one with pages */
static struct { u8 low[128], page[8][128], a0[256]; u8 id; bool silent; u32 busy, page_writes; } sfp;
static void i2c_start(u32 cmd)
{
	u32 dev = r[0x23008 / 4] >> 14 & 0x7f, byte = r[0xbc / 4];
	u8 *p = dev == 0x50 ? &sfp.a0[byte] : byte < 128 ? &sfp.low[byte] :
		&sfp.page[sfp.low[127] & 7][byte - 128];

	CHECK((r[0x23008 / 4] & ~(0x7fu << 14)) == 0x0220013a);
	CHECK(byte < 256 && (dev == 0x50 || dev == 0x51));
	r[0xc4 / 4] = 0;
	sfp.busy = 3;
	if (sfp.silent || r[0x48 / 4] != 0x08082001) {
		r[0xc4 / 4] = 8;
	} else if (cmd & 2) {
		CHECK(dev == 0x51 && byte == 127);	/* no other write, ever */
		*p = r[0xb4 / 4];
		sfp.page_writes++;
	} else {
		r[0xcc / 4] = *p;
	}
}

/* The writes in the order of the fixture, and what must never be written */
static struct { u32 off, val; } wlog[4096];
static u32 wlog_n;
static bool logging, starting, no_header;
static void watch(u32 off, u32 val)
{
	static const u32 host_port[] = { 0x214, 0x110, 0x180, 0x198, 0x1b4, 0x21c00, 0x22e4c, 0x21808 };
	int i;

	for (i = 0; i < ARRAY_SIZE(host_port); i++)
		CHECK(off != host_port[i]);
	CHECK(off < 0x21500 || off > 0x21800);
	CHECK(off != 0x27004);		/* the way between the PON and the CPU */
	CHECK(off != 0x1106c);		/* the routing engine */
	if (logging && ((off >= 0x700000 && off < 0x707000) || off == 0xf02144 ||
			off == 0x11018 || off == 0x11010) && off != 0x704064 && off != 0x705140 &&
	    !(no_header && off >= 0x705054 && off <= 0x7050ac)) {
		CHECK(wlog_n < (u32)ARRAY_SIZE(wlog));
		wlog[wlog_n].off = off;
		wlog[wlog_n++].val = val;
	}
}

static void nj_switch_write(u32 off, u32 val)
{
	/* The queue of OMCI: emptied before its T-CONT gets it, and before the MAC starts */
	static u32 drained, queue_steps;
	struct cam *c = cam_of(off);
	u32 old, row;

	if (off == 0xf020e4)
		drained = val;
	if (off == 0xf023e0) {
		CHECK(val == 1 && drained == 0x206 && r[0xf023e4 / 4] == 0x10000);
		queue_steps++;
	}
	if (off == 0x70000c)
		CHECK(queue_steps);
	CHECK(off < sizeof(r) && off % 4 == 0);
	CHECK(off < 0x26008 || off > 0x26010);
	watch(off, val);
	old = r[off / 4];
	r[off / 4] = val;
	if (c && (val & BIT(15))) {
		row = val & (c == &gem ? 0x7f : c == &alloc ? 0x1f : 0xff);
		CHECK(old == (val & ~BIT(15)));		/* first without, then with the bit */
		CHECK(reset_reads >= 100);		/* not while the MAC resets */
		if (cam_silent)
			return;
		if ((val >> 8 & 3) == 1) { c->used[row] = 1; c->value[row] = r[off / 4 + 1] & 0xfff; }
		if ((val >> 8 & 3) == 3 && !(cam_stuck && row == 5)) c->used[row] = 0;
		r[off / 4 + 3] = c->value[row];
		r[off / 4] = val | BIT(14) | (c->used[row] ? BIT(13) : 0);
		if (starting) mac_ok = !rows_in_use();
	}
	switch (off) {
	/* A receiver that found no frames, and what frees it */
	case 0x22500: case 0x225b0: case 0x1d0:
		if (off == rx_cure && old != val && val == (off == 0x22500 ? 0x30u : off == 0x225b0 ? 0xc848u : 8u)) {
			r[0x701008 / 4] = 0; rx_cure = 0;
		}
		break;
	case 0x70000c:
		if (val & 1) { reset_reads = 0; mac_ok = false; }
		break;
	case 0x701080:
		if ((val & 1) && !(old & 1) && rx_out != rx_in) rx_out++;
		break;
	case 0x7050c0:
		if (!(val & 1))
			break;
		CHECK(!(old & 1) && (old >> 8) == (val >> 8));
		for (row = 0; row < 6; row++) {
			if (val >> 8 == 6) serial_slot[row] = r[0x7050e0 / 4 + row];
			if (val >> 8 == 1) tx[tx_n % 256].w[row] = r[0x7050e0 / 4 + row];
		}
		if (val >> 8 == 6) CHECK(serial_slot[1] != 0x5254);
		tx_n += val >> 8 == 1;
		r[off / 4] = (val & ~0xf0u) | (ploam_leaves ? BIT(5) : 0);
		break;
	case 0x703020:
		if (val & BIT(15)) r[off / 4] |= BIT(14);
		break;
	case 0x1d010:
		r[off / 4] = old & ~val;
		break;
	case 0xc4:
		if (val & 1) i2c_start(val);
		break;
	}
}

static u32 nj_switch_read(u32 off)
{
	u32 v;

	CHECK(off < sizeof(r) && off % 4 == 0);
	CHECK(off < 0x26008 || off > 0x26010);
	v = r[off / 4];
	if (off == 0x70000c)
		return ++reset_reads >= 100 && !reset_stuck ? v | BIT(8) : v;
	if (off == 0x701080)
		return rx_in == rx_out ? BIT(5) : 0;
	if (off >= 0x7010a0 && off < 0x7010b8)
		return rx[rx_out % 64].w[(off - 0x7010a0) / 4];
	if (off == 0xc4 && sfp.busy)
		return sfp.busy--, v | 4;
	/* Cleared by a read */
	if (off == 0x701000 || off == 0x705000 || (off >= 0x701180 && off <= 0x7011c8))
		r[off / 4] = 0;
	return v;
}
static void nj_switch_update(u32 off, u32 mask, u32 val)
{ nj_switch_write(off, (nj_switch_read(off) & ~mask) | (val & mask)); }
static int nj_switch_wait(u32 off, u32 mask, u32 want, unsigned int d, unsigned int t, u32 *last)
{
	u32 v = 0, i;

	for (i = 0; i <= t / d; i++) {
		v = nj_switch_read(off);
		if ((v & mask) == want)
			break;
	}
	if (last) *last = v;
	return (v & mask) == want ? 0 : -ETIMEDOUT;
}
static bool nj_switch_ready(void) { return true; }
static void nj_switch_limits(void) { nj_switch_write(0x2311c, 1); nj_switch_write(0x23120, 1); }
#define NIJIKA_SWITCH_H		/* the functions above are the switch */

#include "../../kernel/overlay/drivers/net/ethernet/nijika/gpon_cam.c"
#include "../../kernel/overlay/drivers/net/ethernet/nijika/i2c.c"
#include "../../kernel/overlay/drivers/net/ethernet/nijika/gpon_ploam.c"
#include "../../kernel/overlay/drivers/net/ethernet/nijika/gpon_fsm.c"
#include "../../kernel/overlay/drivers/net/ethernet/nijika/gpon_hw.c"
#include "../../kernel/overlay/drivers/net/ethernet/nijika/gpon_isr.c"
#include "../../kernel/overlay/drivers/net/ethernet/nijika/gpon_init.c"
#include "../../kernel/overlay/drivers/net/ethernet/nijika/gpon.c"

static void run_timers(void)
{
	struct timer_list *t;

	for (t = timers; t; t = t->next)
		if (t->at && t->at <= jiffies) { t->at = 0; t->fn(t); }
	if (queued) { struct work_struct *w = queued; queued = NULL; w->fn(w); }
	if (restart_work.at && restart_work.at <= jiffies) { restart_work.at = 0; starting = true; restart_work.fn(NULL); starting = false; }
}
static void pass(u32 ms) { while (ms--) { jiffies++; run_timers(); } }
static void msleep(unsigned int ms) { CHECK(!spin); jiffies += ms; }

/* ---- the OLT */
static const u8 SN[8] = { 'T', 'E', 'S', 'T', 0x12, 0x34, 0x56, 0x78 };
static void irq(void)
{
	r[0x700044 / 4] = 2; r[0x701000 / 4] |= BIT(10); r[0x1d010 / 4] |= BIT(10) | BIT(7);
	if (r[0x1d00c / 4] & BIT(10)) CHECK(irq_fn(0, NULL) == IRQ_HANDLED);
	CHECK(r[0x700040 / 4] == 0x22 && !(r[0x1d010 / 4] & BIT(10)));
}
static void olt(u8 id, u8 type, const u8 *c, int copies)
{
	struct nj_gpon_ploam m = { .onu_id = id, .type = type };

	memcpy(m.content, c, 10);
	while (copies--) nj_gpon_ploam_pack_words(&m, rx[rx_in++ % 64].w);
	irq();
	CHECK(rx_in == rx_out);
	if (queued) run_timers();
}
#define OLT(id, type, n, ...) olt(id, type, (const u8[10]){ __VA_ARGS__ }, n)
#define ID 0x1a
static void assign(const u8 *sn)
{
	u8 c[10] = { ID };

	memcpy(c + 1, sn, 8);
	olt(0xff, 3, c, 3);
}
static void light(bool there)
{ r[0x701008 / 4] = there ? 0 : 3; }
static bool sent(u32 back, u8 type)	/* the message that many before the last one */
{ return tx_n > back && tx[(tx_n - 1 - back) % 256].w[0] == (ID << 8 | type); }

static void to_o5(void)
{
	OLT(0xff, 1, 3, 0x20, 0, 0, 0xaa, 0xab, 0x59, 0x83, 0x20, 0, 0);
	CHECK(fsm.state == 3);
	OLT(0xff, 0x14, 1, 0x29, 0x12);
	CHECK((r[0x705054 / 4] & 0xff) == 0x30);
	assign((const u8 *)"OTHR\1\2\3\4");
	CHECK(fsm.state == 3);
	assign(SN);
	CHECK(fsm.state == 4 && alloc.used[16] && alloc.value[16] == ID);
	OLT(0x19, 4, 1, 0, 0, 0, 0x10, 0);	/* for another ONU */
	CHECK(fsm.state == 4);
	OLT(ID, 4, 3, 0, 0, 3, 0x77, 0x64);
	CHECK(fsm.state == 5 && r[0x705044 / 4] == (1 << 24 | 108772));
	CHECK((r[0x705054 / 4] & 0xff) == 0x19 && r[0x11018 / 4] == 2031);
}
static void provision(void)
{
	OLT(ID, 0x0e, 3, 1, 1, 0xa0);
	CHECK(gem.used[64] && gem.value[64] == ID && r[0x701500 / 4] == 4 && r[0xf02144 / 4] == 1);
	CHECK(sent(0, 9) && sent(2, 9));
	OLT(ID, 8, 3, 2, 1, 0xa0);
	OLT(ID, 0x12, 3, 0, 1, 0x38, 0x80);
	OLT(ID, 0x0d, 1, 0);
	CHECK(sent(0, 5) && sent(5, 5));
	OLT(ID, 0x13, 3, 0x0c, 0x5c, 0xc4, 0xa9);
	CHECK(r[0x703014 / 4] == 0x0c5cc4a9);
	OLT(ID, 0x0a, 3, 0x11, 0xa0, 1);
	OLT(ID, 0x0a, 3, 0x31, 0xa0, 1);
	OLT(ID, 0x0a, 3, 0x41, 0xa0, 1);
	OLT(ID, 0x0a, 3, 0x51, 0xa0, 1);
}

/* The same messages as the stock firmware got: the same writes in the same order */
static bool chance(u32 off) { return off == 0x700040 || off == 0x701080; }
static void compare(void)
{
	bool key = false;
	char line[256], *p;
	u32 off, val, n = 0;
	FILE *f = fopen("test/fixtures/gpon-activation.txt", "r");

	CHECK(f != NULL);
	r[0x705100 / 4] = 0x13;
	logging = true;
	nj_gpon_verb_deactivate(&fsm);
	nj_gpon_verb_activate(&fsm, false);
	OLT(0xff, 1, 3, 0x20, 0, 0, 0xaa, 0xab, 0x59, 0x83, 0x20, 0, 0);
	no_header = true;	/* the fixture leaves these writes out */
	OLT(0xff, 0x14, 3, 0x29, 0x12);
	no_header = false;
	assign(SN);
	OLT(ID, 4, 3, 0, 0, 3, 0x77, 0x64);
	provision();
	OLT(ID, 0x0a, 1, 0x21, 0xa0, 1);
	logging = false;
	while (f && fgets(line, sizeof(line), f)) {
		p = strstr(line, " W ");
		if (line[0] == '#' || !p || sscanf(p, " W %x %x", &off, &val) != 2)
			continue;
		/* The mask of the MAC and the queue of received messages: how many
		 * messages one interrupt takes is chance. The key is random.
		 */
		if (chance(off))
			continue;
		while (n < wlog_n && chance(wlog[n].off))
			n++;
		if (off == 0x7050e0)
			key = (val & 0xff) == 5;
		if (n >= wlog_n || wlog[n].off != off || (wlog[n].val != val && off != 0x703024 &&
							 !(key && off >= 0x7050e8 && off <= 0x7050f4))) {
			fprintf(stderr, "write %u: %06x %08x, stock firmware %06x %08x\n", n,
				n < wlog_n ? wlog[n].off : 0, n < wlog_n ? wlog[n].val : 0, off, val);
			for (val = n > 12 ? n - 12 : 0; val < n + 4 && val < wlog_n; val++)
				fprintf(stderr, "  ours %u: %06x %08x\n", val, wlog[val].off, wlog[val].val);
			failures++;
			break;
		}
		n++;
	}
	while (n < wlog_n && chance(wlog[n].off))
		n++;
	CHECK(n == wlog_n && n > 500);
	if (f) fclose(f);
}

static void power_cut(void)
{
	int i;

	for (i = 0; i < 256; i++) {
		gem.used[i] = i < 128; alloc.used[i] = i < 32; mcast.used[i] = 1;
		gem.value[i] = alloc.value[i] = i * 7;
	}
	for (i = 0; i < 128; i++)
		r[0x701400 / 4 + i] = 0x1f;
	mac_started = false; mac_ok = false;
}
static int turn(const char *v)
{
	int ret;

	starting = true;
	ret = on_set(v, NULL);
	starting = false;
	run_timers();
	return ret;
}

int main(void)
{
	u32 i, before;
	u64 t0;

	/* The last system left the laser on: it goes off before all else. */
	soc_regs[0x3308 / 4] = PIN; mac_ok = true;
	CHECK(gpon_init() == 0 && !lit() && irq_line == 8 + 8);
	soc_regs[0x3308 / 4] = 0; mac_ok = false;
	sfp.page[2][0x20] = 0x6a; sfp.low[127] = 3;
	r[0x705040 / 4] = 0x9132;
	light(true);
	power_cut();

	/* Settings */
	CHECK(turn("1") == -EINVAL && !lit());		/* no serial number */
	CHECK(serial_param_set("TEST1234567", NULL) == -EINVAL);
	CHECK(serial_param_set("TEST1234567X", NULL) == -EINVAL);
	CHECK(serial_param_set("TEST12345678\n", NULL) == 0 && !memcmp(fsm.serial_number, SN, 8));
	CHECK(password_param_set("12345678901", NULL) == -EINVAL);
	CHECK(password_param_set("0x123", NULL) == -EINVAL);
	CHECK(password_param_set("0x4142", NULL) == 0 && !memcmp(fsm.password, "AB\0\0\0\0\0\0\0\0", 10));
	CHECK(password_param_set("30313233343536373839", NULL) == 0 && !memcmp(fsm.password, "0123456789", 10));
	CHECK(password_param_set("secret\n", NULL) == 0 && !memcmp(fsm.password, "secret\0\0\0\0", 10));

	/* A module that does not answer, and one with another laser driver */
	sfp.silent = true;
	CHECK(turn("1") == -ENXIO && !lit() && !on && rows_in_use() == 416);
	sfp.silent = false; sfp.page[2][0x20] = 0x55;
	CHECK(turn("1") == -ENODEV && !lit() && !on && rows_in_use() == 416);
	CHECK(sfp.low[127] == 3 && strstr(klog, "laser driver 0x55 is not known"));
	sfp.page[2][0x20] = 0x6a;

	/* A MAC that is not ready: never any light */
	reset_stuck = true;
	CHECK(turn("1") == -ETIMEDOUT && !lit() && !on && !(r[0x1d00c / 4] & BIT(10)));
	reset_stuck = false; cam_silent = true;
	CHECK(turn("1") == -ETIMEDOUT && !lit() && !on);
	cam_silent = false; cam_stuck = true; power_cut();
	CHECK(turn("1") == -EIO && !lit() && !on && tables.passes == 2);
	cam_stuck = false;

	/* A good start after a power cut, with random rows */
	klog[0] = 0; power_cut(); light(false);
	CHECK(turn("1") == 0 && on && lit() && rows_in_use() == 0);
	CHECK(r[0x2311c / 4] == 1 && r[0x23120 / 4] == 1);	/* no recorded value after ours */
	CHECK(tables.before.gem == 128 && tables.before.alloc == 32 && tables.before.mcast == 256 &&
	      tables.before.type == 128 && tables.passes == 1);
	CHECK(sfp.low[127] == 3 && sfp.page_writes % 2 == 0);
	CHECK(serial_slot[0] == 0xff01 && serial_slot[1] == 0x5445 && serial_slot[2] == 0x5354 &&
	      serial_slot[3] == 0x1234 && serial_slot[4] == 0x5678 && serial_slot[5] == 5);
	CHECK(fsm.state == 1 && (r[0x701010 / 4] & 0xffff) == 0xff01);	/* no fibre */
	CHECK(serial_param_set("TEST12345679", NULL) == -EBUSY && password_param_set("x", NULL) == -EBUSY);
	pass(5000);
	CHECK(fsm.state == 1);
	light(true); pass(101);
	CHECK(fsm.state == 2 && r[0x701010 / 4] == 0xff02);

	/* TO1 counts from O3, a message does not start it again */
	OLT(0xff, 1, 1, 0x20, 0, 0, 0xaa, 0xab, 0x59, 0x83, 0x20, 0, 0);
	pass(6000); CHECK(fsm.state == 3);
	OLT(0xff, 1, 1, 0x20, 0, 0, 0xaa, 0xab, 0x59, 0x83, 0x20, 0, 0);
	pass(3990); CHECK(fsm.state == 3);
	pass(20); CHECK(fsm.state == 2 && to1_count == 1);

	/* O5, twice: the second time against the writes of the stock firmware */
	to_o5();
	provision();
	OLT(ID, 0x0a, 1, 0x21, 0xa0, 1);
	CHECK(rows_in_use() == 7);
	compare();
	CHECK(fsm.state == 5 && lit());

	/* The Alloc-ID goes back, the row is used again */
	OLT(ID, 0x0a, 3, 0x31, 0xa0, 0xff);
	CHECK(!alloc.used[1]);
	OLT(ID, 0x0a, 3, 0x3e, 0x80, 1);
	CHECK(alloc.used[1] && alloc.value[1] == 1000);
	/* The password: three times, and not in the list of messages */
	before = tx_n;
	OLT(ID, 9, 1, 0);
	CHECK(tx_n == before + 3 && sent(0, 2) && tx[(tx_n - 1) % 256].w[1] == ('s' << 8 | 'e'));
	seq[0] = 0; show_ploam(NULL, NULL);
	CHECK(strstr(seq, "type 0x02 xx xx xx") && !strstr(seq, "73 65 63"));
	/* What the OLT repeats is counted, so the messages of the activation stay in the list */
	before = ploams_in;
	for (i = 0; i < 200; i++) {
		OLT(0xff, 1, 3, 0x20, 0, 0, 0xaa, 0xab, 0x59, 0x83, 0x20, 0, 0);
		OLT(0xff, 0x14, 3, 0x60, 0x38);
	}
	CHECK(ploams_in <= before + 2 && fsm.state == 5);
	seq[0] = 0; show_ploam(NULL, NULL);
	CHECK(strstr(seq, "type 0x04 ") && strstr(seq, "count 600 last "));

	/* REI: each 10 s, with the errors since the last one */
	r[0x701180 / 4] = 7; before = rei_count;
	pass(10000);
	CHECK(rei_count == before + 1 && sent(0, 8) && tx[(tx_n - 1) % 256].w[2] == 7);
	/* The superframe counter wraps at 30 bits. The idle frames are of the same time. */
	r[0x701048 / 4] = 0x3ffffff0; show_counters(NULL, NULL); before = (u32)ds_frames;
	r[0x701048 / 4] = 0x10; r[0x7011bc / 4] = 1234; seq[0] = 0; show_counters(NULL, NULL);
	CHECK((u32)ds_frames == before + 0x20 && strstr(seq, "ds_gem_idle 1234\n"));
	CHECK(strstr(seq, "ds_bip_blocks 7\n"));

	/* The fibre is out for 50 ms, the OLT takes the ONU back */
	light(false); pass(100); CHECK(fsm.state == 6 && r[0x11018 / 4] == 0);
	light(true); OLT(ID, 0x0c, 1, 0);
	CHECK(fsm.state == 5 && r[0x11018 / 4] == 2031);
	/* Out for longer: O6, O1, and with light again from the start, with no row left */
	light(false); pass(101); CHECK(fsm.state == 6);
	pass(101); CHECK(fsm.state == 1 && rows_in_use() == 0 && r[0xf02144 / 4] == 0);
	pass(60000); CHECK(fsm.state == 1);
	light(true); pass(101); CHECK(fsm.state == 2);
	to_o5();

	/* The OLT turns this ONU off: no light. Another serial number does nothing. */
	OLT(0xff, 6, 1, 0xff, 'O', 'T', 'H', 'R', 1, 2, 3, 4); CHECK(fsm.state == 5);
	OLT(0xff, 6, 1, 0xff, 'T', 'E', 'S', 'T', 0x12, 0x34, 0x56, 0x78);
	CHECK(fsm.state == 7 && !lit() && rows_in_use() == 0);
	pass(20000); CHECK(fsm.state == 7 && !lit());
	OLT(0xff, 6, 1, 0, 'T', 'E', 'S', 'T', 0x12, 0x34, 0x56, 0x78);
	CHECK(fsm.state == 2 && lit() && !held && !stored[0]);

	/* GPON_KEEP_DISABLE: the same, and a stop, a start and a reboot do not end it */
	keep_disable = true;
	to_o5();
	OLT(0xff, 6, 1, 0xff, 'T', 'E', 'S', 'T', 0x12, 0x34, 0x56, 0x78);
	run_timers();
	CHECK(fsm.state == 7 && !lit() && held && !strcmp(stored, "1"));
	CHECK(turn("0") == 0 && held && turn("1") == 0 && fsm.state == 7 && !lit());
	CHECK(turn("0") == 0); power_cut(); held_saved = false;	/* as after a reboot */
	CHECK(turn("1") == 0 && fsm.state == 7 && !lit() && rows_in_use() == 0);
	pass(20000); CHECK(fsm.state == 7 && !lit() && held);
	OLT(0xff, 1, 3, 0x20, 0, 0, 0xaa, 0xab, 0x59, 0x83, 0x20, 0, 0); CHECK(fsm.state == 7 && !lit());
	OLT(0xff, 6, 1, 0, 'O', 'T', 'H', 'R', 1, 2, 3, 4); CHECK(fsm.state == 7 && held);
	OLT(0xff, 6, 1, 0x0f); run_timers();
	CHECK(fsm.state == 2 && lit() && !held && !strcmp(stored, "0"));
	keep_disable = false;

	/* A MAC that is not clocked is no loss of signal */
	to_o5();
	r[0x701008 / 4] = 0xca0eca0f; pass(500); CHECK(fsm.state == 5);
	light(true);

	/* Another interrupt source is cleared, or it comes for ever */
	r[0x1d00c / 4] |= BIT(7); r[0x1d010 / 4] = BIT(7);
	CHECK(irq_fn(0, NULL) == IRQ_HANDLED && r[0x1d010 / 4] == 0);
	CHECK(irq_fn(0, NULL) == IRQ_NONE);

	/* Stop: dark, no rows, no timer. Then a start with a new number, without a reset. */
	provision();
	CHECK(turn("0") == 0 && !lit() && !on && fsm.state == 1 && rows_in_use() == 0);
	CHECK(r[0x11018 / 4] == 0 && !(r[0x1d00c / 4] & BIT(10)));
	pass(200); t0 = 0;
	for (struct timer_list *t = timers; t; t = t->next) t0 |= t->at;
	CHECK(t0 == 0);
	CHECK(serial_param_set("NEWA00000001", NULL) == 0);
	i = reset_reads;
	CHECK(turn("1") == 0 && lit() && fsm.state == 2 && reset_reads == i && serial_slot[4] == 1);
	CHECK(turn("1") == 0 && turn("0") == 0 && turn("0") == 0 && !lit());
	CHECK(turn("1") == 0 && lit());
	laser_off_notify(NULL, 0, NULL);
	CHECK(!lit());

	/* Dying_Gasp: three times in O5, only when it is set, and never without an ONU-ID */
	CHECK(turn("0") == 0 && turn("1") == 0 && fsm.state == 2);
	before = tx_n;
	dying_gasp = true; reboot_notify(NULL, 0, NULL);
	CHECK(tx_n == before && !lit());
	CHECK(serial_param_set("TEST12345678", NULL) == -EBUSY && turn("0") == 0);
	CHECK(serial_param_set("TEST12345678", NULL) == 0 && turn("1") == 0);
	to_o5();
	before = tx_n;
	dying_gasp = false; reboot_notify(NULL, 0, NULL); CHECK(tx_n == before && !lit());
	dying_gasp = true; reboot_notify(NULL, 0, NULL);
	CHECK(tx_n == before + 3 && sent(0, 3) && sent(2, 3) && strstr(klog, "Dying_Gasp sent 3 times"));
	ploam_leaves = false; klog[0] = 0; before = tx_n; reboot_notify(NULL, 0, NULL);
	CHECK(tx_n == before + 1 && strstr(klog, "Dying_Gasp sent 0 times"));
	ploam_leaves = true; dying_gasp = false;

	/* Multicast of the PON off, after the recorded start has written its value */
	CHECK(r[0x704080 / 4] == 0x59 && turn("0") == 0);
	power_cut(); mcast_drop = true;
	CHECK(turn("1") == 0 && r[0x704080 / 4] == 0x58);
	mcast_drop = false; CHECK(turn("0") == 0);

	/* A laser driver that is not known, and one that does not answer: only with the setting */
	power_cut(); laser_id = -1; sfp.page[2][0x20] = 0x55;
	CHECK(turn("1") == -ENODEV && !lit());
	laser_unverified = true; klog[0] = 0;
	CHECK(turn("1") == 0 && lit() && strstr(klog, "not verified (85)") && turn("0") == 0);
	power_cut(); laser_id = -1; sfp.silent = true;
	CHECK(turn("1") == 0 && lit() && turn("0") == 0);
	sfp.silent = false; laser_unverified = false; sfp.page[2][0x20] = 0x6a; laser_id = -1;
	power_cut(); CHECK(turn("1") == 0 && lit() && laser_id == 0x6a);

	/* Light but no frames after the fibre was plugged in: each way to free the receiver */
	CHECK(turn("0") == 0 && turn("1") == 0 && fsm.state == 2 && relock_count == 0);
	for (i = 0; i < 3; i++) {
		static const u32 cure[] = { 0x22500, 0x225b0, 0x1d0 };

		light(false); pass(5000);
		CHECK(relock_count == 0 && fsm.state == 1);	/* no light: nothing is done */
		klog[0] = 0; r[0x701008 / 4] = 2; rx_cure = cure[i];
		pass(900); CHECK(relock_count == 0);
		pass(30000);
		CHECK(!rx_cure && fsm.state == 2 && lit() && !rx_is_off);
		CHECK(relock_count == (i == 0 ? 1u : i == 1 ? 2u : 7u) && strstr(klog, "frames again"));
		CHECK(r[0x22500 / 4] == 0x30 && r[0x225b0 / 4] == 0xc848);
		relock_count = 0;
	}
	/* It never gives up, and a stop in the middle leaves the receiver on. */
	light(false); pass(200); r[0x701008 / 4] = 2; pass(3600000);
	CHECK(relock_count > 300 && relock_count < 400);
	while (!rx_is_off) pass(1);
	CHECK(turn("0") == 0 && r[0x22500 / 4] == 0x30 && r[0x225b0 / 4] == 0xc848);
	i = relock_count; pass(120000); CHECK(relock_count == i && !on && !lit());
	light(true);

	/* The light values */
	sfp.low[96] = 46; sfp.low[97] = 0x80; sfp.low[104] = 1; sfp.low[105] = 0x2c;
	seq[0] = 0; CHECK(show_optics(NULL, NULL) == 0);
	CHECK(strstr(seq, "temperature_mc 46500\n") && strstr(seq, "rx_nw 30000\n"));
	sfp.low[96] = 0xff; sfp.low[97] = 0;
	seq[0] = 0; show_optics(NULL, NULL);
	CHECK(strstr(seq, "temperature_mc -1000\n"));
	seq[0] = 0; CHECK(show_state(NULL, NULL) == 0 && strstr(seq, "password set\n") && !strstr(seq, "secret"));
	CHECK(!strstr(klog, "secret") && !strstr(klog, "TEST"));
	CHECK(!spin && !control.held && !nj_i2c_lock.held);
	return failures != 0;
}
