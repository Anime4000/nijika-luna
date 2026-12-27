// SPDX-FileCopyrightText: 2026 Andre Ziviani
// SPDX-License-Identifier: GPL-2.0-or-later
// Source: https://github.com/AndreZiviani/odi-oss, kernel/extra/drivers/net/ethernet/odi/
// odi_sfp_mirror.c and odi_sfp_mirror.h, commit 6aa8212479e2f3312003a5075f4791d95570694a.
// Changed for Nijika Luna, 2026-12-27: one file, names, waits for the module, shorter log.
/*
 * The EEPROM of the module as the host sees it: A0h and A2h with the live diagnostics, served by the
 * I2C slave of the SoC. Facts: docs/hw/gpon.md, "EEPROM for the host".
 *
 * nijika_eeprom.on: 1 fills the memory of the slave and turns it on, 0 turns it off.
 * nijika_eeprom.state: off, waiting (the module does not answer yet), on or failed.
 *
 * The whole memory is written, read back and protected before the slave is on: the host never
 * sees a part of it. Nothing here writes to the module, and the host can write only the user area,
 * which nothing reads. So it cannot switch the laser off.
 */
#include <linux/errno.h>
#include <linux/init.h>
#include <linux/jiffies.h>
#include <linux/kernel.h>
#include <linux/moduleparam.h>
#include <linux/mutex.h>
#include <linux/printk.h>
#include <linux/proc_fs.h>
#include <linux/seq_file.h>
#include <linux/string.h>
#include <linux/workqueue.h>

#include "i2c.h"
#include "switch.h"

#define HOST_READ_ONLY	0x268		/* 16 words, one bit for each byte */
#define ACCESS		0x2a8		/* one byte: command, write, address, value, read value */
#define ACCESS_RUN	BIT(26)
#define ACCESS_WRITE	BIT(25)
#define SLAVE		0x2ac		/* bit 0: answers the host */
#define SLAVE_ON	BIT(0)
#define PIN_MODE	0x23018		/* bit 23: the I2C pins of the edge go to the slave */
#define PIN_MODE_SLAVE	BIT(23)
#define PIN_IS_GPIO	0x48
#define PIN_SLAVE	BIT(27)

#define A2(b)		(256 + (b))
#define LIVE		96		/* A2h 96-119: values, status, alarm and warning flags */
#define LIVE_LEN	24
#define OPTIONS		93		/* A0h: enhanced options */
#define OPTIONS_SERVED	0xb0		/* flags, TX_FAULT and RX_LOS. No control by the host */
#define CC_EXT		95		/* checksum of A0h 64 to 94 */
#define PAGE_SELECT	127
#define TRIES		20		/* each 3 s: the PON starts the module within a few */
#define TRIES_DATA	5		/* of them for a module that answers and has no valid data yet */
#define CC_BASE		63		/* checksum of A0h 0 to 62 */
#define USER_FIRST	128
#define USER_LAST	247

static DEFINE_MUTEX(eeprom_lock);	/* all below and the registers */
static u8 image[512];
static bool wanted, running, failed, pin_was_gpio, read_warned, lost_warned;
static unsigned int tries;
static void eeprom_work_fn(struct work_struct *w);
static DECLARE_DELAYED_WORK(eeprom_work, eeprom_work_fn);

static int memory(u32 command, u8 *value)
{
	u32 last = 0;
	int ret;

	nj_switch_write(ACCESS, ACCESS_RUN | command);
	ret = nj_switch_wait(ACCESS, ACCESS_RUN, 0, 1, 1000, &last);
	if (!ret && value)
		*value = last;
	return ret;
}

static int memory_write(unsigned int at, u8 value)
{
	return memory(ACCESS_WRITE | at << 16 | value << 8, NULL);
}

/* 96 to 105 are five values of two bytes. When the first byte is another one after a value was read,
 * the module changed it between the two.
 */
static int read_live(u8 *to)
{
	int i, try, ret;
	u8 again;

	for (i = 0; i < 10; i += 2) {
		for (try = 0; try < 3; try++) {
			ret = nj_i2c_read_bytes(NJ_I2C_SEL_A2, LIVE + i, to + i, 2);
			if (!ret)
				ret = nj_i2c_read_bytes(NJ_I2C_SEL_A2, LIVE + i, &again, 1);
			if (ret)
				return ret;
			if (again == to[i])
				break;
		}
	}
	return nj_i2c_read_bytes(NJ_I2C_SEL_A2, LIVE + 10, to + 10, LIVE_LEN - 10);
}

static bool serving(void)
{
	return (nj_switch_read(SLAVE) & SLAVE_ON) && (nj_switch_read(PIN_MODE) & PIN_MODE_SLAVE) &&
	       !(nj_switch_read(PIN_IS_GPIO) & PIN_SLAVE);
}

/* The pin is the way in for the host: last on, first off */
static void serve(void)
{
	nj_switch_update(SLAVE, SLAVE_ON, SLAVE_ON);
	nj_switch_update(PIN_MODE, PIN_MODE_SLAVE, PIN_MODE_SLAVE);
	nj_switch_update(PIN_IS_GPIO, PIN_SLAVE, 0);
}

static void stop(void)
{
	nj_switch_update(PIN_IS_GPIO, PIN_SLAVE, pin_was_gpio ? PIN_SLAVE : 0);
	nj_switch_update(PIN_MODE, PIN_MODE_SLAVE, 0);
	nj_switch_update(SLAVE, SLAVE_ON, 0);
}

/* What the module says, but no control that the host could write and no other page of the laser
 * driver. Page and password read 0.
 */
