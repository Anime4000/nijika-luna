// SPDX-License-Identifier: GPL-2.0-only
// SPDX-FileCopyrightText: 2026 Anime4000, ryukura (https://github.com/ryukora)
/*
 * From the MIB to the list for the kernel: queues, GEM ports and rules. docs/hw/bridge.md
 *
 * On the host side a UNI (VEIP or PPTP) has steps, from its Extended VLAN entity: which frame,
 * and what happens to its tag. On the PON side a bridge port has a filter and, by priority, a
 * GEM port. The switch has one table for both, so each step is joined with each filter.
 */
#include <stdio.h>
#include <string.h>
#include "omcid.h"

enum { ANY = -1, NONE = -1 };
enum op { KEEP, ADD, CHANGE, REMOVE, DROP };

struct frame { bool tagged; int vid, pri; u16 ethertype; };
struct step {
	struct frame in;
	enum op op;
	int vid, pri;	/* the new tag. ANY: as it was */
	bool listed;	/* only the tags that the filter names */
	bool last;	/* a default row: after all that the OLT wrote for a frame */
};
struct filter {	/* what a port of the PON side lets through */
	bool untagged, all_tagged;
	int n;
	struct { int vid, pri; } tag[12];
};

bool pptp_first, uni_lock, alloc_ploam;
int uni_port;
static u16 lan;			/* PPTP that is the host port */
u16 pppoe_vlan, scan_vlan;

static struct nj_bridge *out;
static struct step steps[160];
static int step_count, down_as_is;
static bool with_filter;	/* only the PON ports that have one */
static u16 up_gem_port[NJ_BRIDGE_UP], queue_me[NJ_BRIDGE_QUEUES];	/* entities of the entries */
static bool full;

static u32 val(struct me *m, int attr)
{
	const u8 *p = mib_val(m, attr);
	u32 v = 0;
	int n;

	for (n = m->class->size[attr]; n--; p++)
		v = v << 8 | *p;
	return v;
}

/* ---- the steps of a UNI */

static void step(struct step s)
{
	if (step_count == (int)(sizeof(steps) / sizeof(steps[0])))
		full = true;
	else
		steps[step_count++] = s;
}

/* One row of the table: G.988, 9.3.13 */
static void read_row(const struct me *m, const u8 *row)
{
	/* 1 IPoE, 2 PPPoE, 3 ARP, 4 IPv6 */
	static const u16 ethertypes[][2] = { { 0, 0 }, { 0x0800, 0 }, { 0x8863, 0x8864 },
		{ 0x0806, 0 }, { 0x86dd, 0 } };
	u32 w0 = get32(row), w1 = get32(row + 4), w2 = get32(row + 8), w3 = get32(row + 12);
	int pri = (int)(w1 >> 28), vid = w1 >> 15 & 0x1fff, kind = w1 & 15, remove = (int)(w2 >> 30);
	int outer = w2 >> 16 & 15, add = w3 >> 16 & 15, add_vid = w3 >> 3 & 0x1fff, i;
	struct step s = { .vid = ANY, .pri = ANY };

	if (w0 >> 28 != 15) {	/* two tags. The default row for them is no loss */
		if (remove != 3 && (remove || outer != 15 || add != 15))
			note("171/0x%04x: a rule for two tags is not possible", m->id);
		return;
	}
	s.in.tagged = pri != 15;
	s.in.vid = s.in.tagged && vid < 4095 ? vid : ANY;
	s.in.pri = s.in.tagged && pri < 8 ? pri : ANY;
	s.last = pri == 14;
	if (remove == 3 && pri == 14) {
		/* The default "discard". An OLT gives the VEIP this row and no other one, and
		 * expects the tags that the filter of the PON side names to pass. The stock
		 * firmware does it. */
		s.op = KEEP;
		s.listed = true;
	} else if (remove == 3) {
		s.op = DROP;
	} else if (outer != 15 || remove == 2 || (add != 15 && remove != s.in.tagged) ||
		   (remove && !s.in.tagged)) {
		note("171/0x%04x: a rule that makes two tags is not possible", m->id);
		return;
	} else if (add != 15) {
		s.op = s.in.tagged ? CHANGE : ADD;
		s.vid = add_vid < 4095 ? add_vid : ANY;	/* 4096: that of the frame */
		s.pri = add < 8 ? add : add == 10 ? 0 : ANY;	/* 10: from the DSCP, not done */
		if (!s.in.tagged && s.vid == ANY)
			return;
		if (!s.in.tagged && s.pri == ANY)
			s.pri = 0;
	} else {
		s.op = remove ? REMOVE : KEEP;
	}
	if (s.in.tagged || !kind || kind > 4) {
		if (s.in.tagged && kind)
			note("171/0x%04x: the EtherType behind a tag is not looked at", m->id);
		step(s);
		return;
	}
	for (i = 0; i < 2 && ethertypes[kind][i]; i++) {
		s.in.ethertype = ethertypes[kind][i];
		step(s);
	}
}

