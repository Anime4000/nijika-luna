# OMCI channel

How the management messages of the OLT reach the CPU and how the answers go back. The bridge that
OMCI configures has a page of its own, not written yet.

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

- `verified` in part: with image `36e3b2c` on an M110 on a lab OLT the MAC counted 2388 OMCI messages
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
| 3 | 0x0a baseline. 0x0b, extended, is not supported: no answer, so the OLT uses baseline |
| 4 - 7 | class and instance |
| 8 - 39 | content |
| 40 - 43 | 0x00000028 |
| 44 - 47 | CRC-32 over bytes 0 to 43, polynomial 0x04c11db7, first bit is the highest, start 0xffffffff, inverted |

The CRC is made and checked by the software.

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
is 0. An image of the OLT is checked and thrown away.

## Settings

In `/etc/config/nijika/settings`, read at the start of `omcid`:

| Key | Meaning |
|---|---|
| `ONT_PRESET` | number or name of a row of `presets/ont.tsv`. Default: the row with `default` 1. The GPON serial number does not change |
| `OMCI_REBOOT` | `on`: the OLT can reboot the ONU. Else it gets "not supported" |
| `OMCI_TRACE` | `on`: all messages with their content go to `/var/log/omci.trace`, at most 512 KB in RAM. They can have passwords |

`kill -USR1` of `omcid` writes the MIB to `/var/run/omcid.mib`.

## Open, to check on a unit

| Question | How |
|---|---|
| Does the OLT accept the answers | the lab OLT leaves the state "Omci", no Deactivate_ONU-ID after 12 s |
