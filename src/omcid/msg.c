// SPDX-License-Identifier: GPL-2.0-only
// SPDX-FileCopyrightText: 2026 Anime4000, ryukura (https://github.com/ryukora)
/* The messages: G.988, 11.2 and annex A. The baseline format has 32 bytes of content. The extended
 * one, device identifier 0x0b, has its length in the header and up to EXT_BODY bytes here. An OLT
 * uses it only when the ONU2-G of the ONT says so. */
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "omcid.h"

enum {	/* types */
	CREATE = 4, DELETE = 6, SET = 8, GET = 9, ALARMS = 11, ALARMS_NEXT = 12, UPLOAD = 13,
	UPLOAD_NEXT = 14, RESET = 15, TEST = 18, SW_START = 19, SW_SECTION = 20, SW_END = 21,
	SW_ACTIVATE = 22, SW_COMMIT = 23, TIME = 24, REBOOT = 25, GET_NEXT = 26, TEST_RESULT = 27,
	GET_CURRENT = 28, SET_TABLE = 29,
	WANT_ANSWER = 0x40, IS_ANSWER = 0x20,
};
enum {	/* results */
	OK = 0, FAILED = 1, NOT_SUPPORTED = 2, BAD_PARAMETER = 3, UNKNOWN_CLASS = 4,
	UNKNOWN_ENTITY = 5, BUSY = 6, EXISTS = 7, ATTRIBUTES_FAILED = 9,
};
enum { BODY = 8, BODY_LEN = 32, VALUES = 25, UPLOAD_VALUES = 26, CHUNK = 29 };
enum { BASELINE = 0x0a, EXTENDED = 0x0b, EXT_BODY = 10, EXT_LEN = 1400 };

/* The content of one message and of its answer. room: for the answer, len: used of it, extended only */
struct call { bool ext; const u8 *in; size_t in_len; u8 *out; size_t room, len; };

u32 omci_dropped, mib_changes;

/* What an upload told the OLT it will give, as it was then */
static struct record { u8 *body; u16 len; } *records;
static unsigned int record_count, record_room;

/* The table that a Get asked for last */
static struct { u16 class, id, mask; size_t len; u8 data[8192]; } table;

/* The last answers. An OLT that did not get one sends the same message again, and that must
 * not count as a second change. */
static struct { u8 req[OMCI_MAX], rsp[OMCI_MAX]; size_t req_len, rsp_len; } last[4];
static unsigned int last_at;

/* An image of the OLT: checked, and kept in RAM by image.c. It never gets near the flash. The sections of
 * a window count when the last one of them, which wants an answer, comes: the OLT sends the whole window
 * again when one is missing or the answer is lost.
 */
static struct {
	bool on, gap;
	u16 id;
	u32 size, got, crc;
	u8 window, next, data[32 * EXT_LEN], end[OMCI_MAX];
	size_t held, end_len;
} image;

u32 crc32_be(u32 crc, const u8 *p, size_t n)
{
	int i;

	while (n--) {
		crc ^= (u32)*p++ << 24;
		for (i = 0; i < 8; i++)
			crc = crc << 1 ^ (crc >> 31 ? 0x04c11db7 : 0);
	}
	return crc;
}

void omci_finish(u8 *msg)
{
	put32(msg + 40, 0x28);
	put32(msg + 44, ~crc32_be(0xffffffff, msg, 44));
}

size_t omci_finish_ext(u8 *msg, size_t content)
{
	put16(msg + 8, (u16)content);
	put32(msg + EXT_BODY + content, ~crc32_be(0xffffffff, msg, EXT_BODY + content));
	return EXT_BODY + content + 4;
}

static struct me *data_sync(void)
{
	return mib_find(2, 0);
}

static void changed(void)
{
	struct me *d = data_sync();

	mib_changes++;
	if (d) {	/* after 255 comes 1: 0 is only after a reset */
		u8 *v = mib_val(d, 1);
		*v = *v == 255 ? 1 : (u8)(*v + 1);
	}
}

/* ---- upload ---- */

