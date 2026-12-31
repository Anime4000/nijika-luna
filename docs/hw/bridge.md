# Bridge: GEM ports, queues and rules

How frames go between the host port and the PON. Status `odi` for all facts, if no other status is
given: ODI OSS, commit `6aa82124`, `docs/SWITCH.md`, `odi_switch_cf.c`, `odi_switch_qos.c`,
`odi_switch_tbl.c`, `odi_switch_dal.h` and `odi_switch_hw.h` in
`kernel/extra/drivers/net/ethernet/odi/`. ODI OSS has a part of it from measurements of another
open implementation, and says so there.

## Way of a frame

| Direction | Way |
|---|---|
| host to PON | a rule of the classifier matches port, tag, VID and priority. It changes the tag and names an upstream flow. The flow has a GEM port and a queue, the queue belongs to a T-CONT |
| PON to host | the GEM port must be in the table of downstream ports. A rule matches the tag, changes it and names the ports |

- The rule with the lowest number wins.
- A frame to the PON that no rule matches has no flow. The MAC drops it without a count.
- GEM ports and queues alone forward nothing.
- The isolation of the PON port from the CPU (`switch.md`) stays on. A rule can name only ports 0
  and 1. With the PPPoE Half-Bridge it is open for one VLAN (`half-bridge.md`).

## Rule

Three rows with the same number: match (table kind 4), mask (kind 4) and action (kind 5). Rows 64 to
254 are for rules. Row 255 is the rule for downstream frames without a match: forward.

Match, 64 bits. The rule row has the bits that must be 1, the mask row the bits that must be 0:

| Bits | Field |
|---|---|
| 48 | rule in use, rule row only |
| 47:32 | EtherType, only in rows from 256 - (0x1600c bits 12:5) on |
| 31 | 1 downstream |
| 22:11, 10:8 | VID, priority |
| 4, 3 | frame has an S-tag, a C-tag |
| 2:0 | source port |

- Bit 48 of the mask row is 0 for a new row and 1 for each later write. No effect was seen.
- Which tag the VID and the priority are from: template of the row, 1 bit in 0x16010 + 4 x
  (row / 32). Template 0 is the C-tag, template 1 the S-tag after 0x16034 = 0x55. Template 1 is not
  known to work in the rows with an EtherType.

Action, 96 bits, bit 95 first:

| Bits | Field |
|---|---|
| 55:53, 52:50 | priority and VID of the C-tag: 1 take the values below |
| 49:47, 46:35 | priority, VID of the C-tag |
| 34:33 | C-tag: 1 set, 2 remove, 3 leave |
| 32:31 | upstream 0. Downstream 3: to the ports in 30:27 |
| 30:24, 23 | upstream: number of the flow, 1 use it |
| 30:27 | downstream: ports |
| 23:21 (upstream 22:21), 20:18 | VID and priority of the S-tag: 1 take the values below |
| 17:15, 14:3 | priority, VID of the S-tag |
| 2:0 | S-tag: 1 set, 3 remove, 4 leave |

"Set" adds a C-tag to a frame without one, and changes the VID of a frame with one. Without its
source bit the priority stays as it was. The S-tag has the TPID 0x88a8.

## Table of VLANs

Kind 1, one word for each VID: bits 3:0 member ports, 7:4 members that send without a tag. A frame of
a VID whose row does not have the port can be dropped. So the VID of each rule gets the host port and
the PON port, and a rule for any VID puts them in all rows from 2 to 4094.

## State before the first rule

| Register | Value | Meaning |
|---|---|---|
| 0x1600c bits 1:0, bit 3 | 1, 1 | an upstream frame without a rule passes to the other ports. C-tag actions work on the PON port |
| 0x13008 | 0x18 | no filter by VLAN, VID 0 and 4095 are tags |
| 0x1300c, 0x13010, 0x14004, 0x14008 | 0 | VID of the ports |
| 0x1400c | 0x9 | S-tag: frames without one get that of the port, priority from the C-tag |
| 0x230c4 | 0xf | each port sees S-tags |
| 0x17000 bit 21 | 0 | second part of the address table on |
| 0x1c024 | 0x7 | unknown multicast does not go to the CPU. One exception by the access list, `l34.md` |

- The recorded sequence of the OMCI modules sets these, and a series of others that are written with
  each rule: 0x1c038 to 0x1c080 (reserved multicast) and 0x13020 to 0x1306c (VLAN by protocol).
- Not taken from it: the ACL with its templates, the downstream priorities (0x1c0ac to 0x1c0f4),
  0x2317x, 0x2507x, 0x2d878 and 0x2d888. Their meaning is not known here, or no function needs them.

## Queues and flows

Registers in `gpon.md`, "Upstream queues", and:

