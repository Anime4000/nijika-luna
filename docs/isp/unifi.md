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
