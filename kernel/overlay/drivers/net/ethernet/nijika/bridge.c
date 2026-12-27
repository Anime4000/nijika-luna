// SPDX-License-Identifier: GPL-2.0-only
// SPDX-FileCopyrightText: 2026 Anime4000, ryukura (https://github.com/ryukora)
/*
 * The bridge: takes the whole list of omcid, compares it with what is in the hardware and
 * writes the differences. Facts: docs/hw/bridge.md.
 */
#include <linux/errno.h>
#include <linux/init.h>
#include <linux/kernel.h>
#include <linux/mutex.h>
#include <linux/proc_fs.h>
#include <linux/seq_file.h>
#include <linux/slab.h>
#include <linux/string.h>

#include "bridge.h"
#include "switch.h"
#include "switch_dal.h"

#define PORT_HOST	0U
#define PORT_PON	2U
#define PORT_CPU	3U
/* Where a frame of the PON port may go, one bit for each port: switch.md */
#define ISOLATION_2_3	0x27004U
/* The CPU port has 7 sub-ports. Its frames come only when they are open too */
#define PON_TO_CPU	(1U << PORT_CPU | 0x7fU << 4)
#define VLAN_SUB_PORTS	(0x7fU << 11)
#define MEMBERS		(1U << PORT_HOST | 1U << PORT_PON)
#define QUEUE_COUNT	(2 * NJ_SW_PONQ_GROUP_QUEUES)
#define NO_QUEUE	0xff
#define TYPE_ETHERNET	2
#define TYPE_MULTICAST	3
#define ROWS		(NJ_SW_CF_LAST_ROW + 1)
/* Always kept for the search, so its start and end move no other rule */
#define SCAN_ROW	NJ_SW_CF_FIRST_ROW

struct image {		/* what is in the hardware, or should be */
	struct { u8 used, tcont; u16 weight; } queue[QUEUE_COUNT];
	struct { u16 gem; u8 queue; } up[NJ_BRIDGE_UP];		/* NO_QUEUE: off */
	struct { u16 gem; u8 type; } down[NJ_BRIDGE_DOWN];
	struct nj_sw_cf_entry row[ROWS];
	struct { u32 vid, val; } vlan[NJ_BRIDGE_RULES + 2];
	u32 vlan_other;		/* the value of each row that is not in the list */
	u16 cpu_vlan;
	u16 scan_vlan;
	u8 vlans;
	u8 scan_up;		/* NO_QUEUE: its flow is off */
	u8 cpu_up;		/* NO_QUEUE: its flow is off */
	u8 cpu_ctl;		/* flow for LCP, login and discovery */
};

static DEFINE_MUTEX(bridge_lock);	/* all below, and the table engine of the switch */
static struct image *have, *want;
static u32 mac_seen;
static bool started, broken;
static u32 calls, changes, waiting;

/* For l34.c, which uses the same table engine */
void nj_bridge_lock(void) { mutex_lock(&bridge_lock); }
void nj_bridge_unlock(void) { mutex_unlock(&bridge_lock); }

static bool vid_ok(int vid) { return vid >= 0 && vid <= 4094; }

