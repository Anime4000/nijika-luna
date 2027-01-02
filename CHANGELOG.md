# Changelog

## Unreleased

- PPPoE Half-Bridge: **the default MTU is 1492**, no longer 1500 with a fallback. 1500 (RFC 4638) is a setting, `PPPOE_MTU=1500`. A unit without this
  setting changes to 1492 with the update. "Ignore PPP-Max-Payload" has an effect only with MTU 1500, so set 1500 again where it is used. On the page it is
  not available with 1492, and the selection of 1492 sets it back to Disable.
- PPPoE Half-Bridge: proxy ARP answers the router at once. Before, a router that asks by ARP for each address of the Internet waited up to 0.8 s for
  the first packet to a new one, and longer with many at once. A router that uses the gateway 198.51.100.1 sees no change. `docs/half-bridge.md`,
  "Services". Tested on the PC only.
- `oem`: **System > Developer Options** enables the pages ONT Identity and Flash Layout and the OMCI, GPON, P-bit and Telnet settings, as in `dev`. The user has to
  take the full responsibility first. The agreement is recorded with date and version in the U-Boot environment (`nijika_devopt`), so a factory reset or an
  update never clears it. Telnet runs while they are enabled only. The laser setting and SSH with the key only are not affected. `docs/build.md`, "Variants". Tested on the PC only.
- Device Status, card ONT: the row Private ME, with the vendor of the ONT and the private classes that it reports to this OLT. The `oem` image has no
  page for it. An OLT of another vendor gets class 350 only from a Huawei ONT.
- Fixed: the badge of a VLAN on Device Status, and `nijika vlan`, had PPTP or VEIP also when that UNI has the VLAN from the multicast GEM port only, as
  VLAN 209 on a Maxis line. The badge follows the type of the bridge port, so it is right without class 171 too.
- Fixed: the web UI through an SSH tunnel (`ssh -L 8000:192.168.1.1:80`) answered "invalid host". `127.0.0.1` and `localhost` are accepted now, with any
  port. The session and the origin check are as before.
- PPPoE Half-Bridge: new setting DHCP Option 26 (MTU), `HALF_BRIDGE_DHCP_MTU`, on by default as before. Disabled, the router does not get the MTU of a
  session below 1500 and keeps its own.
- PPPoE Half-Bridge: the values of "Enable" are Yes and No.
- **Maxis: Internet works in bridge mode**, on the line of a beta tester with an M110 and `7fcf60a` (`dev`). The OLT gives VLAN 621, 821, 822 and 823 on
  LAN1 and LAN2 and 209 on the VEIP, and the default settings are enough. UNI Precedence works, as the tester reports. Not checked: VoIP, IPTV and
  the Half-Bridge. `docs/hw/omci.md`, "Session on a Maxis line".
- **Two variants of the image.** `oem`, the default and the one for a release: only for a Nijika V2.0, first password `admin`, SSH with the key of the
  maintainer only, no Telnet, and no ONT Identity, no Flash Layout and only LAN Discovery under Advanced on the pages. `dev`, for the lab: as the test
  images before, and only with the private repository nijika-luna-dev. The board check follows that of rtl9601-nijika-luna. `docs/build.md`, "Variants".
- The pages say when the password is still the one of the image.
- `oem`: after a firmware update the slot is committed automatically after 60 s of operation, there is nothing to confirm. The first start is still a trial
  boot, and after a failed one the previous slot is booted. `dev` is as before. `docs/build.md`, "Variants". Tested on the PC only.
- Fixed, `oem`: each start wrote "the laser driver is not checked" to the log, although the check of the laser is always on there.
- **Web API by the MAC address**: the web server also listens on the IPv6 link-local address of the LAN port, with the same password. A program finds a unit
  by MNDP and reaches it with a wrong or unknown IP address. LAN port only, no SSH or Telnet there, and nothing is taken from a router advertisement. The
  switch gives the neighbour question for this address to the CPU. `docs/api.md`, "Access by the MAC address". Tested on the PC only.
- The access list of the switch is cleared as a whole before its first use. After a power cut the rows that this firmware does not use can have random
  content.
- `image/oem.pub`: a new key of the maintainer. An `oem` image with the earlier key does not accept it.
- **An image that the OLT sends is kept for the user**: a copy in RAM, with Download and Delete on the new page GPON > OLT Download, and a notice on
  VLAN Status. The page shows the SIP server, proxy, user name and password of a VoIP profile
  (XML), for an ATA, and the like of another XML or text file. Nothing is written to
  the flash. The idea is that of Peter-PON. A window that the OLT sends again no longer counts twice, which made the CRC of the image wrong.
