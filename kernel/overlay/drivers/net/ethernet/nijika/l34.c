// SPDX-License-Identifier: GPL-2.0-only
// SPDX-FileCopyrightText: 2026 Anime4000, ryukura (https://github.com/ryukora)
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
#define  FRAGMENTS_TO_CPU (1U << 23)
#define L34_BINDING	0x80002c
#define L34_COMMAND	0x800100
#define L34_READ	(1U << 25)
#define L34_WRITE	(1U << 24)
#define L34_TABLE(t)	((u32)(t) << 16)
#define L34_DATA_IN	0x800108
#define L34_DATA_OUT	0x80011c
#define L34_LOG		0x800200
#define WORDS_MAX	5

#define CLASSIFY_SETUP	0x1600c
#define  NOT_ROUTED	(0xfU << 17)	/* interface number of a frame that is not routed */
#define ROW_PARTS(row)	(0x16038 + 4 * (row))
#define  ALL_PARTS	0x3f
/* Bits 47:32 of a match in the first rows. IS_ROUTED is only set in frames from the PON port. Without
 * it broadcasts and router advertisements of the PON side reach the router.
 */
#define NOT_UP		(1U << 8)
#define IS_IPV6		(1U << 9)
#define IS_IPV4		(1U << 10)
#define IS_ROUTED	(1U << 11)
#define INTERFACE_MASK	(0xfU << 12)
enum { ROW_UP, ROW_DOWN, ROW_UP6, ROW_DOWN6 };

/* Access list for what comes in at a port: the first rows, and some of the 7 templates */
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
/* Never write window 3: with it the engine gives all routed frames to the CPU */
#define WINDOW(n)	(0x23144 + 4 * (n))
#define  IPV6(byte)	((byte) << 3 | 5)
#define  IP_PAYLOAD(byte) ((byte) << 3 | 6)
#define W_FLAGS		1
#define W_NEXT		2
#define W_SOURCE6	4			/* 4 to 7, the first 64 bits */
#define NEXT_HEADER	6			/* byte in the IPv6 header, in 15:8 */
#define SOURCE6		8
#define TCP_FLAGS	12			/* byte in the TCP header, two bytes with the flags */
#define  TCP_SYN	0x0002
#define TEMPLATE_IP	2
#define TEMPLATE_TCP6	3
#define TEMPLATE_TAG	4
#define TEMPLATE_TCP	5
#define TEMPLATE_IP6	6			/* the last one: 7 would be ACL_ON */
enum { ROW_SYN_UP, ROW_SYN_DOWN, ROW_SYN6_UP, ROW_SYN6_DOWN, ROW_ROUTER, ROW_ROUTER6, ROW_WAN6,
       ROW_REST6 = ROW_WAN6 + NJ_L34_WANS6, ROW_UNTAGGED, ACL_ROWS,
       ROW_QUESTION = ROW_UNTAGGED, ACL_ALL = 96 };

#define PORT_HOST	0
#define PORT_CPU	3
#define PORT_PON	2

enum { ROUTE, SESSION, NEXTHOP, INTERFACE, ARP, ROUTE6, TABLES };
static const struct { const char *name; u8 type, entries, words; } tables[TABLES] = {
	[ROUTE] = { "route", 0, 16, 2 },
	[SESSION] = { "session", 1, 8, 1 },
	[NEXTHOP] = { "nexthop", 2, 16, 1 },
	[INTERFACE] = { "interface", 3, 16, 4 },
	[ARP] = { "arp", 13, 128, 2 },
	[ROUTE6] = { "route6", 5, 8, 5 },
};

/* Interface entries, and the first free route */
enum { IF_WAN, IF_LAN };
enum { ROUTE_LOW, ROUTE_ROUTER, ROUTE_HIGH, ROUTE_LOCAL };
enum { HOP_SERVER, HOP_ROUTER, HOPS };
enum { TO_CPU = 0, BY_ARP = 2, BY_NEXTHOP = 3 };

static bool on, cleaned, list_cleaned;
static bool fragments = true;	/* the engine routes IPv4 fragments too */
static bool client;	/* this unit has the PPPoE session of the VLAN */
static u8 mac_server[6], mac_router[6];	/* static in the L2 table */
static bool have_macs;
static u8 mac_host[6];	/* of eth0 */
static bool have_host;	/* it is up */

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

