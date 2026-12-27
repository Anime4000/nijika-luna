# Nijika Luna

Independent open firmware for HSGQ GPON ONU sticks on the Realtek RTL9602C die (sold as RTL9601D). Linux 6.18, own
OMCI daemon, own web pages, no binary of the vendor.

**Test firmware.** It runs on one M110 on a lab OLT. It did not run on the line of an ISP yet. Keep the stock
firmware in the other slot.

## What it does

| Part | State |
|---|---|
| Boot | M110, 4 s to O5. Slot 0 and 1, trial boot with the way back to the other slot |
| Host port | finds 1G and 2.5G by itself. 24 h without a lost link in the locked mode |
| GPON | O5, ranging, back in O5 after a fibre pull. Serial number, PLOAM password (SLID), LOID |
| OMCI | bridge with VEIP and PPTP, LAN1 to LAN4, VLAN filter and tag rules, private ME of Huawei, ZTE and Skyworth, OK for an unknown ME |
| ONT identity | 68 ONTs, or own values. Default: Huawei HG8240H5 |
| PPPoE Half-Bridge | the stick holds the PPPoE session, the router gets the public address by DHCP, IPv6 prefix too. MTU 1500. The switch forwards |
| Web pages, CLI | status, VLAN, topology, PON Logger, flash layout, firmware update, settings. `nijika` on the command line |
| Finding it | MNDP and LLDP on the LAN port: WinBox and any LLDP neighbour list show its address |

Measured on the M110 in the lab, router behind the stick, Half-Bridge at MTU 1500: IPv4 941 Mbit/s up and 941 down, IPv6 924 and
927, on a PC with 1 Gbit/s. With faster links: 1179 up and 2055 down.

Not checked on a unit: the lines of Unifi, Maxis and TIME (their OMCI data are tests), Huawei OLT, several T-CONTs, encryption,
multicast, whether a host reads the EEPROM. Not there yet: TR-069, phone ports with sound, backup of the flash. Details: `CHANGELOG.md`.

## Targets

| Target | Form | State |
|---|---|---|
| M110 | SFP | works |
| M114 | SFP | not tried |
| Z110 | ONT box | not possible yet |

**Never flash this image on a Z110.** Its flash and its wiring are not known. Other sticks with the same chip (V2801F, DFP-34X-2C2 and
the like) have not been tried either.

## Install

`docs/install.md`: from the stock firmware into the slot that does not run, one trial boot, and the way back.

## Build

```
./build.sh
```

Needs, steps, tests and names of the image: `docs/build.md`. Each change runs four levels of tests: with the compiler of the PC and
its sanitizers, a check that no program has an instruction the CPU does not know, the MIPS programs under qemu, and the root filesystem
in a whole emulated system. `./build.sh preview` shows the web pages on the PC.

## Origin

This is a clean start: not a fork, a patch series or an overlay of another firmware. It stands on the work of others, `NOTICE` has the
details, and each file names its source:

- [ODI OSS](https://github.com/AndreZiviani/odi-oss) by Andre Ziviani: the working reference. The cache, interrupt, timer, flash, GPON and
  network drivers are adapted from it, and the register tables are taken from it.
- [Peter-PON](https://github.com/metal-stress/peter-pon-openwrt-falcon): identities of ONTs, vendor OMCI classes, the model for the PON Logger.
- [PPPoE Half-Bridge](https://github.com/PururinCollective/pppoe-half-bridge), Open PON Foundation: the DHCP servers and the method.
- openwrt-rtl960xc by alphaonex86: facts about the routing engine.

Not affiliated with HSGQ, Realtek or any ISP.

## License

Copyright 2026 Anime4000, ryukura (https://github.com/ryukora). GPL-2.0-only, see `LICENSE`. Files with another origin name it in
their header.