static int check(const struct nj_bridge *b)
{
	unsigned int i;

	if (b->queues > NJ_BRIDGE_QUEUES || b->ups > NJ_BRIDGE_UP ||
	    b->downs > NJ_BRIDGE_DOWN || b->rules > NJ_BRIDGE_RULES)
		return -EINVAL;
	for (i = 0; i < b->queues; i++)
		if (b->queue[i].weight > NJ_SW_PONQ_WEIGHT_MAX)
			return -EINVAL;
	for (i = 0; i < b->ups; i++)
		if (b->up[i].gem > 0xfff || b->up[i].queue >= b->queues)
			return -EINVAL;
	for (i = 0; i < b->downs; i++)
		if (b->down[i].gem > 0xfff)
			return -EINVAL;
	if (b->cpu_vlan > 4094 || (b->cpu_vlan && b->cpu_up >= b->ups))
		return -EINVAL;
	if (b->scan_vlan > 4094 || (b->scan_vlan && (b->scan_up >= b->ups || b->scan_vlan == b->cpu_vlan)))
		return -EINVAL;
	for (i = 0; i < b->rules; i++) {
		const struct nj_rule *r = &b->rule[i];

		if (r->vid < -1 || r->vid > 4095 || r->pri < -1 || r->pri > 7 ||
		    r->stag > NJ_TAG_ANY || r->ctag > NJ_TAG_ANY ||
		    r->c_op > NJ_OP_REMOVE || r->s_op > NJ_OP_REMOVE ||
		    (!r->down && r->up >= b->ups && r->up != NJ_NO_FLOW))
			return -EINVAL;
		if (r->c_op == NJ_OP_SET && (!vid_ok(r->c_vid) || r->c_pri < -1 || r->c_pri > 7))
			return -EINVAL;
		if (r->s_op == NJ_OP_SET && (!vid_ok(r->s_vid) || r->s_pri < 0 || r->s_pri > 7))
			return -EINVAL;
		/* The EtherType is known only for frames without a tag */
		if (r->ethertype && (r->stag != NJ_TAG_NO || r->ctag != NJ_TAG_NO || r->by_stag))
			return -EINVAL;
	}
	return 0;
}

static void match_bit(struct nj_sw_cf_entry *e, u32 bit, u8 tag)
{
	if (tag == NJ_TAG_YES)
		e->rule[1] |= bit;
	else if (tag == NJ_TAG_NO)
		e->mask[1] |= bit;
}

/* rule has the bits that must be 1, mask those that must be 0 */
static void match_field(struct nj_sw_cf_entry *e, u32 field, u32 val)
{
	e->rule[1] |= val & field;
	e->mask[1] |= ~val & field;
}

static void encode(const struct nj_rule *r, struct nj_sw_cf_entry *e)
{
	memset(e, 0, sizeof(*e));
	e->used = 1;
	e->is_us = !r->down;
	e->tmpl = !!r->by_stag;
	match_field(e, NJ_SW_CF_W1_DS, r->down ? NJ_SW_CF_W1_DS : 0);
	if (!r->down)
		match_field(e, NJ_SW_CF_W1_UNI_MASK, PORT_HOST);
	if (r->vid >= 0)
		match_field(e, NJ_SW_CF_W1_VID_MASK, (u32)r->vid << NJ_SW_CF_W1_VID_SHIFT);
	if (r->pri >= 0)
		match_field(e, NJ_SW_CF_W1_PRI_MASK, (u32)r->pri << NJ_SW_CF_W1_PRI_SHIFT);
	match_bit(e, NJ_SW_CF_W1_STAG, r->stag);
	match_bit(e, NJ_SW_CF_W1_CTAG, r->ctag);
	if (r->ethertype) {
		e->rule[0] |= r->ethertype;
		e->mask[0] |= ~r->ethertype & NJ_SW_CF_W0_ET_MASK;
	}

	switch (r->c_op) {
	case NJ_OP_KEEP:
		e->action[1] = NJ_SW_CF_CACT_TRANSPARENT << NJ_SW_CF_A1_CACT_SHIFT;
		break;
	case NJ_OP_SET:
		e->action[1] = NJ_SW_CF_CACT_ADD << NJ_SW_CF_A1_CACT_SHIFT |
			       1U << NJ_SW_CF_A1_CVID_ACT_SHIFT |
			       (u32)r->c_vid << NJ_SW_CF_A1_C_VID_SHIFT;
		if (r->c_pri >= 0)
			e->action[1] |= 1U << NJ_SW_CF_A1_CPRI_ACT_SHIFT |
					(u32)r->c_pri << NJ_SW_CF_A1_C_PRI_SHIFT;
		break;
	case NJ_OP_REMOVE:
		e->action[1] = NJ_SW_CF_CACT_DEL << NJ_SW_CF_A1_CACT_SHIFT;
		break;
	}
	switch (r->s_op) {
	case NJ_OP_KEEP:
		e->action[2] = NJ_SW_CF_CSACT_TRANSPARENT;
		break;
	case NJ_OP_SET:
		e->action[2] = NJ_SW_CF_CSACT_ADD | 1U << NJ_SW_CF_A2_CSVID_ACT_SHIFT |
			       1U << NJ_SW_CF_A2_CSPRI_ACT_SHIFT |
			       (u32)r->s_vid << NJ_SW_CF_A2_CS_VID_SHIFT |
			       (u32)r->s_pri << NJ_SW_CF_A2_CS_PRI_SHIFT;
		break;
	case NJ_OP_REMOVE:
		e->action[2] = NJ_SW_CF_CSACT_DEL;
		break;
	}
	if (r->down) {
		e->action[1] |= NJ_SW_CF_DS_UNI_ACT_FWD >> 1;
		e->action[2] |= (NJ_SW_CF_DS_UNI_ACT_FWD & 1U) << 31 |
				(1U << PORT_HOST) << NJ_SW_CF_A2_DS_PMSK_SHIFT;
	} else if (r->up != NJ_NO_FLOW) {	/* the MAC drops a frame without a flow */
		e->action[2] |= NJ_SW_CF_A2_US_SID_ACT |
				(u32)r->up << NJ_SW_CF_A2_US_FLOW_SHIFT;
	}
}

