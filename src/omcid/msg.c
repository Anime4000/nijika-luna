// SPDX-License-Identifier: GPL-2.0-only
/* The messages of the baseline format: G.988, 11.2 and annex A. */
#include <stdlib.h>
#include <string.h>
#include "omcid.h"

enum {	/* types */
	CREATE = 4, DELETE = 6, SET = 8, GET = 9, ALARMS = 11, ALARMS_NEXT = 12, UPLOAD = 13,
	UPLOAD_NEXT = 14, RESET = 15, TEST = 18, SW_START = 19, SW_SECTION = 20, SW_END = 21,
	SW_ACTIVATE = 22, SW_COMMIT = 23, TIME = 24, REBOOT = 25, GET_NEXT = 26, TEST_RESULT = 27,
	GET_CURRENT = 28,
	WANT_ANSWER = 0x40, IS_ANSWER = 0x20,
};
enum {	/* results */
	OK = 0, FAILED = 1, NOT_SUPPORTED = 2, BAD_PARAMETER = 3, UNKNOWN_CLASS = 4,
	UNKNOWN_ENTITY = 5, BUSY = 6, EXISTS = 7, ATTRIBUTES_FAILED = 9,
};
enum { BODY = 8, BODY_LEN = 32, VALUES = 25, UPLOAD_VALUES = 26, CHUNK = 29 };

u32 omci_dropped, mib_changes;

/* What an upload told the OLT it will give, as it was then */
static struct record { u8 body[BODY_LEN]; } *records;
static unsigned int record_count, record_room;

/* The table that a Get asked for last */
static struct { u16 class, id, mask; size_t len; u8 data[8192]; } table;

/* The last answers. An OLT that did not get one sends the same message again, and that must
 * not count as a second change. */
static struct { u8 req[OMCI_LEN], rsp[OMCI_LEN]; bool used; } last[4];
static unsigned int last_at;