/* VLAN tagging operation, G.988 9.3.12, the older way: 0 as it is, 1 one tag with this TCI, 2 a tag before
 * the one that is there. A Huawei OLT writes 15, which is no value of G.988. The stock firmware leaves the
 * tags then, and the router has to send them (line of TIME).
 */
static bool read_operation(u16 uni_class, u16 uni, u16 port)
{
	struct step s = { .in = { .tagged = false, .vid = ANY, .pri = ANY }, .op = ADD };
	struct me *m;
	int mode;

	for (m = mib; m; m = m->next) {
		u32 kind;

		if (m->class->id != 78)
			continue;
		kind = val(m, 4);
		if ((kind == 3 && val(m, 5) == port) ||
		    ((kind == 0 || kind == 10) && uni_class == 11 && (m->id == uni || val(m, 5) == uni)))
			break;
	}
	if (!m)
		return false;
	mode = (int)val(m, 1);
	if (mode != 1 && mode != 2) {
		if (mode || val(m, 3) > 1)
			note("78/0x%04x: mode %d, %u is not of G.988, the tags stay", m->id, mode, (unsigned int)val(m, 3));
		return false;
	}
	down_as_is = val(m, 3) != 1;
	s.vid = (int)val(m, 2) & 0xfff;
	s.pri = (int)val(m, 2) >> 13;
	step(s);
	s.in.tagged = true;
	if (mode == 1) {
		s.op = CHANGE;
		step(s);
	} else {
		note("78/0x%04x: a second tag is not possible, a frame with one stays as it is", m->id);
		s.op = KEEP;
		step(s);
	}
	return true;
}

static void read_steps(u16 uni_class, u16 uni, u16 port)
{
	const struct row *r;
	struct me *m;

	step_count = 0;
	down_as_is = 0;
	for (m = mib; m; m = m->next) {
		u32 kind;

		if (m->class->id != 171)
			continue;
		kind = val(m, 1);
		if ((kind == 0 && val(m, 7) == port) || (kind == 2 && uni_class == 11 && val(m, 7) == uni) ||
		    (kind == 10 && uni_class == 329 && val(m, 7) == uni))
			break;
	}
	if (!m) {
		if (read_operation(uni_class, uni, port))
			return;
		step((struct step){ .in = { .tagged = false, .vid = ANY, .pri = ANY }, .op = KEEP });
		step((struct step){ .in = { .tagged = true, .vid = ANY, .pri = ANY }, .op = KEEP });
		return;
	}
	down_as_is = val(m, 5) == 1;
	for (r = m->rows; r; r = r->next)
		if (r->attr == 6)
			read_row(m, r->data);
}

/* ---- the PON side */

static struct filter read_filter(u16 port)
{
	struct me *m = mib_find(84, port);
	struct filter f = { .untagged = true, .all_tagged = true };
	bool vid, pri;
	int op, i;

	if (!m)
		return f;
	op = (int)val(m, 2);
	for (i = 0; i < filter_op_count; i++)	/* the OLT still reads its own value */
		if (filter_ops[i].id == port)
			op = filter_ops[i].op;
	switch (op) {
	case 0x00: return f;
	case 0x01: f.all_tagged = false; return f;
	case 0x02: case 0x15: f.untagged = false; return f;
	}
	/* "Only these": by VID, by priority or by both. Odd and even: untagged frames pass or not */
	pri = op == 0x07 || op == 0x08 || op == 0x11 || op == 0x12 || op == 0x1e || op == 0x1f;
	vid = op == 0x03 || op == 0x04 || op == 0x0f || op == 0x10 || op == 0x1c || op == 0x1d;
	if (op == 0x0b || op == 0x0c || op == 0x13 || op == 0x14 || op == 0x20 || op == 0x21)
		vid = pri = true;
	if (!vid && !pri) {
		note("84/0x%04x: filter 0x%02x is not possible, it is used as 0x10", port, op);
		vid = true;
		op = 0x10;
	}
	f.all_tagged = false;
	f.untagged = op == 0x03 || op == 0x0f || op == 0x1c || op == 0x07 || op == 0x11 ||
		     op == 0x1e || op == 0x0b || op == 0x13 || op == 0x20;
	f.n = (int)val(m, 3) > 12 ? 12 : (int)val(m, 3);
	for (i = 0; i < f.n; i++) {
		u16 tci = get16(mib_val(m, 1) + 2 * i);

		f.tag[i].vid = vid ? tci & 0xfff : ANY;
		f.tag[i].pri = pri ? tci >> 13 : ANY;
	}
	return f;
}