- System > Advanced, more settings for the compatibility with an OLT: `OLT_SW_DOWNLOAD`, `OMCI_UNI_LOCK`, `OMCI_TCONT_ALLOC_UNSET`, `OMCI_VEIP`, `OMCI_VEIP_SLOT_ID`,
  `OMCI_PRIVATE_ME`, `OMCI_POTS_SLOT_ID`, `GPON_KEEP_DISABLE`, `GPON_DYING_GASP`, `GPON_MCAST_DROP` and `BOSA_LASER_UNVERIFIED`, after the keys of
  ODI OSS. `OMCI_REBOOT` has a third value, `ack`. The defaults change nothing. Tested on the PC only.
- Fixed: a Delete of a private entity by the OLT was refused. A ZTE C610 takes that as a failed configuration, as openwrt-rtl960xc reports.
- Unifi, `docs/isp/unifi.md`: 24 hours of torrent load on r142, 3.90 TB up, without a break of the PPPoE session. The ping loss of that day
  comes mostly from the router.
- `AGENTS.md`, the development policy for people and AI agents, and `.github/CODEOWNERS`. Only the owner and the collaborators of the original repository
  can change or override it.
- README: the links of RTL960x and openwrt-rtl960xc in the credits go to their repositories.
- Fixed: the router had no answer when it used its own IPv6 address (IA_NA) from the /64 or the DHCPv6 of the ISP (r139 to r141). The LANs with the prefix
  were not affected. The switch forwards that address too now.
- Page PPPoE Half-Bridge and the card on the Device page: IPv6 Address, that of the unit itself in the /64 that the ISP announces. `address6` in the API.
- Fixed: a message of `ip6tables` about `conntrack` on the console every 10 s, with an ISP that announces a /64 (r139). The kernel has no connection
  tracking, so the rule is left out. Before, the rules of IPv6 for the unit itself were written again each time.
- "Ignore PPP-Max-Payload" has three values: Disable, IPv4 and IPv4 + IPv6 (`off`, `ipv4`, `both`). With `ipv4`, IPv4 has MTU 1500 and IPv6 stays at
  1492, for an ISP that sends 1492 bytes at most and splits IPv4, as Unifi. IPv6 must not be split, and servers were slow to answer. `on` of the
  test images r132 to r137 counts as `ipv4`.
- IPv6 of the Half-Bridge: the address of the router (IA_NA) comes from the ISP when it gives one: that of DHCPv6, else one of the /64 of its
  router advertisement. Before, it was always the last one of the delegated prefix, which stays for an ISP that gives neither. An ISP that
  only announces a /64 works as well: the router gets that /64. pppoe-half-bridge 6b8aabe.
- Half-Bridge: the switch routes IPv4 fragments, no longer the CPU. A packet above the MTU still goes to the CPU, which splits it. `cpu` in
  `/proc/nijika_l34_fragments` goes back until the next start.
- New setting `PPPOE_IGNORE_MAX_PAYLOAD`, on the page "Ignore PPP-Max-Payload", default off: PPPoE MTU 1500 whatever the server gives in PPP-Max-Payload and in
  its MRU. The session asks for the MRU of 1500 by name now, and the log has the MRU of both sides.
- Fixed: the check of a 1500 session went back to 1492 when the server answers no large LCP echo at all.
- Unifi, `docs/isp/unifi.md`: IPv4 packets of 1500 bytes pass up through the PPPoE session, and come down in pieces of 1492. The server answers no LCP echo
  of 1000 bytes or more. It accepts an MRU of 1500 but asks for 1492, and DF is removed from packets that come down in pieces.
- Device Status and Status > PPPoE Half-Bridge: the MRU of the session beside the MTU. `pppd` gives the negotiated value to `ip-up`.
- Under the Hood, Frame Format: the IPv6 frame, TCP, and the MTU and MSS to set on the router.
- Test: `/proc/nijika_l34_fragments` lets the switch route IPv4 fragments, `cpu` or `switch`, until the next start. `tools/fragment-test.sh`
  compares both on a running unit. Measured on an M110 with r132 and split downloads: 82 Mbit/s and 98 % CPU load by the CPU, 749 to 947 Mbit/s and
  14 to 17 % by the switch.
