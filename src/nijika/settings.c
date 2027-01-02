// SPDX-License-Identifier: GPL-2.0-only
// SPDX-FileCopyrightText: 2026 Anime4000, ryukura (https://github.com/ryukora)
/* The settings: one line KEY=value each. What is not in this table is refused. docs/api.md */
#include <arpa/inet.h>
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "nijika.h"

#define FILE_NAME "/etc/config/nijika/settings"

const char *const cost_name[] = { "none", "service", "internet", "reboot" };

const struct setting settings[] = {
	{ "HALF_BRIDGE", 'c', "off|on", 0, 0, COST_INTERNET,
	  "PPPoE termination on the device, WAN IP address to the router by DHCP" },
	{ "PPPOE_VLAN", 'n', "", 1, 4094, COST_INTERNET, "VLAN ID of the PPPoE WAN, 1-4094" },
	{ "PPPOE_USER", 't', "", 1, 128, COST_INTERNET, "PPPoE user name" },
	{ "PPPOE_PASSWORD", 's', "", 1, 128, COST_INTERNET, "PPPoE password" },
	{ "PPPOE_MTU", 'c', "1500|1492", 0, 0, COST_INTERNET,
	  "1500: RFC 4638, fallback to 1492" },
	{ "PPPOE_IGNORE_MAX_PAYLOAD", 'c', "off|ipv4|both", 0, 0, COST_INTERNET,
	  "MTU 1500 regardless of the PPP-Max-Payload and MRU of the server. MTU setting must be 1500. IPv4: IPv6 uses MTU 1492. "
	  "IPv4 + IPv6: only if the server sends 1500-byte packets" },
	{ "PPPOE_PADT", 'c', "on|off", 0, 0, COST_INTERNET,
	  "Send PADT for the previous session before PADI" },
	{ "HALF_BRIDGE_IPV6", 'c', "on|off", 0, 0, COST_INTERNET, "Delegate the IPv6 prefix to the router by DHCPv6-PD" },
	{ "HALF_BRIDGE_DNS", 'a', "", 0, 160, COST_INTERNET,
	  "DNS servers for the router, space separated. Empty: ISP DNS" },
	{ "HALF_BRIDGE_SUBNET", 'p', "", 24, 30, COST_INTERNET,
	  "Routed IPv4 prefix of the ISP, A.B.C.D/24-30. One /32 for each router. Forwarding by CPU" },
	{ "HALF_BRIDGE_DHCP_MTU", 'c', "on|off", 0, 0, COST_INTERNET,
	  "Send the session MTU to the router by DHCP option 26 if it is below 1500. Disable: the router keeps its own MTU" },
	{ "HALF_BRIDGE_LEASE", 'c', "300|600|1800|3600", 0, 0, COST_INTERNET, "DHCP lease time" },
	{ "HALF_BRIDGE_RECONF", 'c', "off|on", 0, 0, COST_INTERNET,
	  "DHCPv4 FORCERENEW and DHCPv6 Reconfigure on address change. Router: allow-reconfigure" },
	{ "OFFLOAD", 'c', "on|off", 0, 0, COST_SERVICE, "L34 hardware forwarding" },
	{ "LAN_MAC", 'm', "", 0, 0, COST_REBOOT, "UNI MAC address. Empty: factory value" },
	{ "LAN_IP", 'i', "192.168.1.1", 0, 0, COST_INTERNET, "Management IP address" },
	{ "LAN_MASK", 'k', "255.255.255.0", 8, 30, COST_INTERNET, "Subnet mask or prefix length, 8-30" },
	{ "LAN_GATEWAY", 'i', "", 0, 0, COST_NONE, "Default gateway of the device, in the LAN subnet. Used by NTP and management, not by router traffic" },
	{ "LAN_DNS", 'a', "", 0, 60, COST_NONE, "DNS servers of the device, space separated, max. 3" },
	{ "LAN_ROUTES", 'r', "", 0, 0, COST_NONE, "Static routes of the device, A.B.C.D/N:gateway, comma separated, max. 8" },
	{ "NTP", 'c', "on|off", 0, 0, COST_NONE, "NTP client" },
	{ "NTP_SERVER", 'w', "162.159.200.1 216.239.35.0", 0, 200, COST_NONE,
	  "NTP servers, IP address or host name, space separated, max. 3. Host name: DNS server required" },
	{ "TIMEZONE", 'c', "+08:00|-12:00|-11:00|-10:00|-09:00|-08:00|-07:00|-06:00|-05:00|-04:00|-03:30|-03:00|-02:00|-01:00|+00:00|+01:00|+02:00|"
	  "+03:00|+03:30|+04:00|+04:30|+05:00|+05:30|+05:45|+06:00|+06:30|+07:00|+09:00|+09:30|+10:00|+11:00|+12:00|+13:00|+14:00", 0, 0, COST_NONE,
	  "Offset to UTC" },
	{ "TELNET", 'c', "off|on", 0, 0, COST_NONE, "Telnet on the management IP address, port 23. Not encrypted" },
	{ "NEIGHBOR", 'c', "on|off", 0, 0, COST_NONE,
	  "Announce name and IP address by MNDP and LLDP on the LAN port" },
	{ "HOST_EEPROM", 'c', "on|off", 0, 0, COST_NONE,
	  "Serve module EEPROM and DDM (A0h, A2h) to the host" },
	{ "HOST_MODE", 'c', "auto|1|4|6|8", 0, 0, COST_INTERNET,
	  "LAN SerDes: 1 1000BASE-X, 4 HiSGMII, 6 2500BASE-X, 8 HiSGMII locked" },
	{ "HOST_PAUSE", 'c', "off|on", 0, 0, COST_NONE,
	  "Send 802.3x PAUSE frames to the host on buffer congestion" },
	{ "ONT_PRESET", 'o', "", 0, 0, COST_REBOOT, "ONT model reported by OMCI. GPON serial number is not changed" },
	/* Used with ONT_PRESET=custom. Without a value: that of the default ONT */
	{ "ONT_VENDOR", 'v', "", 4, 4, COST_REBOOT, "4 characters. Selects the private ME of the vendor" },
	{ "ONT_MODEL", 't', "", 1, 20, COST_REBOOT, "Max. 20 characters" },
	{ "ONT_SWVER1", 't', "", 1, 14, COST_REBOOT, "Max. 14 characters" },
	{ "ONT_SWVER2", 't', "", 1, 14, COST_REBOOT, "Max. 14 characters. Empty: same as version 1" },
	{ "ONT_HWVER", 't', "", 1, 14, COST_REBOOT, "Max. 14 characters" },
	{ "ONT_OMCC", 'c', "176|128|129|130|131|132|133|134|150|160|161|162|163|164|177|178|179|180", 0, 0, COST_REBOOT,
	  "150, 176-180: baseline and extended message set" },
	{ "ONT_TRAFFIC", 'c', "2|1|0", 0, 0, COST_REBOOT, "Upstream traffic management option" },
	{ "ONT_LAN", 'c', "4|3|2|1", 0, 0, COST_REBOOT, "Ethernet ports. Port 1 is the LAN port" },
	{ "ONT_POTS", 'c', "2|1|0", 0, 0, COST_REBOOT, "POTS ports, reported only" },
	{ "ONT_VEIP", 'c', "on|off", 0, 0, COST_REBOOT, "VEIP (HGU). Disable: PPTP only (SFU)" },
	{ "UNI_PORT", 'c', "auto|1|2|3|4", 0, 0, COST_SERVICE,
	  "PPTP UNI mapped to the LAN port. Auto: first UNI with a service" },
	{ "UNI_FIRST", 'c', "veip|pptp", 0, 0, COST_SERVICE,
	  "UNI used for a VLAN provisioned on both VEIP and PPTP" },
	{ "OMCI_FAKE_OK", 'c', "on|off", 0, 0, COST_NONE,
	  "Reply OK to unsupported ME" },
	{ "OMCI_OLT", 'c', "auto|huawei|other", 0, 0, COST_REBOOT, "OLT vendor. Huawei: report Huawei private ME" },
	{ "VLAN_PBIT", 'b', "", 0, 0, COST_SERVICE, "Upstream P-bit per VLAN, VLAN:P-bit, comma separated, max. 8. Not listed: automatic" },
	{ "OMCI_FWDOP", 'f', "", 0, 0, COST_SERVICE, "Override of the ME 84 forward operation in the bridge" },
	{ "OMCI_REBOOT", 'c', "off|on|ack", 0, 0, COST_NONE, "Reboot request from the OLT. Acknowledge only: reply OK without a reboot" },
	{ "OLT_SW_DOWNLOAD", 'c', "accept|reject", 0, 0, COST_NONE,
	  "Software download from the OLT. Accept: reply OK, a copy is kept in RAM for OLT Download. The flash is never written" },
	{ "OMCI_UNI_LOCK", 'c', "off|on", 0, 0, COST_SERVICE,
	  "Stop the services of the PPTP UNI while it is locked by the OLT (ME 11). LAN link and management stay up" },
	{ "OMCI_TCONT_ALLOC_UNSET", 'c', "unassigned|ploam", 0, 0, COST_NONE,
	  "Alloc-ID reported for a T-CONT not set by the OLT (ME 262). Unassigned: 0x00FF, G.988. PLOAM: Alloc-ID assigned by PLOAM" },
	{ "OMCI_VEIP", 'c', "auto|on|off", 0, 0, COST_REBOOT, "Report a VEIP. Auto: as in ONT Identity" },
	{ "OMCI_VEIP_SLOT_ID", 'n', "", 2, 255, COST_REBOOT, "2-254, not 128. Empty or 255: slot 6" },
	{ "OMCI_PRIVATE_ME", 'c', "on|off", 0, 0, COST_REBOOT, "Report the private ME of the ONT vendor" },
	{ "OMCI_POTS_SLOT_ID", 'n', "", 2, 254, COST_REBOOT, "2-254, not 128. Empty: slot 2. Used if the ONT reports POTS ports" },
	{ "GPON_KEEP_DISABLE", 'c', "off|on", 0, 0, COST_REBOOT,
	  "Keep ONU state O7 after a reboot, until the OLT enables the ONU (G.984.3). To leave O7 without the OLT: disable and reboot" },
	{ "GPON_DYING_GASP", 'c', "off|on", 0, 0, COST_REBOOT, "Send Dying_Gasp to the OLT before a reboot. Not sent on power loss" },
	{ "GPON_MCAST_DROP", 'c', "off|on", 0, 0, COST_REBOOT,
	  "Discard all downstream multicast (IPv4, IPv6), IPTV included. Broadcast is forwarded" },
	{ "BOSA_LASER_UNVERIFIED", 'c', "off|on", 0, 0, COST_REBOOT,
	  "Enable the laser if the laser driver is not a GN25L95. WARNING: a laser that is not calibrated can interrupt all ONUs of the PON port" },
	{ "GPON_SN", 'g', "", 12, 12, COST_REBOOT,
	  "4 letters and 8 hex digits. Empty: factory value" },
	{ "GPON_PLOAM_PASSWD", 't', "", 1, 20, COST_REBOOT,
	  "PLOAM password or SLID: 1-10 ASCII characters or 20 HEX digits, detected automatically. Empty: factory value" },
	{ "LOID", 't', "", 1, 24, COST_REBOOT, "Logical ONU ID, max. 24 characters" },
	{ "LOID_PASSWD", 't', "", 1, 12, COST_REBOOT, "Logical password, max. 12 characters" },
	{ "DEVELOPER_OPTIONS", 'c', "off|on", 0, 0, COST_NONE, "Release image: all pages. No effect without the agreement on the page Developer Options" },
	{ NULL }
};

