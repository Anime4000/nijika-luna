/* SPDX-License-Identifier: GPL-2.0-only */
/* SPDX-FileCopyrightText: 2026 Anime4000, ryukura (https://github.com/ryukora) */
/* DHCPv6 client for one delegated prefix and one address (RFC 8415), and the /64 of a router
 * advertisement (RFC 4861). docs/half-bridge-ipv6.md */
#ifndef DHCP6C_H
#define DHCP6C_H

#include <netinet/in.h>
#include <stddef.h>
#include <stdint.h>

#define DUID_MAX	130	/* RFC 8415, 11.1: 128 bytes and the type */
#define DNS_MAX		4
#define MSG_MAX		1024

enum { SOLICIT = 1, ADVERTISE = 2, REQUEST = 3, RENEW = 5, REBIND = 6, REPLY = 7, RELEASE = 8 };
enum { ST_SUCCESS, ST_UNSPEC, ST_NO_ADDRS, ST_NO_BINDING, ST_NOT_ON_LINK, ST_USE_MULTICAST,
	ST_NO_PREFIX };

struct duid { uint16_t len; uint8_t b[DUID_MAX]; };

struct prefix {
	struct in6_addr addr;
	uint8_t len;		/* 0: none */
	uint32_t preferred, valid;	/* seconds, 0xffffffff: no end */
};

struct answer {
	uint8_t type, preference;
	uint16_t status;	/* the first one that is not a success */
	struct duid server;
	struct prefix pd;
	struct prefix na;	/* an address: length 128 */
	uint32_t t1, t2;
	struct in6_addr dns[DNS_MAX];
	uint8_t dns_count;
	uint8_t ended;		/* a prefix with the lifetime 0 was in it */
	uint8_t na_ended;
};

/* msg.c. The length of the message. server, pd and na may be NULL. na with the length 0 asks for any
 * address.
 */
size_t msg_build(uint8_t *out, uint8_t type, uint32_t xid, const struct duid *client,
		 const struct duid *server, uint32_t iaid, const struct prefix *pd,
		 const struct prefix *na, uint16_t elapsed);
/* 0, or -1 for a message that is not a correct answer to this client and xid */
int msg_parse(const uint8_t *in, size_t len, uint32_t xid, const struct duid *client,
	      uint32_t iaid, struct answer *a);
/* The /64 for addresses in a router advertisement. -1: it has none. ICMPv6 from its type on */
int ra_parse(const uint8_t *in, size_t len, struct prefix *p);

#endif
