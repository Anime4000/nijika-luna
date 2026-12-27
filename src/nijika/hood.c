// SPDX-License-Identifier: GPL-2.0-only
// SPDX-FileCopyrightText: 2026 Anime4000, ryukura (https://github.com/ryukora)
/*
 * What the page "Under the Hood" shows beside the status: the counters of the drivers as they are,
 * the data of the module (SFF-8472) and what the OLT asked by OMCI. docs/api.md
 */
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "nijika.h"

/* A file with "<name> <value>" on each line: numbers as numbers, all else as text. No serial number
 * and nothing about the password.
 */
static void pairs(struct out *o, const char *name, const char *file)
{
	char *t = read_file(file, 8192), *line, *next;
	bool any = false;

	put(o, "\"%s\":{", name);
	for (line = t; line && *line; line = next) {
		char *v = line + strcspn(line, " \n"), *end;

		next = strchr(line, '\n');
		if (next)
			*next++ = 0;
		if (!isalpha((unsigned char)*line) || *v != ' ' || !strncmp(line, "serial", 6) || !strncmp(line, "password", 8))
			continue;
		*v++ = 0;
		put(o, any ? "," : "");
		any = true;
		if (*v && strtoll(v, &end, 10) >= 0 && !*end && isdigit((unsigned char)*v)) {
			put_json(o, line);
			put(o, ":%lld", strtoll(v, NULL, 10));
		} else {
			put_key(o, line, v);
		}
	}
	put(o, "}");
	free(t);
}

/* "queue 0 tcont 2 weight 1", "up 0 gem 264 queue 0", "down 0 gem 264 type 2" */
static void bridge_json(struct out *o)
{
	static const struct { const char *name, *format; } kinds[] = {
		{ "queues", "queue %u tcont %u weight %u" }, { "up", "up %u gem %u queue %u" }, { "down", "down %u gem %u type %u" },
	};
	char *t = read_file("/proc/nijika_bridge", 65536), *line;
	unsigned int k, a, b, c;

	put(o, "\"bridge\":{");
	for (k = 0; k < 3; k++) {
		bool any = false;

		put(o, "%s\"%s\":[", k ? "," : "", kinds[k].name);
		for (line = t; line && *line; line = strchr(line, '\n') ? strchr(line, '\n') + 1 : NULL)
			if (sscanf(line, kinds[k].format, &a, &b, &c) == 3) {
				put(o, "%s[%u,%u,%u]", any ? "," : "", a, b, c);
				any = true;
			}
		put(o, "]");
	}
	put(o, "}");
	free(t);
}

/* " 16:       5514 RTL9602C-ICTL   8  nijika-gpon" */
static void irqs_json(struct out *o)
{
	char *t = read_file("/proc/interrupts", 8192), *line, *next;
	bool any = false;

	put(o, "\"irqs\":[");
	for (line = t; line && *line; line = next) {
		unsigned int nr, n;
		char *name;

		next = strchr(line, '\n');
		if (next)
			*next++ = 0;
		name = strrchr(line, ' ');
		if (!name || !name[1] || sscanf(line, " %u: %u", &nr, &n) != 2)
			continue;
		put(o, "%s[", any ? "," : "");
		put_json(o, name + 1);
		put(o, ",%u]", n);
		any = true;
	}
	put(o, "]");
	free(t);
}

static void omci_json(struct out *o)
{
	char *t = read_file("/var/run/omcid.stats", 16384), *line, *next, v[32];
	static const char *const numbers[] = { "requests", "repeated", "dropped", "extended", "failed", "resets" };
	bool any = false;
	size_t i;

	if (!t) {
		put(o, "\"omci\":null");
		return;
	}
	put(o, "\"omci\":{");
	for (i = 0; i < sizeof(numbers) / sizeof(numbers[0]); i++)
		put(o, "\"%s\":%lu,", numbers[i], line_value(t, numbers[i], ' ', v, sizeof(v)) ? strtoul(v, NULL, 10) : 0);
	/* Seconds since the last request */
	if (line_value(t, "last", ' ', v, sizeof(v)) && atoll(v) > 0 && atoll(v) <= uptime())
		put(o, "\"quiet\":%lld,", uptime() - atoll(v));
	else
		put(o, "\"quiet\":null,");
	put(o, "\"types\":[");
	for (line = t; line && *line; line = strchr(line, '\n') ? strchr(line, '\n') + 1 : NULL) {
		unsigned int n;
		char name[32];

		if (sscanf(line, "type %u %31[^\n]", &n, name) != 2)
			continue;
		put(o, "%s[", any ? "," : "");
		put_json(o, name);
		put(o, ",%u]", n);
		any = true;
	}
	put(o, "],\"classes\":[");
	any = false;
	for (line = t; line && *line; line = next) {
		unsigned int class, n, failed, result;
		char how[12], name[64] = "";

		next = strchr(line, '\n');
		if (next)
			*next++ = 0;
		if (sscanf(line, "me %u %11s %u %u %u %63[^\n]", &class, how, &n, &failed, &result, name) < 5)
			continue;
		put(o, "%s{\"class\":%u,\"requests\":%u,\"failed\":%u,\"result\":%u,", any ? "," : "", class, n, failed, result);
		put_key(o, "answer", !strcmp(how, "known") ? "known" : !strcmp(how, "fake") ? "fake" : "refused");
		put(o, ",");
		put_key(o, "name", strcmp(name, "-") ? name : NULL);
		put(o, "}");
		any = true;
	}
	put(o, "]}");
	free(t);
}

