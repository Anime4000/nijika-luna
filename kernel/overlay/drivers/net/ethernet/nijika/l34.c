// SPDX-License-Identifier: GPL-2.0-only
/*
 * The routing engine of the switch, for the PPPoE Half-Bridge: the address of the session is a
 * route without NAT to the router, and the engine adds and removes the PPPoE header. Entries
 * and reasons: docs/hw/l34.md. The facts are from openwrt-rtl960xc and from tests on a unit.
 *
 * Each entry is read back. When one is wrong the engine stays off and the CPU routes.
 */
#include <linux/errno.h>
#include <linux/init.h>
#include <linux/kernel.h>
#include <linux/proc_fs.h>
#include <linux/seq_file.h>
#include <linux/string.h>

#include "bridge.h"
#include "l34.h"
#include "switch.h"
#include "switch_dal.h"

#define L34_MASTER	0x01106c
#define  MASTER_ON	(1U << 0)
#define L34_CONTROL	0x800010
#define  CONTROL_MASK	(3U << 29 | 1U << 23 | 1U << 12 | 0xfU << 8)
#define  CONTROL_VAL	(1U << 23 | 1U << 12 | 0xeU << 8)
#define L34_BINDING	0x80002c
#define L34_COMMAND	0x800100
#define L34_READ	(1U << 25)
#define L34_WRITE	(1U << 24)
#define L34_TABLE(t)	((u32)(t) << 16)
#define L34_DATA_IN	0x800108
#define L34_DATA_OUT	0x80011c
#define L34_LOG		0x800200
#define WORDS_MAX	4

#define CLASSIFY_SETUP	0x1600c
#define  NOT_ROUTED	(0xfU << 17)	/* interface number of a frame that is not routed */
#define ROW_PARTS(row)	(0x16038 + 4 * (row))
#define  ALL_PARTS	0x3f
/* Bits 47:32 of a match in the first rows */
#define ROUTED		(1U << 10)
#define INTERFACE_MASK	(0xfU << 12)
#define ROW_UP		0
#define ROW_DOWN	1

/* Access list for what comes in at a port: the first rows, and two of the 8 templates */
#define ACL_TEMPLATE(t)	(0x15008 + 8 * (t))	/* two words, four fields of 7 bits each */
#define ACL_ON		0x15040			/* 1 bit for each port */
#define ACL_PASS	0x15044			/* a frame without a match goes on */
#define ACL_PARTS(row)	(0x15048 + 4 * (row))
#define  ACL_FORWARD	0x10
/* Decisions. A frame that is only sent to the CPU port can come with the changes of the engine, one
 * for the CPU comes as it was. A copy to no port: as without a rule.
 */
enum { ACL_SEND = 1, ACL_COPY = 2, ACL_TO_CPU = 3 };
#define FIELDS(a, b, c, d) ((a) | (b) << 7 | (c) << 14 | (u32)(d) << 21)
#define F_MAC(n)	(1 + (n))		/* destination, the last 16 bits first */
#define F_ETHERTYPE	7
#define F_CTAG		9			/* VID in 11:0, 0 without a tag */
#define F_SOURCE(n)	(0x10 + (n))		/* IPv4, the last 16 bits first */
#define F_PROTOCOL	0x14			/* of IPv4, in 7:0 */
#define F_WINDOW(n)	(0x40 + (n))		/* 16 bits at a place that WINDOW(n) names */
#define WINDOW(n)	(0x23144 + 4 * (n))
#define  IP_PAYLOAD(byte) ((byte) << 3 | 6)
#define TCP_FLAGS	12			/* byte in the TCP header, two bytes with the flags */
#define  TCP_SYN	0x0002
#define TEMPLATE_IP	2
#define TEMPLATE_TAG	4
#define TEMPLATE_TCP	5
enum { ROW_SYN_UP, ROW_SYN_DOWN, ROW_ROUTER, ROW_UNTAGGED, ACL_ROWS };

#define PORT_HOST	0
#define PORT_CPU	3
#define PORT_PON	2

enum { ROUTE, SESSION, NEXTHOP, INTERFACE, ARP, TABLES };
static const struct { const char *name; u8 type, entries, words; } tables[TABLES] = {
	[ROUTE] = { "route", 0, 16, 2 },
	[SESSION] = { "session", 1, 8, 1 },
	[NEXTHOP] = { "nexthop", 2, 16, 1 },
	[INTERFACE] = { "interface", 3, 16, 4 },
	[ARP] = { "arp", 13, 128, 2 },
};

