# OMCI channel

How the management messages of the OLT reach the CPU and how the answers go back. The bridge that
OMCI configures: `bridge.md`.

Status `odi` for all facts, if no other status is given: ODI OSS, commit `6aa82124`,
`kernel/extra/drivers/net/ethernet/odi/odi_omci.c`, `odi_nic_hw.h`, `src/omci/respond/`. The format
of the messages is ITU-T G.988, annex A.

## Way in and out

| Step | Fact |
|---|---|
| GEM port of the OMCC | the OLT sends it by PLOAM (Configure_Port-ID). The PON driver writes it, `gpon.md` |
| Way to the CPU | the switch traps OMCI to the CPU port with priority 7. The recorded start of the switch sets this |
| Receive descriptor | reason 246. It has the source port (2, PON) and the number of the GEM stream |
| Send descriptor | word 1: bit 25, no learning, ports from the descriptor. Word 2: tagged, bit 19. Word 3: port mask with the PON port, and the GEM stream. Port and stream are those of the last request |
| Message | 48 bytes from the start of the frame, no Ethernet header. The receive buffer has 4 bytes of FCS after it |

- `verified` in part: with image `37e18a0` on an M110 on a lab OLT the MAC counted 2388 OMCI messages
  and the network device got 2298 frames of the PON port, read a few seconds before. They were
  dropped, because nothing took them. So the way in works without the sequence of the OMCI modules.
- The isolation of the PON port (`switch.md`) does not stop these messages. No other frame of the
  PON reaches the CPU.
- A second receive ring for OMCI exists and is off. In ODI OSS one ring lost no message.

## Message

| Bytes | Content |
|---|---|
| 0 - 1 | transaction number |
| 2 | bit 6 answer wanted, bit 5 is an answer, bits 4:0 type |
| 3 | 0x0a baseline, 0x0b extended. Extended gets an answer only when the ONT reports OMCC version 150 or from 176 on. Else no answer, so the OLT uses baseline |
| 4 - 7 | class and instance |
| 8 - 39 | content |
| 40 - 43 | 0x00000028 |
| 44 - 47 | CRC-32 over bytes 0 to 43, polynomial 0x04c11db7, first bit is the highest, start 0xffffffff, inverted |

The CRC is made and checked by the software.

Extended: bytes 8 - 9 length of the content, then the content, then the CRC-32 over all before it. An answer of
`omcid` has at most 1400 bytes of content. Tested on the PC with messages made from G.988, not with an OLT.

## Private classes

`presets/vendor-me.tsv` has the classes 240 - 255, 350 - 399 and 65280 - 65535 of Huawei (HG8240H), ZTE (F601) and
Skyworth (SK-G7220), from Peter-PON. `omcid` has them while the ONU-G reports that vendor. An attribute without a
known value reads 0. A Set of a private table gets "success" and is not stored.

A Huawei ONT shows its private classes to a Huawei OLT and only class 350 to another one. `omcid` does the same: a Set
of class 350 or the vendor in the OLT-G tells the OLT, a Set of a T-CONT before that means another OLT. The result is
in `/etc/config/nijika/olt` for the first upload after the next start. No file: as for a Huawei OLT.

## `/dev/nijika_omci`

| Call | Effect |
|---|---|
| open | one program at a time, else EBUSY. Empties the queue |
| read | one message for each call. Waits, or EAGAIN. A message longer than the buffer is an error |
| write | one message, at most 1500 bytes. ENOTCONN before the first request: port and stream are not known yet |
| poll | readable when a message waits |

`/proc/nijika_omci` has the counters. The queue holds 64 messages. An OLT waits for each answer, so
more than a few wait only when the program hangs.

## Behaviour of OLTs

| Fact | Consequence |
|---|---|
| An OLT gave only management to an ONU that reported zeros for its own entities, and all services after it reported plausible values | the entities of the ONU have values that fit the hardware |
| An OLT stopped at a Test of the ANI-G without an answer | the Test is answered with the values of the module |
| One OLT never sets the Alloc-ID of a T-CONT. The stock firmware then uses the Alloc-IDs of PLOAM in the order in which they came | needed for the bridge |

The answers of `omcid` differ from G.988 in one place: a Set of an entity that the ONU makes itself
and does not have, for example a card in another slot, gets "success" and is not stored. The Unifi OLT
of the recorded session sets cards that the ONU never reported, and went on after a success.

`omcid` has no alarms and no counters yet: the list of alarms is empty and each performance counter
is 0.

