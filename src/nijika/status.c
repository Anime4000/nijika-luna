// SPDX-License-Identifier: GPL-2.0-only
/* What the unit does now. Each value is read, none is made up: what is not there is null. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/utsname.h>
#include "nijika.h"

bool dbm(long nw, char *to, size_t room)
{
	/* No light, or none that the module can measure */
	if (nw <= 0)
		return false;
	snprintf(to, room, "%.2f", 10 * log10((double)nw / 1e6));
	return true;
}

static void put_num(struct out *o, const char *key, const char *text, const char *from)
{
	char v[64];

	if (line_value(text, from, ' ', v, sizeof(v)) && v[0])
		put(o, "\"%s\":%ld,", key, atol(v));
	else
		put(o, "\"%s\":null,", key);
}

static void pon_json(struct out *o)
{
	char *p = read_file("/proc/nijika_pon", 4096), *l = read_file("/proc/nijika_optics", 1024);
	char *c = read_file("/proc/nijika_pon_counters", 4096), v[64], d[16];

	put(o, "\"pon\":{");
	put_key(o, "state", line_value(p, "state", ' ', v, sizeof(v)) ? v : NULL);
	put(o, ",");
	put_num(o, "state_seconds", p, "state_seconds");
	put_num(o, "onu_id", p, "onu_id");
	put_num(o, "los", p, "los");
	put_num(o, "fec_lost_words", c, "ds_fec_lost_words");
	put_num(o, "bip_bits", c, "ds_bip_bits");
	/* Read: the ends of the class B+ range are those of G.984.2 */
	put(o, "\"rx_dbm\":%s,", line_value(l, "rx_nw", ' ', v, sizeof(v)) && dbm(atol(v), d, sizeof(d)) ? d : "null");
	put(o, "\"tx_dbm\":%s,", line_value(l, "tx_nw", ' ', v, sizeof(v)) && dbm(atol(v), d, sizeof(d)) ? d : "null");
	put_num(o, "temperature_mc", l, "temperature_mc");
	put_num(o, "bias_ua", l, "bias_ua");
	put_num(o, "supply_uv", l, "supply_uv");
	line_value(p, "alloc_ids", ' ', v, sizeof(v));
	put_key(o, "alloc_ids", v);
	put(o, "}");
	free(p);
	free(l);
	free(c);
}

static void host_json(struct out *o)
{
	char *h = read_file("/proc/nijika_host", 1024), v[64];

	put(o, "\"host\":{");
	put_num(o, "mode", h, "mode");
	put_num(o, "sync", h, "sync");
	put_num(o, "signal", h, "signal");
	put_num(o, "link", h, "link");
	put_num(o, "pause", h, "pause");
	put_num(o, "changed", h, "changed");
	put_key(o, "set", line_value(h, "set", ' ', v, sizeof(v)) ? v : NULL);
	put(o, ",");
	put_key(o, "state", line_value(h, "state", ' ', v, sizeof(v)) ? v : NULL);
	put(o, ",");
	put_key(o, "reason", line_value(h, "reason", ' ', v, sizeof(v)) ? v : NULL);
	put(o, "}");
	free(h);
}

/* The files of pppoe-half-bridge and of ip-up */
static void session_json(struct out *o)
{
	char *s = read_file("/var/run/halfbridge/state", 2048), *p = read_file("/var/run/nijika/session", 1024);
	char *l = read_file("/var/run/halfbridge/leases", 4096), *e = read_file("/proc/nijika_l34_route", 512);
	char *x = read_file("/var/run/nijika/prefix", 1024), v[128];
	bool on = setting_get("HALF_BRIDGE", v, sizeof(v)) && !strcmp(v, "on");
	bool up = on && line_value(s, "ST", '=', v, sizeof(v)) && !strcmp(v, "up");
	long long now = uptime();

	put(o, "\"half_bridge\":{\"on\":%s,\"up\":%s,", on ? "true" : "false", up ? "true" : "false");
	put_key(o, "address", up && line_value(s, "WANIP", '=', v, sizeof(v)) ? v : NULL);
	put(o, ",");
	put_key(o, "gateway", up && line_value(s, "GW", '=', v, sizeof(v)) ? v : NULL);
	put(o, ",\"mtu\":%d,", up && line_value(s, "MTU", '=', v, sizeof(v)) ? atoi(v) : 0);
	put(o, "\"seconds\":%lld,", up && line_value(s, "SINCE", '=', v, sizeof(v)) && atoll(v) <= now ? now - atoll(v) : 0);
	put_key(o, "dns", up && line_value(p, "DNS", '=', v, sizeof(v)) ? v : NULL);
	put(o, ",");
	put_key(o, "prefix", up && line_value(x, "PD", '=', v, sizeof(v)) ? v : NULL);
	put(o, ",");
	put_key(o, "dns6", up && line_value(x, "DNS", '=', v, sizeof(v)) && v[0] ? v : NULL);
	put(o, ",\"router\":%s,\"hardware\":%s,\"hardware6\":%s}", l && l[0] ? "true" : "false",
	    e && strncmp(e, "off", 3) && e[0] ? "true" : "false", e && strchr(e, '/') ? "true" : "false");
	free(s);
	free(p);
	free(l);
	free(e);
	free(x);
}

