# Host SerDes: modes and detection

The host port of the SFP targets (M110, M114): switch port 0, one SerDes lane to the
SFP cage. Status words: see CLAUDE.md, section 3.

## Modes

Numbering of the stock key `LAN_SDS_MODE`.

| Mode | Name | Line rate | Detected by stock | Status |
|---|---|---|---|---|
| 0 | GE/FE PHY | lane parked | - | `image` |
| 1 | Fiber 1G (1000BASE-X) | 1.25 Gbaud | yes, first | `odi` |
| 2 | SGMII PHY | 1.25 Gbaud | no | `image` |
| 3 | SGMII MAC | 1.25 Gbaud | yes, second | `image` |
| 4 | HiSGMII PHY | 3.125 Gbaud | yes, third | `odi` |
| 5 | HiSGMII MAC | 3.125 Gbaud | no | `image` |
| 6 | 2500BASE-X | 3.125 Gbaud | no | `odi` |
| 7 | SGMII Force | 1.25 Gbaud | yes, fourth | `image` |
| 8 | no name in the kernel table | 1.25 Gbaud | no | `image` |

The line does not tell the mode, and HiSGMII is no IEEE mode. A mode is found only
by trying it. This is separate from the clause 37 auto-negotiation inside mode 1, which
stays on by default.

## Register values

Modes 1, 4 and 6: the sequence of ODI OSS, `docs/SWITCH.md`, "Host port SerDes mode",
status `odi`. For the SGMII modes, status `image` (M110 230303 kernel, function at
0x801820c0):

| Item | Mode 2 | Mode 3 | Mode 7 |
|---|---|---|---|
| 0x214 bits 4:0, after they were parked at 0x1f | 2 | 2 | 2 |
| 0x214 bit 8, PHY side | 1 | 0 | 0 |
| 0x214 bits 13 and 15 | 0 | 0 | 0 |
| 0x21680, 0x2168c, 0x21698 | 0, 0x3001, 0x68 | same | same |
| 0x215b8, 0x215b4, 0x215bc, 0x215e4 | 0x98c5, 0x1264, 0x400f, 0xfc00 | same | same |
| 0x21c00 | not written | not written | not written |
| Port 0 | follows the SerDes | follows the SerDes | forced: link, 1000 Mbit/s, full duplex |
| 0x21808 | not written | not written | 0x71e0 |

- Modes 4, 5 and 6 force the port at 2.5G in this kernel and pulse 0x21500 with 0x10,
  0x30, 0. ODI OSS reads a forced value of 1000 Mbit/s from its stick. Check on a unit.
- This kernel writes 0x71e0 to 0x21808 in mode 6 also. ODI OSS leaves the reset value
  0x70e0 there. Check on a unit.
- After mode 4 or 7, a change to mode 1 or 3 must write 0x21808 back to 0x70e0. The
  kernel does not do it. The stock detection does it with a separate write.

- The M110 kernel accepts 8 and handles it as mode 7: SGMII, port forced at 1000 Mbit/s. The
  mode 8 of `HOST_MODE` in CLAUDE.md is another thing: the registers of mode 4, locked.
- Mode 4 already has the in-band negotiation off (0x21808 bit 8). A link that drops in mode
  4 is not caused by a negotiation, but by a new write of the sequence or by the host.

The whole sequence, in this order. Status `odi`:

| Step | Register | Mode 1 | Mode 4 | Mode 6 |
|---|---|---|---|---|
| 1 | 0x214 bit 13 | 1 | 1 | 1 |
| 2 | 0x214 bit 15, bits 4:0 (parked) | 0, 0x1f | 0, 0x1f | 0, 0x1f |
| 3 | 0x21c00 bit 11, PCS off | 0 | 1 | 0 |
| 4 | 0x22e4c bits 15:14 | 0 | 1 | 1 |
| 5 | 0x21680, 0x2168c, 0x21698, 0x215b8 | 0, 0x3001, 0x68, 0x98c5 | same | same |
| 6 | 0x215b4, 0x215bc, 0x215e4 | 0x1264, 0x400f, 0xfc00 | 0x1564, same | 0x1764, same |
| 7 | 0x21700, 0x2170c, 0x21718 | - | 0x1800, 0x7b01, 0x168 | same as mode 4 |
| 8 | 0x214 bits 15, 13, 8, 4:0 | 0x4 | 0x112 | 0x16 |
| 9 | 0x110 bit 0 | 1 | 1 | 1 |
| 10 | 0x21500 | - | 0x10, 0x30, 0 | same as mode 4 |
| 11 | 0x21808 bit 8 | 0 | 1 | 0 |
| 12 | 0x180, then 0x1b4 | 0, 0x40 | 0x16, 0xfff | same as mode 4 |
| 13 | 0x21c00 bit 12, auto-negotiation | 1 | 1 | 0 |