- PON Logger: the recording stops with a complete capture, 20 min after light, or after 1 h without O5. It starts again with a loss of light or O5. Before, it
  went on all the time with the messages that an OLT repeats: 274 KB in 13 h on the line of Unifi. Tested on the PC only.
- Unifi, new page `docs/isp/unifi.md`: each VLAN interface of the router needs its own MAC address. With the same one on VLAN 209 and 400 only one of them
  gets a DHCP lease. No change of the firmware.
- Fixed: the host got an EEPROM of zeros. The module was read 2.7 s after the start, before it had loaded its data. The driver waits for a valid checksum now.
- Under the Hood: a module without data says so, and the light has the limits of class B+ then.
- NTP: a try each 15 s in the first 5 minutes. With the Half-Bridge the way is there after half a minute only.
- System > Time / NTP: NTP client, on by default, and the time zone. The first step of the clock moves the times of the leases and of the IPv6 prefix with it.
  With the Half-Bridge on the router is the last server to ask.
- Network > Route: default gateway, DNS servers and static routes of the device itself.
- System > Advanced: Telnet on the management address. Off by default.
- **Under the Hood**, from the PON card of Device Status: the way of the traffic through the device, live, as bridge or as PPPoE Half-Bridge, by the switch
  or by the CPU, what is taken off a frame, and the data of each part: optics with the limits of the module, PLOAM, OMCI with the classes
  that are not known, queues, SerDes, interrupts. The arrangement follows the drawing of openpon.org.
- System > Advanced: the upstream P-bit is a list of the VLANs of the OLT with a value for each. Auto knows the voice VLAN of Unifi: 400 with 4, only on a line with
  209, 400 and 500.
- PLOAM password and LOID password are shown as text: they are bound to the port of the OLT. The report still masks them. The page tells ASCII or HEX.
- PPPoE discovery runs by itself one time for the VLANs of an OLT, with the Half-Bridge on too.
- VLAN Status: both light values have the same distance to the line.
- P-bit up without a setting: when the mapper or the filter of the OLT has a place for one P-bit only, a VLAN gets that one. `VLAN_PBIT` and
  the VLAN rules of the OLT come first. Tested on the PC only.
- QoS Mapper: a queue priority that the OLT did not write has the mark "ONU default". The Topology page leaves it out.
- **First run on the line of an ISP**, Unifi, M110, r113, 2026-12-28: O5 5.4 s after light, 593 requests of the OLT answered and none refused,
  5 T-CONTs, encrypted GEM ports, PPPoE with MTU 1492, IPv6 /56, 2055 Mbit/s down and 1013 up in the speed test of the user.
- Fixed, checked on that line with r117 (VLAN 400): with hardware forwarding on, a broadcast with the tag of another VLAN left on the GEM port of the session, so
  DHCP on VLAN 209 and 400 had no answer. VLAN 209 had none with r117 either, see the MAC address above.
- `VLAN_PBIT`, System > Advanced: the P-bit of a VLAN on its way up, for telephones and adapters that send none. The DHCP server
  of Unifi on VLAN 400 answers with P-bit 0 and with 4.
- PPPoE: when the line is back after a break, the server is asked at once, and without an answer the session starts again. Before, it took up
  to 40 s and 5 s more. A short break keeps the session. Tested on the PC only.
- PON Logger: no line for an REI without errors. The OLT of Unifi asks for one each second.
- README: logo, tables, wording in the style of the Realtek web GUI.
- Web UI and CLI: shorter texts, in the style of the Realtek web GUI.
- For the first publication: README, `docs/install.md`, copyright lines, the address of the toolchain. The history was
  written again without private data, so all commit hashes are new. An image or a log from before has the old one.
- MNDP and LLDP four times in the first 10 s after the link came: a media converter lost the first one.
- `OMCI_FAKE_OK`, **on by default**: success for a class that is not supported, as many users set it on the stock firmware. A supported
  class gets its real answer, and what was answered counts for the MIB data sync. The log says "class not known".
- System > Advanced: OMCI Fake OK, OLT type (`OMCI_OLT`), another forward operation for a VLAN filter of the OLT (`OMCI_FWDOP`, class 84),
  OMCI reboot, MNDP and LLDP. These and the UNI settings have an effect without a reboot, the OLT type not.
  Checked on the M110, `6e2dc53` from RAM: MNDP at the start, after a new address and on request, also with the Half-Bridge on; forward
  operation without a new session. Not checked: WinBox, a switch with LLDP, an OLT that sends a class that is not known.
