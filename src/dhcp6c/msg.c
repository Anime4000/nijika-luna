// SPDX-License-Identifier: GPL-2.0-only
// SPDX-FileCopyrightText: 2026 Anime4000, ryukura (https://github.com/ryukora)
/*
 * DHCPv6 messages: RFC 8415, name servers RFC 3646. Router advertisements: RFC 4861. All of a received message is untrusted:
 * each length is checked against what is left before it is used.
 */
#include <string.h>

#include "dhcp6c.h"

enum { O_CLIENTID = 1, O_SERVERID = 2, O_IA_NA = 3, O_IAADDR = 5, O_ORO = 6, O_PREFERENCE = 7, O_ELAPSED = 8, O_STATUS = 13,
	O_DNS = 23, O_IA_PD = 25, O_IAPREFIX = 26 };

static uint8_t *put16(uint8_t *p, uint32_t v)
{
	p[0] = (uint8_t)(v >> 8);
	p[1] = (uint8_t)v;
	return p + 2;
}

static uint8_t *put32(uint8_t *p, uint32_t v)
{
	return put16(put16(p, v >> 16), v);
}

static uint32_t get16(const uint8_t *p) { return (uint32_t)p[0] << 8 | p[1]; }
static uint32_t get32(const uint8_t *p) { return get16(p) << 16 | get16(p + 2); }

static uint8_t *put_duid(uint8_t *p, uint16_t code, const struct duid *d)
{
	p = put16(put16(p, code), d->len);
	memcpy(p, d->b, d->len);
	return p + d->len;
}

size_t msg_build(uint8_t *out, uint8_t type, uint32_t xid, const struct duid *client,
		 const struct duid *server, uint32_t iaid, const struct prefix *pd,
		 const struct prefix *na, uint16_t elapsed)
{
	uint8_t *p = put32(out, (uint32_t)type << 24 | (xid & 0xffffff));

	p = put_duid(p, O_CLIENTID, client);
	if (server)
		p = put_duid(p, O_SERVERID, server);
	p = put16(put16(put16(p, O_ELAPSED), 2), elapsed);
	if (type != RELEASE)
		p = put16(put16(put16(p, O_ORO), 2), O_DNS);
	/* T1, T2 and the lifetimes are 0: the server decides */
	p = put16(put16(p, O_IA_PD), pd ? 12 + 29 : 12);
	p = put32(put32(put32(p, iaid), 0), 0);
	if (pd) {
		p = put32(put32(put16(put16(p, O_IAPREFIX), 25), 0), 0);
		*p++ = pd->len;
		memcpy(p, &pd->addr, 16);
		p += 16;
	}
	if (na) {
		p = put16(put16(p, O_IA_NA), na->len ? 12 + 28 : 12);
		p = put32(put32(put32(p, iaid), 0), 0);
		if (na->len) {
			p = put16(put16(p, O_IAADDR), 24);
			memcpy(p, &na->addr, 16);
			p = put32(put32(p + 16, 0), 0);
		}
	}
	return (size_t)(p - out);
}

/* The next option: its code, or -1 at the end or when it does not fit */
static int next(const uint8_t **p, const uint8_t *end, const uint8_t **data, size_t *len)
{
	int code;

	if (end - *p < 4)
		return -1;
	code = (int)get16(*p);
	*len = get16(*p + 2);
	*data = *p + 4;
	if ((size_t)(end - *data) < *len)
		return -1;
	*p = *data + *len;
	return code;
}

static void status(struct answer *a, const uint8_t *d, size_t len)
{
	if (len >= 2 && a->status == ST_SUCCESS)
		a->status = (uint16_t)get16(d);
}

static void mask(struct in6_addr *a, unsigned int len)
{
	unsigned int i;

	for (i = 0; i < 16; i++)
		a->s6_addr[i] &= i * 8 + 8 <= len ? 0xff : i * 8 >= len ? 0 :
				 (uint8_t)(0xff00 >> (len - i * 8));
}

static int global(const struct in6_addr *a)
{
	return !IN6_IS_ADDR_UNSPECIFIED(a) && !IN6_IS_ADDR_LOOPBACK(a) && !IN6_IS_ADDR_MULTICAST(a) &&
	       !IN6_IS_ADDR_LINKLOCAL(a);
}

static void ia_prefix(struct answer *a, const uint8_t *d, size_t len)
{
	const uint8_t *p = d + 25, *end = d + len, *od;
	struct answer inner = { .status = ST_SUCCESS };
	struct prefix x;
	size_t ol;
	int code;

	if (len < 25)
		return;
	x.preferred = get32(d);
	x.valid = get32(d + 4);
	x.len = d[8];
	memcpy(&x.addr, d + 9, 16);
	while ((code = next(&p, end, &od, &ol)) >= 0)
		if (code == O_STATUS)
			status(&inner, od, ol);
	/* A prefix with the valid lifetime 0 is the end of an old one. Longer than /64 is of no use
	 * for a router, and a very short one is no prefix of a customer.
	 */
	if (inner.status == ST_SUCCESS && !x.valid)
		a->ended = 1;
	if (inner.status != ST_SUCCESS || !x.valid || x.preferred > x.valid || x.len < 16 ||
	    x.len > 64 || a->pd.len)
		return;
	mask(&x.addr, x.len);
	if (!global(&x.addr))
		return;
	a->pd = x;
}

