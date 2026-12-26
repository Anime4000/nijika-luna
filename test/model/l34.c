// SPDX-License-Identifier: GPL-2.0-only
/*
 * Test of l34.c. The model has the tables of docs/hw/l34.md behind the command register. The
 * driver may write the command register only, and only a read command.
 */
#include "kernel.h"

char klog[4096];
static char out[16384];
static size_t len;
int failures;
typedef uint16_t u16;
#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))
#define DEFINE_MUTEX(x) int x
#define mutex_lock(x) CHECK(!(*(x))++)
#define mutex_unlock(x) ((*(x))--)
struct seq_file { int i; };
#define seq_printf(s, ...) (len += (size_t)snprintf(out + len, sizeof(out) - len, __VA_ARGS__))
#define proc_create_single(n, m, d, f) ((void)(f))
#define device_initcall(f) static int (*init)(void) = f
u32 readl(const void *a) { (void)a; return 0; }
void writel(u32 v, void *a) { (void)v; (void)a; }

static u32 command, data[4], commands;
static bool stuck;
u32 nj_switch_read(u32 off)
{
	if (off >= 0x800108 && off < 0x800118)
		return data[(off - 0x800108) / 4];
	CHECK(off == 0x1106c || off == 0x800010 || off == 0x80002c || off == 0x800100 || off == 0x800200);
	return off == 0x800100 ? command : off;
}
void nj_switch_write(u32 off, u32 v)
{
	int i;

	CHECK(off == 0x800100 && (v & 0xfff00000) == 1u << 25 && !(command >> 24));
	command = v;
	commands++;
	for (i = 0; i < 4; i++)
		data[i] = (v & 0xfffff) << 8 | (u32)i;
	if (!stuck)
		command &= ~(1u << 25);
}
int nj_switch_wait(u32 off, u32 mask, u32 want, unsigned int delay, unsigned int us, u32 *last)
{
	(void)delay; (void)us; (void)last;
	return (nj_switch_read(off) & mask) == want ? 0 : -ETIMEDOUT;
}
bool nj_switch_ready(void) { return true; }

#include "../../kernel/overlay/drivers/net/ethernet/nijika/l34.c"

int main(void)
{
	struct seq_file s;

	CHECK(init() == 0);
	show_control(&s, NULL);
	CHECK(strstr(out, "control 0x00800010\n") && commands == 0);
	len = 0;
	show_tables(&s, NULL);
	CHECK(commands == 16 + 8 + 16 + 16 + 128);
	CHECK(strstr(out, "route 15 00000f00 00000f01\n"));
	CHECK(strstr(out, "interface 2 03000200 03000201 03000202 03000203\n"));
	CHECK(strstr(out, "arp 127 0d007f00 0d007f01\n"));
	stuck = true;
	len = 0;
	show_tables(&s, NULL);
	CHECK(strstr(out, "no answer") && commands == 185);
	show_tables(&s, NULL);		/* the command still runs: no second one */
	CHECK(commands == 185);
	return !!failures;
}
