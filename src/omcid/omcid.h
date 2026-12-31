/* SPDX-License-Identifier: GPL-2.0-only */
/* SPDX-FileCopyrightText: 2026 Anime4000, ryukura (https://github.com/ryukora) */
/*
 * omcid: the ONU side of OMCI. ITU-T G.988.
 *
 * me.c   the classes and their attributes       mib.c  the instances and their values
 * msg.c  the messages                           onu.c  what this ONU is and has
 * plan.c the bridge that the MIB describes       image.c an image that the OLT sends
 * main.c the device, the log, the replay for tests
 */
#ifndef OMCID_H
#define OMCID_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <linux/nijika_bridge.h>

typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;

static inline u16 get16(const u8 *p) { return (u16)(p[0] << 8 | p[1]); }
static inline u32 get32(const u8 *p) { return (u32)get16(p) << 16 | get16(p + 2); }
static inline void put16(u8 *p, u16 v) { p[0] = v >> 8; p[1] = (u8)v; }
static inline void put32(u8 *p, u32 v) { put16(p, v >> 16); put16(p + 2, (u16)v); }

/* ---- me.c ---- */
enum { ATTRS = 16 };
enum { A_READ = 1, A_WRITE = 2, A_CREATE = 4, A_TABLE = 8 };	/* what the OLT may do */
enum maker { BY_ONU, BY_OLT, BY_PARENT };	/* BY_PARENT: comes and goes with another one */

struct class {
	u16 id;
	enum maker by;
	const char *name;
	const char *text;	/* the attributes, see me.c */
	/* Private classes only: ONU-G vendor, instances after a reset, their values */
	const char *vendor, *ids, *values;
	/* filled by classes_init() */
	u8 attrs, size[ATTRS + 1], flags[ATTRS + 1];
	u16 at[ATTRS + 1], bytes;
};
void classes_init(void);
struct class *class_next(const struct class *c);	/* NULL: the first. Those of this ONT only */
struct class *class_find(u16 id);
#define ATTR_BIT(a) ((u16)(0x8000u >> ((a) - 1)))

/* ---- mib.c ---- */
struct row {		/* of a table attribute */
	struct row *next;
	u8 attr;
	u8 data[];
};
struct me {
	struct me *next;
	const struct class *class;
	u16 id, olt;		/* olt: the attributes that a Set of the OLT wrote */
	struct row *rows;
	u8 val[];
};
extern struct me *mib;	/* sorted by class and instance */
struct me *mib_find(u16 class, u16 id);
struct me *mib_add(u16 class, u16 id);	/* also the entities that come with it */
void mib_delete(struct me *me);
void mib_clear(void);
u8 *mib_val(struct me *me, int attr);
void mib_set(struct me *me, int attr, const void *data);
void mib_num(struct me *me, int attr, u32 value);	/* an attribute of 1, 2 or 4 bytes */
void mib_text(struct me *me, int attr, const char *text);
/* A row as the OLT sends it: adds, replaces or removes. False: no room, or a bad row */
bool mib_row_set(struct me *me, int attr, const u8 *data);
size_t mib_table(const struct me *me, int attr, u8 *to, size_t room);	/* the size needed */

/* ---- onu.c ---- */
struct ont {		/* one line of presets/ont.tsv */
	u8 id;
	const char *name, *vendor, *model, *hw, *sw1, *sw2;
	u16 product;
	u8 traffic, omcc, phones, hgu, lan;
	const char *label, *isp;	/* for the web pages */
};
extern const struct ont onts[];
extern const struct ont *ont;
/* What a Reboot of the OLT and an image of it get */
extern enum reboot_answer { REBOOT_REFUSED, REBOOT_DONE, REBOOT_ANSWERED } reboot_answer;
extern bool image_refused;
extern bool private_classes;		/* false: the ONT has none of its vendor */
extern u16 veip_id;			/* slot and port 1 */
bool onu_setup(const char *settings);	/* false: the settings name no known ONT */
void onu_pppoe_vlan(const char *settings);
void onu_build(void);			/* the entities of the ONU, after a MIB reset */
/* What the OLT is. A Huawei ONT shows most of its private classes to a Huawei OLT only */
void onu_olt_set(const struct me *me);	/* after a Set by the OLT */
bool onu_hidden(const struct class *c);	/* not in an upload */
void onu_refresh(struct me *me);	/* the values that change by themselves */
struct optics { int temp_mc, supply_uv, bias_ua, tx_nw, rx_nw; };
bool onu_optics(struct optics *o);
int db500(u32 value);			/* 10 log10(value) in steps of 0.002 dB */
extern const char *proc_dir;		/* /proc, another one for tests */

/* The Alloc-IDs that the OLT assigned by PLOAM, in their order */
int onu_alloc_ids(u16 *to, int room);

/* ---- plan.c ---- */
extern u16 scan_vlan;	/* a search for PPPoE servers, 0: none */
extern u16 pppoe_vlan;	/* the PPPoE client of this unit has it, 0: none */
/* What a user can turn, read at the start and again with SIGHUP */
void onu_options(const char *settings);
extern bool fake_ok;	/* success for a class that is not known */
extern struct vlan_mark { u16 vid; u8 pri; } vlan_marks[8];	/* priority of a VLAN on its way up */
extern int vlan_mark_count;
extern struct filter_op { u16 id; u8 op; } filter_ops[12];	/* class 84: another operation than that of the OLT */
extern int filter_op_count;
extern int uni_port;	/* the LAN port that is the host port, 0: the first one with a service */
extern bool uni_lock;	/* a PPTP that the OLT locks has no service */
extern bool alloc_ploam;	/* a T-CONT that the OLT never set reports its Alloc-ID of PLOAM */
void tcont_report(struct me *m, int attr, u8 *value);	/* of a Get or an upload, not in the MIB */
extern bool pptp_first;	/* of PPTP and VEIP, when both have a rule for a frame */
bool plan_make(struct nj_bridge *b);
void plan_print(FILE *f, const struct nj_bridge *b);

/* ---- msg.c ---- */
enum { OMCI_LEN = 48, OMCI_MAX = 1500 };	/* baseline, extended with its header and CRC */
typedef void send_fn(const u8 *msg, size_t len);
void omci_input(const u8 *msg, size_t len, send_fn *send);
void omci_finish(u8 *msg);		/* baseline: trailer and CRC */
size_t omci_finish_ext(u8 *msg, size_t content);	/* length and CRC. The size of the message */
u32 crc32_be(u32 crc, const u8 *p, size_t n);
void omci_stats(FILE *f);		/* what the OLT asked, and the classes that are not known */
extern u32 omci_dropped;		/* wrong length, format or CRC */
extern u32 mib_changes;			/* counts each accepted Create, Set, Delete and reset */

/* ---- image.c: the image of the OLT, a copy in RAM for the user ---- */
void image_init(void);
void image_begin(u32 bytes);
void image_data(const u8 *p, size_t n);
void image_finish(bool right, u32 crc);
void image_stop(void);

/* ---- main.c ---- */
void note(const char *format, ...) __attribute__((format(printf, 1, 2)));
void onu_reboot(void);
#endif
