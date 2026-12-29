// SPDX-License-Identifier: GPL-2.0-only
// SPDX-FileCopyrightText: 2026 Anime4000, ryukura (https://github.com/ryukora)
/* What the unit does now. Each value is read, none is made up: what is not there is null. */
#include <arpa/inet.h>
#include <math.h>
#include <net/if.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/utsname.h>
#include <time.h>
#include <unistd.h>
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
		put(o, "\"%s\":%lld,", key, atoll(v));	/* counters are longer than 32 bits */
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
	put_num(o, "ds_frames", c, "ds_frames");
	put_num(o, "ds_gem_idle", c, "ds_gem_idle");
	put_num(o, "ds_fec", c, "ds_fec");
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
	{
		char *e = read_file("/sys/module/nijika_eeprom/parameters/state", 32);

		if (e)
			e[strcspn(e, "\n")] = 0;
		put_key(o, "eeprom", e);
		put(o, ",");
		free(e);
	}
	put_num(o, "changed", h, "changed");
	put_key(o, "set", line_value(h, "set", ' ', v, sizeof(v)) ? v : NULL);
	put(o, ",");
	put_key(o, "state", line_value(h, "state", ' ', v, sizeof(v)) ? v : NULL);
	put(o, ",");
	put_key(o, "reason", line_value(h, "reason", ' ', v, sizeof(v)) ? v : NULL);
	put(o, "}");
	free(h);
}

/* The address of the host port. In the tests a file has it: address and mask. */
static void address(char ip[INET_ADDRSTRLEN], char mask[INET_ADDRSTRLEN])
{
	struct ifreq r = { .ifr_name = "eth0" };
	char *t = root_dir[0] ? read_file("/var/run/address", 64) : NULL;
	int s = root_dir[0] ? -1 : socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);

	ip[0] = mask[0] = 0;
	if (t)
		sscanf(t, "%15s %15s", ip, mask);
	free(t);
	if (s < 0)
		return;
	if (!ioctl(s, SIOCGIFADDR, &r))
		inet_ntop(AF_INET, &((struct sockaddr_in *)(void *)&r.ifr_addr)->sin_addr, ip, INET_ADDRSTRLEN);
	if (!ioctl(s, SIOCGIFNETMASK, &r))
		inet_ntop(AF_INET, &((struct sockaddr_in *)(void *)&r.ifr_netmask)->sin_addr, mask, INET_ADDRSTRLEN);
	close(s);
}

static void ont_json(struct out *o)
{
	char ip[INET_ADDRSTRLEN], mask[INET_ADDRSTRLEN], v[64];
	char *mac = read_file("/sys/class/net/eth0/address", 64), *p = read_file("/proc/nijika_pon", 4096);
	char *c = read_file("/proc/nijika_ports", 1024);

	if (mac)
		mac[strcspn(mac, "\r\n")] = 0;
	address(ip, mask);
	put(o, "\"ont\":{");
	put_key(o, "ip", ip[0] ? ip : NULL);
	put(o, ",");
	put_key(o, "mask", mask[0] ? mask : NULL);
	put(o, ",");
	put_key(o, "mac", mac);
	put(o, ",");
	put_key(o, "serial", line_value(p, "serial", ' ', v, sizeof(v)) ? v : NULL);
	put(o, "},\"ports\":{");
	put_num(o, "chip_mc", c, "chip_mc");
	put_num(o, "host_rx_bytes", c, "host_rx_bytes");
	put_num(o, "host_tx_bytes", c, "host_tx_bytes");
	put_num(o, "pon_rx_bytes", c, "pon_rx_bytes");
	put(o, "\"pon_tx_bytes\":%lld}", line_value(c, "pon_tx_bytes", ' ', v, sizeof(v)) ? atoll(v) : 0);
	free(mac);
	free(p);
	free(c);
}