- MNDP and LLDP on the LAN port, `NEIGHBOR`, on by default: WinBox, `/ip neighbor` of a MikroTik and any switch with LLDP show the IP
  address of the unit, also when it is in another subnet. At once after a change of the address, and as an answer to a request. Never on the
  PON, and with no serial number or account. From rtl9601-nijika-luna.
- Checked on the M110, `28f7b4f` from slot 0 on the lab line: LAN1 as the host port, PPPoE scan with the session in the switch, and the
  session 7.3 s after O5 when the PON was off for 65 s. `tools/router-test.sh` with 0 failed, Mbit/s IPv4
  941 up and 941 down, IPv6 924 up and 927 down. Not checked: a line of Maxis or TIME.
- `omcid`: VLAN tagging operation, class 78, modes 1 and 2 of G.988. It was in the MIB and had no effect.
- Test session of a TIME line with a Huawei OLT, from a capture of a user. `tools/stock-mib-session.py` makes one of the output
  of `tools/stock-mib.txt`.
- VLAN Status: a VLAN that the switch forwards was shown as "Discard" when only the default rule of the OLT discards.
- `omcid`: a service on LAN2 to LAN4 reaches the host port. The first PPTP with a way to the PON is used, or the one of the new
  setting `UNI_PORT`. Before, only LAN1 was: an ISP on the fibre of another one, as Maxis on Unifi, had no Internet.
- PPPoE discovery beside an active session: a second VLAN is opened to the CPU, for discovery frames only. The session and its
  routes in the switch stay, and the bridge of that VLAN goes on. Checked on the M110, `565d929` from RAM: same session and same
  route during the scan, and an answer over the second VLAN.
- `tools/stock-mib.txt`: lines to paste into a telnet session of the stock firmware, which print the OMCI service data of an
  ISP line for a test session. Only reads. Used on a stock stick.
- Half-Bridge: the pages and `nijika status` tell why the CPU forwards: no router yet, refused by the switch, disabled, or a
  routed prefix. After a refusal the service tries again each 30 s.
- PPPoE: no search for the server before O5 and the way of the OLT. After a fibre pull the session came 28 s after the light,
  since a search from before was still waiting. Now 7.5 s after O5 on the M110, after 90 s without the PON.
- GPON > PON Logger, after the one of Peter-PON: capture with its standard times (complete 20 min after light with O5, 5 min
  without), the steps of the registration with what fails, all events in one list, and a report for download with the personal
  data masked. `nijika log`, `nijika report`. Checked on the M110 from RAM: the whole activation, a stop and start of the PON,
  a report of 93 KB in 0.4 s with no serial number, account or MAC address in it, complete 20 min after light. The same from
  slot 0, image `c05f522`. Not checked on a unit: a fibre pull and the 5 min without light.
- Kernel: `/proc/nijika_pon_ploam` counts a repeated message, so the activation stays in the list.
- Web UI: cards side by side have the same height. Credits on the About page by project.
- Web UI: System > Flash Layout with the partitions, both slots, "Switch to Slot N and Reboot" (one trial boot) and commit
  of the running slot. System > Firmware Update: upload, check, write to the slot that does not run. `nijika flash`,
  `nijika flash update | switch | commit`, and `nv getenv`, `nv setenv sw_tryactive` as on the stock firmware. Checked
  on the M110: a damaged image is refused, `3282a52` written to slot 0 in 34 s with the PPPoE session up, slot 1 and the boot
  loader unchanged, one trial boot by the switch.
- Web UI: login page with username and password as in OpenWrt, credits below it, a shorter footer on the other pages.
  Only `root` can log in. The API wants `username` too, and `/api/session` tells the version before the login.
- The version of an image is `nijika-r<revision>-<date>-<commit>`, the revision is the number of commits. Its file is still `nijika-luna-test-<date>-<commit>-m110.image`.
- **PPPoE Half-Bridge turned on after a PPPoE discovery had a random MAC address at the server, and the CPU forwarded at
  about 90 Mbit/s, not the switch.** `pon0` gets the MAC address of the unit at the start now, before a program turns it
  on. Seen on the M110 with image `1aa5e63`, right with `3282a52` from slot 0:
  `tools/router-test.sh` with 0 failed, Mbit/s IPv4 941 up and 939 down, IPv6 916 up and 872 down.
