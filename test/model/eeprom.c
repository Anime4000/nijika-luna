// SPDX-License-Identifier: GPL-2.0-only
// SPDX-FileCopyrightText: 2026 Anime4000, ryukura (https://github.com/ryukora)
/* Test of eeprom.c: what the host can read and when, against a model of the slave and of the module */
#include "kernel.h"

char klog[4096];
int failures;
u32 readl(const void *a) { (void)a; return 0; }
void writel(u32 v, void *a) { (void)v; (void)a; }

#define DEFINE_MUTEX(x) int x
#define mutex_lock(m) ((void)(m))
#define mutex_unlock(m) ((void)(m))
struct work_struct { int i; };
struct delayed_work { void (*fn)(struct work_struct *); int wait; };
#define DECLARE_DELAYED_WORK(n, f) struct delayed_work n = { f, -1 }
#define schedule_delayed_work(w, t) ((w)->wait < 0 ? (w)->wait = (t) : 0)
struct kernel_param { int i; };
struct kernel_param_ops { int (*set)(const char *, const struct kernel_param *); int (*get)(char *, const struct kernel_param *); };
#define module_param_cb(n, o, a, m) static const struct kernel_param_ops *const param_##n = o
struct seq_file { int i; };
static char seq[2048];
#define seq_printf(s, ...) ((void)(s), snprintf(seq + strlen(seq), sizeof(seq) - strlen(seq), __VA_ARGS__))
#define seq_puts(s, t) seq_printf(s, "%s", t)
#define seq_putc(s, c) seq_printf(s, "%c", c)
#define proc_create_single(n, m, p, f) ((void)(f))
#define device_initcall(f) static int (*const init_fn)(void) = f
static int kstrtobool(const char *v, bool *to) { *to = v[0] == '1'; return v[0] == '1' || v[0] == '0' ? 0 : -EINVAL; }

#include "../../kernel/overlay/drivers/net/ethernet/nijika/eeprom.c"

static u8 module[2][256], sram[512];
static u32 access_reg, slave = 6, pin_mode = 0x01026040, pins = 0x08082001, protect[16];
static bool answers, broken;
static int writes_on;		/* to the memory, while the host reads it */

int nj_i2c_read_bytes(uint32_t sel, uint32_t addr, uint8_t *out, unsigned int n)
{
	CHECK(sel == NJ_I2C_SEL_A0 || sel == NJ_I2C_SEL_A2);
	CHECK(addr + n <= 256);
	if (!answers)
		return -ENXIO;
	memcpy(out, module[sel == NJ_I2C_SEL_A2] + addr, n);
	return 0;
}
bool nj_switch_ready(void) { return true; }
static bool host_reads(void) { return (slave & 1) && (pin_mode & BIT(23)) && !(pins & BIT(27)); }
u32 nj_switch_read(u32 off)
{
	switch (off) {
	case 0x2a8: return access_reg;
	case 0x2ac: return slave;
	case 0x23018: return pin_mode;
	case 0x48: return pins;
	}
	CHECK(!"a register that is not known");
	return 0;
}
void nj_switch_write(u32 off, u32 v)
{
	u32 at = v >> 16 & 0x1ff;

	if (off == 0x2a8) {
		CHECK(v & BIT(26));
		if (v & BIT(25)) {
			writes_on += host_reads();
			sram[at] = broken && at == 300 ? 0 : v >> 8 & 0xff;
		}
		access_reg = sram[at];
	} else if (off >= 0x268 && off < 0x2a8) {
		protect[(off - 0x268) / 4] = v;
	} else {
		CHECK(!"a write to a register that is not known");
	}
}
void nj_switch_update(u32 off, u32 mask, u32 val)
{
	u32 *r = off == 0x2ac ? &slave : off == 0x23018 ? &pin_mode : off == 0x48 ? &pins : NULL;

	/* The three bits and no other */
	CHECK(r && mask == (off == 0x2ac ? BIT(0) : off == 0x48 ? BIT(27) : BIT(23)));
	if (r)
		*r = (*r & ~mask) | (val & mask);
}
int nj_switch_wait(u32 off, u32 mask, u32 want, unsigned int d, unsigned int t, u32 *last)
{
	*last = nj_switch_read(off);
	return (*last & mask) == want ? 0 : -ETIMEDOUT;
}

static int work(void)
{
	int w = eeprom_work.wait;

	eeprom_work.wait = -1;
	if (w >= 0)
		eeprom_work.fn(NULL);
	return w;
}
static const char *state(void) { static char b[32]; param_state->get(b, NULL); b[strcspn(b, "\n")] = 0; return b; }

