// SPDX-License-Identifier: GPL-2.0-only
// SPDX-FileCopyrightText: 2026 Anime4000, ryukura (https://github.com/ryukora)
/*
 * webd [-l address[:port]]... [-i interface [-6]] [-w directory] [-R directory]
 *
 * Serves the pages and the API of docs/api.md. One process, no thread. A request that changes
 * something needs the session, the same origin and the header X-Nijika.
 *
 * It listens on the host port only (-i): a connection from the fibre or from the PPPoE session
 * comes in on another device and gets no answer.
 *
 * -6: also on the IPv6 link-local address that the interface has from its MAC address. A program finds
 * the unit by that alone, whatever its IP address is. An address of IPv6 is written as [address].
 */
#include <arpa/inet.h>
#include <crypt.h>
#include <errno.h>
#include <fcntl.h>
#include <net/if.h>
#include <netinet/in.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/ioctl.h>
#include <sys/klog.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/wait.h>
#include <syslog.h>
#include <time.h>
#include <unistd.h>
#include "nijika.h"

#ifndef IPV6_FREEBIND
#define IPV6_FREEBIND 78	/* linux/in6.h */
#endif

enum { LISTEN = 4, CONNS = 8, REQUEST = 8192, SESSIONS = 4, SESSION_TIME = 1800, IDLE = 10,
#ifdef NIJIKA_TEST
	TRIAL = 3,
#else
	TRIAL = 120,
#endif
	 FIELDS = 24, IMAGE = 4 << 20 };

#define SETTINGS "/etc/config/nijika/settings"
#define BEFORE "/etc/config/nijika/settings.before"

struct request {
	char *method, *path, *body, *host, *origin, *cookie;
	bool marked;		/* X-Nijika: a form of another page cannot send it */
	size_t length;
	bool image;		/* a firmware image: its bytes go to a file, not through the request */
	size_t here;		/* of the body, that came with the head */
};
struct conn { int up; size_t left;	/* the image that comes in, and how much of it is not here */
	int down; size_t rest;	/* a file that goes out in parts, and how much of it is left */
	int fd; char in[REQUEST + 1]; size_t got; struct out out; size_t sent; long long since; };

static struct conn conns[CONNS];
static struct { char token[33]; long long used; } sessions[SESSIONS];
static struct { char text[INET6_ADDRSTRLEN + 8]; } own[LISTEN];	/* what a Host header may be */
static int own_n;
static const char *www = "/www";
static int wrong;			/* passwords since the last good one */
static long long locked_until, trial_until;

static long long now(void)
{
	struct timespec t;

	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec;
}

static bool random_hex(char *to, size_t bytes)
{
	unsigned char b[32];
	int fd = open("/dev/urandom", O_RDONLY | O_CLOEXEC);
	size_t i;
	bool ok = fd >= 0 && bytes <= sizeof(b) && read(fd, b, bytes) == (ssize_t)bytes;

	if (fd >= 0)
		close(fd);
	for (i = 0; ok && i < bytes; i++)
		sprintf(to + 2 * i, "%02x", b[i]);
	return ok;
}

/* The time does not tell where two texts differ */
static bool same(const char *a, const char *b)
{
	size_t n = strlen(a), i;
	unsigned int d = n != strlen(b);

	for (i = 0; !d && i < n; i++)
		;
	if (d)
		return false;
	for (i = 0; i < n; i++)
		d |= (unsigned char)a[i] ^ (unsigned char)b[i];
	return !d;
}

/* ---- the password of root */

static bool stored_password(char *to, size_t room)
{
	char *t = read_file("/etc/shadow", 4096), *p, *line;
	bool found = false;

	to[0] = 0;
	for (line = t; line && !found; line = strchr(line, '\n') ? strchr(line, '\n') + 1 : NULL)
		if (!strncmp(line, "root:", 5)) {
			p = line + 5;
			snprintf(to, room, "%.*s", (int)strcspn(p, ":\n"), p);
			found = true;
		}
	free(t);
	return found;
}

/* A test image has none. The pages warn about it. */
static bool no_password(void)
{
	char v[256];

	return stored_password(v, sizeof(v)) && !v[0];
}

/* Still the one of the image, which everyone can know */
static bool default_password(void)
{
	char *t = read_file("/etc/shadow.default", 4096), now[256], first[256];
	bool same_one = stored_password(now, sizeof(now)) && now[0] && line_value(t, "root", ':', first, sizeof(first));

	free(t);
	return same_one && !strncmp(first, now, strlen(now)) && first[strlen(now)] == ':';
}

static bool password_right(const char *given)
{
	char v[256];
	const char *c;

	if (!stored_password(v, sizeof(v)))
		return false;
	if (!v[0])
		return !given[0];
	if (v[0] == '*' || v[0] == '!')
		return false;
	c = crypt(given, v);
	return c && c[0] != '*' && same(c, v);
}

