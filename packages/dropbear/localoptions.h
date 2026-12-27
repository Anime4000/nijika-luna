/* SPDX-License-Identifier: GPL-2.0-only */
/* SPDX-FileCopyrightText: 2026 Anime4000, ryukura (https://github.com/ryukora) */
/* Options of dropbear for this firmware. All others are the defaults. */

/* The PATH of a command given to ssh, which reads no profile. */
#define DEFAULT_PATH "/sbin:/usr/sbin:/bin:/usr/bin"
#define DEFAULT_ROOT_PATH "/sbin:/usr/sbin:/bin:/usr/bin"

/* Management only: no tunnel through the unit, no file server. */
#define DROPBEAR_SVR_LOCALTCPFWD 0
#define DROPBEAR_SVR_REMOTETCPFWD 0
#define DROPBEAR_SVR_LOCALSTREAMFWD 0
#define DROPBEAR_SVR_REMOTESTREAMFWD 0
#define DROPBEAR_SVR_AGENTFWD 0
#define DROPBEAR_X11FWD 0
#define DROPBEAR_SFTPSERVER 0

/* The daemon runs from init, one program for each connection. */
#define INETD_MODE 0
