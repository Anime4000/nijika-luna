# PPPoE Half-Bridge: plan of stage 6

The ONU holds the PPPoE session, the router behind it gets the PPPoE address by DHCP. This page has the design for this firmware. **Steps 1 to 3
run on a unit, see "First session", "Services" and "Router".** Stage 6 is the way over the CPU: correct, not fast. Stage 7 gives the work to the L34 engine.

Started on 2026-12-27 by the user, before the web UI and before a test on the Unifi line.

## Way of the packets

```
OLT == VLAN 500 == PON port -> rule: to the CPU -> pon0 -> pon0.500 -> pppd, ppp0
                                                                        | route
router <- DHCP, IPv4 <----------------- host port, eth0 <---------------+
OLT == other VLANs == PON port -> rules of the bridge, as before -> host port, with their tag
```

| Part | Design |
|---|---|
| `pon0` | second network device of the NIC driver. What it sends goes to the PON port on the flow of the PPPoE VLAN, as the answers of OMCI do. It is not there, or down, while the role is off |
| PON to CPU | closed as today (`switch.md`). The role opens it for one VLAN: a rule down names port 3 (CPU), the isolation lets port 2 to port 3, and the driver takes only the EtherTypes 0x8863 and 0x8864 on that VLAN. Each other frame of the PON is dropped, as before |
| Untagged frames | with the role on they are only between the router and this unit. The PON gets none and gives none to the host port. Tagged VLANs stay in the bridge |
| Bridge | `omcid` leaves out the rules of the PPPoE VLAN while the role is on. The flow and the queue of that VLAN come from the same MIB |
| PPPoE and PPP | the kernel has the data path (`PPP`, `PPPOE`). `pppd` with its PPPoE plug-in does discovery, LCP, login and IPCP |
| Management | 192.168.1.1 stays on the host port beside 198.51.100.1, while the role is on too |
| Router | `nbdhcpd` of pppoe-half-bridge, not changed, with an adapter `nijika-luna` there |
| Address | the PPPoE address leaves `ppp0`, 198.51.100.1 takes its place on `ppp0` and on the host port, and a table of its own routes the address |
| Firewall, MSS | iptables (legacy), as the Realtek adapter of pppoe-half-bridge |
| MTU | 1492. With `PPPOE_MTU=1500`: 1500 with the PPP-Max-Payload tag first, 1492 when the server does not answer it. `pon0` 1508 |

## Settings

In `/etc/config/nijika/settings`. The page Network > PPPoE Half-Bridge of the web UI writes them
later: a switch for the role, the Internet VLAN with its priority, user name, password. The page shows
that a password is set, never the password.

| Key | Meaning | State |
|---|---|---|
| `HALF_BRIDGE` | `on`: the role. Else the unit is a bridge only | in `omcid` |
| `PPPOE_VLAN` | VLAN of the Internet, 1 to 4094 | in `omcid` |
| `PPPOE_PRIO` | priority of its tag, 0 to 7, default 0 | not built |
| `PPPOE_USER`, `PPPOE_PASSWORD` | account | in `pppoe` |
| `PPPOE_PADT` | `off`: do not end the old session | in `pppoe` |
| `PPPOE_MTU` | `1492`, the default since 2027-01-02: do not ask for 1500. `1500`: ask for it, back to 1492 when the server or the way does not allow it | in `pppoe` |
| `PPPOE_IGNORE_MAX_PAYLOAD` | Only with `PPPOE_MTU=1500`. `ipv4`, `both`: MTU 1500, whatever the server gives in PPP-Max-Payload and in its MRU. Default `off`. The server can still send at most its own size down. `ipv4` keeps IPv6 at 1492, in the MSS and in the router advertisement. `both` is for a server that sends 1500 bytes | in `pppoe`, `ip-up` |
| `HALF_BRIDGE_IPV6` | `off`: no IPv6, see `half-bridge-ipv6.md` | in `pppoe` and `dhcp6c` |
| `OFFLOAD` | `off`: the CPU routes. Else the switch does, with 1500 and with 1492 bytes. With `HALF_BRIDGE_SUBNET` always the CPU: the engine has a route for one address, and its default route would send packets for the prefix back to the ISP | in `offload` |
| `HALF_BRIDGE_SUBNET` | routed IPv4 prefix, /24 to /30. Each router gets one /32 of it | pppoe-half-bridge |
| `HALF_BRIDGE_DHCP_MTU` | `off`: no MTU in the DHCP answers. Default `on`: option 26 with the MTU of the session when that is below 1500, else none. The MSS rule and the MTU in the router advertisement of IPv6 stay in both cases. A router can ignore the option, as RouterOS does | in `nbdhcpd`, a script before the server of pppoe-half-bridge |
| `HALF_BRIDGE_LEASE` | 300, 600, 1800 or 3600 s | pppoe-half-bridge |
| `HALF_BRIDGE_RECONF` | `on`: FORCERENEW and DHCPv6 Reconfigure after a new address | pppoe-half-bridge |
| `HOST_PAUSE` | `on`: a full switch asks the host to wait. Not only for this role. No effect in the lab, `hw/bridge.md`, "Bursts up" | in `rcS` |
| `HALF_BRIDGE_DNS` | name servers for the router. Empty: those of the ISP | in `halfbridge` |