static const char *password_change(const char *new)
{
	char salt[24], hex[17], *c, *t, *line;
	struct out o = { 0 };
	bool ok;

	if (strlen(new) < 8 || strlen(new) > 64)
		return "invalid password length (8-64)";
	if (!random_hex(hex, 8))
		return "random source failed";
	snprintf(salt, sizeof(salt), "$6$%s$", hex);
	c = crypt(new, salt);
	if (!c || strncmp(c, "$6$", 3))
		return "password hash failed";
	t = read_file("/etc/shadow", 4096);
	for (line = t; line && *line; line = strchr(line, '\n') ? strchr(line, '\n') + 1 : NULL) {
		int n = (int)strcspn(line, "\n");

		if (!strncmp(line, "root:", 5)) {
			const char *rest = strchr(line + 5, ':');

			put(&o, "root:%s%.*s\n", c, rest && rest < line + n ? (int)(line + n - rest) : 0, rest ? rest : "");
		} else {
			put(&o, "%.*s\n", n, line);
		}
	}
	/* The first is for the next boot, the second is the one in use */
	ok = o.p && !o.failed && write_file("/etc/config/nijika/shadow", o.p, 0600) &&
	     write_file("/var/etc/shadow", o.p, 0600);
	free(o.p);
	free(t);
	return ok ? NULL : "write failed";
}

/* ---- sessions */

static int session_of(const struct request *r)
{
	const char *c = r->cookie;
	char token[33];
	int i;

	for (; c; c = strchr(c, ';') ? strchr(c, ';') + 1 : NULL) {
		c += strspn(c, " ");
		if (strncmp(c, "nijika=", 7) || strcspn(c + 7, "; ") != 32)
			continue;
		memcpy(token, c + 7, 32);
		token[32] = 0;
		for (i = 0; i < SESSIONS; i++)
			if (sessions[i].token[0] && now() - sessions[i].used < SESSION_TIME &&
			    same(sessions[i].token, token)) {
				sessions[i].used = now();
				return i;
			}
	}
	return -1;
}

/* ---- answers */

static void answer(struct out *o, int code, const char *type, const char *more, const char *p, size_t n)
{
	static const struct { int code; const char *text; } names[] = {
		{ 200, "OK" }, { 304, "Not Modified" }, { 400, "Bad Request" }, { 401, "Unauthorized" },
		{ 403, "Forbidden" }, { 404, "Not Found" }, { 405, "Method Not Allowed" }, { 409, "Conflict" },
		{ 413, "Content Too Large" }, { 429, "Too Many Requests" }, { 500, "Internal Server Error" }
	};
	const char *text = "Error";
	size_t i;

	for (i = 0; i < sizeof(names) / sizeof(names[0]); i++)
		if (names[i].code == code)
			text = names[i].text;
	put(o, "HTTP/1.1 %d %s\r\nContent-Type: %s\r\nContent-Length: %zu\r\nConnection: close\r\n"
	    "X-Content-Type-Options: nosniff\r\nReferrer-Policy: no-referrer\r\n"
	    "Content-Security-Policy: default-src 'none'; script-src 'self'; style-src 'self'; img-src 'self' data:; "
	    "connect-src 'self'; form-action 'none'; base-uri 'none'; frame-ancestors 'none'\r\n%s\r\n",
	    code, text, type, n, more ? more : "Cache-Control: no-store\r\n");
	if (n && p)	/* else the content comes from a file */
		put_bytes(o, p, n);
}

static void answer_json(struct out *o, int code, struct out *j)
{
	if (j->failed || !j->p)
		answer(o, 500, "application/json", NULL, "{\"error\":\"no memory\"}", 21);
	else
		answer(o, code, "application/json", NULL, j->p, j->n);
	free(j->p);
}

static void say(struct out *o, int code, const char *error)
{
	struct out j = { 0 };

	if (error) {
		put(&j, "{");
		put_key(&j, "error", error);
		put(&j, "}");
	} else {
		put(&j, "{\"ok\":true}");
	}
	answer_json(o, code, &j);
}

