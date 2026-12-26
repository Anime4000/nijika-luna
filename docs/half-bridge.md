# PPPoE Half-Bridge: plan of stage 6

The ONU holds the PPPoE session, the router behind it gets the PPPoE address by DHCP. Rules and
reasons: `CLAUDE.md`, section 5. This page has the design for this firmware. **Nothing of it is built
yet.** Stage 6 is the way over the CPU: correct, not fast. Stage 7 gives the work to the L34 engine.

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
| Bridge | `omcid` leaves out the rules of the PPPoE VLAN while the role is on. The flow and the queue of that VLAN come from the same MIB |
| PPPoE and PPP | the kernel has the data path (`PPP`, `PPPOE`). `pppd` with its PPPoE plug-in does discovery, LCP, login and IPCP |
| Router | `nbdhcpd` of pppoe-half-bridge, not changed, with an adapter `nijika-luna` there |
| Address | the PPPoE address leaves `ppp0`, 198.51.100.1 takes its place on `ppp0` and on the host port, and a table of its own routes the address |
| Firewall, MSS | iptables (legacy), as the Realtek adapter of pppoe-half-bridge |
| MTU | 1500 with the PPP-Max-Payload tag first, 1492 when the server does not answer it. `pon0` 1508 |

## Not decided by pppd

`pppd` has no function for these rules of section 5, so a small own program or script does them:

- PADT for the session before a power cut, from the same MAC address, before the first PADI.
- A longer wait after a refused login, up to 60 s.
- The check of the path with a full-size LCP echo after 1500 was agreed.

## Size

Measured with `tools/kernel-size.sh` on the kernel of commit `9860e8d`, uImage in bytes, 1,359,872
can be used:

| Kernel | uImage | More | Free |
|---|---|---|---|
| now | 1,049,795 | - | 310,077 |
| PPP, PPPoE, policy routing, packet socket | 1,064,078 | 14,283 | 295,794 |
| the same and iptables with the MSS rule | 1,075,139 | 25,344 | 284,733 |
| the same and nftables instead (without its MSS rule) | 1,123,744 | 73,949 | 236,128 |

The rootfs has 2,121,728 bytes free. `pppd`, `iptables` and `nbdhcpd` are not measured.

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
