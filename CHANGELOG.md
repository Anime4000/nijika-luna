# Changelog

## Unreleased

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