/* The host port and the PON port into the row of each VID that a rule names */
static void add_vlan(struct image *w, const struct nj_rule *r)
{
	u32 val = NJ_SW_VLAN_ROW(MEMBERS, 0);
	unsigned int i;

	if (r->ctag == NJ_TAG_NO || r->by_stag || (!r->down && r->up == NJ_NO_FLOW))
		return;
	if (r->vid < 0) {
		w->vlan_other = val;
		return;
	}
	if (r->vid < 2 || r->vid > (int)NJ_SW_VLAN_LAST_ROW)
		return;
	if (r->down && r->c_op == NJ_OP_REMOVE)
		val = NJ_SW_VLAN_ROW(MEMBERS, 1U << PORT_HOST);
	for (i = 0; i < w->vlans; i++)
		if (w->vlan[i].vid == (u32)r->vid) {
			w->vlan[i].val |= val;
			return;
		}
	w->vlan[w->vlans].vid = (u32)r->vid;
	w->vlan[w->vlans++].val = val;
}

/* The VLAN of the PPPoE client: from the PON to the CPU, with its tag, and to no other port.
 * The host port does not get into it: its frames have no flow. Frames without a tag are those
 * of the router behind this unit, so the PON has no part in them: a DHCP server there would
 * answer the router too. Tagged frames of the other VLANs stay in the bridge.
 */
static unsigned int add_cpu(const struct nj_bridge *b, struct image *w, unsigned int row)
{
	struct nj_rule r = {
		.down = 1, .stag = NJ_TAG_NO, .ctag = NJ_TAG_YES, .vid = (s16)b->cpu_vlan, .pri = -1,
	};
	struct nj_sw_cf_entry *e = &w->row[row];

	encode(&r, e);
	e->action[2] &= ~(0xfU << NJ_SW_CF_A2_DS_PMSK_SHIFT);
	e->action[2] |= (1U << PORT_CPU) << NJ_SW_CF_A2_DS_PMSK_SHIFT;
	r.down = 0;
	r.up = NJ_NO_FLOW;
	encode(&r, &w->row[row + 1]);
	r.ctag = NJ_TAG_NO;
	r.vid = -1;
	encode(&r, &w->row[row + 2]);
	r.down = 1;
	e = &w->row[row + 3];
	encode(&r, e);
	e->action[2] &= ~(0xfU << NJ_SW_CF_A2_DS_PMSK_SHIFT);	/* to no port */
	w->vlan[w->vlans].vid = b->cpu_vlan;
	w->vlan[w->vlans++].val = NJ_SW_VLAN_ROW(MEMBERS | 1U << PORT_CPU, 0) |
				  VLAN_SUB_PORTS;
	w->cpu_vlan = b->cpu_vlan;
	w->cpu_up = w->up[b->cpu_up].queue == NO_QUEUE ? NO_QUEUE : (u8)b->cpu_up;
	return row + 4;
}

