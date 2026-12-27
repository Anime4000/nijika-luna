// SPDX-License-Identifier: GPL-2.0-only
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
const struct ont *ont = onts;
const char *proc_dir = "/proc";
bool reboot_allowed;

/* Numbers of entities: slot in the high byte, port in the low one */
enum { SLOT_LAN = 0x0100, VEIP = 0x0601, ANI = 0x8001, TCONTS = 16, QUEUES = 8 };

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

/* One VLAN goes to the CPU. The scan for PPPoE servers borrows it. */
void onu_pppoe_vlan(const char *settings)
{
	char v[64];
	int n = 0;

	if (look_up("/var/run/nijika/scan_vlan", "VLAN", '=', v, sizeof(v)))
		n = atoi(v);
	else if (look_up(settings, "HALF_BRIDGE", '=', v, sizeof(v)) && !strcmp(v, "on") &&
		 look_up(settings, "PPPOE_VLAN", '=', v, sizeof(v)))
		n = atoi(v);
	pppoe_vlan = n > 0 && n < 4095 ? (u16)n : 0;
}

bool onu_setup(const char *settings)
{
	const struct ont *o;
	char v[64];

	reboot_allowed = look_up(settings, "OMCI_REBOOT", '=', v, sizeof(v)) && !strcmp(v, "on");
	onu_pppoe_vlan(settings);
	pptp_first = look_up(settings, "UNI_FIRST", '=', v, sizeof(v)) && !strcmp(v, "pptp");
	ont = onts;
	if (!look_up(settings, "ONT_PRESET", '=', v, sizeof(v)) || !v[0])
		return true;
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

	/* 47: 10/100/1000BASE-T. 48: VEIP. 248: GPON 2488/1244 */
	slot(1, 47, ont->lan, ont->lan * QUEUES, false);
	if (ont->hgu)
		slot(6, 48, 1, QUEUES, false);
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
	if (ont->hgu) {
		m = own(329, VEIP);
		mib_num(m, 1, 1);	/* locked until the OLT opens it */
		mib_num(m, 5, 0xffff);
		uni(VEIP, 2);
		m = own(340, VEIP);
		mib_num(m, 1, 1);
		mib_num(m, 2, 0xffff);	/* no address, no VLAN */
		mib_num(m, 3, 0xffff);
		own(134, 0);
		for (j = 0; j < QUEUES; j++)
			queue(q++, VEIP, j);
	}

	m = own(256, 0);
	mib_text(m, 1, ont->vendor);
	mib_text(m, 2, ont->hw);
	if (serial(sn))
		mib_set(m, 3, sn);
	mib_num(m, 4, ont->traffic);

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
}