/* The T-CONT without a value of the OLT has the next Alloc-ID of PLOAM, in their order */
static u16 alloc_id(struct me *tcont)
{
	u16 ids[32], v = (u16)val(tcont, 1);
	int n = onu_alloc_ids(ids, 32), i, unset = 0;
	struct me *m;

	if (v != 0xff && v != 0xffff)
		return v;
	for (m = mib; m; m = m->next) {
		if (m->class->id != 262)
			continue;
		v = (u16)val(m, 1);
		if (v == 0xff || v == 0xffff) {
			unset += m->id < tcont->id;
			continue;
		}
		for (i = 0; i < n; i++)	/* taken by this one */
			if (ids[i] == v) {
				memmove(ids + i, ids + i + 1, (size_t)(n - i - 1) * sizeof(ids[0]));
				n--;
				break;
			}
	}
	return unset < n ? ids[unset] : 0xffff;
}

void tcont_report(struct me *m, int attr, u8 *value)
{
	u16 id;

	if (!alloc_ploam || m->class->id != 262 || attr != 1)
		return;
	id = alloc_id(m);
	if (id != 0xffff)
		put16(value, id);
}

static int queue_of(struct me *gem)
{
	struct me *tcont = mib_find(262, (u16)val(gem, 2)), *q = mib_find(277, (u16)val(gem, 4));
	struct me *scheduler;
	int i;

	if (!tcont)
		return NONE;
	if (q && !(q->id & 0x8000))
		q = NULL;
	/* Without a queue of its own: one for the T-CONT */
	for (i = 0; i < out->queues; i++)
		if (queue_me[i] == (q ? q->id : 0) && out->queue[i].alloc_id == alloc_id(tcont))
			return i;
	if (out->queues == NJ_BRIDGE_QUEUES) {
		full = true;
		return NONE;
	}
	scheduler = q ? mib_find(278, (u16)val(q, 7)) : NULL;
	out->queue[i].alloc_id = alloc_id(tcont);
	if (q && val(scheduler ? scheduler : tcont, 3) == 2)
		out->queue[i].weight = (u16)(val(q, 8) ? val(q, 8) : 1);
	queue_me[i] = q ? q->id : 0;
	out->queues++;
	return i;
}

/* The upstream flow of a GEM interworking point, and its downstream GEM port */
static int flow_of(u16 point)
{
	struct me *p = mib_find(266, point), *gem = p ? mib_find(268, (u16)val(p, 1)) : NULL;
	u32 direction;
	int i, queue;

	if (!gem)
		return NONE;
	direction = val(gem, 3);
	if (direction & 2) {
		for (i = 0; i < out->downs && out->down[i].gem != val(gem, 1); i++)
			;
		if (i == NJ_BRIDGE_DOWN)
			full = true;
		else if (i == out->downs)
			out->down[out->downs++].gem = (u16)val(gem, 1);
	}
	if (!(direction & 1))
		return NONE;
	for (i = 0; i < out->ups; i++)
		if (up_gem_port[i] == gem->id)
			return i;
	queue = queue_of(gem);
	if (queue == NONE || out->ups == NJ_BRIDGE_UP) {
		full |= out->ups == NJ_BRIDGE_UP;
		return NONE;
	}
	up_gem_port[i] = gem->id;
	out->up[i].gem = (u16)val(gem, 1);
	out->up[i].queue = (u16)queue;
	return out->ups++;
}

struct way {	/* the flow for each priority */
	int flow[8], untagged;
	bool one;	/* the same for all priorities that have one */
	int only;	/* the one priority that has a GEM port, ANY: more than one */
};

