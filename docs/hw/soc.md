# SoC: CPU, memory, boot

RTL9602C die, sold as RTL9601D. Status words: see CLAUDE.md, section 3. All facts on
this page have the status `odi`. Source: ODI OSS, commit `6aa82124`, `docs/KERNEL.md` and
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
| UART0 | 0x18002000 | 8250 type, one register each 4 bytes, clock 200 MHz, 115200 8N1 |
| Interrupt controller | 0x18003000 | stage 2 |
| Timers | 0x18003200 | stage 2 |
| SPI flash controller | 0x18001200 | stage 2 |