**PPPoE scan**, `nijika scan`, checked on the M110. It sends a PADI on each VLAN that the OLT set up, waits for
PADO, and gives the VLAN with the name of the server. No login is needed. The page shows the
name beside the VLAN field. The unit opens one VLAN at a time to its CPU, so
the scan goes through them one after the other. That is a second opening beside the one of the session, for discovery
frames only (`NJ_BRIDGE_SET`, `scan_vlan`), with a rule row of its own: the session and its routes in the switch stay. The name comes
from the ISP network, so the page writes it as text only. When the OLT lets all VLANs pass and names none, it tries `PPPOE_VLAN`, 500, 400
and 209.

## First session

M110 on the lab OLT, 2026-12-27. Kernel, `omcid`, `pppd` and `iptables` in the RAM, rootfs of image
`1f0e95b`. PPPoE server of a router behind the OLT on VLAN 500. Logs: `log/ppp4-20261227.*`.

| Item | Result |
|---|---|
| Session | PADI to PADS, LCP, PAP, IPCP with an address and two DNS servers |
| 1492 bytes | 8 pings of 1492 bytes to the server, no loss |
| Internet through the session | 4 pings, no loss, 9.6 ms |
| 1500 bytes | the tag with 1500 goes out and comes back in PADO and PADS. The server then asks for 1492 in LCP, and the session has 1492. So 1500 is not tested |
| End | LCP Terminate-Request, answer, PADT |
| Other frames of the VLAN | 63 of 63 broadcasts of the router came to the driver and were dropped there |
| Management at the same time | no loss |

- **The CPU port has 7 sub-ports** (`switch.md`). With only the port open in the isolation and in the
  VLAN table no frame came. With the sub-ports open too, all came.
- `pppd` ran by hand in this test.

## Services

init starts three services. Without `HALF_BRIDGE=on` they do nothing.

| Service | Work |
|---|---|
| `pppoe` | the firewall rules that are there before a session, the VLAN device on `pon0`, `pppd`, and the pause after a refused login: 5, 10, 20, 40, 60 s |
| `halfbridge` | `run-c` of pppoe-half-bridge, not changed: address, routes, firewall, MSS, `nbdhcpd`. A small `uci` program gives it the settings |

- `pppd` runs `ip-up` and `ip-down` in `/usr/libexec/nijika`. They write `/var/run/nijika/session` and
  `down`, which the adapter `nijika-luna` reads.
- `offload` looks every 2 s, see "Offload".
- Before the first session nothing is forwarded, and nothing from a PPP device reaches the unit.
  Without the firewall there is no session.
- The management address answers on the host port for its own subnet only. A rule sends that subnet to
  the main table. Without it the unit would answer ARP for the other hosts there.
- The table is 270, not 2700: `ip` of busybox takes tables up to 1023.
- **Proxy ARP answers without a delay** (`proxy_delay` of `eth0` is 0, the default of Linux is up to 0.8 s). A router that has its
  default route on the interface and not through 198.51.100.1 asks by ARP for each new address. Time of the first TCP connection to
  such addresses, 2027-01-02, two network namespaces on a PC, not a unit:

  | Default route of the router | 1 address | 20 at once, slowest | 150 at once, slowest |
  |---|---|---|---|
  | through 198.51.100.1 | 0 ms | 1 ms | 1 ms |
  | on the interface, delay as by default | 310 ms | 780 ms | 2773 ms |
  | on the interface, delay 0 | 0 ms | 1 ms | 1 ms |

  Reason for the change: a tester with a UDM SE reports that new sites fail at first and load after some refreshes, with 1492 and with
  1500 bytes, while downloads are at full rate. Not known: if the UDM routes this way, and if this was the cause.