A Delete of a private entity of the vendor gets "success", and the entity is back after a MIB reset. openwrt-rtl960xc
reports (commit bcca3365, status `owrt`) that a ZTE C610 deletes ME 250 right after the upload, takes a refusal as a failed
configuration and does not set the ONT up again after an outage.

## Image of the OLT

An OLT can send a firmware to the ONT that it sees. It is for that ONT and is never written to the flash. Each step gets
"success" as from a real ONT, and activate and commit change the MIB only.

- A copy is kept in RAM, in `/var/olt`, and complete when size and CRC are right. The page GPON > OLT Download gives it to the user. It is
  gone after a reboot, after a delete, and when the OLT starts the next one.
- Limits: 12 MB, and 5 MB of the RAM must stay free, so about 11 MB on an M110. Below 3 MB of free RAM while it comes, the copy is dropped.
  The OLT gets the same answers without a copy.
- The sections of a window count when the last one comes. A gap gets "failed", and the OLT sends the window again. The same last section
  a second time is a lost answer and does not count twice.
- An OLT that finds the old version again can send the image after each registration. `ONT_SWVER1` with `ONT_PRESET=custom` reports the new one.
- Not each download is a firmware. The OLT of Unifi, a Nokia, sent an XML file of 91,731 bytes to a module with Peter-PON
  (2026-12-31, which ONT it reported is not noted): a signed `VoIPProfile` for the ONTs G-240G-C, G-240G-E, G-240W-C, I-240G-P and others, with ringing, tones,
  dial plan, codecs, line gain and the behaviour when the SIP server is lost. It has fields for SIP accounts, so do not publish such a file. The first bytes
  tell the kind.
- `src/web/voip.js` shows the SIP domain, registrar, proxy, port, codecs, user name and password of such a profile, and of another XML or text file the
  values that look like them. In the file of Unifi the registrar route and the proxy are `dhcp`: option 120 on the VoIP VLAN gives the
  address. The profile is signed, so it is the same for more than one subscriber, and its account is hardly that of the subscriber (not checked). Other OLTs
  give the account by OMCI, classes 148, 150 and 153.
- The same OLT sent nothing to an M110 as HG8240H5 in 34 hours (r142, no message of the types 19 to 23).
- The copy is tested with messages of a test program only.

## Settings

In `/etc/config/nijika/settings`, read at the start of `omcid`:

| Key | Meaning |
|---|---|
| `ONT_PRESET` | number or name of a row of `presets/ont.tsv`. Default: the row with `default` 1, the HG8240H5. `custom`: the keys `ONT_VENDOR`, `ONT_MODEL`, `ONT_SWVER1`, `ONT_SWVER2`, `ONT_HWVER`, `ONT_OMCC`, `ONT_TRAFFIC`, `ONT_LAN`, `ONT_POTS`, `ONT_VEIP`. The GPON serial number does not change |
| `LOID`, `LOID_PASSWD` | ONU-G attributes 10 and 11, and class 65530 where the vendor has it |
| `UNI_PORT` | `1` to `4`: the PPTP LAN port that is the host port. Default `auto`: the first one with a way to the PON. Unifi uses LAN1. Maxis: LAN2 in one capture on the fibre of Unifi (VLAN 621, 821, 822; 209 on the VEIP), LAN1 and LAN2 on another line, see "Session on a Maxis line". TIME, Huawei OLT: one LAN port, VLAN 499 Internet and 140, bridge 0, GEM ports without a mapper, class 78 with mode 15 |
| `UNI_FIRST` | `pptp`: a rule of the PPTP comes before one of the VEIP. Default: the VEIP first |
| `OMCI_FAKE_OK` | default `on`: create, delete, set and get of a class that is not known get "success". Create, delete and set count for the MIB data sync, else the OLT finds another count and starts again. `off`: "unknown managed entity", as in G.988 |
| `OMCI_OLT` | `huawei` or `other`: no detection of the OLT, for the private classes |
| `OMCI_FWDOP` | `0x1102:0x02,0xe104:0x00`: for these instances of class 84 another forward operation in the bridge. The OLT reads its own |
| `VLAN_PBIT` | `400:4,621:5`: the P-bit of these VLANs up, whatever the router sends and the rule of the OLT says. It also names the GEM port. For telephones and adapters that send none, as the ONT of an ISP does it. Without an entry for a VLAN: when the mapper or the filter of the OLT has a place for one P-bit only, that one. Then what a known ISP wants: with VLAN 209, 400 and 500 from the OLT the line is Unifi, and 400 gets 4 (stock settings of the SK-G7220). Else as the router sends it. The priority of the queue is no hint: the ONU has it from its own MIB. Not for the VLAN of the PPPoE session |
| `OMCI_REBOOT` | `on`: the OLT can reboot the ONU. `ack`: it gets "success" and nothing happens, for an OLT that insists on it. Else it gets "not supported" |
| `OLT_SW_DOWNLOAD` | `accept`, the default: see "Image of the OLT". `reject`: each step gets "not supported" |
| `OMCI_UNI_LOCK` | `on`: while the OLT has the PPTP of the host port locked (class 11, attribute 5), its rules are out of the bridge. The link of the host port, the management and the VEIP stay. ODI OSS takes the link down instead, and with it the management. Default `off`: stored and answered only |
| `OMCI_TCONT_ALLOC_UNSET` | what a T-CONT that the OLT never set reports as its Alloc-ID. `unassigned`, the default: 0x00FF, G.988 9.2.2. `ploam`: the next Alloc-ID of PLOAM, as the stock firmware does (status `odi`). The bridge is the same with both |
| `OMCI_VEIP` | `on` or `off`: a VEIP, whatever the ONT has. Default `auto`: as the ONT |
| `OMCI_VEIP_SLOT_ID` | slot of the VEIP, 2 to 254 and not 128. Default, and for 255: 6 |
| `OMCI_POTS_SLOT_ID` | slot of the phone ports, 2 to 254 and not 128 or that of the VEIP. Default 2. No effect without phone ports |
| `OMCI_PRIVATE_ME` | `off`: none of the private classes of the vendor |
| `OMCI_TRACE` | `on`: all messages with their content go to `/var/log/omci.trace`, at most 512 KB in RAM. They can have passwords |