static void records_drop(void)
{
	while (record_count)
		free(records[--record_count].body);
}

/* An entity, or a part of it. Extended: more than one in a message, each with the size of its values */
static bool record_add(const struct me *m, u16 mask, const u8 *values, size_t n, bool ext)
{
	struct record *r = record_count ? &records[record_count - 1] : NULL;
	size_t head = ext ? 8 : 6;
	u8 *p;

	if (!ext || !r || r->len + head + n > EXT_LEN) {
		if (record_count == record_room) {
			unsigned int room = record_room + 256;

			r = realloc(records, room * sizeof(*records));
			if (!r)
				return false;
			records = r;
			record_room = room;
		}
		r = &records[record_count];
		r->len = 0;
		r->body = calloc(1, ext ? EXT_LEN : BODY_LEN);
		if (!r->body)
			return false;
		record_count++;
	}
	p = r->body + r->len;
	if (ext) {
		put16(p, (u16)n);
		p += 2;
	}
	put16(p, m->class->id);
	put16(p + 2, m->id);
	put16(p + 4, mask);
	memcpy(p + 6, values, n);
	r->len = (u16)(r->len + head + n);
	return true;
}

static void upload(bool ext)
{
	size_t most = ext ? ATTRS * 25 : UPLOAD_VALUES;
	struct me *m;
	int a;

	records_drop();
	for (m = mib; m; m = m->next) {
		const struct class *c = m->class;
		u8 values[ATTRS * 25];
		bool any = false;
		size_t n = 0;
		u16 mask = 0;

		if (c->id == 287 || onu_hidden(c))	/* 287: G.988, 9.12.8 */
			continue;
		onu_refresh(m);
		for (a = 1; a <= c->attrs; a++) {
			if (c->flags[a] & A_TABLE)
				continue;
			if (n + c->size[a] > most) {
				if (!record_add(m, mask, values, n, ext))
					return;
				any = true;
				n = 0;
				mask = 0;
			}
			memcpy(values + n, mib_val(m, a), c->size[a]);
			tcont_report(m, a, values + n);
			n += c->size[a];
			mask |= ATTR_BIT(a);
		}
		if ((mask || !any) && !record_add(m, mask, values, n, ext))
			return;
	}
}

/* ---- the messages. Each fills the body of the answer ---- */

static void do_get(struct me *m, struct call *k)
{
	const struct class *c = m->class;
	u8 *out = k->out, *values = out + (k->ext ? 7 : 3);
	u16 want = get16(k->in), got = 0, unknown = 0, failed = 0;
	size_t n = 0, most = k->ext ? k->room - 7 : VALUES;
	int a;

	for (a = 1; a <= c->attrs; a++)	/* a table takes the whole answer: its size */
		if ((want & ATTR_BIT(a)) && (c->flags[a] & A_TABLE)) {
			size_t len = mib_table(m, a, table.data, sizeof(table.data));

			table.class = c->id;
			table.id = m->id;
			table.mask = ATTR_BIT(a);
			table.len = len < sizeof(table.data) ? len : sizeof(table.data);
			put16(out + 1, ATTR_BIT(a));
			put32(values, (u32)table.len);
			k->len = 7 + 4;
			return;
		}
	onu_refresh(m);
	for (a = 1; a <= ATTRS; a++) {
		if (!(want & ATTR_BIT(a)))
			continue;
		if (a > c->attrs) {
			unknown |= ATTR_BIT(a);
		} else if (failed || n + c->size[a] > most) {
			failed |= ATTR_BIT(a);	/* no room: the OLT asks again for these */
		} else {
			memcpy(values + n, mib_val(m, a), c->size[a]);
			tcont_report(m, a, values + n);
			n += c->size[a];
			got |= ATTR_BIT(a);
		}
	}
	put16(out + 1, got);
	k->len = 7 + n;
	if (unknown || failed) {
		out[0] = ATTRIBUTES_FAILED;
		put16(out + (k->ext ? 3 : 28), unknown);
		put16(out + (k->ext ? 5 : 30), failed);
	}
}