The driver uses modes 1, 4, 6 and 8 only. Modes 2, 3, 5 and 7 have the status `image`, so
they are refused until a read on a unit confirms them.

## Signals

| Signal | Meaning | Seen in | Status |
|---|---|---|---|
| 0x214 bit 17 | SerDes in sync with the host | modes 1, 4, 6 | `odi` |
| 0x214 bit 18 | a signal arrives, in sync or not | modes 1, 4 | `odi` |
| Link of port 0 | the host link | modes 1 and 3. A forced port always reads up | `odi` |
| Receive counter of port 0 | the host sends frames | all | `image` |

- At the wrong rate there is a signal without sync, both ways: a 2.5G host in mode 1,
  and a 1G host in mode 4. Source: an unmerged ODI OSS branch, stock DFP-34X-2C2.
- Sync is no proof of a usable link: a stick in mode 4 was in sync and passed no frame
  while 0x21808 was not written.
- A stock stick took up to about 8 s from the sequence of mode 1 to sync.

## Detection in the stock firmware

Status `image`. M110 230303 (`boa`, 0x40d84c to 0x40dd90) and M114 260707 (same logic).
Two users report the same behaviour of a DFP-34X-2C2 in a public forum, with a log of
the modes 7, 1, 3, 4, 7.

- It is not in the SerDes driver. The driver only applies the mode written to
  `/proc/lan_sds/lan_sds_cfg`. The loop is in the web server `boa`. Without `boa` there is
  no detection.
- A check runs when more than 20 s passed since the last one.
- Order: 1, 3, 4, 7, then 1 again. A full round takes about 80 s. Modes 2, 5 and 6 are
  never tried.
- A mode is good when port 0 has link and its receive counter changed since the last
  check. Else the next mode is applied.
- In modes 1 and 3 a good result stops the checks. When the link goes down, the loop
  starts again at mode 1. So it follows a host that changes its mode, without a limit.
- In modes 4 and 7 the port is forced up, so the checks go on. A host that sends nothing
  for 20 s loses a working link: the loop goes to the next mode. A 2.5G router with no
  traffic for that time sees its link drop.
- `boa` does not read `LAN_SDS_MODE`. The key gives only the mode from boot until the
  first check. Value 0 is no special auto mode: each value ends in the same detection.
- The Z110 images do not have this loop. They set mode
  4 once for the PHY.

A note in ODI OSS says that the stock firmware detects nothing. That is not correct for
these images.

## Seen on a unit

M110 of the user, image `1e122cc`, 2026-12-25, host: a media converter at 2.5G. Status `verified`
for mode 4 and for the two signals:

| Time after the kernel start | State |
|---|---|
| 0.5 s | mode 1: signal (bit 18), no sync (bit 17) |
| 10.6 s | mode 4 written |
| 11.0 s | sync, and frames from the host |

After that there was no more write in 172 s. So sync in mode 4 took less than 0.4 s.

Registers of the stock firmware 230303 in mode 4 on the same unit, read with its `diag`, status
`observed`. All are the values that the own driver writes:

| Register | Value | Register | Value |
|---|---|---|---|
| 0x214 | 0x00260112 | 0x21698 | 0x68 |
| 0x110 | 1 | 0x215b8 | 0x98c5 |
| 0x21c00 | 0x1940 | 0x215b4 | 0x1564 |
| 0x22e4c | 0x431b | 0x215bc | 0x400f |
| 0x21808 | 0x71e0 | 0x215e4 | 0xfc00 |
| 0x180, 0x198 | 0x16 | 0x21700 | 0x1800 |
| 0x1b4 | 0xfff | 0x2170c | 0x7b01 |
| 0x21680, 0x2168c | 0, 0x3001 | 0x21718 | 0x168 |