static void page(struct out *o, const char *path)
{
	static const struct { const char *end, *type; } types[] = {
		{ ".html", "text/html; charset=utf-8" }, { ".css", "text/css; charset=utf-8" },
		{ ".js", "text/javascript; charset=utf-8" }, { ".svg", "image/svg+xml" }, { ".txt", "text/plain; charset=utf-8" }
	};
	const char *name = strcmp(path, "/") ? path + 1 : "index.html", *type = NULL;
	char file[128], *p;
	struct stat s;
	size_t n = strlen(name), i, k;
	int fd;

	for (i = 0; i < sizeof(types) / sizeof(types[0]); i++) {
		k = strlen(types[i].end);
		if (n > k && !strcmp(name + n - k, types[i].end))
			type = types[i].type;
	}
	/* One directory with plain names: no way out of it */
	if (!type || n > 40 || name[0] == '.' || strspn(name, "abcdefghijklmnopqrstuvwxyz0123456789-.") != n) {
		say(o, 404, "not found");
		return;
	}
	snprintf(file, sizeof(file), "%s/%s.gz", www, name);
	fd = open(file, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
	p = NULL;
	if (fd >= 0 && !fstat(fd, &s) && S_ISREG(s.st_mode) && s.st_size < 256 * 1024)
		p = malloc((size_t)s.st_size + 1);
	if (p && read(fd, p, (size_t)s.st_size) == s.st_size)
		answer(o, 200, type, "Content-Encoding: gzip\r\nCache-Control: no-cache\r\n", p, (size_t)s.st_size);
	else
		say(o, 404, "not found");
	free(p);
	if (fd >= 0)
		close(fd);
}

/* ---- the body of a request: key=value&key=value */

static int nibble(char c)
{
	return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
}

static bool decode(char *s)
{
	char *to = s;

	for (; *s; s++) {
		if (*s == '%') {
			int a = nibble(s[1]), b = a < 0 ? -1 : nibble(s[2]);

			if (b < 0 || !(a | b))
				return false;	/* also no zero byte */
			*to++ = (char)(a << 4 | b);
			s += 2;
		} else {
			*to++ = *s == '+' ? ' ' : *s;
		}
	}
	*to = 0;
	return true;
}

struct field { char *key, *value; };
static int fields(char *body, struct field *f)
{
	int n = 0;
	char *next;

	for (; body && *body; body = next) {
		next = strchr(body, '&');
		if (next)
			*next++ = 0;
		if (n == FIELDS)
			return -1;
		f[n].key = body;
		f[n].value = strchr(body, '=');
		if (!f[n].value)
			return -1;
		*f[n].value++ = 0;
		if (!decode(f[n].key) || !decode(f[n].value))
			return -1;
		n++;
	}
	return n;
}

static const char *field(const struct field *f, int n, const char *key)
{
	int i;

	for (i = 0; i < n; i++)
		if (!strcmp(f[i].key, key))
			return f[i].value;
	return NULL;
}

/* ---- what a request does */

/* Work that takes seconds: a grandchild, which init takes over */
static bool detach(void)
{
	pid_t pid = fork();
	int i;

	if (pid) {
		if (pid > 0)
			while (waitpid(pid, NULL, 0) < 0 && errno == EINTR)
				;
		return false;
	}
	if (fork())
		_exit(0);
	setsid();
	for (i = 3; i < 64; i++)
		close(i);
	signal(SIGPIPE, SIG_DFL);
	return true;
}

static void login(struct out *o, const struct field *f, int n)
{
	const char *u = field(f, n, "username"), *p = field(f, n, "password");
	char cookie[160];
	int i, at = 0;

	if (now() < locked_until) {
		say(o, 429, "login locked, retry later");
		return;
	}
	/* root is the only user. The answer does not tell which of the two was wrong */
	if (!u || strcmp(u, "root") || !p || strlen(p) > 64 || !password_right(p)) {
		wrong++;
		if (wrong >= 3)
			locked_until = now() + (wrong > 7 ? 60 : 2 << (wrong - 3));
		syslog(LOG_WARNING, "login failed");
		say(o, 401, "invalid username or password");
		return;
	}
	wrong = 0;
	for (i = 0; i < SESSIONS; i++) {
		if (!sessions[i].token[0] || now() - sessions[i].used >= SESSION_TIME) {
			at = i;
			break;
		}
		if (sessions[i].used < sessions[at].used)
			at = i;
	}
	if (!random_hex(sessions[at].token, 16)) {
		sessions[at].token[0] = 0;
		say(o, 500, "random source failed");
		return;
	}
	sessions[at].used = now();
	snprintf(cookie, sizeof(cookie), "Set-Cookie: nijika=%s; Path=/; HttpOnly; SameSite=Strict\r\nCache-Control: no-store\r\n",
		 sessions[at].token);
	answer(o, 200, "application/json", cookie, "{\"ok\":true}", 11);
}

static void apply_all(void)
{
	const struct change c[] = { { setting_find("HALF_BRIDGE"), "" }, { setting_find("HOST_MODE"), "" },
		{ setting_find("LAN_IP"), "" }, { setting_find("LAN_GATEWAY"), "" } };

	settings_apply(c, 4);
}

/* The settings before the trial come back */
static void trial_back(void)
{
	char *t = read_file(BEFORE, 16384);

	trial_until = 0;
	if (t && write_file(SETTINGS, t, 0600)) {
		unlink(in_root(BEFORE));
		syslog(LOG_NOTICE, "confirm timeout, configuration restored");
		if (detach()) {
			apply_all();
			_exit(0);
		}
	}
	free(t);
}

static void save(struct out *o, const struct field *f, int n)
{
	struct change c[FIELDS];
	enum cost cost = COST_NONE;
	const char *error;
	struct out j = { 0 };
	char *before, text[200];
	bool trial = false;
	int i, k;

	for (i = 0; i < n; i++) {
		c[i].s = setting_find(f[i].key);
		c[i].value = f[i].value;
		for (k = 0; k < i; k++)
			if (c[k].s == c[i].s)
				c[i].s = NULL;
		error = !c[i].s ? "unknown or duplicate parameter" : !setting_on_pages(c[i].s) ? "not available in this firmware" :
			setting_error(c[i].s, f[i].value);
		if (error) {
			snprintf(text, sizeof(text), "%.40s: %s", f[i].key, error);
			say(o, 400, text);
			return;
		}
		if (c[i].s->cost > cost)
			cost = c[i].s->cost;
		/* These can cut off the one who changes them */
		if (!strcmp(c[i].s->key, "HALF_BRIDGE") || !strcmp(c[i].s->key, "HOST_MODE") ||
		    !strcmp(c[i].s->key, "LAN_IP") || !strcmp(c[i].s->key, "LAN_MASK") ||
		    !strcmp(c[i].s->key, "LAN_GATEWAY") || !strcmp(c[i].s->key, "LAN_ROUTES"))
			trial = true;
	}
	if (!n) {
		say(o, 400, "no parameter");
		return;
	}
	if (trial && !trial_until) {
		before = read_file(SETTINGS, 16384);
		trial = write_file(BEFORE, before ? before : "", 0600);
		free(before);
		if (!trial) {
			say(o, 500, "write failed");
			return;
		}
	}
	error = settings_save(c, n);
	if (error) {
		if (trial && !trial_until)
			unlink(in_root(BEFORE));
		say(o, strcmp(error, "write failed") ? 400 : 500, error);
		return;
	}
	if (trial)
		trial_until = now() + TRIAL;
	syslog(LOG_NOTICE, "%d parameters changed", n);
	put(&j, "{\"ok\":true,\"cost\":\"%s\",\"confirm_seconds\":%d}", cost_name[cost], trial ? TRIAL : 0);
	answer_json(o, 200, &j);
	if (detach()) {
		settings_apply(c, n);
		_exit(0);
	}
}

static void session_state(struct out *o, bool in)
{
	struct out j = { 0 };
	char *h = read_file("/etc/hostname", 64), *r = read_file("/etc/nijika-release", 2048), v[64];

	if (h)
		h[strcspn(h, "\r\n")] = 0;
	put(&j, "{\"signed_in\":%s,", in ? "true" : "false");
	put_key(&j, "hostname", h);
	put(&j, ",");
	put_key(&j, "version", line_value(r, "version", '=', v, sizeof(v)) ? v : NULL);
	/* Before the sign-in nobody learns that there is no password */
	put(&j, ",\"no_password\":%s,\"default_password\":%s,\"oem\":%s,\"developer\":%s,\"confirm_seconds\":%lld}", in ? no_password() ? "true" : "false" : "null",
	    in ? default_password() ? "true" : "false" : "null", image_oem() ? "true" : "false",
	    in && developer_on() ? "true" : "false", in && trial_until > now() ? trial_until - now() : 0);
	free(h);
	free(r);
	answer_json(o, 200, &j);
}

static void kernel_log(struct out *o)
{
	enum { ROOM = 65536 };
	char *p = root_dir[0] ? NULL : malloc(ROOM + 1);
	int n = p ? klogctl(3, p, ROOM) : 0;

	if (root_dir[0]) {
		p = read_file("/var/log/kernel", ROOM);
		n = p ? (int)strlen(p) : 0;
	}
	answer(o, 200, "text/plain; charset=utf-8", NULL, p ? p : "", n > 0 ? (size_t)n : 0);
	free(p);
}

static void restart(struct out *o)
{
	static const char *const argv[] = { "reboot", NULL };

	say(o, 200, NULL);
	if (!root_dir[0] && detach()) {
		sleep(1);
		_exit(run_program(argv));
	}
}

/* ---- a firmware image */

static bool uploading(void)
{
	int i;

	for (i = 0; i < CONNS; i++)
		if (conns[i].fd >= 0 && conns[i].up > 0)
			return true;
	return false;
}

static long available_kb(void)
{
	char *t = read_file("/proc/meminfo", 4096), v[32];
	long kb = line_value(t, "MemAvailable", ':', v, sizeof(v)) ? atol(v) : 0;

	free(t);
	return kb;
}

/* The copy of the image that the OLT sent. It can be larger than what fits in the RAM a second time */
static void olt_image_send(struct conn *c, const struct request *r)
{
	char *t = read_file(OLT_INFO, 512), crc[16], kind[16] = "", more[128];
	struct stat s;
	int fd;

	if (strcmp(r->method, "GET")) {
		say(&c->out, 405, "method not allowed");
	} else if (session_of(r) < 0) {
		say(&c->out, 401, "login required");
	} else if ((fd = open(in_root(OLT_IMAGE), O_RDONLY | O_CLOEXEC | O_NOFOLLOW)) < 0 || fstat(fd, &s) || !s.st_size) {
		if (fd >= 0)
			close(fd);
		say(&c->out, 404, "no image of the OLT");
	} else {
		if (!line_value(t, "crc", ' ', crc, sizeof(crc)) || strspn(crc, "0123456789abcdef") != 8 || crc[8])
			snprintf(crc, sizeof(crc), "unknown");
		snprintf(more, sizeof(more), "Content-Disposition: attachment; filename=\"olt-image-%s.%s\"\r\nCache-Control: no-store\r\n", crc,
			 line_value(t, "kind", ' ', kind, sizeof(kind)) && (!strcmp(kind, "xml") || !strcmp(kind, "voip")) ? "xml" : !strcmp(kind, "text") ? "txt" : "bin");
		answer(&c->out, 200, "application/octet-stream", more, NULL, (size_t)s.st_size);
		c->down = fd;
		c->rest = (size_t)s.st_size;
	}
	free(t);
}

/* The next part. False: all of it is out, or it cannot be read */
static bool next_part(struct conn *c)
{
	static char b[16384];
	ssize_t n;

	if (c->down <= 0 || !c->rest)
		return false;
	n = read(c->down, b, c->rest < sizeof(b) ? c->rest : sizeof(b));
	if (n <= 0)
		return false;
	c->rest -= (size_t)n;
	c->out.n = c->sent = 0;
	put_bytes(&c->out, b, (size_t)n);
	return !c->out.failed;
}

static void olt_image_delete(struct out *o)
{
	char *t = read_file(OLT_INFO, 512), v[32];
	bool comes = line_value(t, "state", ' ', v, sizeof(v)) && !strcmp(v, "receiving");

	free(t);
	if (comes) {
		say(o, 409, "download by the OLT in progress");
		return;
	}
	unlink(in_root(OLT_IMAGE));
	unlink(in_root(OLT_INFO));
	say(o, 200, NULL);
}

/* The check or the write goes on when this program ends. GET /api/flash tells how it is */
static void firmware_job(bool write)
{
	char *file = strdup(in_root(FIRMWARE));

	unlink(in_root("/var/run/nijika/flash.log"));
	if (file && detach())
		_exit(flash_job(file, write));
	free(file);
}

static void firmware_write(struct out *o)
{
	char *log = read_file("/var/run/nijika/flash.log", 16384);
	const char *no = uploading() ? "upload in progress" : flash_refused();

	if (!no && (!log || !strstr(log, "\nchecked 0\n") || access(in_root(FIRMWARE), R_OK)))
		no = "no checked image";
	free(log);
	say(o, no ? 409 : 200, no);
	if (!no)
		firmware_job(true);
}

/* The head is here: from now on the bytes go to the file */
static void image_start(struct conn *c, struct request *r)
{
	char origin[64];
	const char *no = NULL;
	struct statvfs v;
	int code = 409;

	snprintf(origin, sizeof(origin), "http://%s", r->host);
	if (!r->marked || !r->origin || strcmp(r->origin, origin))
		code = 403, no = "origin check failed";
	else if (session_of(r) < 0)
		code = 401, no = "login required";
	else if (!r->length || r->length > IMAGE)
		code = 413, no = "invalid image size";
	else if (uploading())
		no = "upload in progress";
	else
		no = flash_refused();
	if (!no) {
		mkdir(in_root("/var/tmp"), 01777);
		unlink(in_root(FIRMWARE));
		if (statvfs(in_root("/var/tmp"), &v) || (unsigned long long)v.f_bavail * v.f_frsize < r->length + (512 << 10))
			code = 500, no = "not enough memory";
		else if (!root_dir[0] && available_kb() < (long)(r->length >> 10) + (3 << 10))
			code = 500, no = access(in_root(OLT_IMAGE), F_OK) ? "not enough memory" : "not enough memory, delete the image of the OLT";
	}
	if (!no) {
		c->up = open(in_root(FIRMWARE), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
		if (c->up < 0)
			c->up = 0, code = 500, no = "not enough memory";
	}
	if (no) {
		say(&c->out, code, no);
		return;
	}
	c->left = r->length;
}

static void image_bytes(struct conn *c, const char *p, size_t n)
{
	if (n > c->left)
		n = c->left;
	if (n && write(c->up, p, n) != (ssize_t)n) {
		say(&c->out, 500, "not enough memory");
		return;		/* drop() takes the file away */
	}
	c->left -= n;
	if (c->left)
		return;
	close(c->up);
	c->up = 0;
	say(&c->out, 200, NULL);
	firmware_job(false);
}

static void api(struct out *o, struct request *r)
{
	const char *what = r->path + 5;
	bool post = !strcmp(r->method, "POST");
	int in = session_of(r), n = 0;
	struct field f[FIELDS];
	struct out j = { 0 };

	if (!post && strcmp(r->method, "GET")) {
		say(o, 405, "method not allowed");
		return;
	}
	if (post) {
		char origin[64];

		snprintf(origin, sizeof(origin), "http://%s", r->host);
		if (!r->marked || !r->origin || strcmp(r->origin, origin)) {
			say(o, 403, "origin check failed");
			return;
		}
		n = fields(r->body, f);
		if (n < 0) {
			say(o, 400, "malformed form data");
			return;
		}
	}
	if (!post && !strcmp(what, "session")) {
		session_state(o, in >= 0);
		return;
	}
	if (post && !strcmp(what, "login")) {
		login(o, f, n);
		return;
	}
	if (in < 0) {
		say(o, 401, "login required");
		return;
	}
	if (post) {
		if (!strcmp(what, "logout")) {
			memset(&sessions[in], 0, sizeof(sessions[in]));
			say(o, 200, NULL);
		} else if (!strcmp(what, "settings")) {
			save(o, f, n);
		} else if (!strcmp(what, "confirm")) {
			trial_until = 0;
			unlink(in_root(BEFORE));
			say(o, 200, NULL);
		} else if (!strcmp(what, "revert")) {
			if (trial_until)
				trial_back();
			say(o, 200, NULL);
		} else if (!strcmp(what, "password")) {
			const char *old = field(f, n, "old"), *new = field(f, n, "new"), *error;

			if (now() < locked_until || !old || !new || !password_right(old)) {
				if (++wrong >= 3)
					locked_until = now() + (wrong > 7 ? 60 : 2 << (wrong - 3));
				say(o, 403, "invalid old password");
				return;
			}
			error = password_change(new);
			if (!error)	/* the other sessions end */
				for (n = 0; n < SESSIONS; n++)
					if (n != in)
						memset(&sessions[n], 0, sizeof(sessions[n]));
			say(o, error ? 400 : 200, error);
		} else if (!strcmp(what, "scan")) {
			if (scan_running()) {
				say(o, 409, "discovery already running");
				return;
			}
			say(o, 200, NULL);
			if (!root_dir[0] && detach()) {
				scan_run(false);
				_exit(0);
			}
		} else if (!strcmp(what, "reboot")) {
			restart(o);
		} else if (!strcmp(what, "olt-image/delete")) {
			olt_image_delete(o);
		} else if (!strcmp(what, "flash/write")) {
			firmware_write(o);
		} else if (!strcmp(what, "flash/switch")) {
			const char *no = uploading() ? "upload in progress" : flash_switch();

			if (no)
				say(o, 409, no);
			else
				restart(o);
		} else if (!strcmp(what, "developer")) {
			const char *on = field(f, n, "enabled"), *agree = field(f, n, "agree"), *no;
			char v[8];

			if (!on || (strcmp(on, "on") && strcmp(on, "off"))) {
				say(o, 400, "invalid value");
				return;
			}
			/* The settings before a trial can come back, and this one with them */
			no = trial_until ? "configuration not confirmed" : uploading() ? "upload in progress" :
				developer_set(!strcmp(on, "on"), agree && !strcmp(agree, "yes"));
			if (!no)
				syslog(LOG_WARNING, "Developer Options %s", strcmp(on, "on") ? "disabled" : "enabled, responsibility of the user");
			say(o, no ? 409 : 200, no);
			/* Telnet of this image runs with them only */
			if (!no && setting_get("TELNET", v, sizeof(v)) && !strcmp(v, "on") && detach()) {
				const struct change c = { setting_find("TELNET"), v };

				settings_apply(&c, 1);
				_exit(0);
			}
		} else if (!strcmp(what, "flash/commit")) {
			const char *no = flash_commit();

			say(o, no ? 409 : 200, no);
		} else {
			say(o, 404, "not found");
		}
		return;
	}
	if (!strcmp(what, "status")) {
		status_json(&j);
	} else if (!strcmp(what, "settings")) {
		settings_json(&j, true);
	} else if (!strcmp(what, "halfbridge")) {
		half_bridge_json(&j);
	} else if (!strcmp(what, "vlans")) {
		mib_load();
		vlans_json(&j);
	} else if (!strcmp(what, "mib")) {
		mib_load();
		mib_json(&j);
	} else if (!strcmp(what, "hood")) {
		mib_load();
		hood_json(&j);
	} else if (!strcmp(what, "report") || !strncmp(what, "ponlog/", 7)) {
		if (what[0] == 'r')
			report(&j);
		else
			logger_lines(&j, strtoul(what + 7, NULL, 10));
		if (j.failed)
			say(o, 500, "not enough memory");
		else
			answer(o, 200, "text/plain; charset=utf-8", what[0] == 'r' ? "Content-Disposition: attachment; filename=\"nijika-pon-report.txt\"\r\n" : NULL,
			       j.p ? j.p : "", j.n);
		free(j.p);
		return;
	} else if (!strcmp(what, "capture")) {
		capture_json(&j);
	} else if (!strcmp(what, "route")) {
		routes_json(&j);
	} else if (!strcmp(what, "olt-image/state")) {
		olt_image_json(&j);
	} else if (!strcmp(what, "developer")) {
		developer_json(&j);
	} else if (!strcmp(what, "flash")) {
		flash_json(&j);
	} else if (!strcmp(what, "log")) {
		kernel_log(o);
		return;
	} else {
		say(o, 404, "not found");
		return;
	}
	answer_json(o, 200, &j);
}

/* ---- HTTP */

/* 0: more to come. Else the code of the answer, 200 for a request that is right */
static int parse(char *in, size_t got, struct request *r)
{
	char *end = memmem(in, got, "\r\n\r\n", 4), *line, *next, *v;
	size_t head;

	memset(r, 0, sizeof(*r));
	if (!end)
		return got >= REQUEST ? 413 : 0;
	if (memchr(in, 0, (size_t)(end - in)))
		return 400;
	head = (size_t)(end - in) + 4;
	v = NULL;
	/* The length first: the text stays whole until all of it is here */
	for (line = in; line < end; line = next + 2) {
		next = memmem(line, (size_t)(end + 2 - line), "\r\n", 2);
		if (!strncasecmp(line, "Content-Length:", 15)) {
			if (v)
				return 400;
			v = line + 15 + strspn(line + 15, " ");
			if (!strspn(v, "0123456789") || strspn(v, "0123456789") > 7)
				return 400;
			r->length = (size_t)atoi(v);
		}
		if (!strncasecmp(line, "Transfer-Encoding:", 18))
			return 400;
	}
	r->image = !strncmp(in, "POST /api/firmware ", 19);
	r->body = in + head;
	r->here = got - head;
	if (!r->image) {
		if (head + r->length > REQUEST)
			return 413;
		if (got < head + r->length)
			return 0;
		in[head + r->length] = 0;
	}
	end[2] = 0;
	if (!r->image && strlen(r->body) != r->length)
		return 400;
	next = strstr(in, "\r\n");
	*next = 0;
	r->method = in;
	r->path = strchr(in, ' ');
	if (!r->path)
		return 400;
	*r->path++ = 0;
	v = strchr(r->path, ' ');
	if (!v || strncmp(v, " HTTP/1.", 8) || r->path[0] != '/')
		return 400;
	*v = 0;
	r->path[strcspn(r->path, "?#")] = 0;
	for (line = next + 2; *line; line = next + 2) {
		next = strstr(line, "\r\n");
		if (!next)
			break;
		*next = 0;
		v = strchr(line, ':');
		if (!v)
			return 400;
		*v++ = 0;
		v += strspn(v, " \t");
		if (!strcasecmp(line, "Host"))
			r->host = v;
		else if (!strcasecmp(line, "Origin"))
			r->origin = v;
		else if (!strcasecmp(line, "Cookie"))
			r->cookie = v;
		else if (!strcasecmp(line, "X-Nijika"))
			r->marked = true;
	}
	return r->host ? 200 : 400;
}

/* The browser at the near end of an SSH tunnel: 127.0.0.1 or localhost, with any port. No other site can have
 * these names, and a change still needs the same origin with its port */
static bool tunnel_host(const char *h)
{
	size_t n = strcspn(h, ":");

	if (!(n == 9 && (!strncmp(h, "127.0.0.1", n) || !strncasecmp(h, "localhost", n))))
		return false;
	if (!h[n])
		return true;
	h += n + 1;
	n = strspn(h, "0123456789");
	return n && n <= 5 && !h[n];
}

/* A name of another site that points to this unit must not reach it */
static bool our_host(const char *h)
{
	const char *end = h[0] == '[' ? strchr(h, ']') : NULL;
	char b[sizeof(own[0].text)], ip[INET6_ADDRSTRLEN];
	struct in6_addr a;
	int i;

	/* The same address of IPv6 has more than one form, and the zone of the client can come with it */
	if (end) {
		i = (int)strcspn(h + 1, "%]");
		if (i >= (int)sizeof(ip))
			return false;
		memcpy(ip, h + 1, (size_t)i);
		ip[i] = 0;
		if (inet_pton(AF_INET6, ip, &a) != 1 || !inet_ntop(AF_INET6, &a, ip, sizeof(ip)) ||
		    snprintf(b, sizeof(b), "[%s]%s", ip, end + 1) >= (int)sizeof(b))
			return false;
		h = b;
	}
	for (i = 0; i < own_n; i++)
		if (!strcasecmp(h, own[i].text))
			return true;
	return tunnel_host(h);
}

static void handle(struct conn *c)
{
	struct request r;
	int code = parse(c->in, c->got, &r);

	if (!code)
		return;
	if (code != 200)
		say(&c->out, code, "malformed request");
	else if (!our_host(r.host))
		say(&c->out, 403, "invalid host");
	else if (r.image) {
		image_start(c, &r);
		if (c->up > 0)
			image_bytes(c, r.body, r.here);
	} else if (!strcmp(r.path, "/api/olt-image"))
		olt_image_send(c, &r);
	else if (!strncmp(r.path, "/api/", 5))
		api(&c->out, &r);
	else if (strcmp(r.method, "GET"))
		say(&c->out, 405, "method not allowed");
	else
		page(&c->out, r.path);
	memset(c->in, 0, sizeof(c->in));	/* passwords */
}

static void drop(struct conn *c)
{
	close(c->fd);
	free(c->out.p);
	if (c->down > 0)
		close(c->down);
	if (c->up > 0) {	/* not all of the image came */
		close(c->up);
		unlink(in_root(FIRMWARE));
	}
	memset(c, 0, sizeof(*c));
	c->fd = -1;
}

static int listen_on(const char *text, const char *dev)
{
	struct sockaddr_in a = { .sin_family = AF_INET };
	struct sockaddr_in6 a6 = { .sin6_family = AF_INET6 };
	bool six = text[0] == '[';
	char host[INET6_ADDRSTRLEN], *end;
	int s, one = 1, port = 80;

	snprintf(host, sizeof(host), "%s", six ? text + 1 : text);
	end = strchr(host, six ? ']' : ':');
	if (end) {
		*end++ = 0;
		if (!six || *end++ == ':')
			port = atoi(end);
	}
	a.sin_port = a6.sin6_port = htons((unsigned short)port);
	if (inet_pton(six ? AF_INET6 : AF_INET, host, six ? (void *)&a6.sin6_addr : (void *)&a.sin_addr) != 1 || own_n == LISTEN) {
		errno = EINVAL;
		return -1;
	}
	if (six && dev && IN6_IS_ADDR_LINKLOCAL(&a6.sin6_addr))
		a6.sin6_scope_id = if_nametoindex(dev);
	s = socket(six ? AF_INET6 : AF_INET, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
	if (s < 0)
		return -1;
	setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
	if (six)
		setsockopt(s, IPPROTO_IPV6, IPV6_V6ONLY, &one, sizeof(one));
	/* The gateway can come later, and the link-local address comes with the link */
	setsockopt(s, six ? IPPROTO_IPV6 : IPPROTO_IP, six ? IPV6_FREEBIND : IP_FREEBIND, &one, sizeof(one));
	if ((dev && setsockopt(s, SOL_SOCKET, SO_BINDTODEVICE, dev, (socklen_t)strlen(dev) + 1)) ||
	    bind(s, six ? (struct sockaddr *)&a6 : (struct sockaddr *)&a, six ? sizeof(a6) : sizeof(a)) || listen(s, 8)) {
		int e = errno;

		close(s);
		errno = e;
		return -1;
	}
	if (six)
		inet_ntop(AF_INET6, &a6.sin6_addr, host, sizeof(host));
	snprintf(own[own_n++].text, sizeof(own[0].text), port == 80 ? six ? "[%s]" : "%s" : six ? "[%s]:%d" : "%s:%d", host, port);
	return s;
}

/* The address that the kernel makes from the MAC address, RFC 4291 appendix A. The kernel may have it later */
static bool link_local(const char *dev, char *to, size_t size)
{
	struct ifreq q = { 0 };
	const unsigned char *m = (const unsigned char *)q.ifr_hwaddr.sa_data;
	int s = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
	bool ok;

	snprintf(q.ifr_name, sizeof(q.ifr_name), "%s", dev);
	ok = s >= 0 && !ioctl(s, SIOCGIFHWADDR, &q);
	if (s >= 0)
		close(s);
	if (ok)
		snprintf(to, size, "[fe80::%x:%x:%x:%x]", (m[0] ^ 2U) << 8 | m[1], m[2] << 8 | 0xffU, 0xfe00U | m[3], (unsigned int)m[4] << 8 | m[5]);
	return ok;
}

int web_main(int argc, char **argv)
{
	const char *addr[LISTEN], *dev = NULL;
	char local[INET6_ADDRSTRLEN + 2];
	bool six = false;
	struct pollfd p[LISTEN + CONNS];
	int ls[LISTEN], n = 0, i, o, k;
	struct stat s;

	while ((o = getopt(argc, argv, "l:i:w:R:6")) != -1) {
		switch (o) {
		case 'l':
			if (n < LISTEN)
				addr[n++] = optarg;
			break;
		case 'i': dev = optarg; break;
		case '6': six = true; break;
		case 'w': www = optarg; break;
		case 'R': root_dir = optarg; break;
		default: return 2;
		}
	}
	openlog("webd", 0, LOG_DAEMON);
	signal(SIGPIPE, SIG_IGN);
	for (i = 0; i < n; i++) {
		ls[i] = listen_on(addr[i], dev);
		if (ls[i] < 0) {
			syslog(LOG_ERR, "%s: %s", addr[i], strerror(errno));
			fprintf(stderr, "%s: %s\n", addr[i], strerror(errno));
			return 1;
		}
	}
	if (!n)
		return 2;
	/* Without it the other addresses go on: a kernel or a port without IPv6 */
	if (six && n < LISTEN) {
		ls[n] = dev && link_local(dev, local, sizeof(local)) ? listen_on(local, dev) : -1;
		if (ls[n] < 0)
			syslog(LOG_WARNING, "no IPv6 link-local address: %s", strerror(errno));
		else
			n++;
	}
	for (i = 0; i < CONNS; i++)
		conns[i].fd = -1;
	/* This program ended in a trial: the time starts again */
	if (!stat(in_root(BEFORE), &s))
		trial_until = now() + TRIAL;
	for (;;) {
		for (i = 0; i < n; i++)
			p[i] = (struct pollfd){ .fd = ls[i], .events = POLLIN };
		for (i = 0; i < CONNS; i++)
			p[n + i] = (struct pollfd){ .fd = conns[i].fd, .events = conns[i].out.n ? POLLOUT : POLLIN };
		poll(p, (nfds_t)(n + CONNS), 1000);
		if (trial_until && now() >= trial_until)
			trial_back();
		for (i = 0; i < CONNS; i++) {
			struct conn *c = &conns[i];
			ssize_t got;

			if (c->fd < 0)
				continue;
			if (now() - c->since > IDLE) {
				drop(c);
				continue;
			}
			if (!p[n + i].revents)
				continue;
			if (c->out.n) {
				got = send(c->fd, c->out.p + c->sent, c->out.n - c->sent, MSG_DONTWAIT);
				if (got > 0) {
					c->sent += (size_t)got;
					c->since = now();
				}
				if ((got < 0 && errno != EAGAIN && errno != EINTR) || (c->sent == c->out.n && !next_part(c)))
					drop(c);
				continue;
			}
			if (c->up > 0) {
				got = recv(c->fd, c->in, REQUEST, MSG_DONTWAIT);
				if (got > 0) {
					c->since = now();
					image_bytes(c, c->in, (size_t)got);
				} else if (!got || (errno != EAGAIN && errno != EINTR)) {
					drop(c);
				}
				continue;
			}
			got = recv(c->fd, c->in + c->got, REQUEST - c->got, MSG_DONTWAIT);
			if (got <= 0) {
				if (!got || (errno != EAGAIN && errno != EINTR))
					drop(c);
				continue;
			}
			c->got += (size_t)got;
			handle(c);
			c->since = now();	/* a long answer takes its time to make */
			if (c->out.failed)
				drop(c);
		}
		for (i = 0; i < n; i++) {
			if (!p[i].revents)
				continue;
			o = accept4(ls[i], NULL, NULL, SOCK_NONBLOCK | SOCK_CLOEXEC);
			if (o < 0)
				continue;
			for (k = 0; k < CONNS && conns[k].fd >= 0; k++)
				;
			if (k == CONNS) {
				close(o);
				continue;
			}
			conns[k].fd = o;
			conns[k].since = now();
		}
	}
}