struct ont { int id; const char *name, *vendor, *model, *hw, *sw1, *sw2; int product, traffic, omcc, phones, hgu, lan; const char *label, *isp; };
static const struct ont onts[] = {
#include "presets.h"
};
#define ONTS (int)(sizeof(onts) / sizeof(onts[0]))

void ont_print(void)
{
	char v[64];
	int i;

	setting_get("ONT_PRESET", v, sizeof(v));
	for (i = 0; i < ONTS; i++)
		printf("%c %-18s %s %-16s %s\n", strcmp(v, onts[i].name) ? ' ' : '*', onts[i].name, onts[i].vendor, onts[i].model, onts[i].sw1);
	printf("%c %-18s ONT_VENDOR, ONT_MODEL, ...\n", strcmp(v, "custom") ? ' ' : '*', "custom");
}

void ont_name(char *to, size_t room)
{
	char v[64];
	int i;

	setting_get("ONT_PRESET", v, sizeof(v));
	if (!strcmp(v, "custom") && setting_get("ONT_MODEL", to, room))
		return;
	for (i = 0; i < ONTS - 1 && strcmp(v, onts[i].name); i++)
		;
	snprintf(to, room, "%s", onts[i < ONTS - 1 || !strcmp(v, onts[i].name) ? i : 0].model);
}

