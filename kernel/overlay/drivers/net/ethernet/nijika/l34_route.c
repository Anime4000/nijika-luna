// SPDX-License-Identifier: GPL-2.0-only
// SPDX-FileCopyrightText: 2026 Anime4000, ryukura (https://github.com/ryukora)
/*
 * /proc/nijika_l34_route: the service "offload" writes here which session the routing engine
 * takes over, "off" gives it back to the CPU. docs/half-bridge.md
 *
 *   <session, hexadecimal> <MAC of the server> <address> <MAC of the router> <MTU> [<prefix/bits>]
 *
 * The VLAN, the flow and the addresses of this unit come from the kernel itself. A read gives
 * the line back while the engine routes, else "off".
 *
 * /proc/nijika_l34_fragments: "switch" (default) or "cpu", who routes IPv4 fragments. For a test, until
 * the next start. tools/fragment-test.sh
 */
#include <linux/errno.h>
#include <linux/etherdevice.h>
#include <linux/inet.h>
#include <linux/inetdevice.h>
#include <linux/in6.h>
#include <linux/init.h>
#include <linux/kernel.h>
#include <linux/netdevice.h>
#include <linux/notifier.h>
#include <linux/proc_fs.h>
#include <linux/rtnetlink.h>
#include <linux/seq_file.h>
#include <linux/string.h>
#include <linux/uaccess.h>
#include <net/net_namespace.h>

#include "bridge.h"
#include "l34.h"
#include "switch.h"

static char line[240];	/* what is set, with nj_bridge_lock() */

/* With rtnl. The addresses of the host port, and the MAC address of the unit */
static int from_kernel(struct nj_l34_route *r)
{
	struct net_device *host = __dev_get_by_name(&init_net, "eth0");
	struct net_device *pon = __dev_get_by_name(&init_net, "pon0");
	const struct in_ifaddr *a;
	struct in_device *in;

	if (!host || !pon || !ether_addr_equal(host->dev_addr, pon->dev_addr))
		return -ENODEV;
	ether_addr_copy(r->own, host->dev_addr);
	in = __in_dev_get_rtnl(host);
	if (!in)
		return -ENODEV;
	in_dev_for_each_ifa_rtnl(a, in) {
		if (r->locals == NJ_L34_LOCALS)
			return -ENOSPC;
		r->local[r->locals].address = ntohl(a->ifa_local);
		r->local[r->locals++].prefix = a->ifa_prefixlen;
	}
	return 0;
}

static int set(const char *s)
{
	struct nj_l34_route r = { 0 };
	u32 session, mtu, mtu6 = 0;
	char mtus[10], ip[16], six[INET6_ADDRSTRLEN] = "", wan[NJ_L34_WANS6][INET6_ADDRSTRLEN] = { "" };
	__be32 address;
	int rc, n, i;

	n = sscanf(s, "%x %hhx:%hhx:%hhx:%hhx:%hhx:%hhx %15s %hhx:%hhx:%hhx:%hhx:%hhx:%hhx %9[0123456789-] "
		   "%47[^/]/%hhu,%47[^/]/%hhu,%47[^/]/%hhu",
		   &session, &r.server[0], &r.server[1], &r.server[2], &r.server[3], &r.server[4],
		   &r.server[5], ip, &r.router[0], &r.router[1], &r.router[2], &r.router[3],
		   &r.router[4], &r.router[5], mtus, six, &r.bits6,
		   wan[0], &r.wan6[0].bits, wan[1], &r.wan6[1].bits);
	if ((n != 15 && ((n != 17 && n != 19 && n != 21) || !r.bits6 || !in6_pton(six, -1, r.prefix6, -1, NULL))) ||
	    sscanf(mtus, "%u-%u", &mtu, &mtu6) < 1 || session > 0xffff || mtu > 0xffff || mtu6 > 0xffff || !in4_pton(ip, -1, (u8 *)&address, -1, NULL))
		return -EINVAL;
	for (i = 0; i < (n - 17) / 2; i++)
		if (!r.wan6[i].bits || !in6_pton(wan[i], -1, r.wan6[i].address, -1, NULL))
			return -EINVAL;
	r.session = (u16)session;
	r.mtu = (u16)mtu;
	r.mtu6 = (u16)mtu6;
	r.address = ntohl(address);
	rtnl_lock();
	rc = from_kernel(&r);
	rtnl_unlock();
	if (rc)
		return rc;
	nj_bridge_lock();
	line[0] = 0;
	rc = nj_ponnet_get(&r.vlan, &r.flow) ? nj_l34_set(&r) : -ENOLINK;
	if (rc)
		nj_l34_off();
	else
		strscpy(line, s, sizeof(line));
	nj_bridge_unlock();
	return rc;
}