static bool read_way(struct me *port, struct way *w)
{
	struct me *map;
	int i, first = NONE;

	w->one = true;
	w->only = ANY;
	if (val(port, 3) == 5) {	/* no 802.1p mapper in between */
		first = flow_of((u16)val(port, 4));
		for (i = 0; i < 8; i++)
			w->flow[i] = first;
		w->untagged = first;
		return first != NONE;
	}
	map = mib_find(130, (u16)val(port, 4));
	if (!map)
		return false;
	for (i = 0; i < 8; i++) {
		w->flow[i] = flow_of((u16)val(map, 2 + i));
		if (w->flow[i] == NONE)
			continue;
		w->only = first == NONE ? i : ANY;
		if (first == NONE)
			first = w->flow[i];
		w->one &= w->flow[i] == first;
	}
	i = val(map, 10) == 1 ? (int)val(map, 12) & 7 : 0;
	w->untagged = w->flow[i] != NONE ? w->flow[i] : first;
	/* A priority without a GEM port loses its frames in G.988. When there is one GEM port
	 * only, this ONU sends all of them there, as the stock firmware does. */
	for (i = 0; w->one && i < 8; i++)
		w->flow[i] = first;
	return first != NONE;
}

/* ---- rules */

static bool same_match(const struct nj_rule *a, const struct nj_rule *b)
{
	return a->down == b->down && a->stag == b->stag && a->ctag == b->ctag && a->vid == b->vid &&
	       a->pri == b->pri && a->ethertype == b->ethertype;
}

static void rule(bool down, struct frame f, enum op op, int vid, int pri, int flow)
{
	struct nj_rule r = {
		.down = down, .ctag = f.tagged ? NJ_TAG_YES : NJ_TAG_NO,
		/* A frame with an S-tag goes as it is, when nothing looks at its tag */
		.stag = f.tagged && f.vid == ANY && f.pri == ANY && op == KEEP ? NJ_TAG_ANY : NJ_TAG_NO,
		.vid = (__s16)f.vid, .pri = (__s8)f.pri, .ethertype = f.ethertype,
		.up = (__u8)(down ? 0 : op == DROP ? NJ_NO_FLOW : flow),
	};
	int i;

	if (op == CHANGE && pri == ANY && (vid == ANY || vid == f.vid))
		op = KEEP;	/* the tag that it has */
	if (op == ADD || op == CHANGE) {
		r.c_op = NJ_OP_SET;
		r.c_vid = (__s16)(vid == ANY ? f.vid : vid);
		r.c_pri = (__s8)pri;
		if (r.c_vid < 0)
			return;	/* only the priority of any VID: not possible */
	} else if (op == REMOVE) {
		r.c_op = NJ_OP_REMOVE;
	}
	for (i = 0; i < out->rules; i++)	/* the first one counts */
		if (same_match(&out->rule[i], &r))
			return;
	if (out->rules == NJ_BRIDGE_RULES)
		full = true;
	else
		out->rule[out->rules++] = r;
}

/* An earlier step takes the frames of this VID */
static bool taken(int step, const struct frame *f)
{
	int i;

	for (i = 0; i < step; i++) {
		const struct frame *e = &steps[i].in;

		if (e->tagged && f->tagged && (e->vid == ANY || e->vid == f->vid) &&
		    (e->pri == ANY || e->pri == f->pri))
			return true;
	}
	return false;
}

/* Before a rule for any VID: the tags that the OLT discards. The switch has no such action, but
 * a frame without a flow does not get to the PON. */
static void discard_first(int step)
{
	int i;

	for (i = 0; i < step_count; i++)
		if (steps[i].op == DROP && steps[i].in.tagged &&
		    (i < step || steps[step].last) && (steps[i].in.vid != ANY || steps[i].in.pri != ANY))
			rule(false, steps[i].in, DROP, ANY, ANY, 0);
}

/* The priority that the settings give a VLAN on its way up, ANY without one */
static int mark_of(int vid)
{
	int i;

	for (i = 0; i < vlan_mark_count; i++)
		if (vlan_marks[i].vid == vid)
			return vlan_marks[i].pri;
	return ANY;
}

/* The OLT leaves the priority to the router, but its mapper or its filter has a place for one only. A
 * frame with another one would be lost, or be in no service. Not when a second port of the bridge takes
 * the VLAN too: then the priority chooses between the two.
 */
