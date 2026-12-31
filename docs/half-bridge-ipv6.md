# PPPoE Half-Bridge: plan for IPv6

The ISP gives a prefix to the PPPoE session. This unit gives the whole prefix to the router, as
`half-bridge.md` describes it for the IPv4 address. **All six steps are done: the router gets the
whole prefix.** After them the routing engine got IPv6 too, see the end: 920 Mbit/s up and 863 down.

Started on 2026-12-27.

## Way

```
OLT -> PPPoE -> pppd: IPv4, and IPV6CP for the link-local addresses of ppp0
                 | DHCPv6 on ppp0: asks for a prefix (IA_PD), for example a /56
                 v
        /var/run/nijika/prefix -> adapter nijika-luna -> run-c -> nbdhcp6d on eth0
                                                          | router advertisement from fe80::1
router <- DHCPv6: the whole prefix, name servers, MTU <---+ route of the prefix to the router
```

| Part | Design | State |
|---|---|---|
| Kernel | `IPV6`, `IPV6_MULTIPLE_TABLES`, ip6tables with filter, mangle and the MSS target | built |
| `pppd` | built with IPV6CP. IPv4 goes on when the ISP has no IPv6 | built |
| Prefix from the ISP | own small client, `src/dhcp6c`. The one of busybox does not build with this libc: `ifaddrs.h` is missing | built |
| Prefix to the router | `nbdhcp6d` of pppoe-half-bridge, not changed | built |
| Adapter | `pf_delegated` reads the file of the client. `PF_IP6T` is ip6tables | built |
| Routes, firewall, MSS | the functions of `lib.sh`, table 270 | there |
| Setting | `HALF_BRIDGE_IPV6=off` turns it off, else on | built |

## The DHCPv6 client

RFC 8415, on `ppp0`: a prefix (IA_PD), and an address (IA_NA) for the router. A UDP socket on port 546; the kernel has
the link-local address from IPV6CP. A second socket reads router advertisements, see "The address of the router".

- Solicit, Request, Renew, Rebind and Release, with the waiting times of the RFC. A hint of /56.
- The DUID is made from the MAC address (DUID-LL), so it is the same after a restart, and the ISP can give the
  same prefix again.
- It writes prefix, both lifetimes and name servers to `/var/run/nijika/prefix`, with a new file and a rename.
- A new prefix, a lifetime that ends, or the end of the session change or remove the file.
- All of a message is untrusted: lengths are checked, and the tests run with the sanitizers.

## The address of the router

A router asks for an address (IA_NA) beside the prefix. The first of these that the ISP gives:

| ISP gives | Address of the router | Prefix of the router |
|---|---|---|
| IA_NA and IA_PD | the address of the ISP, as it is | the one of the ISP |
| IA_PD, and a /64 in its router advertisement (RA) | `::ffff:ffff:ffff:fffe` of that /64 | the one of the ISP |
| only a /64 by RA | `::ffff:ffff:ffff:fffe` of it | that /64 |
| only IA_PD | the last but one address of the prefix | the one of the ISP |

- The client sends 3 router solicitations at the start, and again when half of the lifetime is over. It takes an
  advertisement only with hop limit 255 from a link-local address, with a /64 that is for addresses. The kernel ignores
  it, because this unit forwards. The firewall lets it in on `ppp0`.
- A server that answers no Solicit with IA_NA gets the fourth one without it.
- Without DHCPv6 the /64 counts after 15 s, so a slow prefix does not come second.
- The /64 is routed to the host port, where the kernel finds the router by NDP. A /64 that comes alone is routed to the
  router as a prefix is, so the router needs no NDP proxy for its LAN. This expects that the ISP routes the
  whole /64 to the session.
- This unit has `::ffff:ffff:ffff:ff00` of the /64, for ICMPv6 errors that a router passes on.
- The engine forwards the address of the router both ways, as the prefix. All others of the /64 go down over the CPU: the router would send a
  packet for nobody back, and the engine again to the router.
