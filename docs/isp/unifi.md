# Telekom Malaysia Unifi

Line of the user, Nokia OLT, M110, 2026-12-28. Status words: `docs/hw/README.md`.

| VLAN | Service | OLT provisions it on | Address |
|---|---|---|---|
| 500 | Internet | PPTP and VEIP | PPPoE, MTU 1492, IPv6 /56 |
| 400 | VoIP | VEIP | DHCP, /19, lease 3 h |
| 209 | TR-069 | PPTP and VEIP | DHCP, /19, lease 1 h |

## One MAC address for each VLAN

Each VLAN interface of the router needs its own MAC address. With the same address on 209 and 400, only one of them
gets a DHCP lease.

| Image | MAC address | VLAN 209 | VLAN 400 |
|---|---|---|---|
| r113, engine off | the same on both | lease | no answer to about 14 requests |
| r113, engine off, 15 minutes later | the same on both | lease ended | lease |
| r117, engine on and off | the same on both | no answer | lease |
| r125, engine on | one for each VLAN | lease, 5 s after 400 | lease |

- Status: `observed`, one time with separate addresses. The firmware did not change or restart for it. Not done: back to the same address
  with r125, to see 209 fail again.
- It is not known which part keeps the address, the OLT or the DHCP server.
- With the client on 400 off for 45 s, 209 had no answer either. A lease that the network still holds would explain it. Not checked.
- P-bit 2 was set on 209 in the r117 and in the r125 test, so it is not the difference.
- An ONT box of an ISP has one MAC address for each WAN interface, counted up by 1 (report of the user).

RouterOS 7.25 has the setting on the VLAN interface, `Forced. MAC Address` (`forced-mac-address`). By default
a VLAN interface has the address of its port, so all VLANs have the same one.

For the firmware: a TR-069 client on VLAN 209 needs a MAC address of its own, not that of the PPPoE session.

## 1500 bytes in the PPPoE session

M110, r125, 2026-12-29, one line. The session has MTU 1492: the server answers PPP-Max-Payload 1500 in PADO, and its MRU in LCP
is 1492. ICMP echo requests with DF went into the running session from `pon0.500`, each whole in one PPPoE frame:

| IP packet up | Answered, two targets | Reply |
|---|---|---|
| 1493 | 20 of 20 | two pieces, 1492 + 21 bytes |
| 1496 | 20 of 20 | two pieces, 1492 + 24 bytes |
| 1500 | 20 of 20 | two pieces, 1492 + 28 bytes |

- Up, 1500 bytes pass the unit, the OLT and the server. Down, packets are split at 1492. The split fits the MRU of the server, so
  a forced MTU of 1500 on the unit does not change it. Which device splits was not seen.
- Requests of 1400 and 1492 bytes showed no reply to the test program. The switch gives whole packets to the router without the CPU.
- LCP echo: 64, 128, 256 and 512 bytes are answered, 1000 and more are not, 1492 too. So no answer to a large LCP echo says
  nothing about the way.
- IPv6 with 1500 bytes: see "IPv6 and the setting" below.

r132, 2026-12-29, the same line, engine off so that each frame is seen, logs `log/r132-20261229`:

| Item | Result |
|---|---|
| PPP-Max-Payload | 1500 in PADO and in PADS |
| MRU | the server accepts our 1500, sent as an option, and asks for 1492 itself |
| HTTP download, MSS 1452, two servers | whole packets of up to 1492 bytes, DF set |
| The same, MSS 1460 | 48 of 48 full packets in two pieces, the first with 1492 bytes, **DF removed** |
| `PPPOE_IGNORE_MAX_PAYLOAD=on` | the session has MTU 1500. The two lines above stay as they are |

