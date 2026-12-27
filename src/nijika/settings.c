// SPDX-License-Identifier: GPL-2.0-only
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
	{ "PPPOE_PADT", 'c', "on|off", 0, 0, COST_INTERNET,
	  "Send PADT for the previous session before PADI" },
	{ "HALF_BRIDGE_IPV6", 'c', "on|off", 0, 0, COST_INTERNET, "Delegate the IPv6 prefix to the router by DHCPv6-PD" },
	{ "HALF_BRIDGE_DNS", 'a', "", 0, 160, COST_INTERNET,
	  "DNS servers for the router, space separated. Empty: ISP DNS" },
	{ "OFFLOAD", 'c', "on|off", 0, 0, COST_SERVICE, "L34 hardware forwarding" },
	{ "HOST_MODE", 'c', "auto|1|4|6|8", 0, 0, COST_INTERNET,
	  "LAN SerDes: 1 1000BASE-X, 4 HiSGMII, 6 2500BASE-X, 8 HiSGMII locked" },
	{ "HOST_PAUSE", 'c', "off|on", 0, 0, COST_NONE,
	  "Send 802.3x PAUSE frames to the host on buffer congestion" },
	{ "ONT_PRESET", 'o', "", 0, 0, COST_REBOOT, "ONT model reported by OMCI. GPON serial number is not changed" },
	{ "UNI_FIRST", 'c', "veip|pptp", 0, 0, COST_REBOOT,
	  "UNI used for a VLAN provisioned on both VEIP and PPTP" },
	{ "OMCI_REBOOT", 'c', "off|on", 0, 0, COST_REBOOT, "Accept reboot request from the OLT" },
	{ "GPON_SN", 'g', "", 12, 12, COST_REBOOT,
	  "4 letters and 8 hex digits. Empty: factory value" },
	{ "GPON_PLOAM_PASSWD", 's', "", 1, 10, COST_REBOOT,
	  "PLOAM password, max. 10 characters. Empty: factory value" },
	{ NULL }
};

struct ont { int id; const char *name, *vendor, *model, *hw, *sw1, *sw2; int product, traffic, omcc, unknown_ok, phones, hgu, lan; };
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
		printf("%c %-12s %s %s\n", strcmp(v, onts[i].name) ? ' ' : '*', onts[i].name, onts[i].vendor, onts[i].model);
}

const struct setting *setting_find(const char *key)
{
	const struct setting *s;

	for (s = settings; s->key; s++)
		if (!strcmp(s->key, key))
			return s;
	return NULL;
}

static void first_choice(const struct setting *s, char *to, size_t room)
{
	if (s->kind == 'o')
		snprintf(to, room, "%s", onts[0].name);
	else
		snprintf(to, room, "%.*s", (int)strcspn(s->choices, "|"), s->choices);
}

bool setting_get(const char *key, char *to, size_t room)
{
	const struct setting *s = setting_find(key);
	char *t = read_file(FILE_NAME, 16384);
	bool have = line_value(t, key, '=', to, room) && to[0];

	free(t);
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

const char *setting_error(const struct setting *s, const char *v)
{
	size_t n = strlen(v), i;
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
		return "unknown preset";
	case 'n':
		if (n > 6 || strspn(v, "0123456789") != n || (n > 1 && v[0] == '0'))
			return "invalid number";
		return atoi(v) < s->low || atoi(v) > s->high ? "out of range" : NULL;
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
		return (int)n < s->low || (int)n > s->high ? "invalid length" : NULL;
	}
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
		if (c[i].value[0])
			put(&o, "%s=%s\n", c[i].s->key, c[i].value);
	/* The account is in it */
	if (o.failed || !write_file(FILE_NAME, o.p, 0600))
		error = "write failed";
	free(o.p);
	free(t);
	return error;
}

void settings_json(struct out *o)
{
	const struct setting *s;
	char v[256];
	int k;

	put(o, "{\"settings\":[");
	for (s = settings; s->key; s++) {
		bool have = setting_get(s->key, v, sizeof(v));

		put(o, "%s{", s == settings ? "" : ",");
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
		put(o, ",\"hgu\":%s,\"lan\":%d}", onts[k].hgu ? "true" : "false", onts[k].lan);
	}
	put(o, "]}");
}

void settings_apply(const struct change *c, int n)
{
	const char *argv[5] = { "/usr/libexec/nijika/apply" };
	bool half = false, host = false, offload = false;
	int i, a = 1;

	for (i = 0; i < n; i++) {
		if (!strncmp(c[i].s->key, "HOST_", 5))
			host = true;
		else if (!strcmp(c[i].s->key, "OFFLOAD"))
			offload = true;
		else if (c[i].s->cost == COST_INTERNET)
			half = true;
	}
	if (half)
		argv[a++] = "halfbridge";
	else if (offload)
		argv[a++] = "offload";
	if (host)
		argv[a++] = "host";
	if (a > 1 && !root_dir[0])
		run_program(argv);
}