- **r139 to r141: the address did not work.** The access list let only the prefix go on to the engine, and the CPU got the other packets with the PPPoE
  header on, see `hw/l34.md`. Fixed in r142. M110 from slot 0 on the line of Unifi, 2026-12-30: RouterOS pings two targets from
  this address, 5 of 5 each, and 5 of 5 with 1492 bytes.
- **State:** M110 on the line of Unifi, r138 from the RAM with a corrected `run-c`, 2026-12-30: RouterOS has the address of the RA /64, and this unit
  answers a PC behind the router at its own address in it, so the engine gives that /64 to the CPU. An ISP with IA_NA, and one
  with RA only: tests on the PC.

## Rules

- The prefix belongs to the router. This unit has no address of it.
- ICMPv6 "Packet Too Big" comes from `fe80::1` with the C programs, and a router does not pass on such a
  source (FINDINGS of pppoe-half-bridge, section 5). The MSS rule covers TCP: 1440 with 1500 bytes, 1432 with
  1492. For the rest, test first if one address at the end of the prefix is a clean way.
- Closed at the start: IPv6 is off on all devices but `ppp0` and `eth0`, forwarding has the policy DROP, and
  from `ppp0` this unit takes only the answers of DHCPv6 and the ICMPv6 that a link needs.
- SSH stays on IPv4 addresses only. The web server has the link-local address of `eth0` too, from `fe80::/10` on `eth0` only. The chain of
  pppoe-half-bridge drops all TCP of the port, so `/usr/libexec/halfbridge/ip6tables` keeps the rule of the web server before it.
- **The router gets all of the prefix without a filter of this unit**, as with the IPv4 address. Its own
  firewall must be on. The page of the web UI says so.
- IPv6 never ends the IPv4 session: when IPV6CP or DHCPv6 fail, IPv4 stays as it is.
- With the routing engine on, its access list lets only the prefix of the router pass. All other IPv6 of the host port
  goes to the CPU.

## Size

Kernel of commit `efe8c41`, `tools/kernel-size.sh`, uImage in bytes, 1,359,872 can be used:

| Kernel | uImage | More | Free |
|---|---|---|---|
| now | 1,078,569 | - | 281,303 |
| `IPV6`, `IPV6_MULTIPLE_TABLES` | 1,177,781 | 99,212 | 182,091 |
| the same and ip6tables with filter and mangle | 1,179,294 | 100,725 | 180,578 |

| Program | Now | With IPv6 | More, compressed with xz |
|---|---|---|---|
| pppd | 428,692 | 444,640 | 4,636 |
| iptables | 216,036 | 247,600 | 4,656 |
| busybox (`ip -6`) | 682,240 | 683,216 | not measured |
| nbdhcp6d | - | 92,992 | 40,280 |
| own DHCPv6 client, `src/dhcp6c` | - | 75,764 | not measured |

The rootfs has 1,867,776 bytes free, so the kernel is the tight part. RAM, on the unit: 340 KB less in total with
this kernel.

## Lab

The server is the MikroTik of `half-bridge.md`. Its PPPoE profile names two IPv6 pools, which did not exist
until 2026-12-27. They have private addresses (RFC 4193), enough for the steps 1 to 5:

```
/ipv6 pool add name=pool1 prefix=fd4e:1a5c:500:100::/56 prefix-length=64
/ipv6 pool add name=pool2 prefix=fd4e:1a5c:500:8000::/49 prefix-length=56
```

| From the ISP side | In the lab |
|---|---|
| RA | `remote-ipv6-prefix-pool=pool1`: a /64 for the PPPoE link |
| IA_PD | `dhcpv6-pd-pool=pool2`: a /56 for the session |
| IA_NA | the profile has no setting for it, so it is not tested here |

The firewall of the server let DHCPv6 in already, its rules were not changed. The Internet over IPv6 needs a part of a real prefix, later.

## Steps