Checked on the M110 on 2026-12-27, all programs in the RAM, kernel started by `--ram`:

| Case | Result |
|---|---|
| Start of both services | session, address off `ppp0`, routes, rules and DHCP server as designed |
| `pppd` killed, so no PADT | new session after 5 s. **The server still had the old one and gave another address.** Now a PADT ends it, see "Session rules" |
| Wrong password | next try after 5, 10 and 20 s |
| Right password again | session, the first address again |
| A PC with a management address, role on | the unit and another PC of that subnet answer |

**Limit:** the host link stays up when the session gets another address, because it is the way to the
management address too. The router then has the old address until it renews its lease, up to 150 s.

## Router

A PC as the router, `tools/router-test.sh`, on the same unit and day. MTU 1492. Log:
`log/router-test-1492.txt`.

| Item | Result |
|---|---|
| DHCP | 100.64.0.2/32, gateway 198.51.100.1, two name servers, MTU 1492, lease 300 s |
| Ping: unit, Internet, 1492 bytes without fragments | no loss |
| 20 MB by HTTPS | 57 Mbit/s |
| TCP with 4 streams, 8 s, to a PC behind the PPPoE server | 88 Mbit/s up, 90 Mbit/s down |
| Management address, telnet, another source address | closed for the router |
| Router off for 3 s, DHCP again | the same address, the session stayed |

**IPv4 fragments: the engine routes them, since 0x800010 bit 23 is 0** (`docs/hw/l34.md`). Before, up to r132, they took the CPU path. Seen on the line of Unifi with
r125, 2026-12-28, MTU 1492, with a torrent program behind the router that sends UDP packets of 1500 bytes:

| MTU of the router on its WAN interface | Who makes the fragments | Packets/s on the CPU | CPU busy |
|---|---|---|---|
| any, before that program sent so much | - | few | 14 % |
| 1500 | the unit | 3000 in, 5900 out | 85 to 95 % |
| 1492 | the PC or the router | 4900 in and out | 70 to 80 % |

- The router needs the MTU of the lease, 1492 here. RouterOS did not take it, so it is set on the interface by hand. That alone does not end the load.
- The session, O5 and the ping to the unit had no fault.
- **The engine can route fragments, with bit 23 at 0.** The route has no NAT, so it does not need the ports. M110, r132 from RAM, 2026-12-29, line of Unifi, MTU 1500 forced,
  so each full packet down comes in two pieces. 4 HTTPS downloads for 9 s, CPU and switch in turn:

  | `/proc/nijika_l34_fragments` | Mbit/s | CPU busy | Frames to the CPU |
  |---|---|---|---|
  | `cpu`, 2 rounds | 82, 82 | 98 % | 127000 |
  | `switch`, 3 rounds | 918, 749, 947 | 14 to 17 % | 26 to 100 |

  With MTU 1492 and no fragments: 923 Mbit/s, 20 %. Not tested: fragments up at this rate, and a long run.
  `tools/fragment-test.sh`, r132 in flash, the same day: with the switch 75 of 75 split pings of 2000 bytes, up and down, none of their fragments on the CPU. The switch is the default after r132. A packet that is larger than the MTU still goes to the CPU, which splits it.
| SSH at 198.51.100.1 | failed: the server listened on 192.168.1.1 only. Changed after the test: it listens on both. Not tested from a router yet |

- The server has a limit of 1 Gbit/s for the session, so it is not the cause of the 90 Mbit/s. It
  is the CPU, see "Session rules". A bridge on the same unit does 1177 up and 2036 down.
- The way between the PPPoE server and the OLT is 1 Gbit/s, so about 940 is the most that this lab shows.
- `not_sent` of `pon0` was 2268 after the test: the ring to the PON was full during the upload.
- Not tested: the way in from the PON to 198.51.100.1 and 192.168.1.1, and a session with 1500 bytes.

## Session rules

`pppd` has no function for these. The program `pppoe-ctl` sends the two frames, the scripts decide.