/* In an image for a release the ONT that is reported, the OMCI behaviour, the laser and Telnet are not for the user
 * of the pages. "nijika set" over SSH has them all. The Developer Options open the first two. The laser and Telnet
 * stay closed: the start scripts of that image do not look at these settings either.
 */
bool image_oem(void)
{
	char *t = read_file("/etc/nijika-release", 2048), v[16];
	bool oem = line_value(t, "variant", '=', v, sizeof(v)) && !strcmp(v, "oem");

	free(t);
	return oem;
}

/* Reads the flash one time only: the agreement comes by this program, or it is there from the start */
static int agreed = -1;

static bool is_agreed(void)
{
	char v[96];

	if (agreed < 0)
		agreed = agreement_read(v, sizeof(v));
	return agreed;
}

bool developer_on(void)
{
	char v[8];

	return image_oem() && setting_get("DEVELOPER_OPTIONS", v, sizeof(v)) && !strcmp(v, "on") && is_agreed();
}

const char *developer_set(bool on, bool agree)
{
	const struct change c = { setting_find("DEVELOPER_OPTIONS"), on ? "on" : "" };
	const char *error;

	if (!image_oem())
		return "not available in this firmware";
	if (on && !is_agreed()) {
		if (!agree)
			return "agreement required";
		error = agreement_record();
		if (error)
			return error;
		agreed = 1;
	}
	return settings_save(&c, 1);
}