| Step | Result | Pass |
|---|---|---|
| 1 | kernel, `pppd` and `ip` with IPv6, closed by the firewall | all tests of IPv4 as before, RAM measured, link-local addresses on `ppp0` |
| 2 | DHCPv6 client | tests on the PC with recorded and broken messages. On the unit: a prefix from the lab server, renewed, and released at a logout |
| 3 | prefix to the router | a PC as the router gets the whole prefix, and a ping to the server |
| 4 | firewall and MSS | the unit is closed from the PON over IPv6, a wrong source address does not get out, TCP both ways |
| 5 | changes | new session with another prefix, server without IPv6, power cut |
| 6 | routing engine | IPv4 in the hardware as fast as before while IPv6 runs over the CPU, rate of IPv6 measured |

## Results of the steps 1 and 2

M110, 2026-12-27, kernel and programs in the RAM, log `log/v6a-20261227.txt`.

| Case | Result |
|---|---|
| Devices | only `ppp0` has IPv6, with the link-local address of IPV6CP. `eth0`, `pon0`, its VLAN and `lo` have it off |
| Firewall | input and forwarding have the policy DROP. The server pings the unit over IPv6: no answer |
| IPv4 beside it | session, DHCP for the router and routes as before. 1000 of 1000 packets up through the engine. `tools/router-test.sh` was not run with this version |
| Prefix | a /56 from the lab server 1 s after the link-local address, valid for one day |
| Logout | Release, the server has no binding after it |
| New session, `pppd` killed | the same prefix again, about 1 s after the session |
| Renewal | with a test build whose second lasts 1 ms: one Renew after 43 s, answered, the lifetime moved |
| Name servers | this server gives none in DHCPv6 |

The client has 41 checks on the PC with a server made for it (`test/dhcp6c.py`): loss, Rebind, end of the
lifetime, choice of a server, wrong answers and 3000 broken messages, with the sanitizers.

## Results of the steps 3 and 4

The same unit and day, a PC as the router (`tools/router-lab.sh`), all programs in the RAM. The server has
fd4e:1a5c:500::1 as an address to ping.

| Case | Result |
|---|---|
| Router | default route to `fe80::1` by the advertisement, the whole /56 by DHCPv6 |
| Ping from an address of the prefix to the server | 10 of 10, 0.8 ms |
| 500 packets of the router with an address of the prefix | 500 in the session |
| 500 packets with another source address | none in the session, all dropped by this unit |
| The server pings this unit, `ppp0` and `fe80::1` | no answer |
| Open IPv6 ports of this unit | 546 and 547 of UDP, for DHCPv6 only |
| TCP with 4 streams, session with 1500 bytes | 87 Mbit/s up and 87 down, started by the router. 87 up and 90 down, started from the other side |
| The same with 1492 bytes | 81 up, 82 down |
| MSS with 1492 bytes | 1432 both ways, the rule counted 11 SYN each way. A test rule with 1300 showed that it changes the packets both ways |
| 1492 bytes without fragments | 4 of 4. The router has the MTU from the advertisement |
| IPv4 beside it | 939 Mbit/s up and 884 down in the hardware |
| New session, the same prefix | IPv6 is back after 18 s, IPv4 after 6 s |

- **The last row needed work.** The backend drops the DHCPv6 leases with the session, and the router was
  without its route until it renewed, up to 150 s. The adapter keeps the leases now when the prefix is the
  same. In the measurement the lease was written by hand: the client of the test router had ended at a
  renewal, as busybox 1.36 does on that PC. With another prefix the router still waits for its renewal.
- A device behind the router gets "Packet Too Big" from the router, which knows the MTU. So this unit needs no
  address of the prefix for that.
- Two services that set firewall rules at once did not wait for each other, `ip6tables` just failed. All
  calls wait now, for IPv4 too.
- `ip` of busybox does not know `nodad`, so `fe80::1` was missing at first. The adapter sets it another way.
- Name servers: this server gives none by DHCPv6. See "Name servers and the Internet".

## Results of step 5