static void adjust(void)
{
	u8 old = image[OPTIONS], page = image[A2(PAGE_SELECT)];

	image[OPTIONS] = old & OPTIONS_SERVED;
	image[CC_EXT] -= old - image[OPTIONS];
	memset(image + A2(123), 0, 5);
	if (page)
		memset(image + A2(128), 0, 128);
}

/* The laser driver answers on the bus before it has loaded its own memory: all of A0h and the limits of A2h
 * read as 0 for some seconds after a start.
 */
static bool loaded(void)
{
	unsigned int i;
	u8 sum = 0, limits = 0;

	for (i = 0; i < CC_BASE; i++)
		sum += image[i];
	for (i = 0; i < 40; i++)
		limits |= image[A2(i)];
	return image[0] && sum == image[CC_BASE] && limits;
}

/* -EAGAIN: the module does not answer yet, or not with its data */
static int start(void)
{
	unsigned int i, b;
	u8 v;

	if (nj_i2c_read_bytes(NJ_I2C_SEL_A0, 0, image, 256) ||
	    nj_i2c_read_bytes(NJ_I2C_SEL_A2, 0, image + 256, 256) || read_live(image + A2(LIVE)))
		return -EAGAIN;
	if (!loaded()) {
		if (tries + 1 < TRIES_DATA)
			return -EAGAIN;
		pr_warn("nijika-eeprom: the data of the module has no valid checksum\n");
	}
	adjust();
	for (i = 0; i < sizeof(image); i++)
		if (memory_write(i, image[i]))
			return -EIO;
	for (i = 0; i < sizeof(image); i++)
		if (memory(i << 16, &v) || v != image[i])
			return -EIO;
	for (i = 0; i < 16; i++) {
		u32 word = 0;

		for (b = 0; b < 32; b++)
			if (i * 32 + b < A2(USER_FIRST) || i * 32 + b > A2(USER_LAST))
				word |= BIT(b);
		nj_switch_write(HOST_READ_ONLY + 4 * i, word);
	}
	pin_was_gpio = nj_switch_read(PIN_IS_GPIO) & PIN_SLAVE;
	serve();
	if (serving())
		return 0;
	stop();
	return -EIO;
}

static void refresh(void)
{
	u8 live[LIVE_LEN];
	int i, ret = read_live(live);

	if (ret && !read_warned)
		pr_warn("nijika-eeprom: the module does not answer (%d), the host keeps the last values\n", ret);
	read_warned = ret;
	for (i = 0; !ret && i < LIVE_LEN; i++)
		if (live[i] != image[A2(LIVE + i)] && !memory_write(A2(LIVE + i), live[i]))
			image[A2(LIVE + i)] = live[i];
	/* The start of the PON writes the pins again */
	if (serving())
		return;
	if (!lost_warned)
		pr_info("nijika-eeprom: turned off by another part, on again\n");
	lost_warned = true;
	serve();
}

static void eeprom_work_fn(struct work_struct *w)
{
	int ret;

	mutex_lock(&eeprom_lock);
	if (wanted && running) {
		refresh();
	} else if (wanted) {
		ret = start();
		running = !ret;
		failed = ret && (ret != -EAGAIN || ++tries == TRIES);
		if (running)
			pr_info("nijika-eeprom: the host gets A0h and A2h of the module\n");
		if (failed)
			pr_warn("nijika-eeprom: off, %s\n", ret == -EAGAIN ?
				"the module does not answer" : "the memory of the SoC does not keep the values");
	}
	if (wanted && !failed)
		schedule_delayed_work(&eeprom_work, running ? HZ : 3 * HZ);
	mutex_unlock(&eeprom_lock);
}

static int on_set(const char *val, const struct kernel_param *kp)
{
	bool new;
	int ret = kstrtobool(val, &new);

	if (ret)
		return ret;
	if (!nj_switch_ready())
		return -ENODEV;
	mutex_lock(&eeprom_lock);
	if (new != wanted) {
		wanted = new;
		if (!new && running) {
			stop();
			pr_info("nijika-eeprom: off\n");
		}
		running = failed = read_warned = lost_warned = false;
		tries = 0;
	}
	mutex_unlock(&eeprom_lock);
	/* The work takes the lock. Once off, a run that waited for it does nothing */
	if (new)
		schedule_delayed_work(&eeprom_work, 0);
	return 0;
}

static int on_get(char *buf, const struct kernel_param *kp)
{
	return sprintf(buf, "%d\n", wanted);
}

/* A0h and A2h as the host gets them, for the web page */
static int show_module(struct seq_file *s, void *unused)
{
	unsigned int i;

	mutex_lock(&eeprom_lock);
	for (i = 0; running && i < sizeof(image); i++) {
		if (!(i % 256))
			seq_puts(s, i ? "\na2 " : "a0 ");
		seq_printf(s, "%02x", image[i]);
	}
	if (running)
		seq_putc(s, '\n');
	mutex_unlock(&eeprom_lock);
	return 0;
}

static int __init module_file(void)
{
	proc_create_single("nijika_module", 0400, NULL, show_module);
	return 0;
}
device_initcall(module_file);

static int state_get(char *buf, const struct kernel_param *kp)
{
	return sprintf(buf, "%s\n", !wanted ? "off" : running ? "on" : failed ? "failed" : "waiting");
}

static const struct kernel_param_ops on_ops = { .set = on_set, .get = on_get };
static const struct kernel_param_ops state_ops = { .get = state_get };
#undef MODULE_PARAM_PREFIX
#define MODULE_PARAM_PREFIX "nijika_eeprom."
module_param_cb(on, &on_ops, NULL, 0644);
module_param_cb(state, &state_ops, NULL, 0444);