void developer_json(struct out *o)
{
	char v[96] = "", *version;
	bool have = agreement_read(v, sizeof(v));

	put(o, "{\"available\":%s,\"enabled\":%s,\"agreed\":", image_oem() ? "true" : "false", developer_on() ? "true" : "false");
	if (have) {
		version = strchr(v, ',');
		if (version)
			*version++ = 0;
		put(o, "{");
		put_key(o, "date", strlen(v) == 10 ? v : NULL);
		put(o, ",");
		put_key(o, "version", version && *version ? version : NULL);
		put(o, "}}");
	} else {
		put(o, "null}");
	}
}

static bool one_of(const char *key, const char *const list[], size_t n)
{
	size_t i;

	for (i = 0; i < n; i++)
		if (!strncmp(key, list[i], strlen(list[i])))
			return true;
	return false;
}

bool setting_on_pages(const struct setting *s)
{
	static const char *const never[] = { "BOSA_", "TELNET" }, *const developer[] = { "ONT_", "UNI_", "OMCI_", "OLT_", "VLAN_PBIT",
		"GPON_KEEP_DISABLE", "GPON_DYING_GASP", "GPON_MCAST_DROP" };

	if (!strcmp(s->key, "DEVELOPER_OPTIONS"))	/* it has a page and a call of its own */
		return false;
	if (one_of(s->key, never, sizeof(never) / sizeof(never[0])))
		return !image_oem();
	return !one_of(s->key, developer, sizeof(developer) / sizeof(developer[0])) || !image_oem() || developer_on();
}

const struct setting *setting_find(const char *key)
{
	const struct setting *s;

	for (s = settings; s->key; s++)
		if (!strcmp(s->key, key))
			return s;
	return NULL;
}

/* Without a value: the first choice, the only one of an address, or that of the default ONT */
static void first_choice(const struct setting *s, char *to, size_t room)
{
	if (s->kind == 'o')
		snprintf(to, room, "%s", onts[0].name);
	else if (!strcmp(s->key, "ONT_VENDOR"))
		snprintf(to, room, "%s", onts[0].vendor);
	else if (!strcmp(s->key, "ONT_MODEL"))
		snprintf(to, room, "%s", onts[0].model);
	else if (!strcmp(s->key, "ONT_HWVER"))
		snprintf(to, room, "%s", onts[0].hw);
	else if (!strcmp(s->key, "ONT_SWVER1"))
		snprintf(to, room, "%s", onts[0].sw1);
	else
		snprintf(to, room, "%.*s", (int)strcspn(s->choices, "|"), s->choices);
}

bool setting_get(const char *key, char *to, size_t room)
{
	const struct setting *s = setting_find(key);
	char *t = read_file(FILE_NAME, 16384);
	bool have = line_value(t, key, '=', to, room) && to[0];

	free(t);
	/* Test images r132 to r137 had one value for on */
	if (have && s && !strcmp(key, "PPPOE_IGNORE_MAX_PAYLOAD") && !strcmp(to, "on"))
		snprintf(to, room, "ipv4");
	if (!have && s)
		first_choice(s, to, room);
	return have;
}

static bool in_choices(const char *choices, const char *v)
{
	size_t n = strlen(v), l;

	for (; ; choices += l + 1) {
		l = strcspn(choices, "|");
		if (l == n && !strncmp(choices, v, n))
			return true;
		if (!choices[l])
			return false;
	}
}

