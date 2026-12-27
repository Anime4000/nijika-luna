# Switch core and network device

**Checked on a unit.** M110 of the user, image `f7cd61c`, 2026-12-25, in a media converter at
2.5G, 1G to the PC. The start of the switch, the table engine and the network device work: 1500
pings of 1472 bytes and 700 of 5000 bytes with no loss, 0.3 to 0.7 ms. The SSH handshake works
too. Not checked: the closed way to the PON, because there was no fibre, and a long full load.

Status `odi` for all facts: ODI OSS, commit `6aa82124`, `docs/SWITCH.md` and
`kernel/extra/drivers/net/ethernet/odi/`. The kernel of the earlier firmware of the user, made
from the same source, ran on an HSGQ stick with ping, SSH and web UI through the host port
(rtl9601-nijika-luna, README, 2026-11-13).

## Switch core

Physical 0x1b000000, 0xf10000 bytes. The offsets below are in this window.

| Port | Use |
|---|---|
| 0 | host port (SerDes to the SFP cage) |
| 1 | not wired |
| 2 | PON |
| 3 | CPU |

- A read of 0x26008 to 0x26010 stops the bus on some boards. Never read them.
- An address past the window stops the bus.

### Start

The stock firmware starts the switch with a fixed list of writes. The recorded list is in
`kernel/tables`: first the board (88 writes), then the parts switch, svlan, stp, oam, acl, qos,
sec, rate, classify, stat, l2, vlan, port, mirror, cpu, rldp, trap, time and ponmac, in this
order. The parts i2c, i2cen, gpon and rxsd come with stage 4. The laser is not switched on by
any part that runs in stage 3.

Four writes go to the SoC, not to the switch: 0x18000044, 0x1800063c, 0x18003324, 0x18003328.

### Tables

| Offset | Register |
|---|---|
| 0x12000 | command: bit 31 start, bits 20:9 row, bits 6:4 = 1 by row, bit 3 write, bits 2:0 kind |
| 0x12004 | status: bit 13 busy |
| 0x12008 + 4n | data to write. The last word of a row goes to n = 0 |
| 0x1201c + 4n | data that was read, same order |

| Kind | Content | Words | Rows |
|---|---|---|---|
| 1 | VLAN members | 1 | 4096. Value at the start 0xf0, row 1 0x3f8ff |
| 4 | classifier: mask in rows 0 - 255, rule in rows 256 - 511 | 2 | 512 |
| 5 | classifier: action | 3 | 256 |

The tables and the routing engine keep their content over a reset by software. After a
power cut they have random content.

### Single registers

| Offset | Meaning |
|---|---|
| 0x180, 0x1b4 | port 0: forced values, and which values are forced. Bit 4 link, bit 6 send PAUSE. 0x16 is link up, full duplex, 1000 Mbit/s |
| 0x198 | port 0: state now, bit 4 link, bit 5 obeys PAUSE, bit 6 sends PAUSE |
| 0x1106c | routing engine: bit 0 on |
| 0x27004 | where port 2 (bits 10:0) and port 3 (bits 21:11) may send to: bits 3:0 the ports, bits 10:4 extensions of the CPU port. At the start all are open. A frame of the PON comes to the CPU only when bit 3 and the extensions are open, and the extensions in the VLAN row too: bits 17:11 (`verified`, `half-bridge.md`) |
| 0x138, 0x13c | temperature of the chip: bit 16 on, and degrees C in bits 22:16. Good to some degrees. `odi`, not checked on a unit |
| 0x32028 + 0x80 per port | bytes sent, two words, the low one first. `odi`, not checked on a unit |
| 0x32200 + 0x80 per port | receive counters. Words 0 and 1 bytes, the low one first (`odi`), word 8 unicast, 10 multicast, 11 broadcast frames |

This firmware closes the way from the PON port to the CPU port and back right after the
start. The network device also drops each frame of port 2 that is not OMCI, and sends
frames of the IP stack to port 0 only.

## Network device of the CPU port

Physical 0x18012000, interrupt source 26. Registers and descriptors: `nic_hw.h` of the driver,
which is adapted from ODI OSS and has the reason for each value in its comments.

| Fact | Value |
|---|---|
| Rings | 1 for sending with 32 entries of 20 bytes, 1 for receiving with 64 of 16 bytes, base on 256 bytes. A second receive ring for OMCI is off |
| Receive buffer | 1600 bytes. The frame starts 2 bytes after the start of the buffer, the length has the FCS |
| Descriptor | the owner bit is written last, after a `sync` |
| Destination | a mask of ports in the send descriptor. A mask of 0 is a lookup that can flood to the PON, so it is never used |
| Reset | bit 1 of 0x18000600 off for 10 ms |

- The DMA is not stopped by a reset of the CPU. The driver stops it before a reboot and
  after a panic. After a reset by the watchdog it can still run. This kernel stops it as its
  first action, the stock kernel does not.