/* The longest prefix wins, in any order of the entries */
static int route6(u32 entry, const u8 *address, u32 bits, u32 action, u32 hop, bool wan)
{
	u32 w[WORDS_MAX] = { 0 };
	unsigned int i;

	for (i = 0; i < 4; i++)		/* the last 32 bits first */
		w[i] = (u32)address[12 - 4 * i] << 24 | (u32)address[13 - 4 * i] << 16 |
		       (u32)address[14 - 4 * i] << 8 | address[15 - 4 * i];
	put(w, 128, 8, bits);
	put(w, 136, 4, hop);
	put(w, 140, 2, action);
	put(w, 142, 1, 1);
	put(w, 143, 1, wan);
	return l34_write(ROUTE6, entry, w);
}

static int routes6(const struct nj_l34_route *r)
{
	static const u8 any[16], local[16] = { 0xfe, 0x80 }, multicast[16] = { 0xff };
	int rc = route6(0, any, 0, BY_NEXTHOP, HOP_SERVER, true);
	unsigned int i;

	if (!rc)
		rc = route6(1, r->prefix6, r->bits6, BY_NEXTHOP, HOP_ROUTER, false);
	if (!rc)
		rc = route6(2, local, 10, TO_CPU, 0, false);
	if (!rc)
		rc = route6(3, multicast, 8, TO_CPU, 0, false);
	/* The default route would send these back to the ISP. A whole prefix goes to the CPU: the router would
	 * send what is for nobody back to this unit, again and again
	 */
	for (i = 0; i < NJ_L34_WANS6 && !rc; i++)
		if (r->wan6[i].bits)
			rc = route6(4 + i, r->wan6[i].address, r->wan6[i].bits,
				    r->wan6[i].bits == 128 ? BY_NEXTHOP : TO_CPU,
				    r->wan6[i].bits == 128 ? HOP_ROUTER : 0, false);
	return rc;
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
	put(w, 116, 1, r->bits6 > 0);
	return l34_write(INTERFACE, entry, w);
}

static int classify_as(u32 row, const struct nj_sw_cf_entry *e, u32 kind)
{
	struct nj_sw_cf_entry one = *e;

	one.rule[0] |= kind;
	nj_switch_write(ROW_PARTS(row), ALL_PARTS);
	return nj_sw_cf_write(row, &one, true);
}

/* A frame that the engine routed: up on the flow of the session, down to the host port only and
 * without the tag. Before the rows of the bridge, which would take them for its own.
 * A broadcast of the host port looks like a routed frame, also one with the tag of another VLAN. The
 * router has no tag here, so a frame that came with one is not for the session.
 */