/* Why the switch does not forward, from the service offload. False: it does, or it is not known */
static bool cpu_reason(const char *engine, char *to, size_t room)
{
	static const char *const known[] = { "disabled", "subnet", "router", "refused" };
	char *t = engine && engine[0] && strncmp(engine, "off", 3) ? NULL : read_file("/var/run/nijika/offload", 32);
	size_t i;

	to[0] = 0;
	for (i = 0; t && i < sizeof(known) / sizeof(known[0]); i++)
		if (!strncmp(t, known[i], strlen(known[i])))
			snprintf(to, room, "%s", known[i]);
	free(t);
	return to[0];
}

/* The start of a session is a time of the clock. It began in 1970 with the device, and NTP moves it */
static long long since(long long start, long long now)
{
	long long s = start <= now ? now - start : (long long)time(NULL) - start;

	return s < 0 ? 0 : s;
}

/* The files of pppoe-half-bridge and of ip-up */
static void session_json(struct out *o)
{
	char *s = read_file("/var/run/halfbridge/state", 2048), *p = read_file("/var/run/nijika/session", 1024);
	char *l = read_file("/var/run/halfbridge/leases", 4096), *e = read_file("/proc/nijika_l34_route", 512);
	char *x = read_file("/var/run/nijika/prefix", 1024), *a6 = read_file("/var/run/halfbridge/own6", 64), v[128];
	bool on = setting_get("HALF_BRIDGE", v, sizeof(v)) && !strcmp(v, "on");
	bool up = on && line_value(s, "ST", '=', v, sizeof(v)) && !strcmp(v, "up");
	long long now = uptime();
	int mru;

	put(o, "\"half_bridge\":{\"on\":%s,\"up\":%s,", on ? "true" : "false", up ? "true" : "false");
	put_key(o, "address", up && line_value(s, "WANIP", '=', v, sizeof(v)) ? v : NULL);
	put(o, ",");
	put_key(o, "gateway", up && line_value(s, "GW", '=', v, sizeof(v)) ? v : NULL);
	put(o, ",\"mtu\":%d,", up && line_value(s, "MTU", '=', v, sizeof(v)) ? atoi(v) : 0);
	/* The same as mtu, or less */
	put(o, "\"mtu6\":%d,", up && ((line_value(s, "MTU6", '=', v, sizeof(v)) && atoi(v) > 0) || line_value(s, "MTU", '=', v, sizeof(v))) ? atoi(v) : 0);
	/* What the ISP may send. Null: not told */
	mru = up && line_value(p, "MRU", '=', v, sizeof(v)) ? atoi(v) : 0;
	if (mru > 0)
		put(o, "\"mru\":%d,", mru);
	else
		put(o, "\"mru\":null,");
	put(o, "\"seconds\":%lld,", up && line_value(s, "SINCE", '=', v, sizeof(v)) ? since(atoll(v), now) : 0);
	put_key(o, "dns", up && line_value(p, "DNS", '=', v, sizeof(v)) ? v : NULL);
	put(o, ",");
	/* Of this unit, in the /64 that the ISP announces. Null: the ISP announces none */
	if (a6)
		a6[strcspn(a6, "\n")] = 0;
	put_key(o, "address6", up && a6 && a6[0] ? a6 : NULL);
	put(o, ",");
	put_key(o, "prefix", up && (line_value(x, "PD", '=', v, sizeof(v)) || line_value(x, "RA", '=', v, sizeof(v))) ? v : NULL);
	put(o, ",");
	put_key(o, "dns6", up && line_value(x, "DNS", '=', v, sizeof(v)) && v[0] ? v : NULL);
	put(o, ",");
	put_key(o, "cpu_reason", up && cpu_reason(e, v, sizeof(v)) ? v : NULL);
	put(o, ",\"router\":%s,\"hardware\":%s,\"hardware6\":%s}", l && l[0] ? "true" : "false",
	    e && strncmp(e, "off", 3) && e[0] ? "true" : "false", e && strchr(e, '/') ? "true" : "false");
	free(s);
	free(p);
	free(l);
	free(e);
	free(x);
	free(a6);
}

