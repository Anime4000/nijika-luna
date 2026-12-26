# Size

Measured on 2026-12-25 with Linux 6.18.71, nijika-toolchain 1.

| State | uImage | Free |
|---|---|---|
| Stage 1, no board drivers | 1,010,982 | 348,890 |
| Stage 2: cache, interrupts, timers, flash, watchdog, early console | 1,025,778 | 334,094 |
| Stage 3: switch with its table, host port, network device | 1,036,230 | 323,642 |
| Stage 4: GPON MAC, PLOAM, optics | 1,045,600 | 314,272 |
| Stage 5: device for OMCI | 1,046,302 | 313,570 |
| Stage 5: bridge | 1,049,671 | 310,201 |
| Stage 6: `pon0`, PPP, PPPoE, policy routing, iptables | 1,075,841 | 284,031 |
| Stage 7: routing engine | 1,078,569 | 281,303 |

The rest of this page is stage 1.

| Part | Size | Partition | Free |
|---|---|---|---|
| uImage | 1,010,982 | 1,359,872 | 348,890 |
| rootfs | 405,504 | 2,572,288 | 2,166,784 |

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
- With all of the Half-Bridge on, 175,699 bytes are free for all board drivers. Those of stage 2 use about 15,000 of them.
- `-fno-schedule-insns2` makes the kernel smaller: the code before the compression has nearly
  the same size (3,252,804 and 3,252,868), but it compresses better.
