# PPPoE Half-Bridge: plan for IPv6

The ISP gives a prefix to the PPPoE session. This unit gives the whole prefix to the router, as
`half-bridge.md` describes it for the IPv4 address. **The steps 1 and 2 are built: this unit gets a prefix. The
router gets nothing yet.** All of it goes over the CPU: no IPv6 table of the routing engine is known (`hw/l34.md`).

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
| Prefix to the router | `nbdhcp6d` of pppoe-half-bridge, not changed | builds |
| Adapter | `pf_delegated` reads the file of the client. `PF_IP6T` becomes ip6tables | to write |
| Routes, firewall, MSS | the functions of `lib.sh`, table 270 | there |
| Setting | `HALF_BRIDGE_IPV6=off` turns it off, else on | built |

## The DHCPv6 client

RFC 8415, on `ppp0`, IA_PD only. An address (IA_NA) is not built: this unit needs none, and the lab server
gives none. A UDP socket on port
546, no raw socket: the kernel has the link-local address from IPV6CP.

- Solicit, Request, Renew, Rebind and Release, with the waiting times of the RFC. A hint of /56.
- The DUID is made from the MAC address (DUID-LL), so it is the same after a restart, and the ISP can give the
  same prefix again.
- It writes prefix, both lifetimes and name servers to `/var/run/nijika/prefix`, with a new file and a rename.
- A new prefix, a lifetime that ends, or the end of the session change or remove the file.
- All of a message is untrusted: lengths are checked, and the tests run with the sanitizers.

## Rules

- The prefix belongs to the router. This unit has no address of it, except for one if the next point needs it.
- ICMPv6 "Packet Too Big" comes from `fe80::1` with the C programs, and a router does not pass on such a
  source (FINDINGS of pppoe-half-bridge, section 5). The MSS rule covers TCP: 1440 with 1500 bytes, 1432 with
  1492. For the rest, test first if one address at the end of the prefix is a clean way.
- Closed at the start: IPv6 is off on all devices but `ppp0` and `eth0`, forwarding has the policy DROP, and
  from `ppp0` this unit takes only the answers of DHCPv6 and the ICMPv6 that a link needs.
- SSH and later the web UI stay on IPv4 addresses only.
- **The router gets all of the prefix without a filter of this unit**, as with the IPv4 address. Its own
  firewall must be on. The page of the web UI says so.
- IPv6 never ends the IPv4 session: when IPV6CP or DHCPv6 fail, IPv4 stays as it is.
- The access list of the routing engine sends untagged IPv6 of the host port to the CPU already. For frames
  down it is to check that the engine leaves IPv6 in PPPoE alone.

## Size

Kernel of commit `4659a77`, `tools/kernel-size.sh`, uImage in bytes, 1,359,872 can be used:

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

The client has 34 checks on the PC with a server made for it (`test/dhcp6c.py`): loss, Rebind, end of the
lifetime, choice of a server, wrong answers and 3000 broken messages, with the sanitizers.

For step 3: without name servers from the ISP the router needs another source for them.

After that: Internet over IPv6 in the lab, then the Unifi line. IPv6 in the hardware is a question for a
research session.