/* The VLAN of a search: to the CPU, and to the host port as well when the rules give it the frame as
 * it is. Else the host port waits for the second or two of the search.
 */
static void add_scan(const struct nj_bridge *b, struct image *w)
{
	struct nj_rule r = {
		.down = 1, .stag = NJ_TAG_NO, .ctag = NJ_TAG_YES, .vid = (s16)b->scan_vlan, .pri = -1,
	};
	u32 ports = 1U << PORT_CPU, val = NJ_SW_VLAN_ROW(MEMBERS | 1U << PORT_CPU, 0) | VLAN_SUB_PORTS;
	struct nj_sw_cf_entry *e = &w->row[SCAN_ROW];
	unsigned int i;

	for (i = 0; i < b->rules; i++) {
		const struct nj_rule *o = &b->rule[i];

		if (!o->down || o->by_stag || o->stag == NJ_TAG_YES || o->ctag == NJ_TAG_NO ||
		    (o->vid >= 0 && o->vid != (s16)b->scan_vlan))
			continue;
		if (o->c_op == NJ_OP_KEEP && o->s_op == NJ_OP_KEEP && o->pri < 0)
			ports |= 1U << PORT_HOST;
		break;
	}
	encode(&r, e);
	e->action[2] &= ~(0xfU << NJ_SW_CF_A2_DS_PMSK_SHIFT);
	e->action[2] |= ports << NJ_SW_CF_A2_DS_PMSK_SHIFT;
	for (i = 0; i < w->vlans && w->vlan[i].vid != b->scan_vlan; i++)
		;
	if (i == w->vlans)
		w->vlan[w->vlans++].vid = b->scan_vlan;
	w->vlan[i].val |= val;
	w->scan_vlan = b->scan_vlan;
	w->scan_up = w->up[b->scan_up].queue == NO_QUEUE ? NO_QUEUE : (u8)b->scan_up;
}

/* The session ends when the server gets no LCP. So LCP has a queue of its own in the T-CONT of
 * the data, the last strict one, which goes first. It is the last flow, on the same GEM port.
 */
static void add_control(const struct nj_bridge *b, struct image *w, unsigned int next[2])
{
	u8 data = w->up[b->cpu_up].queue, last = NJ_BRIDGE_UP - 1;
	unsigned int group, q;

	w->cpu_ctl = (u8)b->cpu_up;
	if (data == NO_QUEUE || b->ups == NJ_BRIDGE_UP)
		return;
	group = data / NJ_SW_PONQ_GROUP_QUEUES;
	if (next[group] == NJ_SW_PONQ_GROUP_QUEUES)
		return;
	q = group * NJ_SW_PONQ_GROUP_QUEUES + next[group]++;
	w->queue[q].used = 1;
	w->queue[q].tcont = w->queue[data].tcont;
	w->up[last].gem = b->up[b->cpu_up].gem;
	w->up[last].queue = (u8)q;
	w->cpu_ctl = last;
}