static int only_mark(struct me *port, const struct filter *f, const struct way *w, int vid)
{
	int pri = w->only, named = ANY, i;
	bool open = f->n == 0;
	struct me *m;

	if (vid == ANY)
		return ANY;
	for (i = 0; i < f->n; i++) {
		if (f->tag[i].vid != ANY && f->tag[i].vid != vid)
			continue;
		open |= f->tag[i].pri == ANY || (named != ANY && named != f->tag[i].pri);
		named = f->tag[i].pri;
	}
	if (!open && named != ANY) {
		if (pri != ANY && pri != named)
			return ANY;
		pri = named;
	}
	for (m = mib; pri != ANY && m; m = m->next) {
		struct filter other;
		struct way x;

		if (m->class->id != 47 || m == port || val(m, 1) != val(port, 1) || (val(m, 3) != 3 && val(m, 3) != 5) || !read_way(m, &x))
			continue;
		other = read_filter(m->id);
		if (other.all_tagged)
			return ANY;
		for (i = 0; i < other.n; i++)
			if (other.tag[i].vid == ANY || other.tag[i].vid == vid)
				return ANY;
	}
	return pri;
}

/* What an ISP wants and its OLT does not say. vids: the VLANs of the OLT that tell the ISP, all
 * of them. never: one that tells another ISP on the same fibre
 */
static const struct { const char *isp; u16 vids[4], never, vid; u8 pri; } quirks[] = {
	{ "Unifi", { 209, 400, 500 }, 621, 400, 4 },	/* voice: stock settings of the SK-G7220. 621: Maxis */
};

static bool olt_has(u16 vid)
{
	struct me *m;
	u32 i;

	for (m = mib; m; m = m->next)
		for (i = 0; m->class->id == 84 && i < val(m, 3) && i < 12; i++)
			if ((get16(mib_val(m, 1) + 2 * i) & 0xfff) == vid)
				return true;
	return false;
}

static int isp_mark(int vid, const char **isp)
{
	size_t i, k;

	for (i = 0; i < sizeof(quirks) / sizeof(quirks[0]); i++) {
		if (quirks[i].vid != vid || olt_has(quirks[i].never))
			continue;
		for (k = 0; k < 4 && quirks[i].vids[k] && olt_has(quirks[i].vids[k]); k++)
			;
		if (k == 4 || !quirks[i].vids[k]) {
			*isp = quirks[i].isp;
			return quirks[i].pri;
		}
	}
	return ANY;
}

/* The priorities in use and where they are from, for the web page */
static struct { u16 vid; u8 pri; const char *from; } marks[16];
static int mark_count;

static void remember(int vid, int pri, const char *from)
{
	int i;

	for (i = 0; i < mark_count; i++)
		if (marks[i].vid == vid)
			return;
	if (mark_count == (int)(sizeof(marks) / sizeof(marks[0])))
		return;
	marks[mark_count].vid = (u16)vid;
	marks[mark_count].pri = (u8)pri;
	marks[mark_count++].from = from;
}

/* Up with that priority, whatever the frame and the OLT have: a telephone or an adapter sends none. It also names
 * the GEM port. in: the frame with its VID.
 */
static void join_marked(int number, const struct way *w, struct frame in, int vid, int filter_pri, int mark)
{
	if ((filter_pri == ANY || filter_pri == mark) && w->flow[mark] != NONE && !(in.tagged && taken(number, &in)))
		rule(false, in, steps[number].op == ADD ? ADD : CHANGE, vid, mark, w->flow[mark]);
}