static void do_get_next(const u8 *msg, struct call *k)
{
	const u8 *in = k->in;
	u8 *out = k->out;
	size_t chunk = k->ext ? k->room - 3 : CHUNK, at = (size_t)get16(in + 2) * chunk, n;

	k->len = 3;
	if (!table.mask || get16(msg + 4) != table.class || get16(msg + 6) != table.id ||
	    get16(in) != table.mask || at >= table.len) {
		out[0] = BAD_PARAMETER;
		return;
	}
	n = table.len - at < chunk ? table.len - at : chunk;
	put16(out + 1, table.mask);
	memcpy(out + 3, table.data + at, n);
	k->len = 3 + n;
}

static void do_set(struct me *m, struct call *k)
{
	const struct class *c = m->class;
	u8 *out = k->out;
	u16 want = get16(k->in), unknown = 0, failed = 0, done = 0;
	const u8 *p = k->in + 2, *end = k->in + k->in_len;
	int a;

	for (a = 1; a <= ATTRS; a++) {
		if (!(want & ATTR_BIT(a)))
			continue;
		if (a > c->attrs) {
			/* Its size is not known, so nothing after it can be read */
			for (; a <= ATTRS; a++)
				unknown |= want & ATTR_BIT(a);
			break;
		}
		if (p + c->size[a] > end) {
			failed |= ATTR_BIT(a);
			p = end;
			continue;
		}
		if (!(c->flags[a] & A_WRITE))
			failed |= ATTR_BIT(a);
		else if (!(c->flags[a] & A_TABLE))
			mib_set(m, a, p), done |= ATTR_BIT(a);
		else if (mib_row_set(m, a, p))
			done |= ATTR_BIT(a);
		else
			failed |= ATTR_BIT(a);
		p += c->size[a];
	}
	if (done) {
		m->olt |= done;
		changed();
		onu_olt_set(m);
	}
	if (unknown || failed) {
		out[0] = ATTRIBUTES_FAILED;
		put16(out + 1, unknown);
		put16(out + 3, failed);
		k->len = 5;
	}
}

/* Extended only: the rows of one table */
static void do_set_table(struct me *m, struct call *k)
{
	const struct class *c = m->class;
	const u8 *p = k->in + 2, *end = k->in + k->in_len;
	u16 want = get16(k->in);
	int a, done = 0;

	for (a = 1; a <= c->attrs && want != ATTR_BIT(a); a++)
		;
	if (a > c->attrs || !(c->flags[a] & A_TABLE) || !(c->flags[a] & A_WRITE)) {
		k->out[0] = BAD_PARAMETER;
		return;
	}
	for (; p + c->size[a] <= end; p += c->size[a])
		if (mib_row_set(m, a, p))
			done++;
		else
			k->out[0] = BAD_PARAMETER;
	if (done)
		changed();
}

static void do_create(const struct class *c, u16 id, struct call *k)
{
	const u8 *p = k->in, *end = k->in + k->in_len;
	u8 *out = k->out;
	struct me *m;
	int a;

	if (c->by != BY_OLT) {
		out[0] = NOT_SUPPORTED;
		return;
	}
	if (mib_find(c->id, id)) {
		out[0] = EXISTS;
		return;
	}
	m = mib_add(c->id, id);
	if (!m) {
		out[0] = FAILED;
		return;
	}
	for (a = 1; a <= c->attrs; a++) {
		if (!(c->flags[a] & A_CREATE) || p + c->size[a] > end)
			continue;
		mib_set(m, a, p);
		p += c->size[a];
	}
	changed();
}