int main(void)
{
	u8 sum = 0, whole[2][256];
	int i;

	for (i = 0; i < 512; i++)
		module[i / 256][i % 256] = (u8)(i * 7 + 3);
	for (module[0][63] = 0, i = 0; i < 63; i++)
		module[0][63] += module[0][i];
	module[0][93] = 0xf8;		/* offers a control by the host */
	for (module[0][95] = 0, i = 64; i < 95; i++)
		module[0][95] += module[0][i];
	module[1][127] = 0;
	CHECK(!strcmp(state(), "off") && param_on->set("x", NULL) == -EINVAL);

	/* Before the PON has started the module it does not answer */
	CHECK(!param_on->set("1\n", NULL) && work() == 0 && !strcmp(state(), "waiting") && !host_reads());
	/* Then it does, with zeros but for the live values, and the limits of A2h can be the last to come */
	answers = true;
	memcpy(whole, module, sizeof(whole));
	memset(module[0], 0, 256);
	memset(module[1], 0, 96);
	CHECK(work() == 3 * HZ && !strcmp(state(), "waiting") && !host_reads());
	memcpy(module[0], whole[0], 256);
	CHECK(work() == 3 * HZ && !strcmp(state(), "waiting") && !host_reads());
	memcpy(module, whole, sizeof(whole));
	CHECK(work() == 3 * HZ && !strcmp(state(), "on") && host_reads() && !writes_on);
	CHECK((slave & ~1u) == 6 && pin_mode == (0x01026040 | BIT(23)) && pins == 0x00082001);
	for (i = 0; i < 512; i++)
		if (i != 93 && i != 95 && (i < 256 + 123 || i > 256 + 127))
			CHECK(sram[i] == module[i / 256][i % 256]);
	CHECK(sram[93] == 0xb0);
	for (i = 64; i < 95; i++)
		sum += sram[i];
	CHECK(sum == sram[95]);
	for (i = 0; i < 5; i++)
		CHECK(sram[256 + 123 + i] == 0);
	for (i = 0; i < 512; i++)
		CHECK((protect[i / 32] >> i % 32 & 1) == (i < 384 || i > 503));

	/* The same for the web page: 256 bytes on each of two lines */
	{
		struct seq_file s;
		char first[8];

		CHECK(!init_fn() && !show_module(&s, NULL) && strlen(seq) == 2 * (3 + 512 + 1));
		snprintf(first, sizeof(first), "a0 %02x", sram[0]);
		CHECK(!strncmp(seq, first, 5) && !strncmp(seq + 516, "a2 ", 3));
		snprintf(first, sizeof(first), "%02x", sram[511]);
		CHECK(!strncmp(seq + 516 + 3 + 510, first, 2));
	}

	/* Live values, and only those that changed */
	module[1][96] ^= 0x55; module[1][119] ^= 1; module[1][10] ^= 1;
	CHECK(work() == HZ && writes_on == 2 && sram[256 + 96] == module[1][96] && sram[256 + 119] == module[1][119]);
	/* The PON starts and writes the pins */
	pins = 0x08082001;
	CHECK(work() == HZ && host_reads());
	answers = false;
	CHECK(work() == HZ && host_reads() && strstr(klog, "keeps the last values"));
	CHECK(!param_on->set("0", NULL) && !host_reads() && pins == 0x08082001 && pin_mode == 0x01026040 && slave == 6);
	work();
	CHECK(eeprom_work.wait < 0 && !strcmp(state(), "off"));

	/* A checksum that is never right: the host gets the data all the same, later */
	answers = true;
	module[0][5] ^= 1;
	param_on->set("1", NULL);
	for (i = 0; strcmp(state(), "on") && i < 20; i++)
		work();
	CHECK(i == 5 && host_reads() && sram[5] == module[0][5] && strstr(klog, "no valid checksum"));
	param_on->set("0", NULL);
	work();
	module[0][5] ^= 1;

	/* A memory that does not keep a byte, and a module that never answers: the host sees nothing */
	answers = broken = true;
	module[1][300 - 256] = 9;
	param_on->set("1", NULL);
	work();
	CHECK(!strcmp(state(), "failed") && !host_reads() && eeprom_work.wait < 0);
	param_on->set("0", NULL);
	answers = false;
	param_on->set("1", NULL);
	for (i = 0; work() >= 0; i++)
		CHECK(i < 20);
	CHECK(i == 20 && !strcmp(state(), "failed") && !host_reads());
	return failures ? 1 : 0;
}