static ssize_t route_write(struct file *f, const char __user *from, size_t n, loff_t *pos)
{
	char s[sizeof(line)];
	int rc = 0;

	if (!n || n >= sizeof(s))
		return -EINVAL;
	if (copy_from_user(s, from, n))
		return -EFAULT;
	s[n] = 0;
	strim(s);
	if (!strcmp(s, "off")) {
		nj_bridge_lock();
		nj_l34_off();
		nj_bridge_unlock();
	} else {
		rc = set(s);
		if (rc)
			pr_err_ratelimited("nijika-l34: not on (%d), the CPU routes\n", rc);
	}
	return rc ? rc : (ssize_t)n;
}

static int route_show(struct seq_file *s, void *v)
{
	nj_bridge_lock();
	seq_printf(s, "%s\n", nj_l34_is_on() ? line : "off");
	nj_bridge_unlock();
	return 0;
}

static int route_open(struct inode *i, struct file *f)
{
	return single_open(f, route_show, NULL);
}

static const struct proc_ops route_ops = {
	.proc_open = route_open,
	.proc_read = seq_read,
	.proc_lseek = seq_lseek,
	.proc_release = single_release,
	.proc_write = route_write,
};

static ssize_t fragments_write(struct file *f, const char __user *from, size_t n, loff_t *pos)
{
	char s[16];

	if (!n || n >= sizeof(s))
		return -EINVAL;
	if (copy_from_user(s, from, n))
		return -EFAULT;
	s[n] = 0;
	strim(s);
	if (strcmp(s, "cpu") && strcmp(s, "switch"))
		return -EINVAL;
	nj_bridge_lock();
	nj_l34_fragments(s[0] == 's');
	nj_bridge_unlock();
	return (ssize_t)n;
}

static int fragments_show(struct seq_file *s, void *v)
{
	seq_printf(s, "%s\n", nj_l34_has_fragments() ? "switch" : "cpu");
	return 0;
}

static int fragments_open(struct inode *i, struct file *f)
{
	return single_open(f, fragments_show, NULL);
}

static const struct proc_ops fragments_ops = {
	.proc_open = fragments_open,
	.proc_read = seq_read,
	.proc_lseek = seq_lseek,
	.proc_release = single_release,
	.proc_write = fragments_write,
};

/* With rtnl, which comes before nj_bridge_lock() in this file too */
static int host_event(struct notifier_block *nb, unsigned long event, void *data)
{
	struct net_device *dev = netdev_notifier_info_to_dev(data);

	if ((event != NETDEV_UP && event != NETDEV_DOWN && event != NETDEV_CHANGEADDR) ||
	    !net_eq(dev_net(dev), &init_net) || strcmp(dev->name, "eth0"))
		return NOTIFY_DONE;
	nj_bridge_lock();
	nj_l34_host(event != NETDEV_DOWN && dev->flags & IFF_UP ? dev->dev_addr : NULL);
	nj_bridge_unlock();
	return NOTIFY_DONE;
}

static struct notifier_block host_nb = { .notifier_call = host_event };

static int __init route_init(void)
{
	if (!nj_switch_ready())
		return -ENODEV;
	proc_create("nijika_l34_route", 0600, NULL, &route_ops);
	proc_create("nijika_l34_fragments", 0600, NULL, &fragments_ops);
	return register_netdevice_notifier(&host_nb);
}
device_initcall(route_init);