static void ia_pd(struct answer *a, const uint8_t *d, size_t len, uint32_t iaid)
{
	const uint8_t *p = d + 12, *end = d + len, *od;
	size_t ol;
	int code;

	if (len < 12 || get32(d) != iaid || a->pd.len)
		return;
	a->t1 = get32(d + 4);
	a->t2 = get32(d + 8);
	if (a->t1 > a->t2 && a->t2)	/* RFC 8415, 21.21: such an option does not count */
		return;
	while ((code = next(&p, end, &od, &ol)) >= 0) {
		if (code == O_STATUS)
			status(a, od, ol);
		else if (code == O_IAPREFIX)
			ia_prefix(a, od, ol);
	}
}

/* An address is an extra: what is wrong with it does not touch the prefix */
static void ia_na(struct answer *a, const uint8_t *d, size_t len, uint32_t iaid)
{
	const uint8_t *p = d + 12, *end = d + len, *od;
	struct prefix x = { .len = 128 };
	size_t ol;
	int code;

	if (len < 12 || get32(d) != iaid)
		return;
	while ((code = next(&p, end, &od, &ol)) >= 0) {
		if (code != O_IAADDR || ol < 24 || a->na.len)
			continue;
		memcpy(&x.addr, od, 16);
		x.preferred = get32(od + 16);
		x.valid = get32(od + 20);
		if (!x.valid)
			a->na_ended = 1;
		else if (x.preferred <= x.valid && global(&x.addr))
			a->na = x;
	}
}

int ra_parse(const uint8_t *in, size_t len, struct prefix *p)
{
	const uint8_t *o, *end = in + len;
	size_t n;

	if (len < 16 || in[0] != 134 || in[1])
		return -1;
	for (o = in + 16; end - o >= 2; o += n) {
		n = (size_t)o[1] * 8;
		if (!n || (size_t)(end - o) < n)
			return -1;
		/* A /64 with the flag for addresses */
		if (o[0] != 3 || n != 32 || o[2] != 64 || !(o[3] & 0x40))
			continue;
		p->len = 64;
		p->valid = get32(o + 4);
		p->preferred = get32(o + 8);
		memcpy(&p->addr, o + 16, 16);
		mask(&p->addr, 64);
		if (p->preferred <= p->valid && global(&p->addr))
			return 0;
	}
	return -1;
}

/* Name servers go on to the router, which cannot reach a link-local address of this link */
static void name_servers(struct answer *a, const uint8_t *d, size_t l)
{
	struct in6_addr s;
	int i;

	for (; l >= 16 && a->dns_count < DNS_MAX; l -= 16, d += 16) {
		memcpy(&s, d, 16);
		if (IN6_IS_ADDR_UNSPECIFIED(&s) || IN6_IS_ADDR_LOOPBACK(&s) ||
		    IN6_IS_ADDR_LINKLOCAL(&s) || IN6_IS_ADDR_MULTICAST(&s))
			continue;
		for (i = 0; i < a->dns_count && memcmp(&a->dns[i], &s, 16); i++)
			;
		if (i == a->dns_count)
			a->dns[a->dns_count++] = s;
	}
}

int msg_parse(const uint8_t *in, size_t len, uint32_t xid, const struct duid *client,
	      uint32_t iaid, struct answer *a)
{
	const uint8_t *p = in + 4, *end = in + len, *d;
	int code, ours = 0;
	size_t l;

	memset(a, 0, sizeof(*a));
	if (len < 4 || (in[0] != ADVERTISE && in[0] != REPLY) ||
	    (get32(in) & 0xffffff) != (xid & 0xffffff))
		return -1;
	a->type = in[0];
	while ((code = next(&p, end, &d, &l)) >= 0) {
		switch (code) {
		case O_CLIENTID:
			ours = l == client->len && !memcmp(d, client->b, l);
			if (!ours)
				return -1;
			break;
		case O_SERVERID:
			if (!l || l > DUID_MAX || a->server.len)
				return -1;
			a->server.len = (uint16_t)l;
			memcpy(a->server.b, d, l);
			break;
		case O_PREFERENCE:
			if (l == 1)
				a->preference = d[0];
			break;
		case O_STATUS:
			status(a, d, l);
			break;
		case O_IA_PD:
			ia_pd(a, d, l, iaid);
			break;
		case O_IA_NA:
			ia_na(a, d, l, iaid);
			break;
		case O_DNS:
			name_servers(a, d, l);
			break;
		}
	}
	return p == end && ours && a->server.len ? 0 : -1;
}
