// SPDX-License-Identifier: GPL-2.0-only
// SPDX-FileCopyrightText: 2026 Anime4000, ryukura (https://github.com/ryukora)
/*
 * What this ONU is and has: the identity from the settings, and the entities that exist
 * after a MIB reset. docs/hw/omci.md has the reason for values that are not zero.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "omcid.h"

const struct ont onts[] = {
#include "presets.h"
	{ 0 }
};
static char loid[25], loid_password[13];
static enum { OLT_NEW, OLT_HUAWEI, OLT_OTHER } olt;
static bool olt_fixed;
bool fake_ok = true;
struct filter_op filter_ops[12];
struct vlan_mark vlan_marks[8];
int vlan_mark_count;
int filter_op_count;
static bool olt_seen;		/* by its messages, not from the last start */
#define OLT_FILE "/etc/config/nijika/olt"
const struct ont *ont = onts;
const char *proc_dir = "/proc";
enum reboot_answer reboot_answer;
bool image_refused, private_classes = true;
u16 veip_id = 0x0601;
static u16 pots_slot = 0x0200;

/* Numbers of entities: slot in the high byte, port in the low one */
enum { SLOT_LAN = 0x0100, ANI = 0x8001, TCONTS = 16, QUEUES = 8 };

/* The value of a key in a file of lines "key<separator>value" */
static bool look_up(const char *file, const char *key, char separator, char *value, size_t room)
{
	size_t n = strlen(key);
	bool found = false;
	char line[256];
	FILE *f = fopen(file, "r");

	if (!f)
		return false;
	while (!found && fgets(line, sizeof(line), f)) {
		if (strncmp(line, key, n) || line[n] != separator)
			continue;
		line[strcspn(line, "\r\n")] = 0;
		snprintf(value, room, "%s", line + n + 1);
		found = true;
	}
	fclose(f);
	return found;
}

static bool proc(const char *name, const char *key, char *value, size_t room)
{
	char file[128];

	snprintf(file, sizeof(file), "%s/%s", proc_dir, name);
	return look_up(file, key, ' ', value, room);
}

/* The VLAN of the PPPoE client, and the one of a search for servers beside it */
void onu_pppoe_vlan(const char *settings)
{
	char v[64], file[128] = "/var/run/nijika/scan_vlan";
	int n = 0;

	if (strcmp(proc_dir, "/proc"))	/* a test */
		snprintf(file, sizeof(file), "%s/scan_vlan", proc_dir);
	if (look_up(file, "VLAN", '=', v, sizeof(v)))
		n = atoi(v);
	scan_vlan = n > 0 && n < 4095 ? (u16)n : 0;
	n = 0;
	if (look_up(settings, "HALF_BRIDGE", '=', v, sizeof(v)) && !strcmp(v, "on") &&
		 look_up(settings, "PPPOE_VLAN", '=', v, sizeof(v)))
		n = atoi(v);
	pppoe_vlan = n > 0 && n < 4095 ? (u16)n : 0;
}

/* ONT_PRESET=custom: each value from the settings, one that is not there from the default ONT */
static const struct ont *custom(const char *settings)
{
	static char text[5][21];
	static struct ont o;
	static const struct { const char *key; const char **to; size_t room; } texts[] = {
		{ "ONT_VENDOR", &o.vendor, 5 }, { "ONT_MODEL", &o.model, 21 }, { "ONT_HWVER", &o.hw, 15 },
		{ "ONT_SWVER1", &o.sw1, 15 }, { "ONT_SWVER2", &o.sw2, 15 },
	};
	static const struct { const char *key; u8 *to; int low, high; } numbers[] = {
		{ "ONT_OMCC", &o.omcc, 128, 191 }, { "ONT_TRAFFIC", &o.traffic, 0, 2 },
		{ "ONT_LAN", &o.lan, 1, 4 }, { "ONT_POTS", &o.phones, 0, 2 },
	};
	char v[64];
	int i;

	o = onts[0];
	o.name = "custom";
	for (i = 0; i < 5; i++)
		if (look_up(settings, texts[i].key, '=', v, sizeof(v)) && v[0]) {
			v[texts[i].room - 1] = 0;
			memcpy(text[i], v, texts[i].room);
			*texts[i].to = text[i];
			if (i == 3)	/* the second image too, when it has no version of its own */
				o.sw2 = o.sw1;
		}
	for (i = 0; i < 4; i++)
		if (look_up(settings, numbers[i].key, '=', v, sizeof(v)) && v[0] &&
		    atoi(v) >= numbers[i].low && atoi(v) <= numbers[i].high)
			*numbers[i].to = (u8)atoi(v);
	if (look_up(settings, "ONT_VEIP", '=', v, sizeof(v)))
		o.hgu = strcmp(v, "off") != 0;
	return &o;
}