/* ---- the module, SFF-8472 */

static int digits(const char *t, unsigned char *to, int room)
{
	unsigned int x;
	int n = 0;

	while (n < room && isxdigit((unsigned char)t[2 * n]) && isxdigit((unsigned char)t[2 * n + 1]) && sscanf(t + 2 * n, "%2x", &x) == 1)
		to[n++] = (unsigned char)x;
	return n;
}

static void text_key(struct out *o, const char *key, const unsigned char *p, int n)
{
	char v[20];
	int i;

	for (i = 0; i < n; i++)
		v[i] = p[i] >= 32 && p[i] < 127 ? (char)p[i] : ' ';
	while (i && v[i - 1] == ' ')
		i--;
	v[i] = 0;
	put_key(o, key, v[0] ? v : NULL);
	put(o, ",");
}

static void module_json(struct out *o)
{
	static const struct { const char *name; int scale, divide; } kinds[] = {
		{ "temperature_mc", 1000, 256 }, { "supply_uv", 100, 1 }, { "bias_ua", 2, 1 }, { "tx_nw", 100, 1 }, { "rx_nw", 100, 1 },
	};
	char *t = read_file("/proc/nijika_module", 2048), *a2 = t ? strstr(t, "\na2 ") : NULL;
	unsigned char a[256], d[256];
	int i, k;

	if (!a2 || strncmp(t, "a0 ", 3) || digits(t + 3, a, 256) != 256 || digits(a2 + 4, d, 256) != 256) {
		put(o, "\"module\":null");
		free(t);
		return;
	}
	/* Some boards have the data in an EEPROM that only the host reaches. Here all of it is 0 then */
	for (i = 0; i < 96 && !a[i] && !d[i % 40]; i++)
		;
	if (i == 96) {
		put(o, "\"module\":{\"blank\":true}");
		free(t);
		return;
	}
	put(o, "\"module\":{\"blank\":false,");
	text_key(o, "vendor", a + 20, 16);
	text_key(o, "part", a + 40, 16);
	text_key(o, "revision", a + 56, 4);
	text_key(o, "serial", a + 68, 16);
	text_key(o, "date", a + 84, 6);
	put(o, "\"wavelength\":%d,\"rate\":%d,\"internal\":%s,\"flags\":%u,\"limits\":{", a[60] << 8 | a[61], a[12] * 100,
	    a[92] & 0x20 ? "true" : "false", (unsigned int)(d[112] << 24 | d[113] << 16 | d[116] << 8 | d[117]));
	/* High and low alarm, high and low warning. Their units are right with internal calibration only */
	for (i = 0; i < 5; i++) {
		put(o, "%s\"%s\":[", i ? "," : "", kinds[i].name);
		for (k = 0; k < 4; k++) {
			int raw = d[8 * i + 2 * k] << 8 | d[8 * i + 2 * k + 1];

			if (!i && raw > 32767)
				raw -= 65536;
			put(o, "%s%d", k ? "," : "", raw * kinds[i].scale / kinds[i].divide);
		}
		put(o, "]");
	}
	put(o, "}}");
	free(t);
}

void hood_json(struct out *o)
{
	put(o, "{");
	pairs(o, "pon", "/proc/nijika_pon");
	put(o, ",");
	pairs(o, "counters", "/proc/nijika_pon_counters");
	put(o, ",");
	pairs(o, "host", "/proc/nijika_host");
	put(o, ",");
	pairs(o, "nic", "/proc/nijika_nic");
	put(o, ",");
	bridge_json(o);
	put(o, ",");
	irqs_json(o);
	put(o, ",");
	module_json(o);
	put(o, ",");
	omci_json(o);
	put(o, "}");
}