/* The list as the hardware would hold it. The number of queues that wait, or an error. */
static int plan(const struct nj_bridge *b, struct image *w)
{
	unsigned int next[2] = { 0, 0 }, row = SCAN_ROW + 1, i, j, group;
	u32 layout1 = nj_sw_cf_layout1_row();
	u8 number[NJ_BRIDGE_QUEUES];
	int tcont, missing = 0;

	memset(w, 0, sizeof(*w));
	memset(number, NO_QUEUE, sizeof(number));
	for (i = 0; i < b->queues; i++) {
		tcont = nj_gpon_tcont(b->queue[i].alloc_id);
		if (tcont < 0 || tcont >= (int)NJ_SW_PONQ_TCONTS) {
			missing++;
			continue;
		}
		group = (unsigned int)tcont / NJ_SW_PONQ_GROUP_TCONTS;
		if (next[group] == NJ_SW_PONQ_GROUP_QUEUES)
			return -ENOSPC;
		j = group * NJ_SW_PONQ_GROUP_QUEUES + next[group]++;
		number[i] = (u8)j;
		w->queue[j].used = 1;
		w->queue[j].tcont = (u8)tcont;
		w->queue[j].weight = b->queue[i].weight;
	}
	for (i = 0; i < NJ_BRIDGE_UP; i++) {
		w->up[i].queue = i < b->ups ? number[b->up[i].queue] : NO_QUEUE;
		if (w->up[i].queue != NO_QUEUE)
			w->up[i].gem = b->up[i].gem;
	}
	if (b->cpu_vlan)
		add_control(b, w, next);
	for (i = 0; i < b->downs; i++) {
		w->down[i].gem = b->down[i].gem;
		w->down[i].type = b->down[i].multicast ? TYPE_MULTICAST : TYPE_ETHERNET;
	}
	if (b->cpu_vlan)
		row = add_cpu(b, w, row);
	for (i = 0; i < b->rules; i++) {
		const struct nj_rule *r = &b->rule[i];

		if (r->ethertype && row < layout1)
			row = layout1;
		if (row > NJ_SW_CF_LAST_ROW || (r->by_stag && row >= layout1))
			return -ENOSPC;
		add_vlan(w, r);
		/* A flow that is off would lose the frame, a rule after it may not */
		if (!r->down && r->up != NJ_NO_FLOW && w->up[r->up].queue == NO_QUEUE)
			continue;
		encode(r, &w->row[row++]);
	}
	if (b->scan_vlan)
		add_scan(b, w);
	return missing;
}

static u32 vlan_val(const struct image *m, u32 vid)
{
	unsigned int i;

	for (i = 0; i < m->vlans; i++)
		if (m->vlan[i].vid == vid)
			return m->vlan[i].val | m->vlan_other;
	return m->vlan_other;
}

static bool same_vlans(void)
{
	return have->vlans == want->vlans && have->vlan_other == want->vlan_other &&
	       !memcmp(have->vlan, want->vlan, sizeof(have->vlan));
}

static bool up_moved(unsigned int i)
{
	u8 q = have->up[i].queue;

	return memcmp(&have->up[i], &want->up[i], sizeof(have->up[i])) ||
	       (q != NO_QUEUE && memcmp(&have->queue[q], &want->queue[q], sizeof(have->queue[q])));
}

static bool session_open(const struct image *m) { return m->cpu_vlan && m->cpu_up != NO_QUEUE; }
static bool scan_open(const struct image *m) { return m->scan_vlan && m->scan_up != NO_QUEUE; }

/* The way from the PON to the CPU is open only for the VLAN of the PPPoE client and that of a search.
 * Closed first, opened last: rules, isolation and ponnet.c each keep the others out alone. A
 * search does not touch the role of the client, which would end its routes in the switch.
 */
static void cpu_way(const struct image *m, bool client, bool scan)
{
	bool session = session_open(m), search = scan_open(m);

	if (client && !session)
		nj_ponnet_role(0, 0, 0);
	if (scan && !search)
		nj_ponnet_scan(0, 0);
	nj_switch_update(ISOLATION_2_3, PON_TO_CPU, session || search ? PON_TO_CPU : 0);
	if (client && session)
		nj_ponnet_role(m->cpu_vlan, m->cpu_up, m->cpu_ctl);
	if (scan && search)
		nj_ponnet_scan(m->scan_vlan, m->scan_up);
}