void onu_options(const char *settings)
{
	char v[256], *p;

	fake_ok = !(look_up(settings, "OMCI_FAKE_OK", '=', v, sizeof(v)) && !strcmp(v, "off"));
	reboot_answer = !look_up(settings, "OMCI_REBOOT", '=', v, sizeof(v)) ? REBOOT_REFUSED : !strcmp(v, "on") ? REBOOT_DONE :
			!strcmp(v, "ack") ? REBOOT_ANSWERED : REBOOT_REFUSED;
	image_refused = look_up(settings, "OLT_SW_DOWNLOAD", '=', v, sizeof(v)) && !strcmp(v, "reject");
	uni_lock = look_up(settings, "OMCI_UNI_LOCK", '=', v, sizeof(v)) && !strcmp(v, "on");
	alloc_ploam = look_up(settings, "OMCI_TCONT_ALLOC_UNSET", '=', v, sizeof(v)) && !strcmp(v, "ploam");
	uni_port = look_up(settings, "UNI_PORT", '=', v, sizeof(v)) && v[0] >= '1' && v[0] <= '4' && !v[1] ? v[0] - '0' : 0;
	pptp_first = look_up(settings, "UNI_FIRST", '=', v, sizeof(v)) && !strcmp(v, "pptp");
	/* <VLAN>:<priority>, more with a comma: 400:4 */
	vlan_mark_count = 0;
	if (look_up(settings, "VLAN_PBIT", '=', v, sizeof(v)))
		for (p = strtok(v, ","); p && vlan_mark_count < 8; p = strtok(NULL, ",")) {
			unsigned int vid, pri;

			if (sscanf(p, "%4u:%1u", &vid, &pri) == 2 && vid && vid < 4095 && pri < 8)
				vlan_marks[vlan_mark_count++] = (struct vlan_mark){ (u16)vid, (u8)pri };
		}
	/* <class 84 instance>:<operation>, more with a comma: 0x1102:0x02,0xe104:0x00 */
	filter_op_count = 0;
	if (!look_up(settings, "OMCI_FWDOP", '=', v, sizeof(v)))
		return;
	for (p = strtok(v, ","); p && filter_op_count < 12; p = strtok(NULL, ",")) {
		unsigned int id, op;

		if (sscanf(p, "0x%4x:0x%2x", &id, &op) == 2 && op <= 0x21)
			filter_ops[filter_op_count++] = (struct filter_op){ (u16)id, (u8)op };
	}
}

static int slot_of(const char *settings, const char *key)
{
	char v[8];
	int n = look_up(settings, key, '=', v, sizeof(v)) ? atoi(v) : 0;

	return n >= 2 && n <= 254 && n != 0x80 ? n : 0;
}

/* The cards, whatever ONT it is: slot 1 is the LAN, 0x80 the ANI */
static void cards(const char *settings)
{
	static struct ont o;
	int veip = slot_of(settings, "OMCI_VEIP_SLOT_ID"), pots = slot_of(settings, "OMCI_POTS_SLOT_ID");
	char v[8];

	if (look_up(settings, "OMCI_VEIP", '=', v, sizeof(v)) && (!strcmp(v, "on") || !strcmp(v, "off"))) {
		o = *ont;
		o.hgu = !strcmp(v, "on");
		ont = &o;
	}
	private_classes = !(look_up(settings, "OMCI_PRIVATE_ME", '=', v, sizeof(v)) && !strcmp(v, "off"));
	veip = veip ? veip : 6;
	if (!pots || (pots == veip && ont->hgu)) {
		if (pots)
			note("OMCI_POTS_SLOT_ID: slot %d is the VEIP", pots);
		pots = veip == 2 && ont->hgu ? 3 : 2;
	}
	veip_id = (u16)(veip << 8 | 1);
	pots_slot = (u16)(pots << 8);
}

static bool identity(const char *settings);

bool onu_setup(const char *settings)
{
	bool known = identity(settings);

	cards(settings);
	return known;
}