/* Interface entries, and the first free route */
enum { IF_WAN, IF_LAN };
enum { ROUTE_LOW, ROUTE_ROUTER, ROUTE_HIGH, ROUTE_LOCAL };
enum { TO_CPU = 0, BY_ARP = 2, BY_NEXTHOP = 3 };

static bool on, cleaned;
static bool client;	/* this unit has the PPPoE session of the VLAN */
static u8 mac_server[6], mac_router[6];	/* static in the L2 table */
static bool have_macs;

/* The data words belong to the running command, so wait for the end of any before */
static int command(u32 cmd)
{
	nj_switch_write(L34_COMMAND, cmd);
	return nj_switch_wait(L34_COMMAND, L34_READ | L34_WRITE, 0, 1, 2000, NULL);
}

static int l34_read(unsigned int t, u32 entry, u32 *w)
{
	unsigned int i;

	if (nj_switch_wait(L34_COMMAND, L34_READ | L34_WRITE, 0, 1, 2000, NULL))
		return -EBUSY;
	if (command(L34_READ | L34_TABLE(tables[t].type) | entry))
		return -ETIMEDOUT;
	for (i = 0; i < tables[t].words; i++)
		w[i] = nj_switch_read(L34_DATA_IN + 4 * i);
	return 0;
}

static int l34_write(unsigned int t, u32 entry, const u32 *w)
{
	u32 back[WORDS_MAX];
	unsigned int i;
	int rc;

	if (nj_switch_wait(L34_COMMAND, L34_READ | L34_WRITE, 0, 1, 2000, NULL))
		return -EBUSY;
	for (i = 0; i < tables[t].words; i++)
		nj_switch_write(L34_DATA_OUT + 4 * i, w[i]);
	if (command(L34_WRITE | L34_TABLE(tables[t].type) | entry))
		return -ETIMEDOUT;
	rc = l34_read(t, entry, back);
	if (rc)
		return rc;
	return memcmp(back, w, 4 * tables[t].words) ? -EIO : 0;
}

/* A field can go over the end of a word */
static void put(u32 *w, unsigned int first, unsigned int width, u32 val)
{
	unsigned int i;

	for (i = 0; i < width; i++)
		if (val >> i & 1)
			w[(first + i) / 32] |= 1U << (first + i) % 32;
}

static void put_mac(u32 *w, unsigned int first, const u8 *mac)
{
	put(w, first, 32, (u32)mac[2] << 24 | (u32)mac[3] << 16 | (u32)mac[4] << 8 | mac[5]);
	put(w, first + 32, 16, (u32)mac[0] << 8 | mac[1]);
}

/* An address of the L2 table that does not age and that ARP uses. The index, or an error. */
static int l2_write(const u8 *mac, u32 port, bool valid)
{
	u32 w[3] = { 0 }, status;
	unsigned int i;
	int rc;

	put_mac(w, 0, mac);
	if (valid) {
		put(w, 62, 1, 1);
		put(w, 65, 2, port);
		put(w, 67, 3, 1);
		put(w, 73, 1, 1);
		put(w, 77, 1, 1);
	}
	for (i = 0; i < 3; i++)
		nj_switch_write(NJ_SW_TABLE_WRITE_WORD(i), w[i]);
	/* Kind 0, the switch finds the row from the address */
	nj_switch_write(NJ_SW_TABLE_CMD_OFF, NJ_SW_TABLE_CMD_START | NJ_SW_TABLE_CMD_IS_WRITE);
	rc = nj_switch_wait(NJ_SW_TABLE_STATUS_OFF, NJ_SW_TABLE_STATUS_IN_PROGRESS, 0, 1, 2000,
			    &status);
	if (rc)
		return rc;
	return status & 1U << 12 ? (int)(status & 0x7ff) : -ENOSPC;
}

static int route(u32 entry, u32 address, u32 prefix, u32 action, bool internal, u32 to, bool wan)
{
	u32 w[WORDS_MAX] = { 0 };

	put(w, 0, 32, address);
	put(w, 32, 5, prefix - 1);
	put(w, 37, 1, 1);
	put(w, 38, 2, action);
	put(w, 40, 1, internal);
	put(w, 41, 4, to);
	put(w, 45, 1, wan);
	return l34_write(ROUTE, entry, w);
}

static int interface(u32 entry, const struct nj_l34_route *r, u32 vlan, bool tagged)
{
	u32 w[WORDS_MAX] = { 0 };

	put(w, 0, 1, 1);
	put(w, 1, 12, vlan);
	put_mac(w, 13, r->own);
	put(w, 61, 3, 7);
	put(w, 64, 1, 1);
	put(w, 65, 14, r->mtu);
	put(w, 82, 1, 1);
	put(w, 115, 1, tagged);
	return l34_write(INTERFACE, entry, w);
}