/* First off with the old flows and queues, then the new ones, then the rules that use them */
static int apply(void)
{
	bool cpu_moved = have->cpu_vlan != want->cpu_vlan || have->cpu_up != want->cpu_up ||
			 have->cpu_ctl != want->cpu_ctl;
	bool scan_moved = have->scan_vlan != want->scan_vlan || have->scan_up != want->scan_up;
	unsigned int i, flows = 0;
	int rc = 0;

	if (scan_moved)
		nj_ponnet_scan(0, 0);
	if (cpu_moved)
		nj_ponnet_role(0, 0, 0);
	if ((cpu_moved || !session_open(have)) && (scan_moved || !scan_open(have)))
		nj_switch_update(ISOLATION_2_3, PON_TO_CPU, 0);

	for (i = 0; i < NJ_BRIDGE_UP; i++)
		if (have->up[i].queue != NO_QUEUE && up_moved(i)) {
			nj_sw_ponq_sidvalid_set(i, false);
			nj_sw_ponq_us_gem_set(i, 0);
		}
	for (i = 0; i < QUEUE_COUNT; i++)
		if (have->queue[i].used &&
		    memcmp(&have->queue[i], &want->queue[i], sizeof(have->queue[i])))
			nj_sw_ponq_queue_del(have->queue[i].tcont,
					     i % NJ_SW_PONQ_GROUP_QUEUES, i);
	for (i = 0; i < QUEUE_COUNT; i++)
		if (want->queue[i].used &&
		    memcmp(&have->queue[i], &want->queue[i], sizeof(have->queue[i])))
			nj_sw_ponq_queue_add(want->queue[i].tcont, i % NJ_SW_PONQ_GROUP_QUEUES, i,
					     want->queue[i].weight > 0,
					     want->queue[i].weight ? want->queue[i].weight : 1,
					     0, NJ_SW_PONQ_RATE_MAX);
	for (i = 0; i < NJ_BRIDGE_UP; i++)
		flows += want->up[i].queue != NO_QUEUE;
	for (i = 0; i < NJ_BRIDGE_UP; i++)
		if (want->up[i].queue != NO_QUEUE && (have->up[i].queue == NO_QUEUE || up_moved(i))) {
			nj_sw_ponq_us_gem_set(i, want->up[i].gem);
			nj_sw_ponq_glb_th_set(flows);
			nj_sw_ponq_sid2qid_set(i, want->up[i].queue);
			nj_sw_ponq_sidvalid_set(i, true);
		}

	/* A GEM port must not be in the table twice, so the old ones go first */
	for (i = 0; i < NJ_BRIDGE_DOWN; i++)
		if (have->down[i].type && memcmp(&have->down[i], &want->down[i], sizeof(have->down[i])))
			rc = rc ?: nj_gpon_data_port(i, 0, 0);
	for (i = 0; i < NJ_BRIDGE_DOWN; i++)
		if (want->down[i].type && memcmp(&have->down[i], &want->down[i], sizeof(have->down[i])))
			rc = rc ?: nj_gpon_data_port(i, want->down[i].gem, want->down[i].type);

	if (!same_vlans())
		for (i = 2; !rc && i <= NJ_SW_VLAN_LAST_ROW; i++)
			if (vlan_val(have, i) != vlan_val(want, i))
				rc = nj_sw_vlan_row_set(i, vlan_val(want, i));
	for (i = NJ_SW_CF_FIRST_ROW; !rc && i < ROWS; i++) {
		struct nj_sw_cf_entry *o = &have->row[i], *n = &want->row[i];

		if (!memcmp(o, n, sizeof(*o)))
			continue;
		/* The other direction has the action in the same place: off first */
		if (o->used && (!n->used || o->is_us != n->is_us))
			rc = nj_sw_cf_del(i, o->is_us);
		if (!rc && n->used)
			rc = nj_sw_cf_write(i, n, !o->used);
	}
	if (!rc && (cpu_moved || scan_moved))
		cpu_way(want, cpu_moved, scan_moved);
	return rc;
}

