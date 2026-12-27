/* SPDX-License-Identifier: GPL-2.0-only WITH Linux-syscall-note */
/* SPDX-FileCopyrightText: 2026 Anime4000, ryukura (https://github.com/ryukora) */
/*
 * The bridge between the host port and the PON, as omcid wants it: one list with all of it.
 * An ioctl of /dev/nijika_omci. docs/hw/bridge.md
 */
#ifndef _UAPI_LINUX_NIJIKA_BRIDGE_H
#define _UAPI_LINUX_NIJIKA_BRIDGE_H

#include <linux/ioctl.h>
#include <linux/types.h>

#define NJ_BRIDGE_QUEUES	32
#define NJ_BRIDGE_UP		32
#define NJ_BRIDGE_DOWN		64
#define NJ_BRIDGE_RULES		120

struct nj_queue {	/* the order in a T-CONT: the last strict one goes first */
	__u16 alloc_id;
	__u16 weight;	/* 0: strict */
};
struct nj_up {
	__u16 gem;
	__u16 queue;	/* index */
};
struct nj_down {
	__u16 gem;
	__u16 multicast;
};

enum { NJ_TAG_NO, NJ_TAG_YES, NJ_TAG_ANY };
#define NJ_NO_FLOW 0xff
enum { NJ_OP_KEEP, NJ_OP_SET, NJ_OP_REMOVE };
struct nj_rule {	/* the first one that matches counts */
	__u8 down;	/* from the PON to the host port */
	__u8 stag, ctag;	/* NJ_TAG_ */
	__u8 by_stag;	/* vid and pri are those of the S-tag */
	__s16 vid;	/* -1: any */
	__s8 pri;	/* -1: any */
	__u8 up;	/* index of the flow, when not down. NJ_NO_FLOW: the frame is lost */
	__u16 ethertype;	/* 0: any */
	__u8 c_op, s_op;	/* NJ_OP_ */
	__s16 c_vid, s_vid;	/* for NJ_OP_SET */
	__s8 c_pri, s_pri;	/* -1: as it was, C-tag only */
	__u8 zero[2];
};

struct nj_bridge {
	__u16 queues, ups, downs, rules;
	/* PPPoE on this unit, 0 is off: frames of this VLAN from the PON go to the CPU and not
	 * to the host port, before all rules. What the CPU sends goes on this upstream flow.
	 */
	__u16 cpu_vlan, cpu_up;
	/* A search for PPPoE servers on another VLAN, 0 is off: its frames from the PON go to the CPU
	 * too, which takes only discovery for its own address. The rules of the host port stay.
	 */
	__u16 scan_vlan, scan_up;
	struct nj_queue queue[NJ_BRIDGE_QUEUES];
	struct nj_up up[NJ_BRIDGE_UP];
	struct nj_down down[NJ_BRIDGE_DOWN];
	struct nj_rule rule[NJ_BRIDGE_RULES];
};

/* Makes the hardware like the list. The result is the number of queues whose Alloc-ID the
 * OLT did not assign yet: their flows are off, so call it again later. EAGAIN: not in O5.
 */
#define NJ_BRIDGE_SET	_IOW('J', 1, struct nj_bridge)

#endif