/* A frame that the engine routed: up on the flow of the session, down to the host port only and
 * without the tag. Before the rows of the bridge, which would take them for its own.
 */
static int classify(const struct nj_l34_route *r)
{
	struct nj_sw_cf_entry up = {
		.rule = { ROUTED, 0 },
		.mask = { INTERFACE_MASK | 1U << 8, NJ_SW_CF_W1_DS },
		.action = { 0, 0, NJ_SW_CF_A2_US_SID_ACT | (u32)r->flow << NJ_SW_CF_A2_US_FLOW_SHIFT },
		.used = 1, .is_us = 1,
	};
	struct nj_sw_cf_entry down = {
		.rule = { ROUTED, NJ_SW_CF_W1_DS },
		.mask = { INTERFACE_MASK, 0 },
		.action = { 0, NJ_SW_CF_CACT_DEL << NJ_SW_CF_A1_CACT_SHIFT | NJ_SW_CF_DS_UNI_ACT_FWD >> 1,
			    (NJ_SW_CF_DS_UNI_ACT_FWD & 1U) << 31 |
			    (1U << PORT_HOST) << NJ_SW_CF_A2_DS_PMSK_SHIFT | NJ_SW_CF_CSACT_TRANSPARENT },
		.used = 1,
	};
	int rc;

	nj_switch_update(CLASSIFY_SETUP, NOT_ROUTED, NOT_ROUTED);
	nj_switch_write(ROW_PARTS(ROW_UP), ALL_PARTS);
	nj_switch_write(ROW_PARTS(ROW_DOWN), ALL_PARTS);
	rc = nj_sw_cf_write(ROW_DOWN, &down, true);
	return rc ? rc : nj_sw_cf_write(ROW_UP, &up, true);
}

struct acl_row { u32 ones[5], zeros[5], action[3]; };

/* Slot 0 to 7 of the template must have val in the bits of care */
static void acl_field(struct acl_row *a, unsigned int slot, u32 val, u32 care)
{
	unsigned int word = 4 - (16 * slot + 16) / 32, shift = slot % 2 ? 0 : 16;

	a->ones[word] |= (val & care) << shift;
	a->zeros[word] |= (~val & care) << shift;
}

static int acl_write(u32 row, u32 port, u32 template, struct acl_row *a, u32 decision, u32 ports)
{
	static const u32 none[5];
	int rc;

	a->ones[0] |= 1U << 16;		/* in use */
	a->ones[4] |= 1U << (10 + port) | template;
	a->zeros[4] |= (0x3fU & ~(1U << port)) << 10 | (~template & 7);
	a->action[1] = decision << 9 | ports << 5;
	rc = nj_table_write(NJ_SW_TBL_ACL_ONES, row, none, 5);
	if (!rc)
		rc = nj_table_write(NJ_SW_TBL_ACL_ACTION, row, a->action, 3);
	if (!rc)
		rc = nj_table_write(NJ_SW_TBL_ACL_ZEROS, row, a->zeros, 5);
	if (!rc)
		rc = nj_table_write(NJ_SW_TBL_ACL_ONES, row, a->ones, 5);
	nj_switch_write(ACL_PARTS(row), ACL_FORWARD);
	return rc;
}

/* The engine does not change the MSS. A session with less than 1500 bytes needs that in the first
 * packets of a TCP connection, both ways, so these go over the CPU. All others stay.
 */
static int filter_syn(const struct nj_l34_route *r)
{
	struct acl_row up = { .ones = { 0 } }, down = { .ones = { 0 } };
	int rc;

	nj_switch_write(WINDOW(1), IP_PAYLOAD(TCP_FLAGS));
	nj_switch_write(ACL_TEMPLATE(TEMPLATE_TCP), FIELDS(F_PROTOCOL, F_WINDOW(1), F_CTAG, 0));
	nj_switch_write(ACL_TEMPLATE(TEMPLATE_TCP) + 4, 0);
	acl_field(&up, 0, 6, 0xff);
	acl_field(&up, 1, TCP_SYN, TCP_SYN);
	acl_field(&up, 2, 0, 0xfff);
	acl_field(&down, 0, 6, 0xff);
	acl_field(&down, 1, TCP_SYN, TCP_SYN);
	acl_field(&down, 2, r->vlan, 0xfff);
	rc = acl_write(ROW_SYN_UP, PORT_HOST, TEMPLATE_TCP, &up, ACL_TO_CPU, 0);
	return rc ? rc : acl_write(ROW_SYN_DOWN, PORT_PON, TEMPLATE_TCP, &down, ACL_TO_CPU, 0);
}