/* One step with one tag that the filter lets through. ANY in the filter: each value */
static void join(int number, struct me *port, const struct filter *f, const struct way *w, int vid, int pri)
{
	const struct step *s = &steps[number];
	struct frame in = s->in, pon = s->in;
	int p, known, i, mark, out_vid;
	const char *from = "setting";

	pon.tagged = true;
	pon.ethertype = 0;
	if (s->op == ADD || s->op == CHANGE) {
		pon.vid = s->vid == ANY ? in.vid : s->vid;
		pon.pri = s->pri == ANY ? in.pri : s->pri;
	}
	/* The filter against the tag as the PON sees it. What is open there, is open here */
	if (vid != ANY && pon.vid != ANY && pon.vid != vid)
		return;
	out_vid = pon.vid == ANY ? vid : pon.vid;
	mark = mark_of(out_vid);
	if (mark == ANY && s->in.pri == ANY && s->pri == ANY) {
		mark = only_mark(port, f, w, out_vid);
		from = "OLT";
		if (mark == ANY)
			mark = isp_mark(out_vid, &from);
	}
	if (mark != ANY)
		remember(out_vid, mark, from);
	if (mark == ANY && pri != ANY && pon.pri != ANY && pon.pri != pri)
		return;
	if (pon.vid == ANY)
		pon.vid = in.vid = vid;
	if (mark != ANY)
		join_marked(number, w, in, pon.vid, pri, mark);
	if (pon.pri == ANY)
		pon.pri = in.pri = pri;
	known = pon.pri;

	if (in.tagged && in.vid == ANY) {
		discard_first(number);
		for (i = 0; s->op == KEEP && i < vlan_mark_count; i++) {
			struct frame one = in;

			one.vid = vlan_marks[i].vid;
			one.pri = ANY;
			join_marked(number, w, one, one.vid, pri, vlan_marks[i].pri);
		}
	}
	if (mark == ANY && !(in.tagged && taken(number, &in))) {
		if (known != ANY || w->one) {
			p = known == ANY ? 0 : known;
			if (w->flow[p] != NONE)
				rule(false, in, s->op, s->vid, s->pri, w->flow[p]);
		} else {
			for (p = 0; p < 8; p++) {
				in.pri = p;
				if (w->flow[p] != NONE && !taken(number, &in))
					rule(false, in, s->op, s->vid, s->pri, w->flow[p]);
			}
		}
	}

	/* What a rule of the OLT takes or discards, a default row does not bring back */
	if (s->last && in.vid != ANY && taken(number, &in))
		return;

	/* Back: the VID finds the frame, whatever priority the OLT gave it */
	pon.pri = pri;
	if (down_as_is || s->op == KEEP)
		rule(true, pon, KEEP, ANY, ANY, 0);
	else if (s->op == ADD) {
		/* VEIP and PPTP are one port here. When one keeps the tag that the other one takes
		 * off, the frames come back with the tag */
		for (i = 0; i < out->rules; i++)
			if (out->rule[i].down && out->rule[i].ctag == NJ_TAG_YES &&
			    out->rule[i].vid == pon.vid && out->rule[i].pri == pon.pri &&
			    out->rule[i].c_op != NJ_OP_REMOVE)
				note("VLAN %d: VEIP and PPTP want it with and without its tag, the tag stays",
				     pon.vid);
		rule(true, pon, REMOVE, ANY, ANY, 0);
	}
	else if (s->in.vid != ANY)
		rule(true, pon, CHANGE, s->in.vid, s->in.pri, 0);
	else
		rule(true, pon, KEEP, ANY, ANY, 0);
}

static void join_untagged(int number, const struct way *w)
{
	const struct step *s = &steps[number];
	struct frame pon = { .tagged = false, .vid = ANY, .pri = ANY };

	if (!(s->in.tagged && taken(number, &s->in)))
		rule(false, s->in, s->op, ANY, ANY, w->untagged);
	if (s->op == KEEP || down_as_is)
		rule(true, pon, KEEP, ANY, ANY, 0);
	else if (s->in.vid != ANY)
		rule(true, pon, ADD, s->in.vid, s->in.pri == ANY ? 0 : s->in.pri, 0);
}

static void join_step(int number, u16 bridge)
{
	const struct step *s = &steps[number];
	bool untagged = s->op == REMOVE || (!s->in.tagged && s->op == KEEP);
	struct me *pon;
	int i;

	if (s->op == DROP)
		return;
	for (pon = mib; pon; pon = pon->next) {
		struct filter f;
		struct way w;

		if (pon->class->id != 47 || val(pon, 1) != bridge ||
		    (val(pon, 3) != 3 && val(pon, 3) != 5) || (with_filter && !mib_find(84, pon->id)) || !read_way(pon, &w))
			continue;
		f = read_filter(pon->id);
		if (untagged) {
			if (f.untagged)
				join_untagged(number, &w);
			continue;
		}
		if (f.all_tagged && !s->listed)
			join(number, pon, &f, &w, ANY, ANY);
		for (i = 0; i < f.n; i++)
			join(number, pon, &f, &w, f.tag[i].vid, f.tag[i].pri);
	}
}