The same unit, 2026-12-27. The server got a profile of its own for the lab account, removed after the test.

| Case | Result |
|---|---|
| New session with another prefix | the unit has it 1 s after the session. Routes, rules and firewall are those of the new one, and nothing of the old one stays |
| The router then | takes the new prefix at its renewal, about 130 s after the new session. Until then it has no IPv6 |
| Server without IPv6 | session and IPv4 as before, 5 of 5 pings of the router. No prefix, no DHCPv6 server and no default route for the router |
| Start from the flash | session and prefix 10 s after the start of the kernel |
| Power cut from the flash, image `74af011` in slot 0, router and offload on | session, address and prefix as before, 10 s after the start of the kernel, no command. A ping to the router from behind the server: IPv4 back after 36 s, IPv6 after 123 s, both from the last answer before the cut, about 3 s without power included |

- The DHCPv6 lease of the router is in the RAM, so it is gone after a power cut, and the router is without IPv6
  until it renews. The lab router renews only by its clock, and its client crashes at that and starts again. A
  router that asks when its link comes back should be faster, not tested.
- Logs: `log/flash3-20261227.txt`, `log/flash4-20261227.txt`, `log/powercut7-20261227.txt` and
  `log/powercut6-ping4.txt`, `log/powercut6-ping6.txt`.
- **Found with the start from the flash:** the router asked and the unit heard nothing. The switch keeps unknown
  multicast from the CPU, and only the rules of the routing engine let it through, which wait for an IPv4
  lease. The rule belongs to the PPPoE role now. Checked with the engine off: the router had its prefix 29 s
  after the start.

## Results of step 6

All of `tools/router-test.sh` passes on the M110, 2026-12-27, image `74af011` from slot 0, 1500 bytes, with its
new part for IPv6. Log: `log/router-test-ipv6-flash-20261227.txt`.

| | Up | Down |
|---|---|---|
| IPv4, in the hardware | 937 Mbit/s | 798 Mbit/s |
| IPv6, over the CPU | 83 | 85 |
| Both at the same time | IPv4 843, IPv6 88 | not measured |

- Both together are 931 Mbit/s, and the lab has 1 Gbit/s before the server. So IPv6 under full load does not
  slow the hardware here.
- Also passed over IPv6: 1500 bytes without fragments, a wrong source address does not get out, SSH of the unit
  is closed, the MSS, and the same prefix after a restart of the router.
- IPv4 down was 798, the lowest of the full router tests (819 to 910 before). The reason is not known.

## IPv6 in the hardware

The IPv6 route table of the engine was found by tests, `hw/l34.md`. The engine takes the prefix together with the
IPv4 address. Rules:

- The service `offload` adds the prefix to its line when the whole prefix is routed to the device that has the IPv4
  address. Another device, a part of the prefix, or a prefix shorter than 16 or longer than 64 bits: IPv6 goes over the
  CPU, IPv4 stays in the hardware. The same when the switch refuses the IPv6 part.
- Entries: `::/0` to the server with the PPPoE header, the prefix to the router, `fe80::/10` and `ff00::/8` to the CPU.
- Only packets from the prefix to the MAC address of this unit pass the access list. All others go to the CPU, whose
  firewall drops a wrong source.
- With less than 1500 bytes the TCP SYN of IPv6 go over the CPU, as those of IPv4.

**All of `tools/router-test.sh` passes** on the M110, 2026-12-27, image `00785db` from slot 0, 1500 bytes. The
service took the router and its prefix into the engine by itself. Log: `log/router-test-ipv6hw-flash-20261227.txt`.

| Case | IPv6 | IPv4 |
|---|---|---|
| TCP up | 898 Mbit/s | 939 |
| TCP down | 813 Mbit/s | 871 |
| Both up at the same time | 702 Mbit/s over 8 s | 359 over 5 s of it |
| Largest MSS allowed, both ways | 1440 | 1460 |
| Packet with another source address | does not arrive | does not arrive |
| Router starts again | same prefix | same address |