/* While this unit is the PPPoE client, each frame of the host port without a tag goes to the CPU
 * alone. Else the switch would keep multicast from it, and with that the first question of a
 * router for IPv6.
 * With the engine on, IPv4 of the router's own address goes on to it, and nothing else: the
 * engine routes any source address, it sends IPv4 broadcasts of the router to the PON, and the
 * classifier cannot tell them.
 * r: what the engine has, or NULL.
 */
static int filter(const struct nj_l34_route *r)
{
	struct acl_row router = { .ones = { 0 } }, untagged = { .ones = { 0 } };
	static const u32 none[5];
	u32 on_ports = 1U << PORT_HOST;
	unsigned int i;
	int rc = 0;

	nj_switch_update(ACL_ON, 1U << PORT_HOST | 1U << PORT_PON, 0);
	for (i = 0; i < ACL_ROWS && !rc; i++)
		rc = nj_table_write(NJ_SW_TBL_ACL_ONES, i, none, 5);
	if (rc || (!r && !client))
		return rc;

	nj_switch_write(ACL_TEMPLATE(TEMPLATE_TAG), F_CTAG);
	nj_switch_write(ACL_TEMPLATE(TEMPLATE_TAG) + 4, 0);
	acl_field(&untagged, 0, 0, 0xfff);
	rc = acl_write(ROW_UNTAGGED, PORT_HOST, TEMPLATE_TAG, &untagged,
		       ACL_SEND, 1U << PORT_CPU);
	if (r && !rc) {
		nj_switch_write(ACL_TEMPLATE(TEMPLATE_IP), FIELDS(F_ETHERTYPE, F_MAC(0), F_MAC(1), F_MAC(2)));
		nj_switch_write(ACL_TEMPLATE(TEMPLATE_IP) + 4, FIELDS(F_SOURCE(0), F_SOURCE(1), 0, 0));
		acl_field(&router, 0, 0x0800, 0xffff);
		for (i = 0; i < 3; i++)
			acl_field(&router, 1 + i, (u32)r->own[4 - 2 * i] << 8 | r->own[5 - 2 * i], 0xffff);
		acl_field(&router, 4, r->address & 0xffff, 0xffff);
		acl_field(&router, 5, r->address >> 16, 0xffff);
		/* It needs a decision, or the next row decides */
		rc = acl_write(ROW_ROUTER, PORT_HOST, TEMPLATE_IP, &router, ACL_COPY, 0);
		if (!rc && r->mtu < 1500) {
			rc = filter_syn(r);
			on_ports |= 1U << PORT_PON;
		}
	}
	if (rc)
		return rc;
	nj_switch_update(ACL_PASS, on_ports, on_ports);
	nj_switch_update(ACL_ON, on_ports, on_ports);
	return 0;
}

void nj_l34_client(bool now)
{
	if (now == client)
		return;
	client = now;
	if (!on && filter(NULL))
		pr_err_ratelimited("nijika-l34: the rule for the host port was not written\n");
}

static int clear(unsigned int t, unsigned int entries)
{
	static const u32 zero[WORDS_MAX];
	unsigned int i;
	int rc = 0;

	for (i = 0; i < entries && !rc; i++)
		rc = l34_write(t, i, zero);
	return rc;
}

void nj_l34_off(void)
{
	if (!on && !have_macs)
		return;
	nj_switch_update(L34_MASTER, MASTER_ON, 0);
	on = false;
	filter(NULL);
	clear(INTERFACE, 2);
	nj_sw_cf_del(ROW_UP, true);
	nj_sw_cf_del(ROW_DOWN, false);
	nj_switch_update(CLASSIFY_SETUP, NOT_ROUTED, 0);
	clear(ROUTE, tables[ROUTE].entries);
	clear(ARP, 1);
	clear(NEXTHOP, 1);
	clear(SESSION, 1);
	/* The switch learns them again by itself */
	if (have_macs) {
		l2_write(mac_server, 0, false);
		l2_write(mac_router, 0, false);
		have_macs = false;
	}
}