static bool identity(const char *settings)
{
	const struct ont *o;
	char v[64];

	look_up(settings, "LOID", '=', loid, sizeof(loid));
	look_up(settings, "LOID_PASSWD", '=', loid_password, sizeof(loid_password));
	if (!strcmp(proc_dir, "/proc") && look_up(OLT_FILE, "olt", '=', v, sizeof(v)))
		olt = !strcmp(v, "HWTC") ? OLT_HUAWEI : OLT_OTHER;

	/* Named by the user: no guess and no memory */
	if (look_up(settings, "OMCI_OLT", '=', v, sizeof(v)) && (!strcmp(v, "huawei") || !strcmp(v, "other"))) {
		olt = v[0] == 'h' ? OLT_HUAWEI : OLT_OTHER;
		olt_fixed = true;
	}
	onu_pppoe_vlan(settings);
	onu_options(settings);
	ont = onts;
	if (!look_up(settings, "ONT_PRESET", '=', v, sizeof(v)) || !v[0])
		return true;
	if (!strcmp(v, "custom")) {
		ont = custom(settings);
		return true;
	}
	for (o = onts; o->name; o++) {
		char number[8];

		snprintf(number, sizeof(number), "%u", o->id);
		if (!strcmp(v, o->name) || !strcmp(v, number)) {
			ont = o;
			return true;
		}
	}
	return false;
}

int onu_alloc_ids(u16 *to, int room)
{
	char v[256], *p = v, *end;
	int n = 0;

	if (!proc("nijika_pon", "alloc_ids", v, sizeof(v)))
		return 0;
	while (n < room) {
		unsigned long id = strtoul(p, &end, 10);

		if (end == p)
			break;
		to[n++] = (u16)id;
		p = end;
	}
	return n;
}

/* The serial number as the PON sends it: 4 letters, then 4 bytes in hex */
static bool serial(u8 *sn)
{
	unsigned int n;
	char v[32];

	if (!proc("nijika_pon", "serial", v, sizeof(v)) || strlen(v) != 12 ||
	    sscanf(v + 4, "%8x", &n) != 1)
		return false;
	memcpy(sn, v, 4);
	put32(sn + 4, n);
	return true;
}

bool onu_optics(struct optics *o)
{
	static const char *const keys[] = { "temperature_mc", "supply_uv", "bias_ua", "tx_nw",
		"rx_nw" };
	int *to[] = { &o->temp_mc, &o->supply_uv, &o->bias_ua, &o->tx_nw, &o->rx_nw };
	char v[32];
	int i;

	for (i = 0; i < 5; i++) {
		if (!proc("nijika_optics", keys[i], v, sizeof(v)))
			return false;
		*to[i] = atoi(v);
	}
	return true;
}

/* Without the floating point library: the power of 2, then 12 bits after it by squaring */
int db500(u32 value)
{
	unsigned long long m;
	int log2 = 0, i;

	if (!value)
		return -32768;
	while (value >> (log2 + 1))
		log2++;
	m = ((unsigned long long)value << 31) >> log2;	/* 1 to 2, 31 bits after the point */
	for (i = 0; i < 12; i++) {
		m = m * m >> 31;
		log2 <<= 1;
		if (m >> 32) {
			m >>= 1;
			log2 |= 1;
		}
	}
	return (int)((log2 * 150515LL + 204800) / 409600);	/* 1505.15 for each power of 2 */
}

static int level(int nw)	/* 0.002 dB over 1 mW, 16 bits */
{
	int v = db500((u32)nw) - 30000;

	return v < -32768 ? -32768 : v;
}

void onu_refresh(struct me *m)
{
	struct timespec t;
	struct optics o;
	char v[32];
	bool up;

	switch (m->class->id) {
	case 257:
		clock_gettime(CLOCK_MONOTONIC, &t);
		mib_num(m, 10, (u32)(t.tv_sec * 100 + t.tv_nsec / 10000000));
		break;
	case 263:
		if (onu_optics(&o)) {
			mib_num(m, 10, (u32)level(o.rx_nw));
			mib_num(m, 14, (u32)level(o.tx_nw));
		}
		break;
	case 329:
		mib_num(m, 2, mib_val(m, 1)[0]);
		break;
	case 11:	/* the first LAN port is the host port, the others have no socket */
		up = m->id == (SLOT_LAN | 1) && proc("nijika_host", "link", v, sizeof(v)) &&
		     v[0] == '1';
		mib_num(m, 6, !up);
		mib_num(m, 7, up ? 3 : 0);	/* 1000 Mbit/s full duplex. No code for 2500 */
		break;
	}
}

