// SPDX-License-Identifier: GPL-2.0-only
// SPDX-FileCopyrightText: 2026 Anime4000, ryukura (https://github.com/ryukora)
/* The instances of the managed entities, with their values and tables. */
#include <stdlib.h>
#include <string.h>
#include "omcid.h"

struct me *mib;

/* How the rows of a table are told apart */
enum { KEY_ONLY, ALL_ONES_DELETES, ZERO_DELETES, CONTROLLED };
static const struct rule {
	u16 class;
	u8 attr, how, from, len;	/* the key, and what follows it decides on a delete */
	u16 rows;
} rules[] = {
	{ 49, 1, CONTROLLED, 0, 1, 64 },
	{ 171, 6, ALL_ONES_DELETES, 0, 8, 128 },
	{ 281, 9, ZERO_DELETES, 0, 4, 64 },
	{ 281, 10, ZERO_DELETES, 0, 4, 64 },
	{ 309, 7, CONTROLLED, 0, 2, 192 },
	{ 309, 8, CONTROLLED, 0, 2, 192 },
	{ 310, 6, CONTROLLED, 0, 2, 64 },
	{ 310, 7, CONTROLLED, 0, 2, 64 },
};

struct me *mib_find(u16 class, u16 id)
{
	struct me *m;

	for (m = mib; m; m = m->next)
		if (m->class->id == class && m->id == id)
			return m;
	return NULL;
}

static struct me *add(u16 class, u16 id)
{
	const struct class *c = class_find(class);
	struct me **at, *m;

	if (!c)
		return NULL;
	for (at = &mib; *at; at = &(*at)->next)
		if ((*at)->class->id > class || ((*at)->class->id == class && (*at)->id >= id))
			break;
	if (*at && (*at)->class == c && (*at)->id == id)
		return *at;
	m = calloc(1, sizeof(*m) + c->bytes);
	if (!m)
		return NULL;
	m->class = c;
	m->id = id;
	m->next = *at;
	*at = m;
	return m;
}

struct me *mib_add(u16 class, u16 id)
{
	struct me *m = add(class, id), *part;
	/* G.988, 9.3.12: without other rules a frame passes as it is. The rows are for frames
	 * with no tag, one tag and two tags. */
	static const u8 pass[3][16] = {
		{ 0xf8, 0, 0, 0, 0xf8, 0, 0, 0, 0, 0x0f, 0, 0, 0, 0x0f, 0, 0 },
		{ 0xf8, 0, 0, 0, 0xe8, 0, 0, 0, 0, 0x0f, 0, 0, 0, 0x0f, 0, 0 },
		{ 0xe8, 0, 0, 0, 0xe8, 0, 0, 0, 0, 0x0f, 0, 0, 0, 0x0f, 0, 0 },
	};

	if (!m)
		return NULL;
	switch (class) {
	case 45:
		part = add(46, id);
		if (part)
			mib_num(part, 2, 0x8000);
		break;
	case 47:
		add(48, id);
		add(49, id);
		add(50, id);
		add(79, id);
		break;
	case 171:
		mib_num(m, 2, 128);
		mib_num(m, 3, 0x8100);
		mib_num(m, 4, 0x8100);
		if (!mib_row_set(m, 6, pass[0]) || !mib_row_set(m, 6, pass[1]) ||
		    !mib_row_set(m, 6, pass[2])) {
			mib_delete(m);
			return NULL;
		}
		break;
	}
	return m;
}

static void drop(struct me *me)
{
	struct me **at;
	struct row *r;

	for (at = &mib; *at && *at != me; at = &(*at)->next)
		;
	if (!*at)
		return;
	*at = me->next;
	while ((r = me->rows)) {
		me->rows = r->next;
		free(r);
	}
	free(me);
}

void mib_delete(struct me *me)
{
	static const u16 parts[][2] = { { 45, 46 }, { 47, 48 }, { 47, 49 }, { 47, 50 }, { 47, 79 } };
	u16 class = me->class->id, id = me->id;
	struct me *part;
	size_t i;

	drop(me);
	for (i = 0; i < sizeof(parts) / sizeof(parts[0]); i++)
		if (parts[i][0] == class && (part = mib_find(parts[i][1], id)))
			drop(part);
}

void mib_clear(void)
{
	while (mib)
		drop(mib);
}