`kill -USR1` of `omcid` writes the MIB to `/var/run/omcid.mib`.

## First session with an OLT

M110 on the lab OLT, 2026-12-26, preset HG8240H. Rootfs of image `61d37d0` in slot 0, kernel with the
upstream queue of OMCI (`gpon.md`, "Upstream queues") started from the RAM. Logs:
`log/omci-ram1-20261226.*`, `log/omci-20261226/`.

| Item | Result |
|---|---|
| Messages | 507 received, each one answered, none repeated by the OLT |
| Order | vendor, model, reset, upload with 424 records, then bridge, ports, VLAN rules, T-CONT, GEM ports, all within one second |
| Refused | only the private class 65530. The OLT goes on without it |
| Deactivate_ONU-ID | not one. Without OMCI it came after 12.0 s each time |
| Services | one bridge with 4 LAN, VEIP and 4 more ports that this ONU does not have, one GEM port in T-CONT 0x8000 with Alloc-ID 257, one multicast GEM port 4095. VLAN: frames pass as they are |

- `verified` with this: the way out, the descriptor of an answer, the CRC.
- The same OLT shows the unit as "Online" with the stock firmware in slot 1.

## Session on a Maxis line

M110 of a beta tester, 2027-01-01, image `nijika-r157-261231-7fcf60a` (`dev`), preset HG8240H5, all OMCI settings at the default, bridge
mode. PON report of the web UI: `log/maxis-20270101.txt`.

| Item | Result |
|---|---|
| PON | O5 9.6 s after the start, no loss of light or frame in 23 minutes, Rx -18.7 dBm |
| Messages | 1466 received, none lost. Each result in the PON Logger is "success". 115 of the 502 are for private classes that `omcid` does not know (`OMCI_FAKE_OK`) |
| PPTP, bridge 1 | VLAN 621, 821, 822 and 823, on LAN1 and LAN2. `UNI_PORT=auto` takes LAN1 |
| VEIP, bridge 6 | VLAN 209 |
| GEM ports | nine, all in the T-CONT 0x8002: 1505 to 1508 for LAN1, 1509 to 1512 for LAN2, 1513 for the VEIP. LAN1 and LAN2 have the same four mappers, and the OLT set them to 1509 to 1512 last, so the bridge has 1509 to 1513 only. Not checked: whether the OLT sends frames on 1505 to 1508. The T-CONT 0x8001 has an Alloc-ID and no GEM port |
| Multicast | classes 309 and 310 for LAN1 and LAN2, no multicast GEM port |
| PPPoE discovery | a server on VLAN 621, no answer on the other four |
| Internet | works, reported by the tester. The report has 424 MB down and 19 MB up on the PON port |
| `UNI_FIRST` | works, reported by the tester. The report has the default, `veip` |

Not checked: VoIP, IPTV, the Half-Bridge.

## Open, to check on a unit

| Question | How |
|---|---|
| The extended format, the private classes and the phone ports | a session with the lab OLT, then with a Huawei OLT |
| A session with another OLT | the messages of the Unifi OLT are tested from a recording only |
