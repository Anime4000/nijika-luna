// SPDX-License-Identifier: GPL-2.0-only
// SPDX-FileCopyrightText: 2026 Anime4000, ryukura (https://github.com/ryukora)
/* nijika <command>, and the web server when the program is called webd */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "nijika.h"

static int usage(void)
{
	puts("Usage: nijika <command> [argument]\n\n"
	     "  status              Show device, PON, LAN port and Half-Bridge status\n"
	     "  vlan                Show VLANs provisioned by the OLT\n"
	     "  scan                PPPoE discovery on each VLAN\n"
	     "  log                 Show the PON Logger\n"
	     "  report              Show the PON report (personal data masked)\n"
	     "  ont [preset]        Show or set the ONT preset\n"
	     "  serdes [mode]       Show or set the LAN SerDes mode: auto, 1, 4, 6, 8\n"
	     "  settings            Show all parameters\n"
	     "  get <KEY>           Show a parameter\n"
	     "  set <KEY> [value]   Set a parameter. No value: restore default\n"
	     "  flash               Show firmware slots\n"
	     "  flash update <file> Verify an image and write it to the other slot\n"
	     "  flash switch        Boot the other slot once\n"
	     "  flash commit        Set the running slot as default\n"
	     "  json <object>       JSON output: status, vlans, mib, settings, halfbridge, flash, hood, route, developer");
	return 2;
}

static int change(const char *key, const char *value)
{
	const struct setting *s = setting_find(key);
	struct change c = { s, value };
	const char *error = s ? setting_error(s, value) : "unknown parameter";

	if (error) {
		fprintf(stderr, "%s: %s\n", key, error);
		return 1;
	}
	error = settings_save(&c, 1);
	if (error) {
		fprintf(stderr, "%s\n", error);
		return 1;
	}
	settings_apply(&c, 1);
	puts(s->cost == COST_REBOOT ? "OK, reboot required" : "OK");
	return 0;
}

static int list(void)
{
	const struct setting *s;
	char v[256];

	for (s = settings; s->key; s++) {
		bool have = setting_get(s->key, v, sizeof(v));

		printf("%-20s %s%s\n", s->key, s->kind == 's' ? (have ? "(set)" : "") : v, have ? "" : " (default)");
	}
	return 0;
}

static int json(const char *what)
{
	struct out o = { 0 };

	if (!strcmp(what, "status"))
		status_json(&o);
	else if (!strcmp(what, "settings"))
		settings_json(&o, false);
	else if (!strcmp(what, "halfbridge"))
		half_bridge_json(&o);
	else if (!strcmp(what, "flash"))
		flash_json(&o);
	else if (!strcmp(what, "developer"))
		developer_json(&o);
	else if (!strcmp(what, "route"))
		routes_json(&o);
	else if (!strcmp(what, "hood") && (mib_load() || true))	/* omcid writes its statistics with the MIB */
		hood_json(&o);
	else if (!strcmp(what, "vlans") && (mib_load() || true))
		vlans_json(&o);
	else if (!strcmp(what, "mib") && (mib_load() || true))
		mib_json(&o);
	else
		return usage();
	if (o.failed || !o.p)
		return 1;
	puts(o.p);
	return 0;
}

static int flash(int argc, char **argv)
{
	static const char *const reboot[] = { "reboot", NULL };
	const char *what = argc > 2 ? argv[2] : "", *error;

	if (argc == 2)
		return flash_print();
	if (!strcmp(what, "update") && argc == 4) {
		char *file = realpath(argv[3], NULL), *t;
		int status;

		error = flash_refused();
		if (!file || error) {
			fprintf(stderr, "%s\n", error ? error : "file not found");
			free(file);
			return 1;
		}
		/* A copy: the file of the user stays */
		{
			const char *const copy[] = { "cp", file, in_root(FIRMWARE), NULL };

			status = run_program(copy);
		}
		free(file);
		if (!status) {
			file = strdup(in_root(FIRMWARE));
			status = file ? flash_job(file, true) : 1;
			free(file);
			t = read_file("/var/run/nijika/flash.log", 16384);
			fputs(t ? t : "", stdout);
			free(t);
		} else {
			fprintf(stderr, "copy of the image failed\n");
		}
		return !!status;
	}
	if (argc != 3 || (strcmp(what, "switch") && strcmp(what, "commit")))
		return -1;
	error = !strcmp(what, "switch") ? flash_switch() : flash_commit();
	if (error) {
		fprintf(stderr, "%s\n", error);
		return 1;
	}
	puts(!strcmp(what, "switch") ? "OK, reboot" : "OK");
	return !strcmp(what, "switch") && !root_dir[0] ? run_program(reboot) : 0;
}

