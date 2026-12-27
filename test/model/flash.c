// SPDX-License-Identifier: GPL-2.0-only
// SPDX-FileCopyrightText: 2026 Anime4000, ryukura (https://github.com/ryukora)
/* Test of rtl9602c-flash.c with a model of the SPI controller and an 8 MB flash. */
#include "kernel.h"

char klog[4096];
int failures;

/* ---- kernel parts of this driver */
struct mutex { int held; };
#define mutex_init(m) ((m)->held = 0)
#define mutex_lock(m) do { CHECK(!(m)->held); (m)->held = 1; } while (0)
#define mutex_unlock(m) do { CHECK((m)->held); (m)->held = 0; } while (0)
struct erase_info { u64 addr, len, fail_addr; };
struct mtd_info {
	const char *name; int type; u32 flags; u64 size; u32 erasesize, writesize;
	void *owner, *priv;
	int (*_erase)(struct mtd_info *, struct erase_info *);
	int (*_read)(struct mtd_info *, loff_t, size_t, size_t *, u_char *);
	int (*_write)(struct mtd_info *, loff_t, size_t, size_t *, const u_char *);
};
#define MTD_NORFLASH 3
#define MTD_CAP_NORFLASH 0xc00
#define THIS_MODULE NULL
#define GFP_KERNEL 0
#define kzalloc(n, f) calloc(1, n)
#define kfree free
#define device_initcall(f)
static unsigned long now;
#define jiffies (now++)
#define msecs_to_jiffies(m) ((m) / 4)
#define time_after(a, b) ((long)((b) - (a)) < 0)
#define cond_resched() do { } while (0)
#define cpu_relax() do { } while (0)
#define udelay(n) do { } while (0)
#define readl_poll_timeout(a, v, c, s, t) ({ (v) = readl(a); (c) ? 0 : -ETIMEDOUT; })
static struct mtd_info *mtd;
static const char *saved_command_line = "";
static int mtd_device_parse_register(struct mtd_info *m, const char * const *p,
				     void *a, void *b, int n)
{
	(void)a; (void)b; (void)n;
	CHECK(!strcmp(p[0], "cmdlinepart") && !p[1]);
	mtd = m;
	return 0;
}
static u8 cell[8 << 20];
static void memcpy_fromio(void *to, const void *from, size_t n);

#include "../../kernel/overlay/drivers/mtd/devices/rtl9602c-flash.c"

/* ---- the controller and the chip */
static u32 regs[4];
static u8 id[3] = { 0xc2, 0x20, 0x17 };
static bool stuck;		/* the engine never gets ready */
static bool worn;		/* the chip stays busy */
static u8 cmd[600];
static unsigned int fill, out, busy, erases, programs;
static bool selected, enabled;

static void end_of_command(void)
{
	u32 at = cmd[1] << 16 | cmd[2] << 8 | cmd[3], i;

	if (fill && busy)
		CHECK(cmd[0] == 0x05);	/* only the status while busy */
	if (fill == 1 && cmd[0] == 0x06) {
		enabled = true;
	} else if (cmd[0] == 0x02 && fill > 4) {
		CHECK(enabled && fill <= 4 + 256);
		CHECK(at / 256 == (at + fill - 5) / 256);
		for (i = 4; i < fill; i++)
			cell[at + i - 4] &= cmd[i];
		enabled = false; busy = 3; programs++;
	} else if (cmd[0] == 0x20 && fill == 4) {
		CHECK(enabled && at % 4096 == 0);
		memset(cell + (at & ~4095u), 0xff, 4096);
		enabled = false; busy = 5; erases++;
	}
	fill = out = 0;
	cmd[0] = 0;
}

void *ioremap(unsigned long phys, unsigned long size)
{
	(void)size;
	if (phys == 0x18001200)
		return regs;
	CHECK(phys == 0x14000000);
	return cell;
}

u32 readl(const void *a)
{
	switch ((const u32 *)a - regs) {
	case 1: return regs[1];
	case 2: return (regs[2] & ~0x08000c10u) | (stuck ? 0 : 0x08000010) |
			(selected ? 0 : 0xc00);
	case 3:
		CHECK(selected && !(regs[2] & 0x30000000));
		if (cmd[0] == 0x9f)
			return (u32)id[out++ % 3] << 24;
		CHECK(cmd[0] == 0x05);
		if (busy && !worn)
			busy--;
		return (u32)(busy || worn) << 24;
	}
	CHECK(!"a read of the timing register");
	return 0;
}

void writel(u32 v, void *a)
{
	unsigned int i;

	switch ((u32 *)a - regs) {
	case 1: regs[1] = v; return;
	case 2:
		regs[2] = v;
		if (selected && (v & BIT(31)))
			end_of_command();
		selected = !(v & BIT(31));
		return;
	case 3:
		CHECK(selected);
		for (i = 0; i <= (regs[2] >> 28 & 3); i++)
			if (fill < sizeof(cmd))
				cmd[fill++] = v >> (24 - 8 * i);
		return;
	}
	CHECK(!"a write to the timing register");
}

