// SPDX-License-Identifier: GPL-2.0-only
// SPDX-FileCopyrightText: 2026 Anime4000, ryukura (https://github.com/ryukora)
/*
 * Watchdog of the Realtek RTL9602C, and its only software reset. Facts:
 * docs/hw/soc.md, found by ODI OSS (commit 6aa82124, Andre Ziviani).
 *
 * It runs from the probe on. Until a program opens /dev/watchdog the watchdog core
 * kicks it, but only for CONFIG_WATCHDOG_OPEN_TIMEOUT seconds. So a boot that does
 * not reach its services ends in a reset, and a trial goes back to the committed slot.
 */
#include <linux/bits.h>
#include <linux/delay.h>
#include <linux/io.h>
#include <linux/platform_device.h>
#include <linux/watchdog.h>

#define WDT_KICK	0x0
#define WDT_KICK_BIT	BIT(31)
#define WDT_CTRL	0x8
/* On, longest first timeout: the value of U-Boot, a reset 41.6 s after a kick */
#define WDT_CTRL_RUN	0xe7c00000
/* On, shortest timeout: a reset after about 0.33 s */
#define WDT_CTRL_RESET	0x80000000

static void __iomem *wdt_regs;

static int wdt_ping(struct watchdog_device *wdd)
{
	writel(readl(wdt_regs + WDT_KICK) | WDT_KICK_BIT, wdt_regs + WDT_KICK);
	return 0;
}

static int wdt_start(struct watchdog_device *wdd)
{
	writel(WDT_CTRL_RUN, wdt_regs + WDT_CTRL);
	return wdt_ping(wdd);
}

static int wdt_restart(struct watchdog_device *wdd, unsigned long action, void *data)
{
	writel(WDT_CTRL_RESET, wdt_regs + WDT_CTRL);
	wdt_ping(wdd);
	mdelay(2000);
	/* Still here: the normal timeout ends it */
	wdt_start(wdd);
	return 0;
}

static const struct watchdog_info wdt_info = {
	.options	= WDIOF_SETTIMEOUT | WDIOF_KEEPALIVEPING,
	.identity	= "RTL9602C watchdog",
};

/* No stop: nothing on a unit may switch it off */
static const struct watchdog_ops wdt_ops = {
	.start		= wdt_start,
	.ping		= wdt_ping,
	.restart	= wdt_restart,
};

static struct watchdog_device wdt = {
	.info			= &wdt_info,
	.ops			= &wdt_ops,
	.timeout		= 60,
	.min_timeout		= 1,
	.max_hw_heartbeat_ms	= 40000,
};

static int wdt_probe(struct platform_device *pdev)
{
	u32 found;

	wdt_regs = devm_platform_ioremap_resource(pdev, 0);
	if (IS_ERR(wdt_regs))
		return PTR_ERR(wdt_regs);

	found = readl(wdt_regs + WDT_CTRL);
	wdt.parent = &pdev->dev;
	watchdog_set_nowayout(&wdt, true);
	watchdog_set_restart_priority(&wdt, 128);
	wdt_start(&wdt);
	set_bit(WDOG_HW_RUNNING, &wdt.status);
	/* On before this driver: U-Boot did a trial boot */
	dev_info(&pdev->dev, "started, U-Boot left it %s\n",
		 found & WDT_CTRL_RESET ? "on (trial boot)" : "off");
	return devm_watchdog_register_device(&pdev->dev, &wdt);
}

static struct platform_driver wdt_driver = {
	.probe	= wdt_probe,
	.driver	= { .name = "rtl9602c-wdt" },
};
builtin_platform_driver(wdt_driver);