int nj_bridge_set(const struct nj_bridge *b)
{
	unsigned int i;
	u32 mac;
	int rc, missing;

	if (!nj_switch_ready())
		return -ENODEV;
	rc = check(b);
	if (rc)
		return rc;
	mutex_lock(&bridge_lock);
	calls++;
	rc = -EAGAIN;
	mac = nj_gpon_ready();
	if (!mac)
		goto out;
	rc = -ENOMEM;
	if (!have) {
		have = kzalloc(sizeof(*have), GFP_KERNEL);
		want = kzalloc(sizeof(*want), GFP_KERNEL);
		for (i = 0; have && i < NJ_BRIDGE_UP; i++)
			have->up[i].queue = NO_QUEUE;
	}
	if (!have || !want) {
		kfree(have);
		kfree(want);
		have = want = NULL;
		goto out;
	}
	if (!started) {
		rc = nj_sw_cf_start();
		if (rc)
			goto out;
		started = true;
	}
	if (mac != mac_seen) {	/* the MAC lost its GEM ports, the switch kept its rules */
		memset(have->down, 0, sizeof(have->down));
		for (i = 0; i < NJ_BRIDGE_UP; i++)
			if (have->up[i].queue != NO_QUEUE)
				have->up[i].gem = 0xffff;
		mac_seen = mac;
	}
	missing = plan(b, want);
	rc = missing;
	if (missing < 0)
		goto out;
	waiting = missing;
	if (broken || memcmp(have, want, sizeof(*have))) {
		rc = apply();
		/* After an error the content is not known: all of it is written the next time */
		broken = rc < 0;
		if (rc) {
			pr_err_ratelimited("nijika-bridge: not written completely (%d)\n", rc);
			memset(have->down, 0xff, sizeof(have->down));
			memset(have->row, 0xff, sizeof(have->row));
			have->vlan_other = 0xff;
			have->cpu_vlan = 0xffff;
			have->scan_vlan = 0xffff;
			goto out;
		}
		swap(have, want);
		changes++;
		pr_info("nijika-bridge: %u queues, %u flows up, %u GEM ports down, %u rules, %d wait\n",
			b->queues, b->ups, b->downs, b->rules, missing);
		rc = missing;
	}
out:
	mutex_unlock(&bridge_lock);
	return rc;
}

static int bridge_show(struct seq_file *s, void *v)
{
	unsigned int i;

	mutex_lock(&bridge_lock);
	seq_printf(s, "calls %u\nchanges %u\nqueues_waiting %u\n", calls, changes, waiting);
	if (have) {
		for (i = 0; i < QUEUE_COUNT; i++)
			if (have->queue[i].used)
				seq_printf(s, "queue %u tcont %u weight %u\n", i,
					   have->queue[i].tcont, have->queue[i].weight);
		for (i = 0; i < NJ_BRIDGE_UP; i++)
			if (have->up[i].queue != NO_QUEUE)
				seq_printf(s, "up %u gem %u queue %u\n", i, have->up[i].gem,
					   have->up[i].queue);
		for (i = 0; i < NJ_BRIDGE_DOWN; i++)
			if (have->down[i].type)
				seq_printf(s, "down %u gem %u type %u\n", i, have->down[i].gem,
					   have->down[i].type);
		for (i = 0; i < ROWS; i++)
			if (have->row[i].used)
				seq_printf(s, "row %u %s %08x %08x %08x %08x %08x %08x\n", i,
					   have->row[i].is_us ? "up" : "down",
					   have->row[i].rule[0], have->row[i].rule[1],
					   have->row[i].mask[0], have->row[i].mask[1],
					   have->row[i].action[1], have->row[i].action[2]);
		seq_printf(s, "cpu_vlan %u flow %u control %u\nvlan_other 0x%x\n", have->cpu_vlan,
			   have->cpu_up, have->cpu_ctl, have->vlan_other);
		for (i = 0; i < have->vlans; i++)
			seq_printf(s, "vlan %u 0x%x\n", have->vlan[i].vid, have->vlan[i].val);
	}
	mutex_unlock(&bridge_lock);
	return 0;
}

static int __init bridge_init(void)
{
	proc_create_single("nijika_bridge", 0444, NULL, bridge_show);
	return 0;
}
device_initcall(bridge_init);