/* An image of the OLT: checked and thrown away. It never gets near the flash. */
static struct {
	bool on;
	u16 id;
	u32 size, got, crc;
	u8 window, tail[31];
	unsigned int sections;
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

static bool record_add(const struct me *m, u16 mask, const u8 *values, size_t n)
{
	struct record *r;

	if (record_count == record_room) {
		unsigned int room = record_room + 256;

		r = realloc(records, room * sizeof(*records));
		if (!r)
			return false;
		records = r;
		record_room = room;
	}
	r = &records[record_count++];
	memset(r, 0, sizeof(*r));
	put16(r->body, m->class->id);
	put16(r->body + 2, m->id);
	put16(r->body + 4, mask);
	memcpy(r->body + 6, values, n);
	return true;
}

static void upload(void)
{
	struct me *m;
	int a;

	record_count = 0;
	for (m = mib; m; m = m->next) {
		const struct class *c = m->class;
		u8 values[UPLOAD_VALUES];
		bool any = false;
		size_t n = 0;
		u16 mask = 0;

		if (c->id == 287)	/* G.988, 9.12.8: not in an upload */
			continue;
		onu_refresh(m);
		for (a = 1; a <= c->attrs; a++) {
			if (c->flags[a] & A_TABLE)
				continue;
			if (n + c->size[a] > UPLOAD_VALUES) {
				if (!record_add(m, mask, values, n))
					return;
				any = true;
				n = 0;
				mask = 0;
			}
			memcpy(values + n, mib_val(m, a), c->size[a]);
			n += c->size[a];
			mask |= ATTR_BIT(a);
		}
		if ((mask || !any) && !record_add(m, mask, values, n))
			return;
	}
}

/* ---- the messages. Each fills the body of the answer ---- */

static void do_get(struct me *m, const u8 *in, u8 *out)
{
	const struct class *c = m->class;
	u16 want = get16(in), got = 0, unknown = 0, failed = 0;
	size_t n = 0;
	int a;

	for (a = 1; a <= c->attrs; a++)	/* a table takes the whole answer: its size */
		if ((want & ATTR_BIT(a)) && (c->flags[a] & A_TABLE)) {
			size_t len = mib_table(m, a, table.data, sizeof(table.data));

			table.class = c->id;
			table.id = m->id;
			table.mask = ATTR_BIT(a);
			table.len = len < sizeof(table.data) ? len : sizeof(table.data);
			put16(out + 1, ATTR_BIT(a));
			put32(out + 3, (u32)table.len);
			return;
		}
	onu_refresh(m);
	for (a = 1; a <= ATTRS; a++) {
		if (!(want & ATTR_BIT(a)))
			continue;
		if (a > c->attrs) {
			unknown |= ATTR_BIT(a);
		} else if (failed || n + c->size[a] > VALUES) {
			failed |= ATTR_BIT(a);	/* no room: the OLT asks again for these */
		} else {
			memcpy(out + 3 + n, mib_val(m, a), c->size[a]);
			n += c->size[a];
			got |= ATTR_BIT(a);
		}
	}
	put16(out + 1, got);
	if (unknown || failed) {
		out[0] = ATTRIBUTES_FAILED;
		put16(out + 28, unknown);
		put16(out + 30, failed);
	}
}

static void do_get_next(const u8 *msg, const u8 *in, u8 *out)
{
	size_t at = (size_t)get16(in + 2) * CHUNK, n;

	if (!table.mask || get16(msg + 4) != table.class || get16(msg + 6) != table.id ||
	    get16(in) != table.mask || at >= table.len) {
		out[0] = BAD_PARAMETER;
		return;
	}
	n = table.len - at;
	put16(out + 1, table.mask);
	memcpy(out + 3, table.data + at, n < CHUNK ? n : CHUNK);
}

static void do_set(struct me *m, const u8 *in, u8 *out)
{
	const struct class *c = m->class;
	u16 want = get16(in), unknown = 0, failed = 0, done = 0;
	const u8 *p = in + 2, *end = in + BODY_LEN;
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
	if (done)
		changed();
	if (unknown || failed) {
		out[0] = ATTRIBUTES_FAILED;
		put16(out + 1, unknown);
		put16(out + 3, failed);
	}
}

static void do_create(const struct class *c, u16 id, const u8 *in, u8 *out)
{
	const u8 *p = in, *end = in + BODY_LEN;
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
static bool do_test(const u8 *msg, u8 *out, u8 *r)
{
	u8 *b = r + BODY;
	struct optics o;

	if (get16(msg + 4) != 263) {
		out[0] = NOT_SUPPORTED;
		return false;
	}
	if (!onu_optics(&o)) {
		out[0] = FAILED;
		return false;
	}
	memcpy(r, msg, BODY);
	r[2] = TEST_RESULT;
	b[0] = 1;  put16(b + 1, (u16)(o.supply_uv / 20000));	/* 20 mV */
	b[3] = 3;  put16(b + 4, (u16)(db500((u32)o.rx_nw) - 15000));	/* 0.002 dB over 1 uW */
	b[6] = 5;  put16(b + 7, (u16)(db500((u32)o.tx_nw) - 15000));
	b[9] = 9;  put16(b + 10, (u16)(o.bias_ua / 2));	/* 2 uA */
	b[12] = 12; put16(b + 13, (u16)(o.temp_mc * 32 / 125));	/* 1/256 degree */
	omci_finish(r);
	return true;
}

static void do_image(int type, u16 id, const u8 *in, u8 *out)
{
	struct me *m = mib_find(7, id), *other;
	u32 n;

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
		image.on = true;
		image.id = id;
		image.size = get32(in + 1);
		image.got = 0;
		image.crc = 0xffffffff;
		image.window = in[0] > 31 ? 31 : in[0];
		out[1] = image.window;
		mib_num(m, 4, 0);
		note("image of the OLT: %u bytes. It is checked and not written", image.size);
		break;
	case SW_SECTION:	/* number, 31 bytes. The last one is filled up */
		if (!image.on || image.id != id) {
			out[0] = FAILED;
			break;
		}
		n = image.size - image.got < 31 ? image.size - image.got : 31;
		image.crc = crc32_be(image.crc, in + 1, n);
		image.got += n;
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
		}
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
		[REBOOT] = "reboot", [GET_NEXT] = "get-next", [GET_CURRENT] = "get-current",
	};

	return type < (int)(sizeof(names) / sizeof(names[0])) && names[type] ? names[type] : "type";
}