void status_json(struct out *o)
{
	char *r = read_file("/etc/nijika-release", 2048), *m = read_file("/proc/meminfo", 4096);
	char *h = read_file("/etc/hostname", 128), *a = read_file("/proc/loadavg", 128), v[128];
	char *c = read_file("/proc/cmdline", 2048), *q = read_file("/proc/nijika_omci", 1024);
	struct utsname u;

	if (h)
		h[strcspn(h, "\r\n")] = 0;
	if (a && strchr(a, ' '))
		*strchr(a, ' ') = 0;
	put(o, "{\"device\":{");
	put_key(o, "hostname", h);
	put(o, ",");
	put_key(o, "version", line_value(r, "version", '=', v, sizeof(v)) ? v : NULL);
	put(o, ",");
	put_key(o, "board", line_value(r, "board", '=', v, sizeof(v)) ? v : NULL);
	put(o, ",");
	put_key(o, "kernel", root_dir[0] ? (line_value(r, "kernel", '=', v, sizeof(v)) ? v : NULL) : !uname(&u) ? u.release : NULL);
	put(o, ",");
	put_key(o, "load", a);
	put(o, ",\"slot\":%s,\"uptime\":%lld,", c && strstr(c, "root=31:5") ? "0" : c && strstr(c, "root=31:7") ? "1" : "null", uptime());
	setting_get("ONT_PRESET", v, sizeof(v));
	put_key(o, "ont", v);
	put(o, ",\"memory_total\":%ld,\"memory_free\":%ld}",
	    line_value(m, "MemTotal", ':', v, sizeof(v)) ? atol(v) : 0,
	    line_value(m, "MemAvailable", ':', v, sizeof(v)) ? atol(v) : 0);
	put(o, ",");
	pon_json(o);
	put(o, ",");
	host_json(o);
	put(o, ",\"omci\":{");
	put_num(o, "received", q, "received");
	put(o, "\"sent\":%ld}", line_value(q, "sent", ' ', v, sizeof(v)) ? atol(v) : 0);
	put(o, ",");
	session_json(o);
	put(o, "}");
	free(r);
	free(m);
	free(h);
	free(a);
	free(c);
	free(q);
}

static const char *mode_name(int m)
{
	static const char *const names[] = { "none", "1000BASE-X", "2", "SGMII", "HiSGMII 2.5G", "5", "2500BASE-X", "SGMII, forced" };

	return m >= 0 && m < 8 ? names[m] : "?";
}

void status_print(void)
{
	char *p = read_file("/proc/nijika_pon", 4096), *l = read_file("/proc/nijika_optics", 1024);
	char *r = read_file("/etc/nijika-release", 2048), *h = read_file("/proc/nijika_host", 1024);
	char *s = read_file("/var/run/halfbridge/state", 2048), *e = read_file("/proc/nijika_l34_route", 512);
	char v[128], d[16];
	long long t = uptime();
	bool on;

	line_value(r, "version", '=', v, sizeof(v));
	printf("Firmware Version : %s\n", v[0] ? v : "-");
	printf("Uptime           : %lld d %02lld:%02lld:%02lld\n", t / 86400, t / 3600 % 24, t / 60 % 60, t % 60);
	setting_get("ONT_PRESET", v, sizeof(v));
	printf("ONT Preset       : %s\n", v);
	printf("ONU State        : %s\n", line_value(p, "state", ' ', v, sizeof(v)) ? v : "-");
	if (line_value(l, "rx_nw", ' ', v, sizeof(v)) && dbm(atol(v), d, sizeof(d)))
		printf("Rx Power         : %s dBm\n", d);
	else
		printf("Rx Power         : LOS\n");
	if (line_value(l, "tx_nw", ' ', v, sizeof(v)) && dbm(atol(v), d, sizeof(d)))
		printf("Tx Power         : %s dBm\n", d);
	if (line_value(l, "temperature_mc", ' ', v, sizeof(v)))
		printf("Temperature      : %.1f C\n", atof(v) / 1000);
	line_value(h, "mode", ' ', v, sizeof(v));
	printf("LAN Port         : %s, link %s\n", mode_name(atoi(v)), line_value(h, "link", ' ', d, sizeof(d)) && d[0] == '1' ? "up" : "down");
	on = setting_get("HALF_BRIDGE", v, sizeof(v)) && !strcmp(v, "on");
	if (!on)
		printf("Half-Bridge      : disabled\n");
	else if (line_value(s, "ST", '=', v, sizeof(v)) && !strcmp(v, "up"))
		printf("Half-Bridge      : connected, MTU %s, %s forwarding\n", line_value(s, "MTU", '=', v, sizeof(v)) ? v : "-",
		       e && e[0] && strncmp(e, "off", 3) ? "hardware" : "CPU");
	else
		printf("Half-Bridge      : disconnected\n");
	free(p);
	free(l);
	free(r);
	free(h);
	free(s);
	free(e);
}