static bool addresses(const char *v)
{
	char one[64];
	unsigned char b[16];
	int v4 = 0, v6 = 0;

	while (*v) {
		size_t n = strcspn(v, " ");

		if (n >= sizeof(one))
			return false;
		memcpy(one, v, n);
		one[n] = 0;
		if (inet_pton(AF_INET, one, b) == 1)
			v4++;
		else if (inet_pton(AF_INET6, one, b) == 1)
			v6++;
		else
			return false;
		v += n;
		if (*v && !*++v)
			return false;	/* a space at the end */
	}
	return v4 <= 4 && v6 <= 4;
}

/* 12 hex digits, with : - or . between them or nothing */
static bool mac_digits(const char *v, char to[13])
{
	int n = 0;

	for (; *v; v++) {
		if (strchr(":-.", *v)) {
			if (!n || n % 2 || !v[1] || strchr(":-.", v[1]))
				return false;
			continue;
		}
		if (n == 12 || !isxdigit((unsigned char)*v))
			return false;
		to[n++] = (char)tolower((unsigned char)*v);
	}
	to[n] = 0;
	return n == 12;
}

/* 24, /24 or 255.255.255.0: the length. -1: neither */
static int mask_length(const char *v)
{
	unsigned char b[4];
	uint32_t m;
	int n;

	if (inet_pton(AF_INET, v, b) == 1) {
		m = (uint32_t)b[0] << 24 | (uint32_t)b[1] << 16 | (uint32_t)b[2] << 8 | b[3];
		for (n = 0; n < 32 && m & 0x80000000u >> n; n++)
			;
		return n && m == 0xffffffffu << (32 - n) ? n : -1;
	}
	v += *v == '/';
	return strlen(v) - 1 < 2 && strspn(v, "0123456789") == strlen(v) ? atoi(v) : -1;
}

void setting_normal(const struct setting *s, const char *v, char *to, size_t room)
{
	char d[13];
	uint32_t m;
	int n;

	if (s->kind == 'm' && mac_digits(v, d)) {
		snprintf(to, room, "%.2s:%.2s:%.2s:%.2s:%.2s:%.2s", d, d + 2, d + 4, d + 6, d + 8, d + 10);
	} else if (s->kind == 'k' && (n = mask_length(v)) > 0 && n <= 32) {
		m = 0xffffffffu << (32 - n);
		snprintf(to, room, "%u.%u.%u.%u", m >> 24, m >> 16 & 255, m >> 8 & 255, m & 255);
	} else {
		snprintf(to, room, "%s", v);
	}
}

static uint32_t ipv4(const unsigned char b[4])
{
	return (uint32_t)b[0] << 24 | (uint32_t)b[1] << 16 | (uint32_t)b[2] << 8 | b[3];
}

/* An address for a host: not 0, loopback, multicast or above */
static bool host_address(uint32_t a)
{
	return a >> 24 && a >> 24 != 127 && a >> 24 < 224;
}

static const char *prefix_error(const struct setting *s, const char *v)
{
	const char *slash = strchr(v, '/');
	unsigned char b[4];
	char ip[20];
	int n;

	if (!slash || (size_t)(slash - v) >= sizeof(ip))
		return "invalid prefix, A.B.C.D/N required";
	memcpy(ip, v, (size_t)(slash - v));
	ip[slash - v] = 0;
	n = mask_length(slash + 1);
	if (inet_pton(AF_INET, ip, b) != 1 || strlen(slash + 1) != 2 || !host_address(ipv4(b)))
		return "invalid prefix, A.B.C.D/N required";
	if (n < s->low || n > s->high)
		return "prefix length out of range";
	return ipv4(b) & ~(0xffffffffu << (32 - n)) ? "not the network address of the prefix" : NULL;
}

static bool filter_ops_right(const char *v)
{
	int n;

	for (n = 0; n < 12; n++) {
		unsigned int id, op;
		int len = 0;

		if (sscanf(v, "0x%4x:0x%2x%n", &id, &op, &len) != 2 || len != 11 || op > 0x21)
			return false;
		v += len;
		if (!*v)
			return true;
		if (*v++ != ',')
			return false;
	}
	return false;
}