static struct me *own(u16 class, u16 id)
{
	struct me *m = mib_add(class, id);

	if (!m) {
		note("no memory for %u/0x%04x", class, id);
		exit(1);
	}
	return m;
}

static void slot(u16 number, u8 type, int ports, int queues, bool pon)
{
	struct me *m = own(5, 0x0100 | number);

	mib_num(m, 1, type);
	mib_num(m, 2, type);
	mib_num(m, 3, (u32)ports);

	m = own(6, 0x0100 | number);
	mib_num(m, 1, type);
	mib_num(m, 2, (u32)ports);
	mib_text(m, 4, ont->hw);
	mib_text(m, 5, ont->vendor);
	mib_num(m, 12, (u32)queues);
	if (pon) {
		mib_num(m, 11, TCONTS);
		mib_num(m, 13, TCONTS);
	}
}

/* The first queue of a port has the priority 7, as on the stock firmware. No scheduler: the
 * T-CONT itself */
static void queue(u16 id, u16 owner, int number)
{
	struct me *m = own(277, id);

	mib_num(m, 1, 1);
	mib_num(m, 2, 256);
	mib_num(m, 3, 256);
	mib_num(m, 6, (u32)owner << 16 | (u32)(QUEUES - 1 - number));
	mib_num(m, 8, 1);
	mib_num(m, 16, 1);
}

static void uni(u16 id, u8 management)
{
	struct me *m = own(264, id);

	mib_num(m, 3, management);
}

/* As the ONT itself does it: a Set of its class 350 is from a Huawei OLT, one of a T-CONT before
 * that from another one. The OLT-G has the vendor when the OLT writes it. */
void onu_olt_set(const struct me *me)
{
	static const char huawei[] = "HWTC";
	int now = olt;
	FILE *f;

	if (olt_fixed)
		return;
	if (me->class->id == 131)
		now = memcmp(me->val, huawei, 4) ? me->val[0] ? OLT_OTHER : (int)olt : OLT_HUAWEI;
	else if (me->class->id == 350 && !strcmp(ont->vendor, huawei))
		now = OLT_HUAWEI;
	else if (me->class->id == 262 && !olt_seen)
		now = OLT_OTHER;
	else
		return;
	olt_seen = olt_seen || now != OLT_NEW;
	if (now == (int)olt)
		return;
	olt = now;
	/* For the first upload after the next start. Not in a test */
	f = strcmp(proc_dir, "/proc") ? NULL : fopen(OLT_FILE ".new", "w");
	if (f) {
		fprintf(f, "olt=%s\n", now == OLT_HUAWEI ? huawei : "other");
		if (!fclose(f))
			rename(OLT_FILE ".new", OLT_FILE);
	}
}

bool onu_hidden(const struct class *c)
{
	if (!c->vendor || strcmp(c->vendor, "HWTC"))
		return false;
	return c->id == 65530 || (olt == OLT_OTHER && c->id != 350);
}

/* The private classes of the vendor: instances and values of presets/vendor-me.tsv */
static void private_build(void)
{
	const struct class *c = NULL;

	while ((c = class_next(c))) {
		const char *p = c->ids, *v;
		char *end;

		while (c->vendor && *p) {
			unsigned long id = strtoul(p, &end, 10);
			struct me *m;

			p = *end ? end + 1 : end;
			if (id > SLOT_LAN && id <= SLOT_LAN + 4 && id > (unsigned long)(SLOT_LAN + ont->lan))
				continue;
			m = own(c->id, (u16)id);
			/* <attribute>=<hex>, or with <instance>: before it */
			for (v = c->values; *v; v += *v == ' ') {
				unsigned long a = strtoul(v, &end, 10), only = id;
				unsigned int x;
				int i;

				if (*end == ':') {
					only = a;
					a = strtoul(end + 1, &end, 10);
				}
				v = end + 1;
				for (i = 0; i < c->size[a] && sscanf(v, "%2x", &x) == 1; i++, v += 2)
					if (only == id)
						mib_val(m, (int)a)[i] = (u8)x;
			}
		}
	}
	if (loid[0]) {
		struct me *m = mib_find(65530, 0);

		if (m && m->class->attrs == 4) {
			mib_text(m, 2, loid);
			mib_text(m, 3, loid_password);
		}
	}
}