About 11 minutes after the start, with the test in it, `ppp0` had counted 19 packets sent and 32 received: the
load did not go over the CPU.

More cases, same unit and day, kernel from the RAM and the service started by hand, a PC as the router
(`tools/router-lab.sh`). Not repeated from the flash:

| Case | Result |
|---|---|
| TCP with 4 streams, 1500 bytes | 920 Mbit/s up, 863 down, no packet over the CPU. IPv4: 939 and 862 |
| The same with 1492 bytes | 916 up, 768 down. IPv4: 937 and 797 |
| 50 TCP connections with 1492 bytes | 50 packets over the CPU each way. MSS 1420 at both ends, that is 1432 without the time stamps |
| 1500 bytes without fragments | 3 of 3. With 1492 bytes: 1492 pass |
| Hop limit 1 | `fe80::1` answers "Time exceeded" |
| 100 packets with another source address | none arrived |
| IPv4 broadcast and IPv6 multicast from the PON side | none at the router. Before, the engine let IPv4 broadcasts pass, see `hw/l34.md` |
| Router without a DHCPv6 lease yet | IPv4 in the hardware, and IPv6 follows after the lease |

- In some short tests the router sent its packets to a wrong gateway, left from an advertisement that came through
  before the fix. Its own counter shows that they never went to this unit.

## Name servers and the Internet

The name servers of the DHCPv6 answer go to the router, in DHCPv6 and in the router advertisement. The client
leaves out what a router cannot reach (link-local, multicast, `::`, `::1`) and what is there twice, and takes 4 at
most. A renewal without name servers keeps the ones before. IPv6 addresses in `HALF_BRIDGE_DNS` replace those of the
ISP; with IPv4 addresses only, the IPv6 ones of the ISP stay. Without any, the router uses those of IPv4.

M110, 2026-12-27, image `00785db` from slot 0, the new client from the RAM, 1500 bytes, engine on. The lab server
gives no IPv6 name servers, so two public ones were in `HALF_BRIDGE_DNS`. The server translates the lab prefix to its
own public address. Log: `log/router-test-ipv6dns-20261227.txt`.

| Case | Result |
|---|---|
| Name servers | both in DHCPv6 and in the router advertisement, the same |
| AAAA question to each, over IPv6 | both answer |
| Ping of 2606:4700:4700::1111 | answered |
| 20 MB by HTTPS over IPv6 | 648 Mbit/s |

One check of that run failed, for IPv4: 5 pings in the first second of the router had no answer. The engine still had
the MAC address of the router before it. The service looks every 2 s and changed it 1 s after the DHCP lease. So
another router has no answers for 2 s at most. `tools/router-test.sh` measures that time now, and more than 3 s fail.

**Name servers from the server of the session**, the same unit and day: `HALF_BRIDGE_DNS` empty, and the MikroTik had
a DHCPv6 option 23 with two addresses in a binding for this unit, removed after the tests. All of
`tools/router-test.sh` passes: both name servers arrive in DHCPv6 and in the router advertisement and answer, and
another router had its first answer from the Internet after 0.4 s. Log: `log/router-test-ipv6dns-isp-20261227.txt`.

A RouterOS server takes no such option for the DHCPv6 server that it makes for a PPPoE session, and refuses a second
one on that interface. A binding with `server=all` works.

From the flash: image `cfe7454` in slot 0 of the same unit has the new client. Session with 1500 bytes and prefix 10 s
after the start, no fault. The router tests were not repeated with it. Log: `log/flashrun-ipv6dns-20261227.txt`.

## Speed above 1 Gbit/s

`tools/router-test2.sh`, M110, 2026-12-27, image `00785db` from slot 0, 1500 bytes, engine on. A Windows PC with
10 Gbit/s behind the server, the port of the server at 2.5 Gbit/s, this PC as the router with 2.5 Gbit/s. TCP with 4
streams, 10 s. Log: `log/router-test2-20261227.txt`.