static bool marks_right(const char *v)
{
	int n;

	for (n = 0; n < 8; n++) {
		unsigned int vid, pri;
		int len = 0;

		if (!isdigit((unsigned char)*v) || sscanf(v, "%4u:%1u%n", &vid, &pri, &len) != 2 || !vid || vid > 4094 || pri > 7 ||
		    !isdigit((unsigned char)v[len - 1]) || v[len - 2] != ':')
			return false;
		v += len;
		if (!*v)
			return true;
		if (*v++ != ',')
			return false;
	}
	return false;
}

/* 10.0.0.0/8:192.168.1.254, more with a comma. each: called with the network, its mask and the gateway */
static const char *routes_error(const char *v, uint32_t ip, uint32_t mask)
{
	static const char *const form = "invalid format, A.B.C.D/N:gateway[,...] required, max. 8";
	int n;

	for (n = 0; n < 8; n++) {
		char net[16], gw[16];
		unsigned char a[4], b[4];
		int len, used = 0;
		uint32_t wide;

		if (sscanf(v, "%15[0-9.]/%2d:%15[0-9.]%n", net, &len, gw, &used) != 3 || inet_pton(AF_INET, net, a) != 1 ||
		    inet_pton(AF_INET, gw, b) != 1 || len < 0 || len > 32 || !host_address(ipv4(b)))
			return form;
		if (!len)
			return "default route: use LAN_GATEWAY";
		wide = 0xffffffffu << (32 - len);
		if (ipv4(a) & ~wide)
			return "not the network address of the prefix";
		if (mask && (ipv4(b) & mask) != (ip & mask))
			return "gateway not in the LAN subnet";
		if (mask && ((ipv4(a) ^ ip) & mask & wide) == 0)
			return "overlaps the LAN subnet";
		v += used;
		if (!*v)
			return NULL;
		if (*v++ != ',')
			return form;
	}
	return form;
}

/* Host names or addresses with one space between them. They go to a resolver and never to a shell */
static bool names_right(const char *v)
{
	int n = 1, len = 0;

	for (; *v; v++) {
		if (*v == ' ') {
			if (!len || ++n > 3)
				return false;
			len = 0;
		} else if (++len > 63 || !(isalnum((unsigned char)*v) || *v == '.' || (*v == '-' && len > 1))) {
			return false;
		}
	}
	return len > 0;
}

const char *setting_error(const struct setting *s, const char *v)
{
	size_t n = strlen(v), i;
	unsigned char b[4];
	char d[13];
	int k;

	if (!n)
		return NULL;	/* out of the file: the default */
	for (i = 0; i < n; i++)
		if ((unsigned char)v[i] < 32 || v[i] == 127)
			return "invalid character";
	switch (s->kind) {
	case 'c':
		return in_choices(s->choices, v) ? NULL : "invalid value";
	case 'o':
		for (k = 0; k < ONTS; k++)
			if (!strcmp(onts[k].name, v))
				return NULL;
		if (!strcmp(v, "custom"))
			return NULL;
		return "unknown preset";
	case 'n':
		if (n > 6 || strspn(v, "0123456789") != n || (n > 1 && v[0] == '0'))
			return "invalid number";
		if (strstr(s->key, "_SLOT_ID") && atoi(v) == 128)
			return "slot 128 is the ANI";
		return atoi(v) < s->low || atoi(v) > s->high ? "out of range" : NULL;
	case 'm':
		/* Not a group address, and not all zero */
		if (!mac_digits(v, d) || !strcmp(d, "000000000000"))
			return "invalid MAC address";
		return strchr("13579bdf", d[1]) ? "multicast MAC address" : NULL;
	case 'i':
		return inet_pton(AF_INET, v, b) == 1 && host_address(ipv4(b)) ? NULL : "invalid IP address";
	case 'k':
		k = mask_length(v);
		return k < s->low || k > s->high ? "invalid subnet mask" : NULL;
	case 'p':
		return prefix_error(s, v);
	case 'r':
		return routes_error(v, 0, 0);
	case 'w':
		return names_right(v) ? NULL : "invalid host name";
	case 'b':	/* 400:4,621:5 */
		return marks_right(v) ? NULL : "invalid format, VLAN:P-bit[,...] required, max. 8";
	case 'f':	/* 0x1102:0x02,0xe104:0x00 */
		return filter_ops_right(v) ? NULL : "invalid format, 0xIIII:0xOO[,...] required, max. 12";
	case 'v':
		for (i = 0; i < n; i++)
			if (!isupper((unsigned char)v[i]) && !isdigit((unsigned char)v[i]))
				return "invalid vendor ID";
		return n == 4 ? NULL : "invalid length";
	case 'a':
		return (int)n <= s->high && addresses(v) ? NULL : "invalid IP address list";
	case 'g':
		if (n != 12)
			return "invalid length";
		for (i = 0; i < 12; i++)
			if (i < 4 ? !isupper((unsigned char)v[i]) : !isxdigit((unsigned char)v[i]))
				return "invalid format";
		return NULL;
	default:
		/* More than 10 characters are a PLOAM password in hex digits */
		if (!strcmp(s->key, "GPON_PLOAM_PASSWD") && n > 10)
			return n == 20 && strspn(v, "0123456789abcdefABCDEF") == n ? NULL : "invalid length";
		return (int)n < s->low || (int)n > s->high ? "invalid length" : NULL;
	}
}