- `tools/router-test.sh`: less than 300 Mbit/s is a failure, `MIN_RATE=` changes that. Before, the fault above passed.
- PPPoE discovery on an OLT that lets all VLANs pass and names none: `PPPOE_VLAN`, then 500, 400 and 209. CLI and web
  pages say that all VLANs pass. Checked on the M110: `nijika scan` and the web page from RAM, and by itself
  after a boot from slot 0, image `1aa5e63`, 24 s after the start.
- PPPoE discovery: the VLAN of a Half-Bridge that was turned off was `closed`, since its device `pon0.<VLAN>` stayed. The
  service removes it now. Checked on the M110: the server of the lab answers on VLAN 500, none on 209 and 400.
- Checked on the M110, `8499acd` started from RAM: O5 and the OMCI of the lab OLT with the HG8240H5, session at MTU 1500,
  web pages with the values of the CLI, load of the shared PON against a known traffic. Not checked: whether a host
  reads the EEPROM, an OLT of Huawei with the private classes, the extended messages.
- Web UI: text of 13 px as in the OpenWrt theme Footstrap, the light both ways on VLAN Status, OMCI Topology without
  a scroll bar of its own, tabs on the notice page. New pages: Status > PPPoE Half-Bridge with the leases and
  prefixes, GPON > ONT Authentication.
- ONT identity: 68 ONTs, 58 of them from Peter-PON, or `custom` with own values. **The default is the
  HG8240H5 now, before the HG8240H.** A unit without `ONT_PRESET` reports another model after the update.
- `omcid`: the private OMCI classes of Huawei, ZTE and Skyworth, from Peter-PON. Phone ports with their VoIP classes.
  The extended message format for an ONT that reports it, such as the HG8240H5 with OMCC 0xb0. LOID.
- Settings `LAN_MAC`, `LAN_IP`, `LAN_MASK`. A new address is a trial of 120 s on the web pages.
- Settings `HALF_BRIDGE_SUBNET`, `HALF_BRIDGE_LEASE`, `HALF_BRIDGE_RECONF`: routed IPv4 prefix, lease time, and a new
  address to the router at once. With a routed prefix the CPU forwards, not the switch.
- Kernel: the host reads the EEPROM and the diagnostics of the module from the SoC, `HOST_EEPROM`, on by default.
- Web UI: Device Status with the drawing of the stick, traffic, SoC temperature and the load of the shared PON. VLAN
  Status with a lane for each VLAN from the OLT over the SFP to the host, and which UNI is in use. OMCI Topology
  with details on hover, zoom and drag.
- Kernel: `/proc/nijika_ports` with the bytes of the host and the PON port and the SoC temperature, idle GEM frames and
  frame count in `/proc/nijika_pon_counters`. Read only, not checked on a unit yet.
- Web UI: `webd` and its pages, 98 KB in the rootfs together with the CLI. Status, VLAN Status, OMCI Topology, QoS
  Mapper, PPPoE Half-Bridge, LAN Port, ONT Identity, System Log, About, License. Not tested on a unit yet.
- `nijika`: status, vlan, scan, ont, serdes, settings, get, set, json.
- PPPoE discovery on each VLAN that the OLT set up, once after the start and on request. Not with the Half-Bridge
  on. Not tested on a unit yet.
- The image has the license texts of dropbear, ppp and pppoe-half-bridge, and the GPL.
- `omcid`: SIGHUP reads the VLAN of the PPPoE client again, and the MIB file is written whole.
- `./build.sh preview`: the MIPS `webd` with recorded data on this PC.
- Docs: the commit hashes of the images follow the rewritten history. A unit flashed before that shows the
  old hash in its version.
- `HOST_PAUSE=on`: a full switch asks the host to wait with PAUSE frames. Off by default. No effect on
  the loss with the adapter of the lab.
- `tools/router-test2.sh`: speed above 1 Gbit/s, with a second PC behind the PPPoE server and the CPU load of that
  server. M110: 1178 Mbit/s up and 2060 down, IPv6 1142 and 1930. It also shows packets lost at the port of the server.
- IPv6 name servers from the server of the session reach the router, tested on an M110. The new client
  starts from the flash there.
- The switch takes 256 pages more before it drops frames. Bursts of a 2.5 Gbit/s host lose fewer packets on the way
  up: of 132 packets none, before 18. Tested from the flash of an M110. The speed is the same.
