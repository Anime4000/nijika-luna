# Nijika Luna

Independent open firmware for HSGQ GPON ONUs on the Realtek RTL9602C die (sold as
RTL9601D). Planned functions: bridge with VEIP and PPTP, ONT identity, PPPoE
Half-Bridge on the L34 engine, TR-069.

## State

Nothing here runs on a unit yet. The order of work and the pass condition of each
stage are in `CLAUDE.md`, section 4.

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
are in `docs/hw/` with the status `odi`.

## License

GPL-2.0-only, see `LICENSE`. Files with another origin name it in their header.