/* What fits only together: the address is not the network or the broadcast address of its subnet, the
 * gateway address of the Half-Bridge is not in it, and the routed prefix neither */
static const char *lan_error(const struct change *c, int n)
{
	static const char *const keys[] = { "LAN_IP", "LAN_MASK", "HALF_BRIDGE_SUBNET", "LAN_GATEWAY", "LAN_ROUTES" };
	char v[5][320], *slash;
	const char *error;
	unsigned char b[4];
	uint32_t ip, mask, net, wide;
	bool ours = false;
	int i, k, len;

	for (k = 0; k < 5; k++) {
		setting_get(keys[k], v[k], sizeof(v[k]));
		for (i = 0; i < n; i++)
			if (!strcmp(c[i].s->key, keys[k])) {
				ours = true;
				if (c[i].value[0])
					setting_normal(c[i].s, c[i].value, v[k], sizeof(v[k]));
				else
					snprintf(v[k], sizeof(v[k]), "%s", c[i].s->choices);
			}
	}
	len = mask_length(v[1]);
	if (!ours || inet_pton(AF_INET, v[0], b) != 1 || len < 1)
		return NULL;
	ip = ipv4(b);
	mask = 0xffffffffu << (32 - len);
	if (!(ip & ~mask) || (ip | mask) == 0xffffffffu)
		return "LAN_IP: network or broadcast address";
	if ((ip & mask) == (0xc6336401u & mask))	/* 198.51.100.1 */
		return "LAN_IP: subnet of the Half-Bridge gateway 198.51.100.1";
	if (v[3][0] && (inet_pton(AF_INET, v[3], b) != 1 || (ipv4(b) & mask) != (ip & mask) || ipv4(b) == ip))
		return "LAN_GATEWAY: not another address of the LAN subnet";
	error = v[4][0] ? routes_error(v[4], ip, mask) : NULL;
	if (error)
		return !strncmp(error, "gateway", 7) ? "LAN_ROUTES: gateway not in the LAN subnet" : !strncmp(error, "overlaps", 8) ? "LAN_ROUTES: overlaps the LAN subnet" : error;
	slash = strchr(v[2], '/');
	if (!slash)
		return NULL;
	*slash = 0;
	if (inet_pton(AF_INET, v[2], b) != 1)
		return NULL;
	net = ipv4(b);
	wide = mask & 0xffffffffu << (32 - atoi(slash + 1));
	return (net & wide) == (ip & wide) ? "HALF_BRIDGE_SUBNET: overlaps the LAN subnet" : NULL;
}

/* Keeps each line that is not ours to change, also a key that this table does not have */
const char *settings_save(const struct change *c, int n)
{
	char *t = read_file(FILE_NAME, 16384), *line, *next;
	struct out o = { 0 };
	const char *error = NULL;
	int i;

	for (i = 0; i < n; i++)
		if (setting_error(c[i].s, c[i].value)) {
			free(t);
			return "invalid value";
		}
	error = lan_error(c, n);
	if (error) {
		free(t);
		return error;
	}
	put_bytes(&o, "", 0);
	for (line = t; line && *line; line = next) {
		next = strchr(line, '\n');
		if (next)
			*next++ = 0;
		for (i = 0; i < n; i++) {
			size_t k = strlen(c[i].s->key);

			if (!strncmp(line, c[i].s->key, k) && line[k] == '=')
				break;
		}
		if (i == n)
			put(&o, "%s\n", line);
	}
	for (i = 0; i < n; i++)
		if (c[i].value[0]) {
			char v[256];

			setting_normal(c[i].s, c[i].value, v, sizeof(v));
			put(&o, "%s=%s\n", c[i].s->key, v);
		}
	/* The account is in it */
	if (o.failed || !write_file(FILE_NAME, o.p, 0600))
		error = "write failed";
	free(o.p);
	free(t);
	return error;
}