| Offset | Register |
|---|---|
| 0xf020f8 + 4 x (flow / 4) | queue of a flow, 7 bits each |
| 0xf02198 + 4 x queue, 0xf0229c + 4 x queue | guaranteed and highest rate, 18 bits, 0x3ffff no limit |
| 0xf023e8 + 4 x (queue / 32) | 1: shares by weight, 0: strict |
| 0xf023f8 + 4 x (queue / 3) | weight, 10 bits each |
| 0xf02454 | buffer limits for all flows, on 28:16, off 12:0 |

- The number of a T-CONT is the row of its Alloc-ID in the table of `gpon.md`. PLOAM writes that
  row. A T-CONT whose Alloc-ID did not come by PLOAM has no row, so its flows must wait.
- In a T-CONT the strict queue with the highest number goes first, the queues with a weight last.
- A new queue is emptied first. Limits for n flows: on 7904 - (n - 1) x 150, off 160 less, on not
  below 2000.
- GEM port table: rows 0 to 63 for data. Type 2 for a normal one, 3 for multicast, and bit 4 when the
  OLT encrypts it (Encrypted_Port-ID). That message can come before OMCI makes the port.

## Buffers

| Offset | Register | Status |
|---|---|---|
| 0xf020e0, 0xf020e8 | upstream buffer of the PON in the RAM: 8192 pages of 128 bytes, 1 MB | `owrt` |
| 0xf020e0 | pages at which it is full: RAM 28:16 (8024), on the chip 12:0 (126) | `owrt`, read there |
| 0xf020ec | pages in use: RAM 28:16, on the chip 12:0 | `verified`, see "Bursts up" |
| 0xf02450 | pages of all flows at which all stop | `owrt` |
| 0x2d038 + 4 x (8 x port + queue) | most pages that a queue of a port had, bits 25:16 | `odi` |
| 0x230dc, 0x230e4 | pages of the switch in use at which it stops taking frames, on 25:16 or 9:0, off beside it. For ports with and without PAUSE | `odi`, read there |
| 0x230ec, 0x230f4 | the same for each port | `odi`, read there |
| 0x230e0, 0x230e8 | on 0x1e6, off 0x1d7: **the limit that bursts up meet first** | `verified` |
| 0x2311c, 0x23120 | on 0x230 and 0x216, off 0x224 and 0x207. Above the ones before, no effect alone | read there |
| 0x2d8b8 | second rate of the host port, bits 18:0. Bit 19: "full 2.5G". Start value 0x3ffff. 0x46500 changes nothing, bit 19 makes the download worse, see "Rate" | `odi`, tried |
| 0x20010 | rate limit of what comes in at the host port, bits 20:2 in 8 kbit/s, bit 1 with PAUSE | `odi` |

## What the firmware does

- `omcid` makes one list from the MIB: queues, upstream flows, downstream GEM ports and rules in
  their order. It gives the whole list to the kernel with one call, after one second without a
  change, and again each second.
- The kernel compares the list with what is in the hardware and writes only differences. The same
  list again writes nothing.
- VEIP and PPTP 1 are both the host port. PPTP 2 to 4 have no socket and get no rule. When both have
  a rule for the same frame, the one of the VEIP comes first. `UNI_FIRST=pptp` changes this.
- No setting is needed. The order is VEIP, PPTP, and then the filter alone: when neither of the two
  has a rule, and a bridge has a filter (class 84) on the PON side but no VEIP and no PPTP port, the
  frames of that filter go to the host port as they are.
- A default row "discard" of the Extended VLAN entity does not stop the VLANs that the filter of the
  PON side names. The stock firmware does the same, and the line ISP1 of ODI OSS depends on it.
- Not done, and written to the log: rules for two tags, a tag in front of another one, the rates of
  a traffic descriptor, a filter with "all except". A locked port stays open.

## What the recorded OLTs use

The lab OLT makes one GEM port and passes all frames as they are. Real lines do more. `omcid` was run
with the recorded sessions: Unifi (own capture) and the lines ISP1 to ISP3 of ODI OSS (read from
there, not copied). On the PC only, without a unit.

| Line | T-CONTs, GEM ports | VLANs in the bridge | In use |
|---|---|---|---|
| Unifi | 5, 6 and 1 multicast | 209, 400, 500 on the VEIP | 5 bridges, a rule and a filter for each VLAN, untagged frames discarded |
| ISP1 | 5, 5 and 1 multicast | 10 to 14 | filters only, all default rows "discard", queues with weights |
| ISP2 | 1, 1 and 1 multicast | all, with and without a tag | no filter, a default row for two tags |
| ISP3 | 3, 6 and 1 multicast | 10, 20, 30, 32, 40, 50, 60 | four GEM ports share a T-CONT, untagged frames get VLAN 30 on the PPTP |