void omci_input(const u8 *msg, size_t len, send_fn *send)
{
	u8 result[OMCI_LEN] = { 0 }, rsp[OMCI_LEN] = { 0 }, *out = rsp + BODY;
	const u8 *in = msg + BODY;
	const struct class *c;
	bool entity = false, reboot = false, tested = false, absent = false;
	struct me *m = NULL;
	unsigned int i;
	u16 id;
	int type;

	if (len < OMCI_LEN || msg[3] != 0x0a || (msg[2] & IS_ANSWER) ||
	    get32(msg + 44) != ~crc32_be(0xffffffff, msg, 44)) {
		omci_dropped++;
		return;
	}
	type = msg[2] & 31;
	id = get16(msg + 6);

	if (type == CREATE || type == DELETE || type == SET)
		for (i = 0; i < 4; i++)
			if (last[i].used && !memcmp(last[i].req, msg, OMCI_LEN)) {
				if (msg[2] & WANT_ANSWER)
					send(last[i].rsp);
				return;
			}

	c = class_find(get16(msg + 4));
	switch (type) {
	case CREATE: case DELETE: case SET: case GET: case GET_CURRENT: case TEST:
		entity = true;
	}
	if (entity) {
		if (c)
			m = mib_find(c->id, id);
		if (!c)
			out[0] = ont->unknown_ok && type != TEST ? OK : UNKNOWN_CLASS;
		else if (!m && type == SET && c->by == BY_ONU)
			absent = true;
		else if (!m && type != CREATE)
			out[0] = UNKNOWN_ENTITY;
	}

	switch (type) {
	case RESET:
		mib_clear();
		onu_build();
		record_count = 0;
		table.mask = 0;
		image.on = false;
		memset(last, 0, sizeof(last));
		mib_changes++;
		break;
	case UPLOAD:
		upload();
		put16(out, (u16)record_count);
		break;
	case UPLOAD_NEXT:
		if (get16(in) < record_count)
			memcpy(out, records[get16(in)].body, BODY_LEN);
		else
			out[0] = BAD_PARAMETER;
		break;
	case ALARMS:	/* none: this ONU finds no alarm yet */
		break;
	case ALARMS_NEXT:
		out[0] = BAD_PARAMETER;
		break;
	case CREATE:
		if (c)
			do_create(c, id, in, out);
		break;
	case DELETE:
		if (m && c->by != BY_OLT) {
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
			do_set(m, in, out);
		else if (absent)
			changed();
		break;
	case GET:
	case GET_CURRENT:
		if (m)
			do_get(m, in, out);
		break;
	case GET_NEXT:
		do_get_next(msg, in, out);
		break;
	case TEST:
		if (m)
			tested = do_test(msg, out, result);
		break;
	case SW_START: case SW_SECTION: case SW_END: case SW_ACTIVATE: case SW_COMMIT:
		if (c && c->id == 7)
			do_image(type, id, in, out);
		else
			out[0] = NOT_SUPPORTED;
		break;
	case TIME:	/* second byte: 0 is success too */
		break;
	case REBOOT:
		reboot = c && c->id == 256 && reboot_allowed;
		out[0] = reboot ? OK : NOT_SUPPORTED;
		break;
	default:
		out[0] = NOT_SUPPORTED;
	}

	/* The content never goes to the log: it can be a password or an address */
	if (type == RESET || type == UPLOAD)
		note("%s, %u records", type_name(type), record_count);
	else if (type == CREATE || type == DELETE || type == SET || type == TEST || type == REBOOT ||
		 (out[0] && type != ALARMS_NEXT && type != UPLOAD_NEXT && type != SW_SECTION))
		note("%s %u/0x%04x%s%s mask 0x%04x result %u%s", type_name(type), get16(msg + 4),
		     id, c ? " " : "", c ? c->name : "",
		     type == SET || type == GET ? get16(in) : 0, out[0],
		     absent ? ", not here" : "");

	memcpy(rsp, msg, BODY);
	rsp[2] = (u8)(type | IS_ANSWER);
	omci_finish(rsp);
	if (type == CREATE || type == DELETE || type == SET) {
		i = last_at++ % 4;
		memcpy(last[i].req, msg, OMCI_LEN);
		memcpy(last[i].rsp, rsp, OMCI_LEN);
		last[i].used = true;
	}
	if (msg[2] & WANT_ANSWER)
		send(rsp);
	if (tested)	/* after the answer */
		send(result);
	if (reboot)
		onu_reboot();
}