- Both router tests give their address and prefix back at the end.
- `dhcp6c`: name servers that a router cannot reach are left out, and a renewal without name servers keeps the ones
  before. On an M110 a router behind the unit reached the Internet over IPv6, with name servers from
  `HALF_BRIDGE_DNS`.
- `tools/router-test.sh`: IPv6 name servers, Internet over IPv6, and the time until another router has answers.
- PPPoE Half-Bridge: IPv6 in the routing engine. On an M110 920 Mbit/s up and 863 down, before 83 and 85 over the
  CPU. The IPv6 route table of the RTL9602C and its fields are in `docs/hw/l34.md`.
  The router test passes from the flash, with 898 up and 813 down.
- Fixed: with the routing engine on, broadcasts of the PON side reached the router behind the unit.
- The service `offload` keeps IPv4 in the hardware when the switch refuses IPv6.
- PPPoE Half-Bridge: the IPv6 prefix goes to the router, with `nbdhcp6d` of pppoe-half-bridge. On an
  M110 with a PC as the router 87 Mbit/s each way over the CPU, IPv4 stays in the hardware.
- Fixed: without the routing engine the switch kept multicast of the router from the CPU, so IPv6 did not start
  before the first IPv4 lease, and never with `OFFLOAD=off`.
- Fixed: two services that set firewall rules at the same time did not wait for each other. The session could
  stay down at a start.
- `dhcp6c`: a DHCPv6 client that gets the IPv6 prefix of the PPPoE session (RFC 8415). First prefix from a lab
  server on an M110. The router does not get it yet.
- IPv6 in the kernel, `pppd`, `ip` and `ip6tables`. Only `ppp0` has it, closed by the firewall, and nothing is
  forwarded yet. `HALF_BRIDGE_IPV6=off` leaves it out. The kernel is 100,675 bytes larger.
- `docs/half-bridge-ipv6.md`: plan for IPv6 with the size of the kernel and the programs.
- Repository: license, README, project rules, host SerDes specification.
- Hardware pages: SoC, flash with boot slots and image format, open questions.
- Build: `build.sh` with pinned sources (Linux 6.18.71, busybox 1.38.0, dropbear 2026.95,
  nijika-toolchain 1) in a pinned Debian root. The build stops when a partition is too small
  or when a program has an instruction that never ran on an RLX5281.
- Kernel: machine RTL9602C as a stub without board drivers. It links and has its size, but
  does not start.
- Rootfs: busybox init, syslogd, klogd, and SSH on 192.168.1.1 with an Ed25519 host key.
- Image: `.image` for the M110 and its flasher. The flasher refuses the running slot, another
  board, an image that does not fit, and a build test.
- Tests: levels 1 to 4, all without a unit.
- Kernel: cache, interrupt, timer and SPI flash driver of the RTL9602C, adapted from ODI OSS
  (Andre Ziviani, commit 6aa82124). Changed: U-Boot is write protected, and an ID without a
  usable size is an error. Own board setup and watchdog driver. Not run on a unit yet.
- Watchdog: a boot that starts no service in 120 s ends in a reset. The image is not marked
  as a stub any more.
- Tests: the flash, timer and interrupt drivers against a register model.
- Flash driver: the name of the flash comes from `mtdparts=`. U-Boot of the M110 calls it
  `physmap-flash` in slot 1 and `rtk_spi_nor_mtd` in slot 0. A fixed name works in one slot only.
- `docs/hw/flash.md`: partitions, U-Boot and boot slots as read on a unit with stock 230303.
- Serial console: byte access to the UART, as the HSGQ sticks need it. The first trial boot
  on a unit had no output and ended in a watchdog reset. The second trial, image ef1b673, comes up to the login on the serial port.
- Early console: no lost characters. The limit for the wait was used up by a long log.
- Boot test: `nijika.boottest=<seconds>` on the kernel command line reports the state, runs for
  that time and reboots. `tools/boot-test.py` does it many times from the U-Boot prompt.
- Stage 2 passed on an M110 with image fe76308: 20 boots of 20, log clock off by 1 ppm over
  5 minutes.
- Network: eth0 on the host port. The network driver is adapted from ODI OSS (Andre Ziviani,
  commit 6aa82124), the start of the switch is its recorded register table. The way between the
  PON and the CPU is closed from the start.
- Host port: own driver with detection of the SerDes mode, `HOST_MODE` in
  `/etc/config/nijika/settings` (auto, 1, 4, 6, 8) and the state in `/proc/nijika_host`. The
  SGMII modes 3 and 7 are not tried yet.