- No message of these lines that makes the bridge is refused, and no line uses a traffic descriptor,
  a filter with "all except", or a change of two tags.
- ISP3 gives VLAN 30 with its tag on the VEIP and without it on the PPTP. Both are the host port, so only
  one can work: the first in the order. The log says so.

Missing, the most important first:

| Missing | Who needs it |
|---|---|
| A test of more than one T-CONT on a unit | each of these lines but ISP2 |
| Decryption, tested with a model only | an OLT that turns AES on |
| Multicast: tag control and IGMP | IPTV of ISP1 to ISP3 and Unifi (classes 281, 309, 310) |
| Counters and alarms | OLTs that read them. Now zero and none |
| Rates of a traffic descriptor, class 280 | none of the recorded lines |
| Two tags, filter "all except" | none of the recorded lines |

## First frames on a unit

M110 on the lab OLT, 2026-12-26, preset HG8240H. Kernel and `omcid` of the commit of this page, both
started from the RAM, rootfs of image `61d37d0`. A PC on the host port, a router behind the OLT. Logs:
`log/bridge1-20261226*`.

| Item | Result |
|---|---|
| From O5 to the bridge | 2.3 s, without a setting. 1 queue, 1 GEM port, 4 rules |
| 20000 pings of 1500 bytes to the router, 2 ms apart | no loss, 0.4 ms on average |
| Frames with a VLAN tag, 1500 bytes of IP | the router answers on VLAN 400 and 500, 250 pings on 500 without a loss |
| PON off | no answer from the router, the management address still answers |
| PON on again | the first answer after 1.5 s |
| Management address at the same time | 250 pings, no loss |
| Host SerDes | no write by any of this |

- `verified` with this: match, action and order of the rules for frames that stay as they are, the
  VLAN table, the queue and flow registers, the GEM port rows, the state before the first rule.

The same from the flash, without a command: image `1f0e95b` in slot 0, empty settings, one trial boot.
Log: `log/autostart-20261227.*`. Seconds from the start of the kernel: PON on 2.6, O5 3.4, bridge
5.7, host link 11.0, first answer of the router 11.4 at the latest. 10000 pings of 1500 bytes without a
loss. The host port needs most of the time: the kernel tries mode 1 for 10 s before the 2.5G host of
this test is found, because the last good mode is read only by `rcS`.

## Rules on a unit

M110 on the lab OLT, 2026-12-27, kernel and `omcid` in the RAM, rootfs of image `1f0e95b`. The lab OLT
gives one GEM port and no rule. A test build of `omcid` (`-DOMCID_INJECT`, never in an image) took more
messages from a file as if the OLT had sent them. A PC sent pings without a tag and with the VLANs 7,
400, 500 and 600 to a router behind the OLT, which answers without a tag and on 400, 500 and 600. Log:
`log/vlan-20261227.txt`.

| Rules | Answers |
|---|---|
| untagged to 500, or to 400 with priority 5 | untagged |
| untagged to 777, where nobody is | none |
| untagged to 500, filter 500 | untagged |
| untagged to 500, filter 400 only | none |
| untagged to 500, filter 400 and 500, tagged discarded by default, as ISP1 | untagged |
| untagged discarded, as Unifi | none for untagged frames |
| no Extended VLAN on the VEIP, filter 400 and 500 only | 400 and 500, not 600 |
| filter 400 and 500 only, no VEIP and no PPTP | 400 and 500, not 600 |
| 7 to 500, rest discarded | 7 |
| 7 to 500, 600 to 400 with priority 2, untagged to 400 | 7 and 600. Untagged not: the answers on 400 go to 600 |
| tag of 7 off, rest as it is | 7, 400, 500, 600. Untagged not: the answers go to 7 |
| 600 discarded, 7 to 500, rest as it is | 7, 400 and untagged, not 600 |

- The management address answered in each test.
- The last test failed at first: 600 passed. The switch has no action "discard" that is known, so such a
  VLAN now has a rule without a flow, and the MAC drops the frame. `verified`.
- The priority of a tag was not looked at behind the OLT.

## Rate

M110, image `1f0e95b` and the same with a test kernel, 2026-12-27. A PC with a 10G USB adapter at 2.5G on
the converter, iperf3 with TCP over IPv6 to a PC behind the lab OLT, 5 to 10 s for each value, Mbit/s
as received. Between OLT and PC there is a switch, at first with a limit of 1244 Mbit/s for what comes
from the OLT and 2488 Mbit/s to it. Logs: `log/iperf-20261227/`.

