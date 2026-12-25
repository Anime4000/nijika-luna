# Size

Measured on 2026-12-25 with Linux 6.18.71, nijika-toolchain 1.

| Part | Size | Partition | Free |
|---|---|---|---|
| uImage | 1,010,982 | 1,359,872 | 348,890 |
| rootfs | 405,504 | 2,572,288 | 2,166,784 |

- The kernel has no board drivers yet: no flash, NIC, switch, GPON, L34 and watchdog.
- Programs before the compression: busybox 676,428, dropbear 538,196.

## Kernel options

`tools/kernel-size.sh <name> <option...>`, difference to the uImage above:

| Change | uImage | Difference |
|---|---|---|
| `IPV6` | 1,108,210 | +97,223 |
| `PPP`, `PPPOE`, `IP_ADVANCED_ROUTER`, `IP_MULTIPLE_TABLES` | 1,025,236 | +14,249 |
| Half-Bridge: both, `IPV6_MULTIPLE_TABLES`, and nftables for IPv4 and IPv6 for the MSS rule | 1,184,173 | +173,186 |
| `IKCONFIG`, `IKCONFIG_PROC` | 1,021,101 | +10,114 |
| without `-fno-schedule-insns2` | 1,068,873 | +57,886 |

- The base for the differences is 1,010,987: the script sets no fixed date.
- With all of the Half-Bridge on, 175,699 bytes are free for the board drivers.
- `-fno-schedule-insns2` makes the kernel smaller: the code before the compression has nearly
  the same size (3,252,804 and 3,252,868), but it compresses better.
