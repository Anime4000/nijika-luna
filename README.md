# Nijika Luna

Independent open firmware for HSGQ GPON ONUs on the Realtek RTL9602C die (sold as
RTL9601D). Planned functions: bridge with VEIP and PPTP, ONT identity, PPPoE
Half-Bridge on the L34 engine, TR-069.

## State

The firmware starts on an M110 and has network on the host port. It has no PON yet. The order of work and the pass condition of each
stage are in `CLAUDE.md`, section 4.

| Stage | State |
|---|---|
| 1. Build | done. The image fits and passes test levels 1 to 4 |
| 2. Boot | done on an M110: 20 boots of 20, and the clock is off by 1 ppm over 5 minutes. |
| 3. Host port | works on an M110: ping, SSH, detection of 1G and 2.5G hosts. 4 of the 8 tests of the host port table in `CLAUDE.md` passed. Mode 8 ran for 24 h without a write or a lost ping, the part with a loss of the PON is open |
| 4. PON | driver up to state O5 written. An M110 reaches O5 on a lab OLT in 0.7 s. Back in O5 after six of nine fibre pulls, the other three had too little light. Open: once, before these, the receiver found no frames any more after a pull. The recovery for it is not proven. Starts at boot, `PON=off` stops that. Started while three tests of stage 3 wait for another host |
| 5. Bridge | frames pass between the host port and a router behind the lab OLT, with and without a VLAN tag, and no setting is needed. 1177 Mbit/s up, 2036 Mbit/s down. VLAN tags are added, removed and changed. Open: several T-CONTs and encryption on a unit, multicast, and the Unifi line |
| 6. Half-Bridge | started, `docs/half-bridge.md`. The unit holds a PPPoE session with a lab server. A router behind it gets the address and has Internet, and the hardware routes: 939 Mbit/s up and 895 down with 1500 bytes, 940 and 910 with 1492. IPv6 goes through the hardware too. With faster links in the lab: 1179 up and 2055 down, IPv6 1159 and 1990. Large bursts up lose packets, see `docs/half-bridge-ipv6.md` |

Web UI and CLI: `webd` and `nijika`, one program. Device Status, VLAN Status, OMCI Topology, QoS Mapper, PPPoE
Half-Bridge, LAN Port, ONT Identity, System Log, About, License. Tested with recorded data, not on a unit yet.
`./build.sh preview` shows them on this PC. API: `docs/api.md`.

## Build

```
./build.sh
```

Needs, steps, tests and names of the image: `docs/build.md`. Sizes: `docs/size.md`.

## Targets

| Target | Form | Order |
|---|---|---|
| M110 | SFP | first |
| M114 | SFP | second |
| Z110 | ONT box | last |

An M11x image must never be flashed on a Z110.

## Origin

This is a clean start: not a fork, a patch series or an overlay of another firmware.
[ODI OSS](https://github.com/AndreZiviani/odi-oss) by Andre Ziviani is the working
reference: it boots, bridges and gives Internet on this hardware. Facts taken from it
are in `docs/hw/` with the status `odi`. The cache, interrupt, timer, flash and network
drivers of the kernel are adapted from it (GPL-2.0-or-later). The register tables in `kernel/tables` are
taken from it. Each file names its source.

## License

GPL-2.0-only, see `LICENSE`. Files with another origin name it in their header.