| Test | With the limits of the switch | Without |
|---|---|---|
| Up, 1 connection | 1045, about 300 sent again | 1177, 94 and 198 sent again |
| Up, 1 connection, the PC sends at most 1150 | 1157, 6 sent again | - |
| Up, 4 connections | 1156, 2800 sent again | 1177, 949 sent again |
| Down, 1 connection | 1229 | 1335 |
| Down, 4 connections | 2036 | 2036 |
| Stock firmware of slot 1, 4 connections up | 937 | - |
| Stock firmware of slot 1, 4 connections down | 1517 to 1785 | - |

- 1177 Mbit/s up is close to what the 1244 Mbit/s of GPON can carry.
- **The loss on the way up was the limit of the switch behind the OLT**, not the ONU: the traffic
  with its Ethernet overhead is at 1244 Mbit/s there. The buffer of the ONU was used up to 14 percent.
  Higher buffer limits (0x230dc to 0x230f4, 0xf02450 to 0xf02458) changed nothing that matters, and a
  rate limit at the host port (0x20010) made it worse. So all stay as the start sets them.
- The stock firmware writes "PON egress rate 120000" to its console all the time. In steps of 8 kbit/s
  that is 960 Mbit/s and fits its 937. A cap at the PC does not change that value.
- The CPU of the ONU is 1 to 2 percent busy: the switch forwards alone. No error of the PON in any
  test but a few bits of BIP.
- iperf3 with both directions at once and with UDP down gave no result: the PC side ended it.

## Bursts up

M110, 2026-12-27, a test kernel from the RAM, a router at 2.5 Gbit/s with bursts of UDP packets of 1500 bytes.

- A page of the switch has 128 bytes, such a packet takes 12. The queue of the PON port (0x2d038, port 2, queue 0)
  had at most 540 pages, 45 packets, and then the switch dropped. The 240 pages of the limit for each port do not
  hold it back.
- The switch gives about 1.3 Gbit/s to the buffer of the PON in the RAM. That one had at most 332 of 8024 pages in a
  burst of 704 packets. So the rest waits in the switch. What sets this rate is not known. 0xf02458 does not.
- 0x230e0 and 0x230e8 higher, with the other four limits (0x230dc, 0x230e4, 0x2311c, 0x23120) higher by the same:

| Pages more | Lost of bursts of 132 | Lost of 200 | Most pages in use |
|---|---|---|---|
| 0 | 13.6 percent | - | 540 |
| 64 | 9.4 | 22.3 | 600 |
| 128 | 5.3 | 19.5 | 660 |
| 256 | 0 | 14.3 | 792 |
| 448 | 0 | 6.5 | 984 |

- TCP with 4 connections, 3 times each, upload held at 400 Mbit/s beside a download from a Windows PC: with 256 more,
  857 packets sent again and 533 Mbit/s down, before 1317 and 414.
- With one direction alone the rates stay: 1178 up and 2054 down. With 448 more, a full upload has a delay of 3.7 ms
  and not 1.8, and the download was 1991. So 256 is the better value.
- Bursts of 704 packets of 100 or 500 bytes lose the same as before, 50 to 60 percent.
- `switch.c` sets 256 more in all six after the recorded start, and again after that of the GPON MAC, which writes
  0x2311c and 0x23120.
- The driver with these values, the same unit, kernel from the RAM: of bursts of 132 packets none is lost, of 200 14
  percent, of 352 29. All six read back.
- `HOST_PAUSE=on` lets the host port send PAUSE (0x198 bit 6 goes on, the link stays). With the USB adapter of the
  lab the loss is the same with it. The adapter shows PAUSE as off also after `ethtool -A`, and a media converter is
  between. So it is not known if the switch sends a PAUSE frame, nor if one arrives.
- From the flash, image `d7d0eb2` in slot 0, `log/router-test-limits-20261227.txt` and
  `log/router-test2-limits-20261227.txt`: both router tests pass. Beside the run with the old limits
  (`log/router-test2-fc2-20261227.txt`), one run each, Mbit/s:

| Run | Old limits | 256 more |
|---|---|---|
| IPv4 up, down | 1175, 2055 | 1179, 2055 |
| IPv6 up, down | 1142, 1930 | 1159, 1990 |
| Both ways | 1166 up, 399 down | 1174 up, 289 down |
| Both ways, upload held at 800 | 710 up, 344 down | 800 up, 320 down |

- So with a large upload the download of the Windows PC is not faster. The gain above was at 400 Mbit/s up only.

This corrects "Rate" above for bursts: they get lost in the ONU.

## Open, to check on a unit

| Question | How |
|---|---|
| What holds the download at 2036 Mbit/s | another 2.5G adapter, host and OLT. A PC behind the OLT without the stick |
| More than one T-CONT, rules by priority and by EtherType | an OLT with more services. Tested with a model only |
| Encrypted GEM ports | an OLT that turns AES on |
| Multicast | IPTV, stage 8 |
