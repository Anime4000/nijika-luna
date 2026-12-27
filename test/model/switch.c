// SPDX-License-Identifier: GPL-2.0-only
// SPDX-FileCopyrightText: 2026 Anime4000, ryukura (https://github.com/ryukora)
/* Test of switch.c: the recorded start with a model of the table engine. */
#include "kernel.h"

char klog[4096];
int failures;
#define __initconst
#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))
#define WARN_ON_ONCE(c) ({ bool _c = (c); CHECK(!_c); _c; })
#define device_initcall(f)
static u32 soc[0x4000 / 4], core[0xf10000 / 4];
void *ioremap(unsigned long phys, unsigned long size)
{
	CHECK((phys == 0x18000000 && size == sizeof(soc)) || (phys == 0x1b000000 && size == sizeof(core)));
	return phys == 0x18000000 ? soc : core;
}
u32 readl(const void *a) { (void)a; return 0; }
void writel(u32 v, void *a) { (void)v; (void)a; }
static u32 __raw_readl(const void *a);
static void __raw_writel(u32 v, void *a);
#define read_poll_timeout_atomic(f, v, c, d, t, s, a) ({ (v) = f(a); (c) ? 0 : -ETIMEDOUT; })

#include "../../kernel/overlay/drivers/net/ethernet/nijika/switch.c"

static bool stuck;
static u32 vlan[4096], cls[512][2], action[256][3], rows, soc_writes;

static u32 __raw_readl(const void *a)
{
	u32 i = (const u32 *)a - core;

	CHECK(i < ARRAY_SIZE(core));
	/* These three stop the bus on some boards */
	CHECK(i * 4 < 0x26008 || i * 4 > 0x26010);
	return i * 4 == TABLE_STATUS ? (stuck ? TABLE_BUSY : 0) : core[i];
}
static void __raw_writel(u32 v, void *a)
{
	u32 *p = a, i, row = v >> 9 & 0xfff;

	if (p >= soc && p < soc + ARRAY_SIZE(soc)) {
		i = (p - soc) * 4;
		CHECK(i == 0x44 || i == 0x63c || i == 0x3324 || i == 0x3328);
		*p = v; soc_writes++;
		return;
	}
	i = p - core;
	CHECK(i < ARRAY_SIZE(core));
	core[i] = v;
	if (i * 4 != TABLE_CMD || !(v & TABLE_START))
		return;
	CHECK((v & 0x78) == 0x18);
	rows++;
	switch (v & 7) {
	case KIND_VLAN: vlan[row] = core[TABLE_DATA(0) / 4]; break;
	case KIND_CLS_MATCH: memcpy(cls[row], &core[TABLE_DATA(0) / 4], 8); break;
	case KIND_CLS_ACTION: memcpy(action[row], &core[TABLE_DATA(0) / 4], 12); break;
	default: CHECK(!"another table");
	}
}

int main(void)
{
	u32 i, sum = 0;

	memset(cls, 0xff, sizeof(cls)); memset(action, 0xff, sizeof(action));
	core[L3_CONTROL / 4] = 5;
	core[ISOLATION_2_3 / 4] = 0x003fffff;
	CHECK(!nj_switch_ready() && switch_init() == 0 && nj_switch_ready());
	CHECK(vlan[0] == 0xf0 && vlan[1] == 0x3f8ff && vlan[2] == 0xf0 && vlan[4095] == 0xf0);
	for (i = 0; i < 512; i++)
		sum |= cls[i][0] | cls[i][1] | (i < 256 ? action[i][0] | action[i][1] | action[i][2] : 0);
	CHECK(sum == 0 && rows == 2 + 4095 + 2 * 512 + 256 && soc_writes == 4);
	CHECK(core[L3_CONTROL / 4] == 4);
	/* The buffer limits: 256 pages more than the recorded ones, in order, each on above off */
	CHECK(core[0x230e0 / 4] == 0x01e601d7 + 0x01000100 && core[0x230e8 / 4] == core[0x230e0 / 4]);
	CHECK(core[0x230dc / 4] == 0x020001f4 + 0x01000100 && core[0x230e4 / 4] == core[0x230dc / 4]);
	CHECK(core[0x2311c / 4] == 0x02300224 + 0x01000100 && core[0x23120 / 4] == 0x02160207 + 0x01000100);
	/* The PON port to the CPU, and the CPU to the PON port: closed. The rest open. */
	CHECK((core[ISOLATION_2_3 / 4] & 0x7ff) == 0x007);
	CHECK((core[ISOLATION_2_3 / 4] >> 11 & 0x7ff) == 0x7fb);

	ready = false; stuck = true;
	CHECK(switch_init() == -ETIMEDOUT && !nj_switch_ready());
	return failures != 0;
}