/* The values of the module. The result comes as a message of its own: G.988, A.3.40 */
static size_t do_test(const u8 *msg, u8 *out, u8 *r)
{
	bool ext = msg[3] == EXTENDED;
	u8 *b = r + (ext ? EXT_BODY : BODY);
	struct optics o;

	if (get16(msg + 4) != 263) {
		out[0] = NOT_SUPPORTED;
		return 0;
	}
	if (!onu_optics(&o)) {
		out[0] = FAILED;
		return 0;
	}
	memcpy(r, msg, BODY);
	r[2] = TEST_RESULT;
	b[0] = 1;  put16(b + 1, (u16)(o.supply_uv / 20000));	/* 20 mV */
	b[3] = 3;  put16(b + 4, (u16)(db500((u32)o.rx_nw) - 15000));	/* 0.002 dB over 1 uW */
	b[6] = 5;  put16(b + 7, (u16)(db500((u32)o.tx_nw) - 15000));
	b[9] = 9;  put16(b + 10, (u16)(o.bias_ua / 2));	/* 2 uA */
	b[12] = 12; put16(b + 13, (u16)(o.temp_mc * 32 / 125));	/* 1/256 degree */
	if (ext)
		return omci_finish_ext(r, 17);	/* and no general purpose buffer */
	omci_finish(r);
	return OMCI_LEN;
}

static u8 do_section(const u8 *msg, size_t len, const u8 *in, size_t n)
{
	bool end = msg[2] & WANT_ANSWER;
	u8 number = in[0];

	/* The last answer was lost: this window is in already */
	if (end && len == image.end_len && !memcmp(msg, image.end, len)) {
		image.held = 0;
		image.gap = false;
		image.next = (u8)(number + 1);
		return OK;
	}
	if (!number) {
		image.held = 0;
		image.next = 0;
		image.gap = false;
	}
	if (number > image.next || (number == image.next && image.held + n > sizeof(image.data))) {
		image.gap = true;
	} else if (number == image.next && !image.gap) {
		memcpy(image.data + image.held, in + 1, n);
		image.held += n;
		image.next++;
	}
	if (!end)
		return OK;
	n = image.held < image.size - image.got ? image.held : image.size - image.got;	/* the last one is filled up */
	image.held = 0;
	if (image.gap) {
		image.next = 0;
		image.gap = false;
		return FAILED;
	}
	image.crc = crc32_be(image.crc, image.data, n);
	image.got += (u32)n;
	image_data(image.data, n);
	memcpy(image.end, msg, len);
	image.end_len = len;
	return OK;
}

static void do_image(const u8 *msg, size_t len, int type, u16 id, struct call *k)
{
	struct me *m = mib_find(7, id), *other;
	const u8 *in = k->in;
	u8 *out = k->out;
	u32 n, part = k->ext ? k->in_len ? (u32)k->in_len - 1 : 0 : 31;

	/* Extended: start and end name the image again, with a result of its own */
	if (k->ext && type == SW_START) {
		out[2] = 1;
		put16(out + 3, id);
		k->len = 6;
	} else if (k->ext && type == SW_END) {
		out[1] = 1;
		put16(out + 2, id);
		k->len = 5;
	} else if (type == SW_SECTION) {
		k->len = 2;
	}

	if (!m) {
		out[0] = UNKNOWN_ENTITY;
		return;
	}
	switch (type) {
	case SW_START:	/* window - 1, size */
		if (mib_val(m, 3)[0]) {	/* never the image that runs */
			out[0] = BAD_PARAMETER;
			return;
		}
		if (image.on)
			image_stop();
		image.on = true;
		image.gap = false;
		image.next = 0;
		image.held = image.end_len = 0;
		image.id = id;
		image.size = get32(in + 1);
		image.got = 0;
		image.crc = 0xffffffff;
		image.window = in[0] > 31 ? 31 : in[0];
		out[1] = image.window;
		mib_num(m, 4, 0);
		image_begin(image.size);
		break;
	case SW_SECTION:	/* number, data */
		if (!image.on || image.id != id) {
			out[0] = FAILED;
			break;
		}
		out[0] = do_section(msg, len, in, part);
		out[1] = in[0];
		break;
	case SW_END:	/* CRC, size */
		if (!image.on || image.id != id) {
			out[0] = FAILED;
			break;
		}
		if (image.got != image.size || get32(in + 4) != image.size ||
		    get32(in) != ~image.crc) {
			out[0] = FAILED;
			note("image of the OLT: wrong size or CRC, %u of %u bytes", image.got,
			     image.size);
		} else {
			mib_num(m, 4, 1);
			note("image of the OLT: complete, not written to the flash");
		}
		image_finish(!out[0], ~image.crc);
		image.on = false;
		break;
	case SW_ACTIVATE:
	case SW_COMMIT:	/* only in the MIB */
		if (!mib_val(m, 4)[0]) {
			out[0] = BAD_PARAMETER;
			break;
		}
		other = mib_find(7, id ^ 1);
		n = type == SW_COMMIT ? 2 : 3;
		mib_num(m, (int)n, 1);
		if (other)
			mib_num(other, (int)n, 0);
		note("image %u: %s, only in the MIB", id, n == 2 ? "commit" : "activate");
		break;
	}
}