/* The next word of a line, NULL at its end */
static char *word(char **p)
{
	char *w = *p + strspn(*p, " \t");

	if (!*w)
		return NULL;
	*p = w + strcspn(w, " \t");
	if (**p)
		*(*p)++ = 0;
	return w;
}

/* Leases that have not ended. The files of pppoe-half-bridge:
 * leases   <end> <MAC> <address> <static> <host name>
 * leases6  <end> <DUID> <IAID> <prefix> <link-local address> <static> */
static void leases_json(struct out *o, const char *file, bool v6)
{
	char *t = read_file(file, 65536), *line, *next;
	long long now = time(NULL);
	bool any = false;

	put(o, "\"%s\":[", v6 ? "prefixes" : "leases");
	for (line = t; line && *line; line = next) {
		char *w[6], *p = line;
		int n;

		next = strchr(line, '\n');
		if (next)
			*next++ = 0;
		for (n = 0; n < 6 && (w[n] = word(&p)); n++)
			;
		if (n < (v6 ? 6 : 4) || atoll(w[0]) <= now)
			continue;
		put(o, "%s{", any ? "," : "");
		any = true;
		put(o, "\"seconds\":%lld,\"static\":%s,", atoll(w[0]) - now, w[v6 ? 5 : 3][0] == '1' ? "true" : "false");
		put_key(o, v6 ? "duid" : "mac", w[1]);
		put(o, ",");
		put_key(o, v6 ? "prefix" : "address", w[v6 ? 3 : 2]);
		put(o, ",");
		if (v6)
			put_key(o, "router", strcmp(w[4], "-") ? w[4] : NULL);
		else
			put_key(o, "host", n > 4 && strcmp(w[4], "-") ? w[4] : NULL);
		put(o, "}");
	}
	put(o, "]");
	free(t);
}

void half_bridge_json(struct out *o)
{
	char *s = read_file("/var/run/halfbridge/state", 16384), v[128], *p;
	bool up = line_value(s, "ST", '=', v, sizeof(v)) && !strcmp(v, "up");
	int pool = 0;

	put(o, "{");
	session_json(o);
	setting_get("HALF_BRIDGE_SUBNET", v, sizeof(v));
	put(o, ",");
	put_key(o, "subnet", v[0] ? v : NULL);
	/* POOL has each address for the routers: more than one when the prefix is in use */
	p = s ? strstr(s, "\nPOOL=") : NULL;
	for (p = p ? p + 6 : NULL; p && *p && *p != '\n'; p++)
		pool += p[0] != ' ' && (p[1] == ' ' || p[1] == '\n' || !p[1]);
	put(o, ",\"addresses\":%d,", up ? pool : 0);
	setting_get("HALF_BRIDGE_LEASE", v, sizeof(v));
	put(o, "\"lease_time\":%d,", atoi(v));
	setting_get("HALF_BRIDGE_RECONF", v, sizeof(v));
	put(o, "\"reconfigure\":%s,\"part\":%d,", strcmp(v, "on") ? "false" : "true",
	    up && line_value(s, "P6LEN", '=', v, sizeof(v)) ? atoi(v) : 0);
	leases_json(o, "/var/run/halfbridge/leases", false);
	put(o, ",");
	leases_json(o, "/var/run/halfbridge/leases6", true);
	put(o, "}");
	free(s);
}