| Rule | How |
|---|---|
| Old session at the server | `ip-up` keeps session number and server on the flash, `/etc/config/nijika/pppoe_session`, one write for each session. Before each login a PADT for it goes out from the same MAC address. `PPPOE_PADT=off` turns it off |
| 1500 bytes | after the login an LCP echo of 1500 bytes. When it does not come back three times, the session starts again with 1492, until the next start of the service. A server that answers no echo of 1492 bytes either (Unifi, `isp/unifi.md`) says nothing about the way: then 1500 stays, with a log line. No check with `PPPOE_IGNORE_MAX_PAYLOAD=on` |
| Refused login | 5, 10, 20, 40, 60 s |
| LCP under a full upload | LCP, login and discovery have an upstream flow and a queue of their own, on the GEM port and T-CONT of the data. The queue is the last strict one, so it goes first |
| Full send ring | the last 4 of 32 places are for discovery, LCP and OMCI. Data waits or is dropped before |

Checked on the M110, 2026-12-27, kernel and programs in the RAM, logs `log/hb2-20261227.*` and
`log/hb3-20261227.*`. The server is a MikroTik, the MTU of its VLAN interface is 1508.

| Case | Result |
|---|---|
| Session at 1500 bytes | negotiated, and the LCP echo of 1500 bytes came back |
| `pppd` killed without a PADT, 3 times | the same address each time, one session at the server |
| The echo does not come back (a stand-in that always fails) | after 6 s a session with 1492, MSS and DHCP follow |
| Hard restart with no logout (`reboot -f`) | the server still had the session. After the start the saved number was on the flash, login with the same address |

- The start of a kernel from the RAM takes over a minute, and this server ends a dead session after 20 s.
  So in the last case the old session was gone before the PADT.
- **Power cut**, 2026-12-27, image `8051ed3` in slot 0 of the M110, settings on the config partition, no
  command after the start. The power of the media converter was off for some seconds while the session was
  up. The next session came 10 s after the start of the kernel, about 24 s after the last answer of the
  unit, with the same address, at the first try. Logs: `log/powercut-20261227.txt`,
  `log/powercut-times-20261227.txt`. The log of the server says that it ended the old session itself, 3 s
  before the new login ("peer is not responding", keepalive 20 s). So this case does not show that the PADT
  was needed: the three tests with `pppd` killed do.
- The same image starts from the flash without a command: session after 12 s, DHCP server for the router
  after 14 s (`log/flash1-first-20261227.txt`).

**Full upload for 60 s**, a PC as the router, session at 1500 bytes, logs `log/router-test.txt` and
`log/hb-load-20261227.txt`:

| Item | Result |
|---|---|
| Rate | 100 Mbit/s up, then 91 down |
| CPU | 0 percent idle, 82 to 94 percent in the packet work of the kernel. **So the CPU is the limit** |
| Session | the same number before and after, `not_sent` 0 |
| 1500 bytes to the Internet | no answer. The uplink of the lab has 1492: a PC without the unit gets the same |
| SSH at 198.51.100.1 | failed, the server was started before the setting was there. Later from `tools/router-lab.sh`: works |

## Offload

The service `offload` writes the session to `/proc/nijika_l34_route`: session number and server from
`/proc/net/pppoe`, the address and MTU from pppoe-half-bridge, the router from the neighbour table or from
its DHCP lease. The kernel adds VLAN, flow and its own addresses, writes the entries of `hw/l34.md`,
reads each one back and starts the engine. After any error the engine is off and the CPU routes.

The engine goes off at once when `pppd` ends a session (`ip-down`) and when the VLAN or its flow change,
and after 2 s at most when `pppd` was killed or the router changed.

M110, 2026-12-27, kernel and programs in the RAM, logs `log/off1-20261227.*` and `log/off2-20261227.*`:

| Case | Result |
|---|---|
| Rate, TCP with 4 streams | 938 Mbit/s up, 886 down, 82 percent of the CPU idle. The lab has 1 Gbit/s |
| Logout, `pppd` killed | engine off, then on with the new session number |
| Service stopped, started | engine off, on |
| LCP echo of 1500 bytes, 15 s of full load through the session | 870 up and 925 down, none lost, 30 ms at most |
| LCP echo while bridge traffic fills the PON (1.19 Gbit/s, 16 and 32 streams) | **without the queue for LCP 5 of 887 lost, with it none of 3152**, 30 ms at most |
| The server pings 198.51.100.1 and 192.168.1.1 through the session | no answer, engine on and off |
| The server pings a PC with a management address | engine on: no answer. **CPU: it had an answer.** A rule closes this now, tested again |

