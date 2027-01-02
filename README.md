<p align="center">
  <img src="docs/img/Nijika-Luna%20Prism%20Rainbow%20Logo.png" alt="Nijika Luna" width="600">
</p>

# Nijika Luna

Open source firmware for GPON ONU SFP modules based on Realtek RTL9602C (RTL9601D). Linux 6.18, OMCI daemon, web UI and CLI.
No vendor binaries.

> **Test release.** Verified on one M110 with a lab OLT and on one Unifi line (Nokia OLT). Long-term operation is not verified. Keep the stock firmware in the other slot.

## Supported Devices

| Device | Form Factor | Status |
|---|---|---|
| M110 | SFP | Supported |
| M114 | SFP | Not tested |
| Z110 | ONT box | Not supported |

**WARNING: Do not flash this image on a Z110.** The flash layout and board wiring are different or unknown. Other modules with the same SoC
(V2801F, DFP-34X-2C2) are not tested.

## Features

| Function | Description |
|---|---|
| GPON | ONU state O1-O5, ranging, automatic recovery after LOS. Authentication by serial number, PLOAM password (SLID) and LOID |
| OMCI | VEIP and PPTP bridge, LAN1-LAN4, VLAN filter and VLAN tagging operation, Huawei, ZTE and Skyworth private ME, OMCI Fake OK |
| ONT Identity | 68 presets or custom values. Default: Huawei HG8240H5 |
| PPPoE Half-Bridge | PPPoE termination on the device, WAN IP address to the router by DHCP, IPv6 prefix delegation, MTU 1492 or 1500 (RFC 4638), hardware forwarding |
| PPPoE Discovery | PADI on each VLAN. The active session is not affected |
| LAN Port | 1000BASE-X, HiSGMII and 2500BASE-X. Automatic SerDes mode detection or fixed mode |
| LAN Discovery | MNDP and LLDP. The IP address is shown in WinBox and in LLDP neighbor lists |
| Under the Hood | Live traffic path in bridge and Half-Bridge mode, optical limits, OMCI statistics with unknown ME, queues, SerDes |
| PON Logger | ONU state, PLOAM, OMCI and optical events, troubleshooting report with masked personal data |
| Firmware Update | Dual image, trial boot, automatic return to the committed slot after a failed boot |
| Management | Web UI, SSH, `nijika` CLI, Telnet (disabled by default), NTP client, static routes |

## Performance

Test setup: M110, lab OLT, PPPoE Half-Bridge, MTU 1500, hardware forwarding.

| Test | Upstream | Downstream |
|---|---|---|
| IPv4, 1 Gbit/s test host | 941 Mbit/s | 941 Mbit/s |
| IPv6, 1 Gbit/s test host | 924 Mbit/s | 927 Mbit/s |
| IPv4, test host above 1 Gbit/s | 1179 Mbit/s | 2055 Mbit/s |

## Limitations

Not tested:

- ISP lines: TIME. OMCI data is verified by simulation only.
- Maxis: VoIP, IPTV, PPPoE Half-Bridge. Internet in bridge mode is verified by a beta tester on one line.
- Unifi: VoIP registration (VLAN 400), IPTV. VLAN 209 and 400 require a different MAC address for each VLAN interface of the router
  (`docs/isp/unifi.md`).
- Huawei OLT, multicast (IGMP).
- Reading of the module EEPROM by the host.

Not implemented:

- TR-069.
- VoIP. POTS is reported to the OLT only.
- Flash backup.

## Default Settings

| Parameter | Value |
|---|---|
| IP Address | 192.168.1.1 |
| Subnet Mask | 255.255.255.0 |
| Username | root |
| Password | admin |

**WARNING: Change the default password after the first login: System > Password / Reboot.**

## Release Image

The release image is the build variant `oem`:

- It runs on Nijika sticks with hardware revision V2.0 only. The flasher and the boot check `nijika_hw` in the U-Boot environment. On another board the PON stays off and the other slot is booted.
- **SSH accepts one key only, that of the maintainer (`image/oem.pub`).** The person with that key has root access from the LAN side of the device. SSH is closed from the PON and from the PPPoE session. There is no SSH password login. Telnet is disabled.
- The web UI has no ONT Identity, no Flash Layout, and only LAN Discovery on the page Advanced. The web server refuses these settings too.
- System > Developer Options enables these pages and settings and Telnet, but not the laser setting. The user must accept the full responsibility. **The agreement is recorded permanently in the U-Boot environment of the device.** A factory reset or a firmware update does not clear it.
- After a firmware update the new slot is booted once as trial and committed automatically after 60 s of operation. After a failed boot the previous slot is booted.
- The serial console has a login with the root password.

## Installation

Refer to [docs/install.md](docs/install.md). The image is written to the inactive slot and booted once as trial.

## Build

```bash
./build.sh
```

| Command | Description |
|---|---|
| `./build.sh` | Build the release image (`oem`) and run all tests |
| `OEM_KEY=<file> ./build.sh` | The same with your own SSH public key |
| `./build.sh dev` | Lab image. Needs the private repository nijika-luna-dev |
| `./build.sh preview` | Run the web UI on the PC with recorded data |

Requirements, build steps and test levels: [docs/build.md](docs/build.md). Release history: [CHANGELOG.md](CHANGELOG.md).

## Credits

| Project | Usage |
|---|---|
| [RTL960x](https://github.com/Anime4000/RTL960x), Anime4000, rajkosto, stich86. | Years of community research and reference |
| [ODI OSS](https://github.com/AndreZiviani/odi-oss), Andre Ziviani | Cache, interrupt, timer, flash, GPON and network drivers (adapted), register tables |
| [Peter-PON](https://github.com/metal-stress/peter-pon-openwrt-falcon), Pedro Teixeira | ONT database, vendor OMCI classes, PON Logger reference |
| [PPPoE Half-Bridge](https://github.com/PururinCollective/pppoe-half-bridge), Open PON Foundation | DHCPv4 and DHCPv6 server |
| [openwrt-rtl960xc](https://github.com/alphaonex86/openwrt), alphaonex86 | L34 engine reference |

Details: [NOTICE](NOTICE). Not affiliated with or supported by HSGQ, Realtek or any ISP.

## License

Copyright 2026 Anime4000, ryukura (https://github.com/ryukora). Licensed under GPL-2.0-only, refer to [LICENSE](LICENSE). Files from
other projects keep their own copyright and license notices.