void onu_build(void)
{
	struct me *m;
	u16 q = 0;
	u8 sn[8];
	int i, j;

	own(2, 0);
	own(131, 0);
	own(133, 0);
	own(287, 0);

	/* 47: 10/100/1000BASE-T. 32: phone. 48: VEIP. 248: GPON 2488/1244 */
	slot(1, 47, ont->lan, ont->lan * QUEUES, false);
	if (ont->phones)
		slot(pots_slot >> 8, 32, ont->phones, 0, false);
	if (ont->hgu)
		slot(veip_id >> 8, 48, 1, QUEUES, false);
	slot(0x80, 248, 1, TCONTS * QUEUES, true);

	for (i = 0; i < 2; i++) {
		m = own(7, (u16)i);
		mib_text(m, 1, i ? ont->sw2 : ont->sw1);
		mib_num(m, 2, !i);
		mib_num(m, 3, !i);
		mib_num(m, 4, 1);
	}

	for (i = 1; i <= ont->lan; i++) {
		u16 id = (u16)(SLOT_LAN | i);

		m = own(11, id);
		mib_num(m, 1, 47);
		mib_num(m, 2, 47);
		mib_num(m, 8, 1518);
		mib_num(m, 10, 0xffff);
		mib_num(m, 11, 2);
		uni(id, ont->hgu ? 2 : 0);
		for (j = 0; j < QUEUES; j++)
			queue(q++, id, j);
	}
	for (i = 1; i <= ont->phones; i++) {	/* no socket: never off hook, not registered */
		u16 id = (u16)(pots_slot | i);

		m = own(53, id);
		mib_num(m, 10, 1);
		uni(id, 0);
		own(141, id);
	}
	if (ont->phones) {
		m = own(138, 0);
		mib_num(m, 1, 1);	/* SIP */
		mib_num(m, 2, 1);
		mib_num(m, 3, 1);	/* set up by OMCI */
		mib_num(m, 4, 1);
		mib_num(m, 5, 0xffff);
	}
	if (ont->hgu) {
		m = own(329, veip_id);
		mib_num(m, 1, 1);	/* locked until the OLT opens it */
		mib_num(m, 5, 0xffff);
		uni(veip_id, 2);
		m = own(340, veip_id);
		mib_num(m, 1, 1);
		mib_num(m, 2, 0xffff);	/* no address, no VLAN */
		mib_num(m, 3, 0xffff);
		own(134, 0);
		for (j = 0; j < QUEUES; j++)
			queue(q++, veip_id, j);
	}

	m = own(256, 0);
	mib_text(m, 1, ont->vendor);
	mib_text(m, 2, ont->hw);
	if (serial(sn))
		mib_set(m, 3, sn);
	mib_num(m, 4, ont->traffic);
	mib_text(m, 10, loid);
	mib_text(m, 11, loid_password);

	m = own(257, 0);
	mib_text(m, 1, ont->model);
	mib_num(m, 2, ont->omcc);
	mib_num(m, 3, ont->product);
	mib_num(m, 4, 1);
	mib_num(m, 5, 1);
	mib_num(m, 6, TCONTS * QUEUES);
	mib_num(m, 7, TCONTS);
	mib_num(m, 8, 1);
	mib_num(m, 9, 64);
	mib_num(m, 11, 0x007f);
	mib_num(m, 13, 0x003b);
	mib_num(m, 14, 1);

	m = own(263, ANI);
	mib_num(m, 1, 1);
	mib_num(m, 2, TCONTS);
	mib_num(m, 3, 48);
	mib_num(m, 6, 5);
	mib_num(m, 7, 9);
	mib_num(m, 11, 0xff);
	mib_num(m, 12, 0xff);
	mib_num(m, 15, 0x81);
	mib_num(m, 16, 0x81);

	for (i = 0; i < TCONTS; i++) {
		u16 id = (u16)(0x8000 | i);

		m = own(262, id);
		mib_num(m, 1, 0x00ff);	/* none yet */
		mib_num(m, 2, 1);
		mib_num(m, 3, 1);
		m = own(278, id);
		mib_num(m, 1, id);
		mib_num(m, 3, 2);	/* weighted round robin */
		for (j = 0; j < QUEUES; j++)
			queue((u16)(0x8000 | (i * QUEUES + j)), id, j);
	}
	private_build();
}