void settings_json(struct out *o, bool pages)
{
	bool first = true;
	const struct setting *s;
	char v[256];
	int k;

	put(o, "{\"settings\":[");
	for (s = settings; s->key; s++) {
		bool have;

		if (pages && !setting_on_pages(s))
			continue;
		have = setting_get(s->key, v, sizeof(v));
		put(o, "%s{", first ? "" : ",");
		first = false;
		put_key(o, "key", s->key);
		put(o, ",\"kind\":\"%s\",\"cost\":\"%s\",\"set\":%s,", s->kind == 'c' ? "choice" :
		    s->kind == 'o' ? "ont" : s->kind == 'n' ? "number" : s->kind == 's' ? "secret" : "text",
		    cost_name[s->cost], have ? "true" : "false");
		if (s->kind == 'n')
			put(o, "\"low\":%d,\"high\":%d,", s->low, s->high);
		if (s->kind == 'c')
			put(o, "\"choices\":\"%s\",", s->choices);
		/* A secret goes in and never out */
		put_key(o, "value", s->kind == 's' ? NULL : v);
		put(o, ",");
		put_key(o, "help", s->help);
		put(o, "}");
	}
	put(o, "],\"onts\":[");
	for (k = 0; k < ONTS; k++) {
		put(o, "%s{\"id\":%d,", k ? "," : "", onts[k].id);
		put_key(o, "name", onts[k].name);
		put(o, ",");
		put_key(o, "vendor", onts[k].vendor);
		put(o, ",");
		put_key(o, "model", onts[k].model);
		put(o, ",");
		put_key(o, "label", onts[k].label);
		put(o, ",");
		put_key(o, "hw", onts[k].hw);
		put(o, ",");
		put_key(o, "sw1", onts[k].sw1);
		put(o, ",");
		put_key(o, "sw2", onts[k].sw2);
		put(o, ",");
		put_key(o, "isp", onts[k].isp);
		put(o, ",\"omcc\":%d,\"traffic\":%d,\"pots\":%d,\"hgu\":%s,\"lan\":%d}", onts[k].omcc,
		    onts[k].traffic, onts[k].phones, onts[k].hgu ? "true" : "false", onts[k].lan);
	}
	put(o, "]}");
}

void settings_apply(const struct change *c, int n)
{
	const char *argv[12] = { "/usr/libexec/nijika/apply" };
	bool half = false, host = false, offload = false, lan = false, omci = false, route = false, ntp = false, telnet = false;
	char v[64];
	int i, a = 1;

	for (i = 0; i < n; i++) {
		if (!strncmp(c[i].s->key, "HOST_", 5))
			host = true;
		else if (!strcmp(c[i].s->key, "OFFLOAD"))
			offload = true;
		else if (!strncmp(c[i].s->key, "UNI_", 4) || !strcmp(c[i].s->key, "VLAN_PBIT") || (!strncmp(c[i].s->key, "OMCI_", 5) && c[i].s->cost != COST_REBOOT))
			omci = true;
		else if (!strcmp(c[i].s->key, "LAN_GATEWAY") || !strcmp(c[i].s->key, "LAN_DNS") || !strcmp(c[i].s->key, "LAN_ROUTES") || !strcmp(c[i].s->key, "TIMEZONE"))
			route = true;
		else if (!strncmp(c[i].s->key, "NTP", 3))
			ntp = true;
		else if (!strcmp(c[i].s->key, "TELNET"))
			telnet = true;
		else if (!strcmp(c[i].s->key, "LAN_IP") || !strcmp(c[i].s->key, "LAN_MASK"))
			lan = true;
		else if (c[i].s->cost == COST_INTERNET)
			half = true;
	}
	/* The rules of the Half-Bridge have the management address */
	if (lan) {
		argv[a++] = "lan";
		half = half || (setting_get("HALF_BRIDGE", v, sizeof(v)) && !strcmp(v, "on"));
	}
	if (half)
		argv[a++] = "halfbridge";
	else if (offload)
		argv[a++] = "offload";
	if (host)
		argv[a++] = "host";
	if (omci)
		argv[a++] = "omci";
	if (route)
		argv[a++] = "route";
	if (route || ntp)
		argv[a++] = "ntp";
	if (telnet || lan)
		argv[a++] = "telnet";
	if (a > 1 && !root_dir[0])
		run_program(argv);
}