void status_json(struct out *o)
{
	char *r = read_file("/etc/nijika-release", 2048), *m = read_file("/proc/meminfo", 4096);
	char *h = read_file("/etc/hostname", 128), *a = read_file("/proc/loadavg", 128), v[128];
	char *c = read_file("/proc/cmdline", 2048), *q = read_file("/proc/nijika_omci", 1024);
	struct utsname u;

	if (h)
		h[strcspn(h, "\r\n")] = 0;
	/* The first three numbers */
	if (a) {
		char *e = a;
		int k;

		for (k = 0; k < 3 && e; k++)
			e = strchr(k ? e + 1 : e, ' ');
		if (e)
			*e = 0;
	}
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
	put(o, ",");
	{
		char *i = read_file("/proc/cpuinfo", 2048), *m2 = i ? strstr(i, "cpu model") : NULL;
		char *t = read_file("/proc/stat", 512);
		long long n[8] = { 0 };

		if (m2 && strchr(m2, ':')) {
			m2 = strchr(m2, ':') + 2;
			m2[strcspn(m2, "\n")] = 0;
		}
		put_key(o, "cpu", m2);
		/* All time of the CPU and its idle time, for the load between two answers */
		if (t && sscanf(t, "cpu %lld %lld %lld %lld %lld %lld %lld %lld", n, n + 1, n + 2, n + 3, n + 4, n + 5, n + 6, n + 7) == 8)
			put(o, ",\"cpu_total\":%lld,\"cpu_idle\":%lld",
			    n[0] + n[1] + n[2] + n[3] + n[4] + n[5] + n[6] + n[7], n[3] + n[4]);
		free(i);
		free(t);
	}
	put(o, ",\"slot\":%s,\"uptime\":%lld,", c && strstr(c, "root=31:5") ? "0" : c && strstr(c, "root=31:7") ? "1" : "null", uptime());
	ont_name(v, sizeof(v));
	put_key(o, "ont", v);
	put(o, ",\"memory_total\":%ld,\"memory_free\":%ld}",
	    line_value(m, "MemTotal", ':', v, sizeof(v)) ? atol(v) : 0,
	    line_value(m, "MemAvailable", ':', v, sizeof(v)) ? atol(v) : 0);
	put(o, ",");
	pon_json(o);
	put(o, ",");
	ont_json(o);
	put(o, ",");
	host_json(o);
	put(o, ",\"omci\":{");
	put_num(o, "received", q, "received");
	put(o, "\"sent\":%ld}", line_value(q, "sent", ' ', v, sizeof(v)) ? atol(v) : 0);
	put(o, ",");
	session_json(o);
	put(o, ",");
	time_json(o);
	put(o, "}");
	free(r);
	free(m);
	free(h);
	free(a);
	free(c);
	free(q);
}

/* The routes in use, without those of the subnets of the devices: [[network, length, gateway, device], ...] */
void routes_json(struct out *o)
{
	char *t = read_file("/proc/net/route", 16384), *line;
	bool any = false;

	put(o, "{\"routes\":[");
	for (line = t ? strchr(t, '\n') : NULL; line && *++line; line = strchr(line, '\n')) {
		char dev[16], net[INET_ADDRSTRLEN], gw[INET_ADDRSTRLEN];
		unsigned int to, via, mask;

		/* Addresses as they are in the memory of the CPU */
		if (sscanf(line, "%15s %x %x %*x %*d %*d %*d %x", dev, &to, &via, &mask) != 4)
			continue;
		put(o, "%s[\"%s\",%d,", any ? "," : "", inet_ntop(AF_INET, &to, net, sizeof(net)), __builtin_popcount(mask));
		put_json(o, via ? inet_ntop(AF_INET, &via, gw, sizeof(gw)) : "");
		put(o, ",");
		put_json(o, dev);
		put(o, "]");
		any = true;
	}
	put(o, "]}");
	free(t);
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
	ont_name(v, sizeof(v));
	printf("ONU Model        : %s\n", v);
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
		printf("Half-Bridge      : connected, MTU %s, %s forwarding%s\n", line_value(s, "MTU", '=', v, sizeof(v)) ? v : "-",
		       e && e[0] && strncmp(e, "off", 3) ? "hardware" : "CPU",
		       !cpu_reason(e, d, sizeof(d)) ? "" : !strcmp(d, "router") ? ", no router connected" : !strcmp(d, "refused") ?
		       ", rejected by switch" : !strcmp(d, "subnet") ? ", routed IPv4 prefix" : ", hardware forwarding disabled");
	else
		printf("Half-Bridge      : disconnected\n");
	free(p);
	free(l);
	free(r);
	free(h);
	free(s);
	free(e);
}