/* ---- */

static const char *type_name(int type)
{
	static const char *const names[] = {
		[CREATE] = "create", [DELETE] = "delete", [SET] = "set", [GET] = "get",
		[ALARMS] = "alarms", [ALARMS_NEXT] = "alarms-next", [UPLOAD] = "upload",
		[UPLOAD_NEXT] = "upload-next", [RESET] = "reset", [TEST] = "test",
		[SW_START] = "image-start", [SW_SECTION] = "image-section", [SW_END] = "image-end",
		[SW_ACTIVATE] = "image-activate", [SW_COMMIT] = "image-commit", [TIME] = "time",
		[REBOOT] = "reboot", [GET_NEXT] = "get-next", [GET_CURRENT] = "get-current", [SET_TABLE] = "set-table",
	};

	return type < (int)(sizeof(names) / sizeof(names[0])) && names[type] ? names[type] : "type";
}

/* What the OLT asked since the start of this program */
enum { KNOWN, FAKED, REFUSED };
static struct { u32 requests, repeated, extended, failed, resets, by_type[32]; long last; } stats;
static struct seen { u16 class; u8 how, result; u32 n, failed; } seen[96];

static void count(u16 class, bool entity, bool known, bool fake, int type, u8 result, bool ext)
{
	struct timespec t;
	struct seen *s;

	clock_gettime(CLOCK_MONOTONIC, &t);
	stats.last = (long)t.tv_sec;
	stats.requests++;
	stats.by_type[type]++;
	stats.extended += ext;
	stats.resets += type == RESET;
	/* These answers begin with a number and not with a result */
	if (type == UPLOAD || type == UPLOAD_NEXT || type == ALARMS || type == ALARMS_NEXT)
		result = OK;
	stats.failed += result != OK;
	if (!entity)
		return;
	for (s = seen; s < seen + sizeof(seen) / sizeof(seen[0]) && s->n; s++)
		if (s->class == class)
			break;
	if (s == seen + sizeof(seen) / sizeof(seen[0]))
		return;
	s->class = class;
	s->how = known ? KNOWN : fake ? FAKED : REFUSED;
	s->n++;
	if (result != OK) {
		s->failed++;
		s->result = result;
	}
}

void omci_stats(FILE *f)
{
	static const char *const how[] = { "known", "fake", "refused" };
	const struct class *p;
	const struct seen *s;
	int i;

	fprintf(f, "requests %u\nrepeated %u\ndropped %u\nextended %u\nfailed %u\nresets %u\nlast %ld\n", stats.requests,
		stats.repeated, omci_dropped, stats.extended, stats.failed, stats.resets, stats.last);
	for (i = 0; i < 32; i++)
		if (stats.by_type[i])
			fprintf(f, strcmp(type_name(i), "type") ? "type %u %s\n" : "type %u %s-%d\n", stats.by_type[i], type_name(i), i);
	for (s = seen; s < seen + sizeof(seen) / sizeof(seen[0]) && s->n; s++) {
		const struct class *c = s->how == KNOWN ? class_find(s->class) : NULL;

		fprintf(f, "me %u %s %u %u %u %s\n", s->class, how[s->how], s->n, s->failed, s->result, c ? c->name : "-");
	}
	/* The private classes that an upload has now */
	fprintf(f, "private %s %s", ont->vendor, private_classes ? "on" : "off");
	for (p = NULL; (p = class_next(p));)
		if (p->vendor && *p->ids && !onu_hidden(p))
			fprintf(f, " %u", p->id);
	fputc('\n', f);
}

