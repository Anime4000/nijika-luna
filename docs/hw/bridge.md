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
  and 1.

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
| 0x1c024 | 0x7 | unknown multicast does not go to the CPU |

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

## First frames on a unit

M110 on the lab OLT, 2026-12-26, preset HG8240H. Kernel and `omcid` of the commit of this page, both
started from the RAM, rootfs of image `846ce27`. A PC on the host port, a router behind the OLT. Logs:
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

The same from the flash, without a command: image `17b46cd` in slot 0, empty settings, one trial boot.
Log: `log/autostart-20261227.*`. Seconds from the start of the kernel: PON on 2.6, O5 3.4, bridge
5.7, host link 11.0, first answer of the router 11.4 at the latest. 10000 pings of 1500 bytes without a
loss. The host port needs most of the time: the kernel tries mode 1 for 10 s before the 2.5G host of
this test is found, because the last good mode is read only by `rcS`.

## Open, to check on a unit

| Question | How |
|---|---|
| Rate in both directions | iperf between two PCs |
| Rules that change a tag, more than one T-CONT, EtherType | an OLT service with a VLAN. Tested with a model only |
| Encrypted GEM ports | an OLT that turns AES on |
| Multicast | IPTV, stage 8 |