- A run of `tools/router-test.sh` got its address from the DHCP server of the lab network, over the
  untagged bridge beside the role, so it says nothing about the Half-Bridge
  (`log/router-test-wrong-dhcp-20261227.txt`). Since then the kernel keeps untagged frames of the PON away
  from the host port while the role is on. Checked: 192.168.1.1 answers, a PC behind the PON does not. The
  script stops now when the address is not from the unit.
- The rule for untagged frames did not hold for broadcasts while the engine was on, and the engine took any
  source address. The driver closes both with the access list of the switch, `hw/l34.md`, "Two leaks".
- `nbdhcpd` has one address. Another router gets it when the lease of the first one ends, after 300 s at most.
- **The whole of `tools/router-test.sh` passes**, driver and services on, 1500 bytes, another MAC address
  than the router before it (`log/router-test-offload-20261227.txt`, `log/off4-20261227.*`): DHCP from the
  unit, 1500 bytes without fragments, SSH at 198.51.100.1, 192.168.1.1 closed for the router, a wrong source
  address does not get out, 939 Mbit/s up and 895 down, HTTPS from the Internet at 456 Mbit/s, the same
  address after a restart of the router. The engine followed the new router after about 1 s.

**With 1492 bytes** the switch routes too. The engine does not change the MSS, so the first packets of each
TCP connection (SYN) go over the CPU, both ways, and all others stay in the switch (`hw/l34.md`). M110,
2026-12-27, kernel in the RAM, logs `log/mss3-20261227.*`, `log/router-test-1492-offload-20261227.txt`:

| Case | Result |
|---|---|
| TCP with 4 streams | 940 Mbit/s up, 910 down. Over the CPU it was about 90 |
| MSS rule of the CPU | 32 SYN up and 32 down. A host with 1500 bytes behind the router and the server both got an MSS that fits |
| Other frames of the session at the CPU | 60 in the whole test |
| A packet of 1500 bytes with DF | goes to the CPU, which answers with ICMP "too big". **It came from 192.168.1.1**, so the check of the script failed. The route to the router names 198.51.100.1 now, and the kernel takes that address. Tested below |
| The same without DF | split by the CPU, arrives |

- **From the flash**, image `03ffc76` in slot 0, nothing started by hand, 1492 bytes: all of
  `tools/router-test.sh` passes, 938 Mbit/s up and 819 down. The answer "too big" comes from 198.51.100.1 with
  MTU 1492. The engine took the session by itself. Logs: `log/flash2-20261227.txt`,
  `log/router-test-flash-1492-20261227.txt`.
- The rate down was between 819 and 910 Mbit/s in the router tests with the engine, 785 in one short lab run.
  The reason is not known.
- Stop of the service `halfbridge` (SIGTERM): it hung in its cleanup, because `read` in a trap does not
  end in busybox 1.38.0. With the patch the DHCP server ends, and init starts the service again within 14 s.
- The unit can answer for what goes up. A packet from the Internet that is too large for the session ends at
  the PPPoE server, and only that one can answer.
- In a first try the SYN packets were lost: the access list has to give them to the CPU with another
  decision, `hw/l34.md`.

## Size

Measured with `tools/kernel-size.sh` on the kernel of commit `8d20397`, uImage in bytes, 1,359,872
can be used:

| Kernel | uImage | More | Free |
|---|---|---|---|
| now | 1,049,795 | - | 310,077 |
| PPP, PPPoE, policy routing, packet socket | 1,064,078 | 14,283 | 295,794 |
| the same and iptables with the MSS rule | 1,075,139 | 25,344 | 284,733 |
| the same and nftables instead (without its MSS rule) | 1,123,744 | 73,949 | 236,128 |

In the rootfs `pppd` and `iptables` take 221,184 bytes together. `nbdhcpd`, the scripts and `ip rule`
take 28,672 more, 1,871,872 are free.

## Steps

| Step | Result | Pass, on the lab PPPoE server |
|---|---|---|
| 1 | `pon0` and the opening for the CPU, in the model and on the unit | PADI goes out, PADO comes in, and no other frame of the PON reaches the CPU |
| 2 | `pppd` | session at 1492, then at 1500 |
| 3 | address to the router by DHCP | a PC behind the ONU has the PPPoE address and a ping to the server |
| 4 | MSS, firewall | a large TCP transfer both ways, management closed from the PON |
| 5 | session rules | router unplugged, session stays. Power cut, new login. Full upload, session stays |
| 6 | role off | the same bridge as before |

Only accounts of the lab server are used. No account goes to a tracked file or a log.