u8 *mib_val(struct me *me, int attr)
{
	return me->val + me->class->at[attr];
}

void mib_set(struct me *me, int attr, const void *data)
{
	memcpy(mib_val(me, attr), data, me->class->size[attr]);
}

void mib_num(struct me *me, int attr, u32 value)
{
	u8 *p = mib_val(me, attr);
	int n = me->class->size[attr];

	while (n--) {
		p[n] = (u8)value;
		value >>= 8;
	}
}

void mib_text(struct me *me, int attr, const char *text)
{
	size_t n = strlen(text), room = me->class->size[attr];

	memset(mib_val(me, attr), 0, room);
	memcpy(mib_val(me, attr), text, n < room ? n : room);
}

static bool all(const u8 *p, size_t n, u8 value)
{
	while (n--)
		if (*p++ != value)
			return false;
	return true;
}

static void rows_remove(struct me *me, int attr, const u8 *key, const u8 *mask, size_t n)
{
	struct row **at = &me->rows, *r;
	size_t i;

	while ((r = *at)) {
		for (i = 0; r->attr == attr && i < n; i++)
			if ((r->data[i] ^ key[i]) & mask[i])
				break;
		if (r->attr != attr || i < n) {
			at = &r->next;
			continue;
		}
		*at = r->next;
		free(r);
	}
}

bool mib_row_set(struct me *me, int attr, const u8 *data)
{
	static const u8 full[8] = { 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff };
	static const u8 number[2] = { 0x3f, 0xff };	/* 2 control bits, then part and row */
	size_t size = me->class->size[attr], i;
	const struct rule *rule = NULL;
	struct row *r, **at;
	const u8 *mask = full;
	bool remove = false;
	u16 rows = 0;

	for (i = 0; i < sizeof(rules) / sizeof(rules[0]); i++)
		if (rules[i].class == me->class->id && rules[i].attr == attr)
			rule = &rules[i];
	/* A private table: what it does is not known. The OLT goes on, and nothing is stored */
	if (!rule)
		return me->class->vendor != NULL;

	switch (rule->how) {
	case ALL_ONES_DELETES:
		remove = all(data + rule->len, size - rule->len, 0xff);
		break;
	case ZERO_DELETES:	/* no group address */
		remove = all(data + rule->len, size - rule->len, 0);
		break;
	case CONTROLLED:
		if (rule->len == 1) {	/* class 49: index, then bit 0 is add */
			remove = !(data[1] & 1);
			break;
		}
		mask = number;
		switch (data[0] >> 6) {
		case 1: break;
		case 2: remove = true; break;
		case 3: rows_remove(me, attr, data, full, 0); return true;
		default: return false;
		}
		break;
	}
	rows_remove(me, attr, data, mask, rule->len);
	if (remove)
		return true;

	/* The rows stay in the order of their key: the order of the reading and of the filters */
	for (r = me->rows; r; r = r->next)
		rows += r->attr == attr;
	if (rows >= rule->rows)
		return false;
	for (at = &me->rows; *at; at = &(*at)->next)
		if ((*at)->attr > attr || ((*at)->attr == attr && memcmp((*at)->data, data, size) > 0))
			break;
	r = malloc(sizeof(*r) + size);
	if (!r)
		return false;
	r->attr = (u8)attr;
	memcpy(r->data, data, size);
	r->next = *at;
	*at = r;
	return true;
}

size_t mib_table(const struct me *me, int attr, u8 *to, size_t room)
{
	size_t n = 0, size = me->class->size[attr];
	const struct class *c;
	const struct row *r;
	int i;

	if (me->class->id == 287) {	/* the classes, or the types of message */
		static const u8 types[] = { 4, 6, 8, 9, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20,
			21, 22, 23, 24, 25, 26, 27, 28, 29 };
		if (attr == 1) {
			for (c = class_next(NULL); c; c = class_next(c), n += 2)
				if (n + 2 <= room)
					put16(to + n, c->id);
		} else {
			for (i = 0; i < (int)sizeof(types); i++, n++)
				if (n < room)
					to[n] = types[i];
		}
		return n;
	}
	for (r = me->rows; r; r = r->next) {
		if (r->attr != attr)
			continue;
		if (n + size <= room)
			memcpy(to + n, r->data, size);
		n += size;
	}
	return n;
}