The port is forced at 1000 Mbit/s (0x16) in mode 4, as ODI OSS reads it, not at 2.5G.

Rate change, the same unit, image and converter, 2026-12-25. The converter was switched four
times while the unit ran, no reboot. Modes 1 and 4 have the status `verified` with it.

| Change | No ping for | Sync after the write of the mode |
|---|---|---|
| 2.5G to 1G | 16.6 s | 8.1 s |
| 1G to 2.5G | 8.1 s | 0.3 s |
| 2.5G to 1G | 16.1 s | 8.1 s |
| 1G to 2.5G | 9.0 s | 0.9 s |

- The limit is 40 s. 5 s of each gap are the wait of the driver before it takes a loss for a
  change of the host.
- Six writes of a mode in 604 s: two at the start, one for each change. None in the last 376 s.
- At the start after a power cut, sync in mode 4 took 4.3 s.

Tests of the host port table in CLAUDE.md, the same unit and converter at 2.5G, image `82a66fb`,
2026-12-25. The write counter is in `/proc/nijika_host`:

| Test | Result |
|---|---|
| Fixed mode 1, which the host does not have | after 60 s mode 4 and the detection, no ping for 61 s. The setting stays 1 |
| Mode 8 | one write of the mode. None after that in 33 s, with the same value again, a restart of syslogd, klogd and the watchdog service, and a save of settings. Change to auto: none |
| Host at 2.5G that sends nothing: PC cable out of the converter for 16 min 14 s | no write, no mode change, ping at once after it |
| Start value 0 to 7, one boot each. 2 and 6 with image `77e3c1b` | mode 4 in each. 11 to 14 s with traffic, 21 s with a host that sends nothing |
| The same setting again, restart of services, a save, in auto | no write |
| Modes 3, 7 and values that do not exist | refused, no write |

In the silent time the converter kept its signal to the stick: 5 minutes without a signal would
have started a new round, with writes.

The start value was given in `host_last`, which goes before `LAN_SDS_MODE`. The reading of the
stock key is tested without a unit (`test/user.sh`). The converter works in mode 4 and in mode 6.

With the image before, the start value 6 led to mode 6, with sync and ping. Mode 6 is for a set
mode only, so that was a fault of the driver.

Mode 8 for 24 h, the same unit and converter at 2.5G, image `77e3c1b`, 2026-12-25 16:56 to
2026-12-26 16:56, with `tools/host-soak.sh`:

| Item | Result |
|---|---|
| Write counter of the host SerDes | 3 at the start and 3 at the end |
| State, read each minute except in the pauses | 1320 of 1320 with set 8, mode 4 and sync. No restart of the unit |
| Ping, each second except in the pauses | 77752 answers, none missing. Longest answer 0.59 ms |
| Load on the unit | 24 restarts of syslogd, klogd, hostport and watchdog with a touch of the settings file, 24 pauses of 5 minutes without ping and SSH |

Not covered by this run:

- The loss of the PON. The image has no PON driver. Repeat with stage 4.
- The link loss counter of the host. The converter has none that can be read. A loss shorter
  than the time between two pings, or one in a pause, is not seen on the host side.

Open: mode 8 with a loss of the PON, 20 cuts of the signal, a host that comes 15 minutes after
the boot, and mode 8 with a host that comes 3 minutes after the stick.
The converter also powers the stick, so the cuts and the late host
need another host, for example a router that can switch its SFP port off by command, or a
board with its own supply.

## Open, to check on a unit

| Question | How |
|---|---|
| Bits 17 and 18 in modes 3 and 7 | read 0x214 with a 1G SGMII host |
| Time from a mode change to sync, for each host | log both bits every 100 ms |
| Does mode 4 link a host that is fixed at 2500BASE-X | RB5009, BPI-R4 |
| Forced speed and 0x21808 in mode 6 | read both on the stock image |
| Does the port link in mode 3 follow the host | pull the host side |