/* The UNI against each port of its bridge that goes to the PON */
static void join_uni(u16 class, u16 uni, u8 port_type)
{
	struct me *port;
	int i, turn;

	for (port = mib; port; port = port->next)
		if (port->class->id == 47 && val(port, 3) == port_type && val(port, 4) == uni)
			break;
	if (!port)
		return;
	read_steps(class, uni, port->id);
	for (turn = 0; turn < 2; turn++)
		for (i = 0; i < step_count; i++)
			if (steps[i].last == turn)
				join_step(i, (u16)val(port, 1));
}

static bool has_uni(u16 bridge)
{
	struct me *m;

	for (m = mib; m; m = m->next)
		if (m->class->id == 47 && val(m, 1) == bridge && (val(m, 3) == 1 || val(m, 3) == 11))
			return true;
	return false;
}

/* The bridge port of a UNI has a way to the PON beside it: a mapper or a GEM port */
static bool has_service(u16 uni)
{
	struct me *port, *m;

	for (port = mib; port; port = port->next)
		if (port->class->id == 47 && val(port, 3) == 1 && val(port, 4) == uni)
			break;
	for (m = port ? mib : NULL; m; m = m->next)
		if (m->class->id == 47 && val(m, 1) == val(port, 1) &&
		    ((val(m, 3) == 3 && mib_find(130, (u16)val(m, 4))) || (val(m, 3) == 5 && mib_find(266, (u16)val(m, 4)))))
			return true;
	return false;
}

/* This unit has one socket, but reports the LAN ports of its ONT. An OLT gives the service to one of
 * them: Unifi to LAN1, another ISP on the same fibre, as Maxis, to LAN2.
 */
static u16 host_lan(void)
{
	int i;

	if (uni_port)
		return (u16)(0x0100 | uni_port);
	for (i = 1; i <= 4; i++)
		if (has_service((u16)(0x0100 | i)))
			return (u16)(0x0100 | i);
	return 0x0101;
}

/* An OLT can give a filter on the PON side and no VEIP and no PPTP in the bridge. Then the
 * frames of the filter go to the host port as they are. */
static void join_filters(void)
{
	struct me *m;
	int i;

	read_steps(0, 0, 0xffff);	/* no Extended VLAN: each frame as it is */
	with_filter = true;
	for (m = mib; m; m = m->next)
		if (m->class->id == 47 && (val(m, 3) == 3 || val(m, 3) == 5) && mib_find(84, m->id) &&
		    !has_uni((u16)val(m, 1)))
			for (i = 0; i < step_count; i++)
				join_step(i, (u16)val(m, 1));
	with_filter = false;
}

/* In a T-CONT the queues with a weight come first, then the strict ones with the highest
 * priority at the end: the switch takes the last strict one first */
static bool goes_after(int a, int b)
{
	struct me *x = mib_find(277, queue_me[a]), *y = mib_find(277, queue_me[b]);

	if (!out->queue[a].weight != !out->queue[b].weight)
		return !out->queue[a].weight;
	return !out->queue[a].weight && x && y && (val(x, 6) & 0xffff) > (val(y, 6) & 0xffff);
}

static void sort_queues(void)
{
	int i, j, k;

	for (i = 1; i < out->queues; i++)
		for (j = i; j > 0 && goes_after(j - 1, j); j--) {
			struct nj_queue q = out->queue[j];
			u16 me = queue_me[j];

			out->queue[j] = out->queue[j - 1];
			queue_me[j] = queue_me[j - 1];
			out->queue[j - 1] = q;
			queue_me[j - 1] = me;
			for (k = 0; k < out->ups; k++) {
				if (out->up[k].queue == j)
					out->up[k].queue = (u16)(j - 1);
				else if (out->up[k].queue == j - 1)
					out->up[k].queue = (u16)j;
			}
		}
}

/* The flow that the rules of the OLT give to a frame of the host port with this tag, NONE without one */
static int flow_for_tag(u16 vlan)
{
	int i;

	for (i = 0; i < out->rules; i++) {
		const struct nj_rule *r = &out->rule[i];

		if (!r->down && r->ctag == NJ_TAG_YES && r->up != NJ_NO_FLOW && r->pri <= 0 &&
		    (r->c_op == NJ_OP_KEEP || (r->c_op == NJ_OP_SET && r->c_vid == vlan)) &&
		    (r->vid == ANY || r->vid == vlan))
			return r->up;
	}
	return NONE;
}

