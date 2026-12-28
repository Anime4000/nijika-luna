# Open questions

What is not known yet. An answer goes to a page in `docs/hw/`, and the question gets a link to it.

| Nr | Question | Needed for | Already searched | Answer |
|---|---|---|---|---|
| Q1 | How does a program on a running stock system tell an M110, M114 and Z110 apart? For example a U-Boot variable, a `/proc` file or a flash value | the flasher must refuse an M11x image on a Z110. Until then it checks only the partition names and sizes | `docs/`, ODI OSS (one board only) | open |
| Q2 | Is the partition table of `flash.md` the same on an M110 and an M114? | stage 2 | ODI OSS | partly: a unit with stock 230303 has the same table (`flash.md`, "Partitions"). Open: the M114 |
| Q3 | What are 0x214, 0x21808, 0x180, 0x1b4 and 0x21c00 on a stock unit that runs in mode 3, and in mode 7? | the detection does not try these two modes yet, so a host with SGMII is not found | `host-serdes.md`, status `image` | open. Tried on 2026-12-25: mode 4 was read and fits, modes 3 and 7 were not. `diag` of the stock firmware does not end when its input ends, and it blocks the console when the web server uses it at the same time. A mode change starts the detection of the web server |
| Q4 | Why does DHCP on VLAN 209 (TR-069) of Unifi have an answer only some of the time? | a router behind the unit, and the TR-069 client later | M110, 2026-12-28, one MikroTik with the same MAC address on 209 and 400. r113, engine off, P-bit 0, nothing on 400: an address, one time. r117, P-bit 2: none with the engine on, none with it off, none for 45 s with the client on 400 off, none after the time of the first lease. The rules, GEM port and T-CONT of 209 are made as those of 400, which works | answered, `observed`: the MAC address. With one for each VLAN both have a lease (r125, engine on, P-bit 2). See `docs/isp/unifi.md` |
