# SoC: CPU, memory, boot

**Checked on a unit.** M110 of the user, image `644c677`, 2026-12-25, `tools/boot-test.py`: 20
boots of 20 from the U-Boot prompt, each after a reset by software, each with all services, the
settings partition and the watchdog. Over 300.4 s the log clock was off by -1 ppm and the uptime
by +10 ppm against the PC. The facts that the kernel uses for this have the status `verified`:
PRId, start sequence, cache operations, interrupt routing, timer 0 and 1, UART0, watchdog with
the reset by software, and SLEEP. Not covered: a start after a power cut (one was seen, not
counted), and the DMA functions of the cache code, which no driver uses yet.

RTL9602C die, sold as RTL9601D. Status words: see CLAUDE.md, section 3. The other
facts on this page have the status `odi`. Source: ODI OSS, commit `6aa82124`, `docs/KERNEL.md` and
`kernel/extra/arch/mips/`. Its unit is an ODI DFP-34X-2C2, not an M110.

## CPU

| Item | Value |
|---|---|
| Core | Lexra RLX5281, big-endian, no FPU |
| PRId | 0x0000dc02 (company 0, implementation 0xdc) |
| Exception model | R3000: KU/IE stack in Status, return with `rfe`, not `eret` |
| TLB | 64 entries, R3000 format, 6-bit ASID, 4 KB pages |
| Atomics | `ll`, `sc`, `sync` run |
| Not there | CP0 Count and Compare, a working `rdhwr $29` (so no TLS), the instructions on the deny list of `isa-audit` |
| Conditional traps | `teq`, `tne` and the others trap. A kernel for this CPU must not use them for `BUG_ON()` |
| Caches | 32-byte lines, controlled by a Lexra CP0 register, not by the R3000 method. The instruction cache does not see data writes |

Mainline knows only the R2000 and R3000 numbers in its R3000 probe. With an unknown number
it stops before any console works, so stage 2 needs an entry for 0xdc.

## Memory

| Physical range | Use |
|---|---|
| 0x00000000 - 0x01ffffff | RAM, 32 MB |
| 0x016ff000 - 0x017fffff | packet buffer of the PON, downstream: 1 MB and one 4 KB page before it. Not for the kernel |
| 0x01eff000 - 0x01ffffff | packet buffer of the PON, upstream: same size. Not for the kernel |

## Boot

- U-Boot starts the kernel with `bootm` on a uImage. The load address is 0x80000000. The
  entry address is the kernel entry symbol, which is not at the load address in Linux 6.18.
- The first 0x400 bytes of the image are empty, because the exception vectors go there.
- The kernel arguments come as argc in `a0` and argv in `a1`. They are made for each boot
  slot: `root=31:5` is slot 0, `root=31:7` is slot 1, and `mtdparts=` has the partitions.
- The loader leaves the receive DMA of the CPU port on. It writes to RAM until it is
  stopped: 0 to 0x18013434 and 0x18013438 (physical). To be done before the first page is
  given out.

## Fixed blocks

| Block | Physical address | Note |
|---|---|---|
| UART0 | 0x18002000 | 8250 type, one register each 4 bytes, clock 200 MHz, 115200 8N1. Access below |
| Interrupt controller | 0x18003000 | below |
| Timers | 0x18003200 | below |
| Watchdog | 0x18003260 | below |
| SPI flash controller | 0x18001200 | `flash.md` |

The bus clock of UART and timers is 200 MHz.

Each UART register is one byte in bits 31:24 of its word, so it is read and written as a
byte at the word address. Status `verified` by the earlier firmware of the user on an HSGQ
stick, 2026-11-13 (rtl9601-nijika-luna, `patches/odi-oss/0001`). The board file of ODI OSS
writes 32-bit words. On an HSGQ stick that gives no readable output.

## Caches

| Item | Value |
|---|---|
| Data cache | 32 KB, lines of 32 bytes, write-back, not coherent with DMA |
| Instruction cache | 64 KB, lines of 32 bytes. The indexing is not known |
| Whole cache | CP0 register 20. Write 0, then the operation bits |
| Lines | `cache` instruction with an address |

| Bit of CP0 register 20 | Operation |
|---|---|
| 0x001 | data cache: invalidate |
| 0x002 | instruction cache: invalidate |
| 0x100 | data cache: write back. Not tried by ODI OSS |
| 0x200 | data cache: write back and invalidate |
| 0x020, 0x800 | switch off the two on-chip memory banks, in select 0 and select 1 |

| `cache` operation | Effect |
|---|---|
| 0x11 | data line: invalidate |
| 0x15 | data line: write back and invalidate |
| 0x1b | data line: write back, instruction line: invalidate |

- Register 20 works only with the coprocessor 3 bit (31) set in Status. Without it a write
  has no effect and gives no error.
- At the kernel entry, in this order: the coprocessor 3 bit, both memory banks off, both
  caches reset. The on-chip banks would else cover normal RAM.
- A page with new code needs the whole instruction cache invalidated, after a `sync`.
- `sync` empties the write buffer. A Linux kernel for the R3000 does not issue it by itself.
- Idle: the instruction word 0x42000038 stops the CPU until the next interrupt.

## Interrupt controller, 0x18003000

| Offset | Register |
|---|---|
| 0x00, 0x04 | enable, sources 0 - 31 and 32 - 63 |
| 0x08, 0x0c | pending, same layout |
| 0x10 - 0x28 | routing, 4 bits for each source: the CPU line 2 - 7 |

| Source | Block |
|---|---|
| 12, 31 | sums of the second bank. They must be enabled, or no source from 32 up reaches the CPU. No handler of their own |
| 43 | timer 0 |
| 49 | UART0 |

Routing as read from a unit: all sources on line 2, UART0 on line 3, timer 0 on line 7.

## Timers, 0x18003200

One block of 16 bytes for each timer.

| Offset | Register |
|---|---|
| 0x0 | end value, 28 bits |
| 0x4 | counter, 28 bits |
| 0x8 | control: bit 28 on, bit 24 periodic, bits 15:0 divider of the bus clock |
| 0xc | interrupt: bit 20 enable, bit 16 pending, write 1 to clear |

- Write the control register as a whole. After a stop its divider can be 0, and then the
  counter does not move.
- A write that clears the pending bit must keep the enable bit.
- Without the periodic bit, a timer counts to the end value once and stops.
- Timer 0 is the tick. Timer 1 with divider 64 is the clock: 3.125 MHz, 320 ns for one step,
  it wraps after 85.9 s.

## Watchdog, 0x18003260

| Offset | Register |
|---|---|
| 0x0 | kick: set bit 31 in the value that is there |
| 0x8 | control: bit 31 on, bits 30:29 divider, bits 26:22 first timeout, bits 19:15 second, bits 1:0 reset mode |

- U-Boot writes 0xe7c00000 before a trial boot: the reset comes 41.6 s after the last kick.
  Before a boot of the committed slot it leaves the watchdog off.
- Control 0x80000000 and a kick reset the unit after about 0.33 s. There is no other
  software reset.