static int fill(const struct nj_l34_route *r)
{
	u32 w[WORDS_MAX] = { 0 }, next = ROUTE_LOCAL;
	int server, router, rc;
	unsigned int i;

	/* ARP has content of the power-on */
	if (!cleaned) {
		rc = clear(ARP, tables[ARP].entries);
		if (rc)
			return rc;
		cleaned = true;
	}
	nj_switch_update(L34_CONTROL, CONTROL_MASK, CONTROL_VAL);

	memcpy(mac_server, r->server, 6);
	memcpy(mac_router, r->router, 6);
	have_macs = true;
	server = l2_write(r->server, PORT_PON, true);
	if (server < 0)
		return server;
	router = l2_write(r->router, PORT_HOST, true);
	if (router < 0)
		return router;

	w[0] = r->session;
	rc = l34_write(SESSION, 0, w);
	if (rc)
		return rc;
	w[0] = 0;
	put(w, 0, 1, 1);		/* PPPoE */
	put(w, 1, 4, IF_WAN);
	put(w, 8, 11, (u32)server);
	put(w, 19, 2, 2);		/* adds the header, or keeps one that is there */
	rc = l34_write(NEXTHOP, 0, w);
	if (rc)
		return rc;
	memset(w, 0, sizeof(w));
	put(w, 0, 32, r->address);
	put(w, 32, 1, 1);
	put(w, 33, 11, (u32)router);
	rc = l34_write(ARP, 0, w);
	/* The default route is two halves. The router is external, or the engine looks for NAPT. */
	if (!rc)
		rc = route(ROUTE_LOW, 0, 1, BY_NEXTHOP, false, 0, true);
	if (!rc)
		rc = route(ROUTE_HIGH, 0x80000000, 1, BY_NEXTHOP, false, 0, true);
	if (!rc)
		rc = route(ROUTE_ROUTER, r->address, 32, BY_ARP, false, IF_LAN, false);
	/* Addresses of this unit. One without a subnet is the gateway of the router: external,
	 * or the router does not reach it. The others are closed for the router.
	 */
	for (i = 0; i < r->locals && !rc; i++) {
		bool subnet = r->local[i].prefix < 32;

		rc = route(next++, r->local[i].address, 32, TO_CPU, subnet, IF_LAN, false);
		if (!rc && subnet)
			rc = route(next++, r->local[i].address & ~0U << (32 - r->local[i].prefix),
				   r->local[i].prefix, TO_CPU, true, IF_LAN, false);
	}
	if (!rc)
		rc = classify(r);
	if (!rc)
		rc = filter(r);
	if (!rc)
		rc = interface(IF_WAN, r, r->vlan, true);
	return rc ? rc : interface(IF_LAN, r, 0, false);
}

int nj_l34_set(const struct nj_l34_route *r)
{
	unsigned int i;
	int rc;

	if (!r->session || !r->vlan || r->vlan > 4094 || r->flow > 0x7f || r->mtu < 576 ||
	    r->mtu > 1500 || !r->address || r->locals > NJ_L34_LOCALS ||
	    (r->own[0] | r->server[0] | r->router[0]) & 1)
		return -EINVAL;
	for (i = 0; i < r->locals; i++)
		if (r->local[i].prefix < 1 || r->local[i].prefix > 32 ||
		    r->local[i].address == r->address)
			return -EINVAL;
	nj_l34_off();
	rc = fill(r);
	if (rc) {
		nj_l34_off();
		return rc;
	}
	nj_switch_update(L34_MASTER, MASTER_ON, MASTER_ON);
	on = true;
	return 0;
}

bool nj_l34_is_on(void)
{
	return on;
}

static int show_control(struct seq_file *s, void *v)
{
	seq_printf(s, "master 0x%08x\n", nj_switch_read(L34_MASTER));
	seq_printf(s, "control 0x%08x\n", nj_switch_read(L34_CONTROL));
	seq_printf(s, "binding 0x%08x\n", nj_switch_read(L34_BINDING));
	seq_printf(s, "command 0x%08x\n", nj_switch_read(L34_COMMAND));
	seq_printf(s, "log 0x%08x\n", nj_switch_read(L34_LOG));
	return 0;
}

static int show_tables(struct seq_file *s, void *v)
{
	u32 w[WORDS_MAX];
	unsigned int t, i, n;
	int rc = 0;

	nj_bridge_lock();
	for (t = 0; t < TABLES && !rc; t++) {
		for (i = 0; i < tables[t].entries; i++) {
			rc = l34_read(t, i, w);
			if (rc)
				break;
			seq_printf(s, "%s %u", tables[t].name, i);
			for (n = 0; n < tables[t].words; n++)
				seq_printf(s, " %08x", w[n]);
			seq_printf(s, "\n");
		}
	}
	nj_bridge_unlock();
	if (rc)
		seq_printf(s, "no answer (%d)\n", rc);
	return 0;
}

static int __init l34_init(void)
{
	if (!nj_switch_ready())
		return -ENODEV;
	proc_create_single("nijika_l34", 0400, NULL, show_control);
	proc_create_single("nijika_l34_tables", 0400, NULL, show_tables);
	return 0;
}
device_initcall(l34_init);