static int classify(const struct nj_l34_route *r)
{
	struct nj_sw_cf_entry up = {
		.mask = { INTERFACE_MASK | NOT_UP, NJ_SW_CF_W1_DS | NJ_SW_CF_W1_CTAG },
		.action = { 0, 0, NJ_SW_CF_A2_US_SID_ACT | (u32)r->flow << NJ_SW_CF_A2_US_FLOW_SHIFT },
		.used = 1, .is_us = 1,
	};
	struct nj_sw_cf_entry down = {
		.rule = { IS_ROUTED, NJ_SW_CF_W1_DS },
		.mask = { INTERFACE_MASK, 0 },
		.action = { 0, NJ_SW_CF_CACT_DEL << NJ_SW_CF_A1_CACT_SHIFT | NJ_SW_CF_DS_UNI_ACT_FWD >> 1,
			    (NJ_SW_CF_DS_UNI_ACT_FWD & 1U) << 31 |
			    (1U << PORT_HOST) << NJ_SW_CF_A2_DS_PMSK_SHIFT | NJ_SW_CF_CSACT_TRANSPARENT },
		.used = 1,
	};
	int rc;

	nj_switch_update(CLASSIFY_SETUP, NOT_ROUTED, NOT_ROUTED);
	rc = classify_as(ROW_DOWN, &down, IS_IPV4);
	if (!rc)
		rc = classify_as(ROW_UP, &up, IS_IPV4);
	if (!rc && r->bits6)
		rc = classify_as(ROW_DOWN6, &down, IS_IPV6);
	if (!rc && r->bits6)
		rc = classify_as(ROW_UP6, &up, IS_IPV6);
	return rc;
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
static int syn_rows(u32 row, u32 template, u32 tcp, u32 care, u32 vlan)
{
	struct acl_row up = { .ones = { 0 } }, down = { .ones = { 0 } };
	int rc;

	acl_field(&up, 0, tcp, care);
	acl_field(&up, 1, TCP_SYN, TCP_SYN);
	acl_field(&up, 2, 0, 0xfff);
	acl_field(&down, 0, tcp, care);
	acl_field(&down, 1, TCP_SYN, TCP_SYN);
	acl_field(&down, 2, vlan, 0xfff);
	rc = acl_write(row, PORT_HOST, template, &up, ACL_TO_CPU, 0);
	return rc ? rc : acl_write(row + 1, PORT_PON, template, &down, ACL_TO_CPU, 0);
}

static int filter_syn(const struct nj_l34_route *r)
{
	int rc = 0;

	nj_switch_write(WINDOW(W_FLAGS), IP_PAYLOAD(TCP_FLAGS));
	nj_switch_write(ACL_TEMPLATE(TEMPLATE_TCP), FIELDS(F_PROTOCOL, F_WINDOW(W_FLAGS), F_CTAG, 0));
	nj_switch_write(ACL_TEMPLATE(TEMPLATE_TCP) + 4, 0);
	if (r->mtu < 1500)
		rc = syn_rows(ROW_SYN_UP, TEMPLATE_TCP, 6, 0xff, r->vlan);
	if (rc || !r->bits6)
		return rc;
	nj_switch_write(WINDOW(W_NEXT), IPV6(NEXT_HEADER));
	nj_switch_write(ACL_TEMPLATE(TEMPLATE_TCP6), FIELDS(F_WINDOW(W_NEXT), F_WINDOW(W_FLAGS), F_CTAG, 0));
	nj_switch_write(ACL_TEMPLATE(TEMPLATE_TCP6) + 4, 0);
	return syn_rows(ROW_SYN6_UP, TEMPLATE_TCP6, 6 << 8, 0xff00, r->vlan);
}

/* IPv6 to the MAC address of this unit from a prefix, up to 64 bits of it */
static int from6(u32 row, const struct nj_l34_route *r, const u8 *prefix, u32 length, u32 decision)
{
	struct acl_row a = { .ones = { 0 } };
	unsigned int i;

	nj_switch_write(ACL_TEMPLATE(TEMPLATE_IP6), FIELDS(F_ETHERTYPE, F_MAC(0), F_MAC(1), F_MAC(2)));
	nj_switch_write(ACL_TEMPLATE(TEMPLATE_IP6) + 4,
			FIELDS(F_WINDOW(W_SOURCE6), F_WINDOW(W_SOURCE6 + 1), F_WINDOW(W_SOURCE6 + 2),
			       F_WINDOW(W_SOURCE6 + 3)));
	acl_field(&a, 0, 0x86dd, 0xffff);
	for (i = 0; i < 3; i++)
		acl_field(&a, 1 + i, (u32)r->own[4 - 2 * i] << 8 | r->own[5 - 2 * i], 0xffff);
	for (i = 0; i < 4; i++) {
		u32 bits = length > 16 * i ? length - 16 * i : 0;

		nj_switch_write(WINDOW(W_SOURCE6 + i), IPV6(SOURCE6 + 2 * i));
		acl_field(&a, 4 + i, (u32)prefix[2 * i] << 8 | prefix[2 * i + 1],
			  bits > 15 ? 0xffff : 0xffff & ~(0xffffU >> bits));
	}
	return acl_write(row, PORT_HOST, TEMPLATE_IP6, &a, decision, 0);
}

/* What the router sends goes on to the engine. The rest to the CPU as it came: the row for all frames
 * without a tag gives it after the engine, with the PPPoE header, and the kernel does not know it.
 */
static int filter_router6(const struct nj_l34_route *r)
{
	unsigned int i;
	int rc = from6(ROW_ROUTER6, r, r->prefix6, r->bits6, ACL_COPY);

	for (i = 0; i < NJ_L34_WANS6 && !rc; i++)
		if (r->wan6[i].bits)
			rc = from6(ROW_WAN6 + i, r, r->wan6[i].address, r->wan6[i].bits, ACL_COPY);
	return rc ? rc : from6(ROW_REST6, r, r->prefix6, 0, ACL_TO_CPU);
}

/* The switch keeps multicast from the CPU, and so the question for the IPv6 link-local address of this
 * unit (RFC 4861: to 33:33:ff and the last 3 bytes of the MAC address). It goes to the CPU alone. All
 * other frames of the bridge stay as they are.
 */
static int filter_question(void)
{
	struct acl_row question = { .ones = { 0 } };
	int rc;

	nj_switch_write(ACL_TEMPLATE(TEMPLATE_TAG), FIELDS(F_CTAG, F_MAC(0), F_MAC(1), F_MAC(2)));
	nj_switch_write(ACL_TEMPLATE(TEMPLATE_TAG) + 4, 0);
	acl_field(&question, 0, 0, 0xfff);
	acl_field(&question, 1, (u32)mac_host[4] << 8 | mac_host[5], 0xffff);
	acl_field(&question, 2, 0xff00 | mac_host[3], 0xffff);
	acl_field(&question, 3, 0x3333, 0xffff);
	rc = acl_write(ROW_QUESTION, PORT_HOST, TEMPLATE_TAG, &question, ACL_TO_CPU, 0);
	if (rc)
		return rc;
	nj_switch_update(ACL_PASS, 1U << PORT_HOST, 1U << PORT_HOST);
	nj_switch_update(ACL_ON, 1U << PORT_HOST, 1U << PORT_HOST);
	return 0;
}

/* While this unit is the PPPoE client, each frame of the host port without a tag goes to the CPU
 * alone. Else the switch would keep multicast from it, and with that the first question of a
 * router for IPv6.
 * With the engine on, IPv4 of the router's own address and IPv6 of its prefix and address go on to it, and
 * nothing else: the engine routes any source address, it sends IPv4 broadcasts of the router to
 * the PON, and the classifier cannot tell them.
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
	/* The first time all rows: they have content of the power-on */
	for (i = 0; i < (list_cleaned ? ACL_ROWS : ACL_ALL) && !rc; i++)
		rc = nj_table_write(NJ_SW_TBL_ACL_ONES, i, none, 5);
	if (rc)
		return rc;
	list_cleaned = true;
	if (!r && !client)
		return have_host ? filter_question() : 0;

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
		if (!rc && r->bits6)
			rc = filter_router6(r);
		if (!rc && (r->mtu < 1500 || (r->bits6 && r->mtu6 && r->mtu6 < 1500))) {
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

void nj_l34_host(const u8 *mac)
{
	if (have_host == !!mac && (!mac || !memcmp(mac_host, mac, 6)))
		return;
	have_host = mac;
	if (mac)
		memcpy(mac_host, mac, 6);
	/* The client has all frames without a tag already */
	if (!on && !client && filter(NULL))
		pr_err_ratelimited("nijika-l34: the rule for IPv6 on the host port was not written\n");
}

static int clear(unsigned int t, unsigned int entries)
{
	static const u32 zero[WORDS_MAX];
	unsigned int i;
	int rc = 0;

	/* All of them, also after an error */
	for (i = 0; i < entries; i++) {
		int one = l34_write(t, i, zero);

		rc = rc ? rc : one;
		if (one == -EBUSY || one == -ETIMEDOUT)
			break;
	}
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
	nj_sw_cf_del(ROW_UP6, true);
	nj_sw_cf_del(ROW_DOWN6, false);
	nj_switch_update(CLASSIFY_SETUP, NOT_ROUTED, 0);
	clear(ROUTE, tables[ROUTE].entries);
	clear(ARP, 1);
	clear(NEXTHOP, HOPS);
	clear(ROUTE6, tables[ROUTE6].entries);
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
	nj_switch_update(L34_CONTROL, CONTROL_MASK, fragments ? CONTROL_VAL & ~FRAGMENTS_TO_CPU : CONTROL_VAL);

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
	rc = l34_write(NEXTHOP, HOP_SERVER, w);
	if (rc)
		return rc;
	if (r->bits6) {
		w[0] = 0;
		put(w, 1, 4, IF_LAN);
		put(w, 8, 11, (u32)router);
		rc = l34_write(NEXTHOP, HOP_ROUTER, w);
		if (!rc)
			rc = routes6(r);
		if (rc)
			return rc;
	}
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
	    r->mtu > 1500 || (r->mtu6 && (r->mtu6 < 1280 || r->mtu6 > r->mtu)) || !r->address || r->locals > NJ_L34_LOCALS ||
	    (r->own[0] | r->server[0] | r->router[0]) & 1)
		return -EINVAL;
	/* The access list compares up to 64 bits. Not link-local or multicast. */
	if (r->bits6 && (r->bits6 < 16 || r->bits6 > 64 || r->prefix6[0] >= 0xfe))
		return -EINVAL;
	for (i = 0; i < NJ_L34_WANS6; i++)
		if (r->wan6[i].bits && (!r->bits6 || r->wan6[i].bits < 16 || r->wan6[i].bits > 128 ||
					r->wan6[i].address[0] >= 0xfe))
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

/* The route has no NAT, so it needs no ports, which only the first fragment has */
void nj_l34_fragments(bool by_engine)
{
	fragments = by_engine;
	if (on)
		nj_switch_update(L34_CONTROL, FRAGMENTS_TO_CPU, by_engine ? 0 : FRAGMENTS_TO_CPU);
}

bool nj_l34_has_fragments(void)
{
	return fragments;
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