static void memcpy_fromio(void *to, const void *from, size_t n)
{
	CHECK(!selected);
	CHECK(regs[1] >> 24 == 3 && (regs[1] >> 21 & 7) == 6);
	memcpy(to, from, n);
}

static void start(void)
{
	mtd = NULL; klog[0] = 0; stuck = worn = false; busy = 0;
	regs[1] = 0x6b1ff800; regs[2] = 0xc8000c10;
}

static bool only_changed(u32 from, u32 to)
{
	u32 i;

	for (i = 0; i < sizeof(cell); i++)
		if ((i < from || i >= to) && cell[i] != 0x5a)
			return false;
	return true;
}

static bool name_is(const char *line, const char *want)
{
	saved_command_line = line;
	strcpy((char *)rtl9602c_sf_name(), "rtk_spi_nor_mtd");	/* as at boot */
	start();
	return rtl9602c_sf_init() == 0 && !strcmp(mtd->name, want);
}

int main(void)
{
	static u8 in[1000], back[1000];
	struct erase_info e = { .addr = 0x440000, .len = 0x2000 };
	size_t n;
	unsigned int i;

	for (i = 0; i < sizeof(in); i++)
		in[i] = i * 7 + 1;
	start();
	CHECK(rtl9602c_sf_init() == 0 && mtd);
	CHECK(mtd->size == 8 << 20 && mtd->erasesize == 4096);
	/* No name given, the line of an M110, the last one counts, no usable name */
	CHECK(name_is("console=ttyS0", "rtk_spi_nor_mtd"));
	CHECK(name_is("console=ttyS0,115200   mtdparts=physmap-flash:256K(boot),8K(env) root=31:7",
		      "physmap-flash"));
	CHECK(name_is("mtdparts=a:1K(x) mtdparts=rtk_spi_nor_mtd:256K(boot)", "rtk_spi_nor_mtd"));
	CHECK(name_is("mtdparts= root=31:7", "rtk_spi_nor_mtd"));
	CHECK(name_is("mtdparts=broken root=31:7", "rtk_spi_nor_mtd"));
	CHECK(name_is("mtdparts=a_name_that_is_longer_than_the_buffer_of_it:1K(x)", "rtk_spi_nor_mtd"));
	saved_command_line = "";
	start();
	CHECK(rtl9602c_sf_init() == 0 && mtd);

	memset(cell, 0x5a, sizeof(cell));
	CHECK(mtd->_erase(mtd, &e) == 0 && erases == 2);
	CHECK(only_changed(0x440000, 0x442000) && cell[0x440000] == 0xff && cell[0x441fff] == 0xff);

	/* Not on a page border, over five pages */
	CHECK(mtd->_write(mtd, 0x4400f0, sizeof(in), &n, in) == 0 && n == sizeof(in));
	CHECK(programs == 5 && only_changed(0x440000, 0x442000));
	CHECK(cell[0x4400ef] == 0xff && cell[0x4400f0 + sizeof(in)] == 0xff);
	CHECK(mtd->_read(mtd, 0x4400f0, sizeof(in), &n, back) == 0 && !memcmp(in, back, sizeof(in)));

	/* Refused, with no command to the chip */
	erases = programs = 0;
	memset(cell, 0x5a, sizeof(cell));
	e = (struct erase_info){ .addr = 0x3f000, .len = 0x1000 };
	CHECK(mtd->_erase(mtd, &e) == -EROFS);
	e = (struct erase_info){ .addr = 0x100, .len = 0x1000 };
	CHECK(mtd->_erase(mtd, &e) == -EINVAL);
	e = (struct erase_info){ .addr = 0x7ff000, .len = 0x2000 };
	CHECK(mtd->_erase(mtd, &e) == -EINVAL);
	CHECK(mtd->_write(mtd, 0x3ffff, 2, &n, in) == -EROFS && n == 0);
	CHECK(mtd->_write(mtd, (8 << 20) - 1, 2, &n, in) == -EINVAL);
	CHECK(mtd->_read(mtd, (8 << 20) - 1, 2, &n, back) == -EINVAL);
	CHECK(!erases && !programs && only_changed(0, 0));
	/* The first sector after U-Boot is free */
	e = (struct erase_info){ .addr = 0x40000, .len = 0x1000 };
	CHECK(mtd->_erase(mtd, &e) == 0 && only_changed(0x40000, 0x41000));

	/* A chip that never ends, and an engine that never gets ready: errors, no hang */
	worn = true;
	CHECK(mtd->_erase(mtd, &e) == -ETIMEDOUT && e.fail_addr == 0x40000);
	worn = false; stuck = true;
	CHECK(mtd->_write(mtd, 0x50000, 1, &n, in) == -EIO && n == 0);
	start(); stuck = true;
	CHECK(rtl9602c_sf_init() == -EIO && !mtd);

	for (i = 0; i < 3; i++) {
		start();
		id[2] = (u8[]){ 0x00, 0xff, 0x19 }[i];
		CHECK(rtl9602c_sf_init() == -ENODEV && !mtd);
	}
	return failures != 0;
}