- Log: klogd waits for syslogd. Before, the kernel log of the boot could be missing in logread.
- First network trial on an M110, image b778b48: 2.5G host found 11 s after the kernel start,
  ping without loss, SSH answers.
- Test images have an empty root password, with a warning at the login. `ROOT_PW` sets one.
- Host port, rate change test passed on an M110 with image b778b48: four changes between 2.5G and
  1G, ping back after 8 to 17 s, limit 40 s.
- Host port tests passed on an M110 with image 86983ea: fall back from a fixed mode after 60 s,
  no write in mode 8 (short run), none by a restart of services or a save of settings.
- Host port, silent host test passed on an M110: 16 minutes without a frame, no write.
- Host port: the start value 6 does not lead to mode 6 any more. The detection uses it only when
  it is set. Found by the boot test with all start values.
- hostport service: no write to the settings at a shutdown.
- Boot test: up to 25 hours.
- Host port, start value test passed on an M110: mode 4 with each value from 0 to 7.
- Host port: the mode of a host that sends its first frame late is kept for the next boot too.
- `tools/host-soak.sh`: long run of the host port over SSH.
- Host port, mode 8 for 24 h on an M110 with image 4aa7346: no write, no ping without an answer.
  The part with a loss of the PON is open until stage 4.
- `docs/hw/board-v2802rh-clone.md`: pins, parts and straps of a DIY ONT box, read in its design
  files. Not checked on a unit. Its 4 MB flash is too small for this firmware.
- `.gitignore`: `/docs/board/`, the design files of other boards stay local.
- `docs/hw/gpon.md`: GPON MAC, PLOAM, laser, I2C to the module and order of the start, from ODI OSS.
  Not checked on a unit.
- PON: driver for the GPON MAC, the PLOAM messages, the laser and the values of the module, up to
  state O5. State machine, registers, interrupt, start and I2C are adapted from ODI OSS (Andre
  Ziviani, commit 6aa82124). The laser goes on last, only with a known laser driver and a clean MAC.
  Off without `PON=on`. Tested against a register model and a recorded activation, not on a unit.
- Settings `PON`, `GPON_SN` and `GPON_PLOAM_PASSWD`. The kernel is 8,820 bytes larger.
- `docs/hw/gpon.md`: the order of the start corrected.
- PON, first start on an M110 without a fibre, image bf908fc: laser driver known, MAC ready, state
  O1 with loss of signal, values of the module, stop and start. The host port was not disturbed.
- PON: O5 on a lab OLT with an M110, image bf908fc, 0.7 s after the start, also after a power cut. No
  line errors. Without OMCI the OLT ends it after 12 s.
- PON: recovery of a receiver that finds no frames after a fibre was plugged in. Seen after the second
  of two pulls. Tested with a model, not on a unit yet.
- PON: 100 minutes on the lab OLT with an M110, image 37e18a0, without a pull: no LOS, no LOF, back in
  O5 after each of 478 deactivations. The recovery of the receiver was not needed and stays open.
- PON: nine fibre pulls on the same unit. Back in O5 in 0.25 to 4.2 s after the six with good light.
  Three had weak light, about -28 dBm, and stayed in O3. The receiver was never stuck, so its recovery
  is still not proven. The host port in `auto` had no write and no change of mode.
- OMCI: `/dev/nijika_omci` for the messages of the OLT, and `omcid`, which answers them: MIB with 56
  classes of G.988, upload, tables, retransmission, test of the ANI-G, an image is checked and not
  written. Own code. It does not program the switch yet. Tested with a recorded Unifi session, on the
  PC and with qemu, not on a unit.
- `presets/ont.tsv`: the ONT identities of rtl9601-nijika-luna with the same numbers, for `ONT_PRESET`.
- The kernel is 709 bytes larger, the rootfs 36,864 bytes.
- OMCI: the upstream queue is switched on before the MAC starts. Without it no answer left the unit.
- OMCI on an M110 with the lab OLT: 507 messages, all answered, the whole ONU is provisioned and stays
  in O5. The session is a test now. No traffic yet: the switch is not programmed.
- Bridge: `omcid` makes rules, queues and GEM ports from the MIB, and the kernel writes them to the
  switch. No setting needed: VEIP first, then PPTP, then the filter of the PON side alone.
  `UNI_FIRST=pptp` changes the order. Tables, rules and queues are adapted from ODI OSS (Andre
  Ziviani, commit 6aa82124), the rest is own code. The kernel is 3,368 bytes larger, the rootfs 4,096.