| Run | Rate | Cores of the server, mean of each |
|---|---|---|
| IPv4 up | **1177 Mbit/s** | 4 to 44 percent |
| IPv4 down | **1552 Mbit/s** | 9 to 41 |
| IPv4 both ways | 1168 up and 391 down | 20 to 44 |
| IPv6 up | **1161 Mbit/s** | 49 to 59 |
| IPv6 down | **1558 Mbit/s** | 49 to 62 |

- The CPU of the server was not the limit: no sample of a core above 69 percent.
- Up is near what GPON has for one ONU, 1244 Mbit/s with its overhead.
- Down has a limit in the lab, before the unit. See below.
- The earlier numbers for down, 777 to 910 Mbit/s, are at least in part those of the PC behind the server: it has
  1 Gbit/s and sent about 200 Mbit/s of other traffic when it was looked at.

**The same from the flash**, image `cfe7454` in slot 0, `log/router-test2-flash-20261227.txt`: IPv4 1180 up and 1537
down, both ways 1162 and 412, IPv6 1146 and 1450.

**Where the packets of the download get lost.** The load comes to the switch, a CRS305, with 10 Gbit/s and goes on to
the server over an RJ45 module that has 10 Gbit/s on the side of the switch and 2.5 on the cable. Counters of both
ends during that run, `log/crs305-20261227.txt`:

| | Up only | With a download |
|---|---|---|
| Pause frames from the module to the switch, each second | 0 | 600 to 7200 |
| Packets that the switch sent and the server did not get | - | 24,189 of 7.4 million in the whole run |
| Packets that the server lost at its port, receive buffer full | 0 | 0 |
| CPU of the switch | 0 to 4 percent | the same |

The switch has flow control off and does not obey the pause frames, so the module drops what it cannot hold, about 0.9
percent during a download. TCP goes slower with each loss.

**With receive flow control on for that one port of the switch**, `log/router-test2-fc-20261227.txt`: IPv4 down
**2060 Mbit/s**, before 1537. The server got all but one of 5.0 million packets, and the switch lost none itself. So
the limit was the module. No core of the server was above 60 percent.

A second run with it, `log/router-test2-fc2-20261227.txt`, with IPv6:

| Run | IPv4 | IPv6 |
|---|---|---|
| Up | 1175 Mbit/s | 1142 |
| Down | **2055** | **1930** |
| Both ways | 1166 up, 399 down | not run |
| Both ways, upload held at 800 | 710 up, 344 down | not run |

The highest core of the server was at 81 percent, with IPv6 down. The switch lost 57 packets in the whole run.

**Both ways at once.** Beside an upload of only 100 Mbit/s the download of the Windows PC fell to 1062, beside 400 to
416. That is mostly its TCP. With a Linux PC as the far end, which has 1 Gbit/s and other traffic:

| Upload wanted | Up | Down |
|---|---|---|
| none | - | 785 Mbit/s |
| 100 | 100 | 757 |
| 400 | 396 | 740 |
| 700 | 623 | 713 |

So the unit carries both ways at once. What the uploads have is loss, with 4 connections about 1 percent also at 100
Mbit/s, with one connection none. Numbered packets in bursts at 2.5 Gbit/s show it: 88 packets of 1500 bytes pass,
of 132 there are 18 lost, of 352 there are 121. That is a buffer of about 44 packets, 66 kB, in front of something
that takes 0.53 of the rate. Nothing comes late or out of order.

| Point, one burst of 352 | Frames, with some others |
|---|---|
| Sent by the router | 371 |
| Received by the host port of the unit | 371 |
| Behind the OLT, at the switch | 231 |

Nothing gets lost after that switch port. The loss is in the switch of the unit, whose queue to the PON is full. A
higher limit takes a third of the loss away, `hw/bridge.md`, "Bursts up". The driver sets it.

Both router tests give the prefix back at the end, with `tools/release6.py`. One run had no IPv6 because the test
before it still had the prefix.

After that: the Unifi line.