/* The PPPoE client of this unit takes one VLAN away from the host port. A search takes none. */
static void take_pppoe_vlan(void)
{
	int flow = scan_vlan && scan_vlan != pppoe_vlan ? flow_for_tag(scan_vlan) : NONE, i, n = 0;

	if (flow != NONE) {
		out->scan_vlan = scan_vlan;
		out->scan_up = (__u16)flow;
	}
	if (!pppoe_vlan)
		return;
	flow = flow_for_tag(pppoe_vlan);
	if (flow == NONE) {
		if (out->rules)
			note("PPPoE: the OLT has no way for VLAN %u", pppoe_vlan);
		return;
	}
	for (i = 0; i < out->rules; i++)
		if (out->rule[i].ctag != NJ_TAG_YES || out->rule[i].vid != pppoe_vlan)
			out->rule[n++] = out->rule[i];
	out->rules = (__u16)n;
	out->cpu_vlan = pppoe_vlan;
	out->cpu_up = (__u16)flow;
}

bool plan_make(struct nj_bridge *b)
{
	struct me *m, *gem;
	int turn, i;

	memset(b, 0, sizeof(*b));
	out = b;
	full = false;
	mark_count = 0;
	if (lan != host_lan()) {
		if (lan)
			note("LAN%u is the host port", host_lan() & 255);
		lan = host_lan();
	}
	for (turn = 0; turn < 2; turn++) {
		if ((turn == 0) == pptp_first) {
			struct me *port = uni_lock ? mib_find(11, lan) : NULL;

			if (!port || val(port, 5) != 1)
				join_uni(11, lan, 1);
			else
				note("LAN%u is locked by the OLT, its services are off", lan & 255);
		} else {
			join_uni(329, veip_id, 11);
		}
	}
	if (!b->rules)
		join_filters();
	for (m = mib; m; m = m->next) {	/* the GEM ports for multicast */
		if (m->class->id != 281 || !(gem = mib_find(268, (u16)val(m, 1))))
			continue;
		for (i = 0; i < b->downs && b->down[i].gem != val(gem, 1); i++)
			;
		if (i == NJ_BRIDGE_DOWN) {
			full = true;
			continue;
		}
		b->down[i].gem = (u16)val(gem, 1);
		b->down[i].multicast = 1;
		if (i == b->downs)
			b->downs++;
	}
	sort_queues();
	take_pppoe_vlan();
	if (full)
		note("the bridge of the OLT is too large, a part is left out");
	return !full;
}

void plan_print(FILE *f, const struct nj_bridge *b)
{
	static const char *const tag[] = { "no", "yes", "any" };
	int i;

	for (i = 0; i < b->queues; i++)
		fprintf(f, "queue %d alloc %u weight %u\n", i, b->queue[i].alloc_id, b->queue[i].weight);
	for (i = 0; i < b->ups; i++)
		fprintf(f, "up %d gem %u queue %u\n", i, b->up[i].gem, b->up[i].queue);
	for (i = 0; i < b->downs; i++)
		fprintf(f, "down gem %u%s\n", b->down[i].gem, b->down[i].multicast ? " multicast" : "");
	fprintf(f, "lan %u\n", lan & 255);
	for (i = 0; i < mark_count; i++)
		fprintf(f, "mark %u %u %s\n", marks[i].vid, marks[i].pri, marks[i].from);
	if (b->cpu_vlan)
		fprintf(f, "cpu vlan %u flow %u\n", b->cpu_vlan, b->cpu_up);
	if (b->scan_vlan)
		fprintf(f, "scan vlan %u flow %u\n", b->scan_vlan, b->scan_up);
	for (i = 0; i < b->rules; i++) {
		const struct nj_rule *r = &b->rule[i];

		fprintf(f, "rule %s tag %s vid %d pri %d", r->down ? "down" : "up", tag[r->ctag],
			r->vid, r->pri);
		if (r->ethertype)
			fprintf(f, " type %04x", r->ethertype);
		if (r->c_op == NJ_OP_SET)
			fprintf(f, " set %d/%d", r->c_vid, r->c_pri);
		else
			fputs(r->up == NJ_NO_FLOW ? " discard" :
			      r->c_op == NJ_OP_REMOVE ? " remove" : " keep", f);
		if (!r->down && r->up != NJ_NO_FLOW)
			fprintf(f, " flow %u", r->up);
		fputc('\n', f);
	}
}