- Bridge on an M110 with the lab OLT: frames pass in both directions, with and without a VLAN tag,
  20000 pings of 1500 bytes without a loss. The rate was not measured.
- The PON starts by itself at the end of the boot. `PON=off` in the settings keeps it off. Before, it
  needed `PON=on`. On an M110 with empty settings, image 1f0e95b in slot 0: traffic to the router behind
  the lab OLT 11 s after the start of the kernel, without a command.
- `docs/hw/bridge.md`: what the recorded OLTs of four ISPs use, and what is missing for them. A log line
  when VEIP and PPTP want the same VLAN with and without its tag.
- Rate on an M110 with the lab OLT: 1177 Mbit/s up and 2036 Mbit/s down, CPU 1 to 2 percent busy. The
  stock firmware has 937 and at most 1785 on the same way.
- Rules that change VLAN tags on an M110: add, remove, change, the filter alone without VEIP and PPTP, and
  rules as those of ISP1 and Unifi. Fixed: a single discarded VLAN passed when any other one may pass.
- `tools/omci-session.py`: makes a test session from a trace of `omcid` or from the PON Logger of
  Peter-PON (`omci_trace --raw`), without passwords.
- `docs/half-bridge.md`: design, steps and measured kernel sizes of stage 6.
- PPPoE on the unit: `pon0`, a network device to the PON for one VLAN. From the fibre it takes only PPPoE
  for its own address. `HALF_BRIDGE=on` and `PPPOE_VLAN` give the VLAN to the unit, all others stay in
  the bridge. pppd 2.5.5 and iptables 1.8.13, both with checked signatures. First session on an M110 with
  a lab server. The kernel is 26,029 bytes larger, the
  rootfs 221,184.
- PPPoE session rules: a PADT ends the old session before a login, an LCP echo checks 1500 bytes and the
  session goes back to 1492 without an answer, and control frames keep places in the send ring. New
  program `pppoe-ctl`.
- PPPoE Half-Bridge starts from the flash by itself on an M110, with the hardware at 1492 bytes, and gets the
  same address after a power cut.
- PPPoE Half-Bridge in the hardware: a driver for the routing engine and the service `offload`, which
  follows the session. 938 Mbit/s up and 886 down on an M110, over the CPU it was 102 and 88. Setting
  `OFFLOAD`.
- LCP has an upstream queue of its own that goes first, so a full PON does not end the session.
- Fixed: a service did not stop on SIGTERM when its cleanup used `read`, a fault of ash in busybox 1.38.0.
  The Half-Bridge kept its routes and its DHCP server. Patch in `packages/busybox`.
- The ICMP answer for a packet that is too large comes from the gateway address 198.51.100.1.
- The routing engine takes sessions with less than 1500 bytes too: the first packets of a TCP connection go
  over the CPU, which sets the MSS. `OFFLOAD=on` has no meaning of its own now.
- The routing engine takes packets with the address of the router only. Each other untagged frame of the host
  port goes to the CPU alone. Before, the engine sent broadcasts and false source addresses to the PON.
- Fixed: with the Half-Bridge on, untagged frames of the PON still came to the host port, so a DHCP server
  there could answer the router.
- Fixed: over the CPU the PPPoE side reached devices with a management address on the host port.
- `NIJIKA_L34_LAB`, off in the image: writes single entries of the routing engine for tests.
  `tools/router-lab.sh`: a PC as a router that stays.
- `docs/hw/l34.md`, and a view of the routing engine in `/proc/nijika_l34` and `nijika_l34_tables`. It
  only reads, the engine stays off.
- PPPoE Half-Bridge: the services `pppoe` and `halfbridge`, off without `HALF_BRIDGE=on`. Account in
  `PPPOE_USER` and `PPPOE_PASSWORD`. The router gets the PPPoE address by DHCP from the programs of
  pppoe-half-bridge, commit 45838fd with the new adapter `nijika-luna`. On an M110 with a
  PC as the router: address, Internet, 88 Mbit/s up and 90 down over the CPU. The rootfs is 28,672 bytes larger.
- `tools/router-test.sh`: a PC as the router behind the unit.
- `tools/boot-test.py`: locks the serial port, and asks U-Boot again when its prompt does not come.
- `tools/boot-test.py --ram`: starts a kernel from the RAM over the serial port, without a flash write.
