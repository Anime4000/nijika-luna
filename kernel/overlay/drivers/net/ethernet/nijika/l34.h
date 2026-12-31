/* SPDX-License-Identifier: GPL-2.0-only */
/* SPDX-FileCopyrightText: 2026 Anime4000, ryukura (https://github.com/ryukora) */
/* The routing engine: one PPPoE session, one router behind the host port. docs/hw/l34.md */
#ifndef NJ_L34_H
#define NJ_L34_H

#include <linux/types.h>

#define NJ_L34_LOCALS	4
#define NJ_L34_WANS6	2

struct nj_l34_route {
	u16 session, mtu, vlan;
	u16 mtu6;		/* 0: as mtu. Less: the MSS of IPv6 needs the CPU */
	u8 flow;		/* upstream flow of the VLAN */
	u8 own[6];		/* MAC address of this unit, on both sides */
	u8 server[6], router[6];
	u32 address;		/* of the session, and now of the router */
	struct { u32 address; u8 prefix; } local[NJ_L34_LOCALS];	/* of the host port */
	u8 locals;
	/* IPv6 prefix of the router, 0 bits: IPv6 stays with the CPU */
	u8 prefix6[16], bits6;
	/* The address of the router when it is not in that prefix, 128 bits: to the router. Less, the
	 * prefix that it is from: down over the CPU, which knows who has an address. Up all of it goes on.
	 */
	struct { u8 address[16], bits; } wan6[NJ_L34_WANS6];
};

/* Both with nj_bridge_lock() held. An error of set leaves the engine off, so the CPU routes. */
int nj_l34_set(const struct nj_l34_route *r);
void nj_l34_off(void);
bool nj_l34_is_on(void);
/* IPv4 fragments: true the engine, false the CPU. With nj_bridge_lock(), at any time */
void nj_l34_fragments(bool by_engine);
bool nj_l34_has_fragments(void);
/* True while this unit is the PPPoE client: untagged frames of the host port go to the CPU only */
void nj_l34_client(bool now);
/* The MAC address of eth0, or NULL while it is down: the question for its IPv6 link-local address goes to
 * the CPU. With nj_bridge_lock().
 */
void nj_l34_host(const u8 *mac);

#endif