int main(int argc, char **argv)
{
	const char *me = strrchr(argv[0], '/') ? strrchr(argv[0], '/') + 1 : argv[0], *c;
	const struct setting *s;
	char v[256];

	if (!strcmp(me, "webd"))
		return web_main(argc, argv);
	if (!strcmp(me, "nv"))
		return nv_main(argc, argv);
	/* For the tests: all files below this directory, and nothing is started again */
	if (argc > 2 && !strcmp(argv[1], "-R")) {
		root_dir = argv[2];
		argv += 2;
		argc -= 2;
	}
	c = argc > 1 ? argv[1] : "";
#ifdef NIJIKA_TEST
	if (!strcmp(c, "capture"))
		return capture_test();
	if (!strcmp(c, "fill") && argc == 3)
		return logger_fill(atoi(argv[2])), 0;
	if (!strcmp(c, "mask")) {
		char b[4096] = "", *secret[] = { argc > 2 ? argv[2] : (char *)"" };
		struct out o = { 0 };

		b[fread(b, 1, sizeof(b) - 1, stdin)] = 0;
		report_mask(&o, b, secret, 1);
		fwrite(o.p ? o.p : "", 1, o.n, stdout);
		return 0;
	}
	if (!strcmp(c, "ntp") && argc == 4 && !strcmp(argv[2], "move")) {
		ntp_move(atoll(argv[3]));
		return 0;
	}
	if (!strcmp(c, "ntp") && argc == 4 && !strcmp(argv[2], "ask")) {	/* a real server: by hand, not in a test */
		puts(ntp_ask(argv[3], (char[80]){ 0 }, 80));
		return 0;
	}
	if (!strcmp(c, "ntp") && argc == 6) {	/* answer and mark in hexadecimal, sent and got */
		unsigned char b[2][128] = { { 0 } };
		size_t n[2], k;
		unsigned int i, x;
		long long add = 0;
		const char *error;
		int stratum = 0;

		for (i = 0; i < 2; i++)
			for (n[i] = 0, k = 0; k < sizeof(b[0]) && sscanf(argv[2 + i] + 2 * k, "%2x", &x) == 1; k++)
				b[i][n[i]++] = (unsigned char)x;
		error = ntp_parse(b[0], n[0], b[1], atoll(argv[4]), atoll(argv[5]), &add, &stratum);
		if (error)
			puts(error);
		else
			printf("%lld %d\n", add, stratum);
		return 0;
	}
	if (!strcmp(c, "pado") && argc == 4) {	/* mark and frame, both in hexadecimal */
		unsigned char b[2][1600] = { { 0 } };
		char ac[80], service[80];
		size_t n[2], k;
		unsigned int i, x;

		for (i = 0; i < 2; i++)
			for (n[i] = 0, k = 0; k < sizeof(b[0]) && sscanf(argv[2 + i] + 2 * k, "%2x", &x) == 1; k++)
				b[i][n[i]++] = (unsigned char)x;
		if (!pado_parse(b[1], n[1], b[0], ac, service, sizeof(ac)))
			return 1;
		printf("%s|%s\n", ac, service);
		return 0;
	}
#endif
	if (!strcmp(c, "webd"))
		return web_main(argc - 1, argv + 1);
	if (!strcmp(c, "nv"))
		return nv_main(argc - 1, argv + 1);
	if (!strcmp(c, "flash")) {
		int rc = flash(argc, argv);

		return rc < 0 ? usage() : rc;
	}
	if (!strcmp(c, "announce") && (argc == 2 || (argc == 3 && !strcmp(argv[2], "print"))))
		return announce("eth0", argc == 3);
	if (!strcmp(c, "ntp") && argc == 2)
		return ntp_main();
	if (!strcmp(c, "logger") && (argc == 2 || (argc == 3 && !strcmp(argv[2], "once"))))
		return logger_main(argc == 3);
	if (!strcmp(c, "log") && argc == 2) {
		struct out o = { 0 };

		logger_lines(&o, 0);
		fwrite(o.p ? o.p : "", 1, o.n, stdout);
		return 0;
	}
	if (!strcmp(c, "report") && argc == 2) {
		struct out o = { 0 };

		report(&o);
		fwrite(o.p ? o.p : "", 1, o.n, stdout);
		return o.failed;
	}
	if (!strcmp(c, "status") && argc == 2)
		return status_print(), 0;
	if (!strcmp(c, "vlan") && argc == 2)
		return mib_load(), vlans_print(), 0;
	if (!strcmp(c, "scan") && (argc == 2 || (argc == 3 && !strcmp(argv[2], "once"))))
		return scan_run(argc == 3);
	if (!strcmp(c, "json") && argc == 3)
		return json(argv[2]);
	if (!strcmp(c, "settings") && argc == 2)
		return list();
	if (!strcmp(c, "ont") && argc == 3)
		return change("ONT_PRESET", argv[2]);
	if (!strcmp(c, "ont") && argc == 2)
		return ont_print(), 0;
	if (!strcmp(c, "serdes") && argc == 3)
		return change("HOST_MODE", argv[2]);
	if (!strcmp(c, "serdes") && argc == 2) {
		char *t = read_file("/proc/nijika_host", 1024);

		fputs(t ? t : "LAN port driver not available\n", stdout);
		free(t);
		return 0;
	}
	if (!strcmp(c, "set") && (argc == 3 || argc == 4))
		return change(argv[2], argc == 4 ? argv[3] : "");
	if (!strcmp(c, "get") && argc == 3 && (s = setting_find(argv[2]))) {
		bool have = setting_get(argv[2], v, sizeof(v));

		puts(s->kind == 's' ? (have ? "(set)" : "(not set)") : v);
		return 0;
	}
	return usage();
}
