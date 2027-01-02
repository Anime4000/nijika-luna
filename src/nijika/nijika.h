/* SPDX-License-Identifier: GPL-2.0-only */
/* SPDX-FileCopyrightText: 2026 Anime4000, ryukura (https://github.com/ryukora) */
/*
 * nijika: the command line and, as webd, the web server. Both use the same settings and the
 * same status. docs/api.md
 *
 * out.c       text that grows, and JSON     settings.c  the table of settings
 * status.c    what the unit does now        mib.c       the OMCI entities and the VLANs
 * scan.c      PPPoE servers of each VLAN    web.c       HTTP, sign-in, the API
 * flash.c     boot slots, firmware image       logger.c    PON Logger and report
 * announce.c  LLDP and MNDP                     hood.c      drivers, module, OMCI statistics
 * main.c      the commands
 */
#ifndef NIJIKA_H
#define NIJIKA_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

/* ---- out.c ---- */
struct out { char *p; size_t n, room; bool failed; };
void put(struct out *o, const char *format, ...) __attribute__((format(printf, 2, 3)));
void put_bytes(struct out *o, const char *p, size_t n);
void put_json(struct out *o, const char *text);		/* with its quotes, all of it escaped */
void put_key(struct out *o, const char *key, const char *text);	/* "key":"text", null for NULL */

extern const char *root_dir;		/* empty on a unit, a directory in the tests */
const char *in_root(const char *path);	/* one at a time */
char *read_file(const char *path, size_t most);	/* NULL: not there. The caller frees it */
bool write_file(const char *path, const char *text, unsigned int mode);	/* whole or not at all */
/* The value of the line "<key><gap><value>" of a text: false when it has none */
bool line_value(const char *text, const char *key, char gap, char *to, size_t room);
long long uptime(void);			/* seconds */

/* ---- settings.c ---- */
enum cost { COST_NONE, COST_SERVICE, COST_INTERNET, COST_REBOOT };
struct setting {
	const char *key;
	/* c choice, n number, t text, s secret text, a IP addresses, i one IPv4 address, k netmask,
	 * p IPv4 prefix, m MAC address, o ONT, g GPON serial number, v ONU-G vendor */
	char kind;
	const char *choices;	/* c: with | between them. The first one is the default */
	int low, high;		/* n: the range. t, s: the length */
	enum cost cost;
	const char *help;
};
extern const struct setting settings[];
const struct setting *setting_find(const char *key);
bool setting_get(const char *key, char *to, size_t room);	/* false: not set, to has the default */
const char *setting_error(const struct setting *s, const char *value);	/* NULL: good */
/* The form in which a value is kept: a MAC address without separators, 24 as a netmask. Else as it is */
void setting_normal(const struct setting *s, const char *value, char *to, size_t room);
struct change { const struct setting *s; const char *value; };	/* value "" takes it out */
const char *settings_save(const struct change *c, int n);	/* NULL: saved */
void ont_print(void);
void ont_name(char *to, size_t room);	/* the model that omcid reports */
void half_bridge_json(struct out *o);	/* leases and prefixes of the router */
bool image_oem(void);	/* the variant of the image: fewer settings on the pages */
bool developer_on(void);	/* oem with the Developer Options: the pages have nearly all of them */
const char *developer_set(bool on, bool agree);	/* NULL: done */
void developer_json(struct out *o);
bool setting_on_pages(const struct setting *s);
void settings_json(struct out *o, bool pages);
extern const char *const cost_name[];
void settings_apply(const struct change *c, int n);	/* starts the services again that need it */

/* ---- status.c ---- */
void status_json(struct out *o);
void status_print(void);
void routes_json(struct out *o);
bool dbm(long nw, char *to, size_t room);

/* ---- mib.c ---- */
bool mib_load(void);			/* asks omcid for it. False: there is none */
int mib_vlans(uint16_t *to, int room);	/* those of the OLT, in order */
int mib_scan_vlans(uint16_t *to, int room);	/* those of the OLT, else the usual ones when all pass */
void mib_json(struct out *o);		/* no identity, no password */
void vlans_json(struct out *o);
void vlans_print(void);

/* ---- scan.c ---- */
int scan_run(bool once);		/* once: waits for the VLANs of the OLT first */
bool scan_running(void);
void scan_json(struct out *o);
/* PADO: the names of the server and the service. False: another frame */
bool pado_parse(const unsigned char *p, size_t n, const unsigned char *uniq, char *ac, char *service, size_t room);

/* ---- flash.c ---- */
#define FIRMWARE "/var/tmp/firmware.image"
/* The image that the OLT sent, from omcid */
#define OLT_IMAGE "/var/olt/image"
#define OLT_INFO "/var/olt/info"
void olt_image_json(struct out *o);
void flash_json(struct out *o);
int flash_print(void);
const char *flash_refused(void);	/* why no image can be written now. NULL: it can */
bool flash_busy(void);
int flash_job(const char *file, bool write);	/* checks the file, or writes it too. Its exit status */
const char *flash_switch(void);		/* the other slot at the next start. NULL: done */
const char *flash_commit(void);		/* the running slot at each start */
bool agreement_read(char *to, size_t room);	/* to the Developer Options. False: none */
const char *agreement_record(void);	/* NULL: it is there */
int nv_main(int argc, char **argv);

/* ---- logger.c ---- */
int logger_main(bool once);
void capture_json(struct out *o);
int capture_test(void);
void logger_fill(int n);
void logger_lines(struct out *o, unsigned long after);
void report(struct out *o);		/* all of it as text, personal data masked */
void report_mask(struct out *o, const char *text, char *const secret[], int n);

/* ---- ntp.c ---- */
int ntp_main(void);
const char *ntp_ask(const char *name, char *to, size_t room);	/* test build only */
void ntp_move(long long seconds);	/* the times in the files of the Half-Bridge, before the clock jumps */
void time_json(struct out *o);
const char *ntp_parse(const unsigned char *p, size_t n, const unsigned char *cookie, long long sent, long long got,
		      long long *add, int *stratum);

/* ---- hood.c ---- */
void hood_json(struct out *o);

/* ---- announce.c ---- */
int announce(const char *dev, bool print);	/* LLDP and MNDP on the host port. print: only as text */

/* ---- web.c ---- */
int web_main(int argc, char **argv);

int wait_for(pid_t pid);			/* its exit status */
int run_program(const char *const argv[]);	/* its exit status. No shell */
#endif