void omci_input(const u8 *msg, size_t len, send_fn *send)
{
	static u8 rsp[OMCI_MAX];
	u8 result[OMCI_LEN] = { 0 }, *out;
	const u8 *in;
	const struct class *c;
	bool entity = false, reboot = false, absent = false, fake = false;
	struct me *m = NULL;
	struct call k = { 0 };
	size_t rsp_len, tested = 0;
	unsigned int i;
	u16 id;
	int type;

	k.ext = len > 3 && msg[3] == EXTENDED && (ont->omcc == 150 || ont->omcc >= 176);
	if (k.ext && len >= EXT_BODY + 4) {
		k.in_len = get16(msg + 8);
		if (EXT_BODY + k.in_len + 4 > len || k.in_len > OMCI_MAX - EXT_BODY - 4)
			k.ext = false;
		else
			len = EXT_BODY + k.in_len + 4;
	}
	if (len < (k.ext ? EXT_BODY + 4 : OMCI_LEN) || (!k.ext && msg[3] != BASELINE) || (msg[2] & IS_ANSWER)) {
		omci_dropped++;
		return;
	}
	if (!k.ext) {
		len = OMCI_LEN;
		k.in_len = BODY_LEN;
	}
	if (get32(msg + len - 4) != ~crc32_be(0xffffffff, msg, len - 4)) {
		omci_dropped++;
		return;
	}
	memset(rsp, 0, sizeof(rsp));
	k.in = in = msg + (k.ext ? EXT_BODY : BODY);
	k.out = out = rsp + (k.ext ? EXT_BODY : BODY);
	k.room = k.ext ? EXT_LEN : BODY_LEN;
	k.len = 1;
	type = msg[2] & 31;
	id = get16(msg + 6);

	/* The shortest content of a type in the extended format. The baseline has always 32 bytes */
	if (k.ext && k.in_len < (type == SET || type == GET || type == GET_CURRENT || type == UPLOAD_NEXT ||
				 type == SET_TABLE ? 2U : type == GET_NEXT ? 4U : type == SW_START ? 5U :
				 type == SW_SECTION ? 1U : type == SW_END ? 8U : 0U)) {
		omci_dropped++;
		return;
	}

	if (type == CREATE || type == DELETE || type == SET || type == SET_TABLE)
		for (i = 0; i < 4; i++)
			if (last[i].req_len == len && !memcmp(last[i].req, msg, len)) {
				stats.repeated++;
				if (msg[2] & WANT_ANSWER)
					send(last[i].rsp, last[i].rsp_len);
				return;
			}

	c = class_find(get16(msg + 4));
	switch (type) {
	case CREATE: case DELETE: case SET: case GET: case GET_CURRENT: case TEST: case SET_TABLE:
		entity = true;
	}
	if (entity) {
		if (c)
			m = mib_find(c->id, id);
		if (!c)
			out[0] = (fake = fake_ok && type != TEST) ? OK : UNKNOWN_CLASS;
		else if (!m && type == SET && c->by == BY_ONU)
			absent = true;
		else if (!m && type != CREATE)
			out[0] = UNKNOWN_ENTITY;
	}

	/* The OLT counts what it was told is done. Without the same count here it finds another MIB data sync
	 * at its next check and starts all over. */
	if (fake && type != GET && type != GET_CURRENT)
		changed();

	switch (type) {
	case RESET:
		mib_clear();
		onu_build();
		records_drop();
		table.mask = 0;
		if (image.on)
			image_stop();
		image.on = false;
		memset(last, 0, sizeof(last));
		mib_changes++;
		break;
	case UPLOAD:
		upload(k.ext);
		put16(out, (u16)record_count);
		k.len = 2;
		break;
	case UPLOAD_NEXT:
		k.len = 0;	/* extended: no content after the last one */
		if (get16(in) < record_count) {
			struct record *r = &records[get16(in)];

			k.len = r->len;
			memcpy(out, r->body, r->len);
		} else if (!k.ext) {
			out[0] = BAD_PARAMETER;
		}
		break;
	case ALARMS:	/* none: this ONU finds no alarm yet */
		k.len = 2;
		break;
	case ALARMS_NEXT:
		k.len = 0;
		if (!k.ext)
			out[0] = BAD_PARAMETER;
		break;
	case CREATE:
		k.len = 3;
		if (c)
			do_create(c, id, &k);
		break;
	case DELETE:
		/* A ZTE OLT deletes private entities that it found in the upload, and takes a refusal as a failed
		 * configuration (openwrt-rtl960xc, commit bcca3365). They are back after a reset.
		 */
		if (m && c->by != BY_OLT && !c->vendor) {
			out[0] = NOT_SUPPORTED;
		} else if (m) {
			mib_delete(m);
			changed();
		}
		break;
	case SET:
		/* An OLT sets entities that its own ONT model has, a card in another slot for
		 * example. G.988 wants "unknown entity", but the recorded Unifi session goes on
		 * after a success. So: success, and nothing is stored. */
		if (m)
			do_set(m, &k);
		else if (absent)
			changed();
		break;
	case SET_TABLE:
		if (!k.ext)
			out[0] = NOT_SUPPORTED;
		else if (m)
			do_set_table(m, &k);
		break;
	case GET:
	case GET_CURRENT:
		k.len = 7;
		if (m)
			do_get(m, &k);
		break;
	case GET_NEXT:
		do_get_next(msg, &k);
		break;
	case TEST:
		if (m)
			tested = do_test(msg, out, result);
		break;
	case SW_START: case SW_SECTION: case SW_END: case SW_ACTIVATE: case SW_COMMIT:
		if (c && c->id == 7 && !image_refused)
			do_image(msg, len, type, id, &k);
		else
			out[0] = NOT_SUPPORTED;
		break;
	case TIME:	/* second byte: 0 is success too */
		break;
	case REBOOT:
		reboot = c && c->id == 256 && reboot_answer == REBOOT_DONE;
		out[0] = c && c->id == 256 && reboot_answer != REBOOT_REFUSED ? OK : NOT_SUPPORTED;
		break;
	default:
		out[0] = NOT_SUPPORTED;
	}

	count(get16(msg + 4), entity, c, fake, type, out[0], k.ext);

	/* The content never goes to the log: it can be a password or an address */
	if (type == RESET || type == UPLOAD)
		note("%s, %u records", type_name(type), record_count);
	else if (type == CREATE || type == DELETE || type == SET || type == SET_TABLE || type == TEST || type == REBOOT ||
		 fake || (out[0] && type != ALARMS_NEXT && type != UPLOAD_NEXT && type != SW_SECTION))
		note("%s %u/0x%04x%s%s mask 0x%04x result %u%s", type_name(type), get16(msg + 4),
		     id, c ? " " : "", c ? c->name : "",
		     type == SET || type == GET || type == SET_TABLE ? get16(in) : 0, out[0],
		     absent ? ", not here" : fake ? ", class not known" : "");

	memcpy(rsp, msg, BODY);
	rsp[2] = (u8)(type | IS_ANSWER);
	rsp_len = OMCI_LEN;
	if (k.ext)
		rsp_len = omci_finish_ext(rsp, k.len);
	else
		omci_finish(rsp);
	if (type == CREATE || type == DELETE || type == SET || type == SET_TABLE) {
		i = last_at++ % 4;
		memcpy(last[i].req, msg, len);
		memcpy(last[i].rsp, rsp, rsp_len);
		last[i].req_len = len;
		last[i].rsp_len = rsp_len;
	}
	if (msg[2] & WANT_ANSWER)
		send(rsp, rsp_len);
	if (tested)	/* after the answer */
		send(result, tested);
	if (reboot)
		onu_reboot();
}