- **A ping of 1500 bytes with DF from the Internet proves nothing here**: DF is removed on the way, the router puts the pieces together and answers.
- With the setting on, TCP takes an MSS of 1460, so each full packet down comes as two. Up to r133 the CPU routes them, so leave it off there.
- r134, the setting on and the WAN of the router at 1500: a torrent program on a PC sent 660 to 1540 UDP packets/s that its system split. No piece came to the
  unit in 4 rounds of 9 s, also not with `cpu` in `/proc/nijika_l34_fragments`. The router had 1500 bytes for them, so the likely reason is that it sends them whole. CPU busy 14 to 16 % with 220 to 420 Mbit/s up.

## IPv6 and the setting

r134, 2026-12-29, `PPPOE_IGNORE_MAX_PAYLOAD=on`, so the MSS of IPv6 is 1440. Time of the TLS start from a PC, 14 servers that it had not
contacted before, first connection:

| MSS | Slow (0.8 s or more) or failed |
|---|---|
| 1432, set by the program | 3 of 14 |
| 1440 | 12 of 14 |

- The likely reason: packets of 1500 bytes do not fit the 1492 of the server, and a router may not split IPv6. The servers find
  the size after a while. **With the setting on, IPv6 needs an MSS of 1432: use `ipv4`, not `both`.** With `ipv4`
  (r138, 2026-12-30, the unit sets the MSS) no first connection of the 14 was slow.
- **The server announces a /64 by RA at the start of a session**, a part of the network beside the /56 of DHCPv6. Seen with r138, 2026-12-30: 2
  advertisements after 1 solicitation. In a session that is 12 hours old it answers no solicitation, and none came in 30 minutes.
- **Other protocols than TCP, r139, 2026-12-30:** pings of 1493 and 1500 bytes over IPv6 leave whole. Of 4 servers, 3 answer in two pieces, which the server
  makes itself, and one (2001:4860:4860::8888) does not answer above 1492. So a test like mturoute shows 1500 bytes, but the way down
  has 1492. There is no MSS for UDP: QUIC finds its size by itself.

## 24 hours of load on the Half-Bridge

M110, r142 (`fe1f919`), 2026-12-30 05:18 to 2026-12-31 05:19, one line, IPv4 and IPv6, router MikroTik RB5009 with RouterOS 7.25.3 at 2.5G. Load: a
torrent program on a PC, uTP only, mostly upload. One sample per minute, 1,442 samples, log `log/stress-20261230`:

| Item | Result |
|---|---|
| Data | 3.90 TB up, 0.38 TB down |
| Rate up | mean 361 Mbit/s, highest minute 703 Mbit/s |
| Rate down | mean 35 Mbit/s, highest minute 220 Mbit/s |
| CPU busy | mean 16 %, highest minute 21 %, the same at 220 and at 570 Mbit/s |
| PPPoE session, O5, uptime | no break |
| Alerts, kernel faults | none |
| Available memory | 17.1 to 17.8 MB |
| Temperature | 29.5 to 32.5 C |
| Ping loss from the PC | unit 2.3 %, server of the ISP 3.0 %, a server in a data center 2.9 % |

- **The ping loss does not follow the rate.** 06:00 to 12:00 with 526 to 571 Mbit/s: 0.2 to 0.7 % to the unit. 15:00 to 16:00 with 228 Mbit/s: 6.8 %.
- **The router accounts for most of it.** Its counters of received packets at the port and at the driver of its CPU differ by 1.4 % on the port of the PC and by
  1.7 % on the port of the unit (23:04 to 23:45). A ping to the unit passes both, and its loss was 3.0 % in that time. Why the packets are lost
  there was not seen.
- No effect on the loss: FastTrack, RPS and the port queues `fq-codel` and `only-hardware-queue` of the router, and a rate limit of 500 Mbit/s on the PC.
- A limit of 500 connections in the torrent program: 1.6 % to the unit in 96 minutes, after 4.9 % and before 2.9 % without the limit, at the same rate up.
- Not an undisturbed run: a pause of about 3 minutes, the tests of the router and the 100 minutes with the limit are in it. A day of high load down is not tested.
