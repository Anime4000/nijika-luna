# PON: GPON MAC, PLOAM, optics

**Checked on a unit up to O5**, see "First start on a unit" and "First O5". Not solved yet: the
receiver can stay without frames after a fibre was plugged in. The driver (`gpon*.c`, `i2c.c`) makes
the same writes as a recorded activation of the stock firmware against a model.
Status `odi` for all facts, if no other status is given: ODI OSS, commit `6aa82124`, files
`odi_gpon*.c` and `.h`, `odi_i2c.*`, `odi_ddm.*`, `odi_board.*`, `odi_switch_hw.h` in
`kernel/extra/drivers/net/ethernet/odi/`, `tools/regtrace/tables`, `docs/BOOT.md` and
`docs/kb`. Its unit is an ODI DFP-34X-2C2, and it reached O5 on two ISP lines. Users report O5
for sticks sold by HSGQ, hardware v08 (`docs/QUALIFICATION.md` there). The author never ran
one.

Offsets below 0x1000000 are in the switch core window (`switch.md`), physical 0x1b000000.
GPIO addresses are physical. Message formats, states and timers: ITU-T G.984.3, clauses 9 and 10.

## Safety of the line

A PON is shared. A laser that lights outside its time slot stops all ONUs of the OLT port.

- After a reset the laser is off: the line for "transmitter off" of the module is an input, and
  the module pulls it high.
- The laser is switched on only when the laser driver chip is known: ID 0x6a, a GN25L95 that
  loads its calibration by itself. With another ID, or with no answer, the laser stays off and
  the MAC is not started.
  `BOSA_LASER_UNVERIFIED=on` leaves this check out. It is for a test on a PON without other ONUs.
- An HSGQ stick had this ID with the earlier firmware of the user (rtl9601-nijika-luna, README,
  2026-11-13). There was no fibre then: neither light nor O5 were checked.
- The module has pages with the calibration of the laser. Write nothing to the module except the
  page select, byte 127 of address 0x51.
- A row that stays in the table of Alloc-IDs after a deactivation can answer a grant that
  belongs to another ONU. Remove all rows when the ONU-ID is lost.
- In state O7 the laser line goes to off. G.984.3 wants O7 to last over a restart. `GPON_KEEP_DISABLE=on` does it: the file
  `/etc/config/nijika/gpon_held` is there from the disable of the OLT to its enable, and a start with it goes to O7
  without light. Default off: after a restart the OLT has to send the message again.
- The PON starts at the end of the boot. `PON=off` in the settings keeps it off. A stop, a reboot and a
  panic switch the laser off.

## Order of the start

| Step | What | Note |
|---|---|---|
| 1 | bit 5 of 0x1800063c on | before the first write to the PON block. Without it the bus stops, and the watchdog did not end that. The start of the switch in stage 3 has it |
| 2 | 0x48 = 0x08082001 | pins 0, 13, 19 and 27 as GPIO. Without it the module does not answer on I2C |
| 3 | part i2c, then i2cen of the recorded table | before them a read gives 0 and no error |
| 4 | read the ID of the laser driver, then switch the laser on | see "Laser" |
| 5 | part gpon, then rxsd | rxsd is one write: 0x225b0 = 0xc848. Without bit 15 the receiver reports a loss of signal for ever |
| 6 | the second recorded table, `gpon_init`, 800 writes, with the serial number put in | with the reset of the MAC and the clean of its tables inside |

- The parts of steps 3 and 5 are in `kernel/tables/sdkinit.txt`, step 6 in
  `kernel/tables/gpon_init.txt`. The parts of stage 3 come before them, as in the recording.
- ODI OSS has one more recorded sequence between steps 5 and 6, the writes of the stock OMCI
  modules when they load. It turns the ONU off, so it must come before step 6. It has no
  register of the MAC. This firmware takes three writes of it, for the
  queue of OMCI ("Upstream queues"). The rest is for the bridge.
- None of these steps writes a register of the host port. A test watches that.
- **This firmware switches the laser on after step 6, not in step 4.** Step 4 only reads the ID.
  So there is no light before the MAC is ready. This order was not seen on a unit.
- Below 0x701000 the block answers at any time. From 0x701000 on it answers 0xca0eca0f until the
  start is done. This is no register content. As an alarm word it would read as four alarms.

### Reset and clean of the tables

Inside `gpon_init`, after the reset pulse (0x70000c: bit 0 on, then off):

1. Wait until bit 8 of 0x70000c is 1. Limit 20 ms.
2. Clear all rows of the four tables: GEM ports (128), flow types (128), Alloc-IDs (32),
   multicast filter (256). After a power cut they have random content.
3. Read them back. When a row is still in use, clear once more. When a row is left after
   that, ODI OSS goes on. This firmware stops, and the laser stays off.
4. Go on with the rest of the recorded table.

### What the recorded table contains

- It sets a serial number of the capture first (`RTKG` and 0x11111111) and the real one later.
  Bytes 0 to 7 of the real one go to 0x7050e4, 0x7050e8, 0x7050ec and 0x7050f0, two bytes each.
  This firmware puts the real one in both places.
- Its last writes set a burst header of the OLT of the capture and the state 3 in 0x701010. This
  firmware leaves them out: it stops after the last interrupt enable and goes to O1.
- The I2C part has reads of the module with no wait between them. This firmware leaves them out.
- It has no write to 0x27004. The closed way between the PON and the CPU stays closed.

## Laser

| Item | Value |
|---|---|
| Line "transmitter off" | GPIO 13. High is off |
| Direction | 0x18003308, bit 13, 1 is output |
| Level | 0x1800330c, bit 13 |
| Switch on | level to 0 first, then direction to output, so that the pin is never driven high |
| ID of the laser driver | address 0x51: select page 2 with byte 127, read byte 0xa0, put the page back |

- Both words are shared by all pins: change only bit 13.
- After a page change the module may not answer for a while. Read byte 127 back, up to 20 times,
  10 ms apart. Write it only when it differs: it is kept in the module.
- When the ID cannot be read, try 3 times, 200 ms apart. Another ID is an answer, no reason to
  try again.
- With the line high the receiver works: the ONU syncs, but the OLT never sees it.

## I2C to the module

Second port of the I2C block. One byte for each transaction.

| Offset | Register |
|---|---|
| 0x23008 | bus: bits 9:0 clock divider (0x13a), bits 20:14 device address. 0x0234013a for address 0x50, 0x0234413a for 0x51 |
| 0xb4 | byte to write |
| 0xbc | byte address in the device |
| 0xc4 | command: bit 0 start, bit 1 write, bit 2 busy, bit 3 no answer from the device |
| 0xcc | byte that was read, bits 7:0 |

Order: bus, byte to write (for a write), byte address, command, wait for bit 2 to clear (limit
5 ms), check bit 3, read the byte. Only one user at a time for a whole run of bytes.

Values of the module: SFF-8472, address 0x51, big-endian, internal calibration.

| Bytes | Value | Unit |
|---|---|---|
| 96, 97 | temperature, with sign | 1/256 degree C |
| 98, 99 | supply | 100 uV |
| 100, 101 | laser current | 2 uA |
| 102, 103 | light sent | 0.1 uW |
| 104, 105 | light received | 0.1 uW |
| 110, bit 1 | loss of signal, as the module sees it | - |

The two bytes of a value are two transactions, so the module can change it between them. Read the
high byte once more. When it differs, read the value again.

## EEPROM for the host

Status `odi`: ODI OSS, commit `6aa82124`, `odi_sfp_mirror.h`, measured there on boards v06 and v08. The driver is `eeprom.c`.
On the M110, `8499acd` from RAM, 2026-12-27, the memory kept all 512 bytes, and the driver turned the slave on again
after the start of the PON. Not checked: whether a host reads it. The media converter of the lab shows no EEPROM.

The SoC has an I2C slave for the edge pins of the module. It answers the host at 0x50 (A0h) and 0x51 (A2h) from a memory
of 512 bytes: A0h at 0 to 255, A2h at 256 to 511. A board v08 has the pins there. On a board v06 the host reads a
fixed EEPROM, and the slave has no effect.

| Offset | Register |
|---|---|
| 0x268 - 0x2a4 | write protection against the host, one bit for each byte |
| 0x2a8 | one byte of the memory: bit 26 start and busy, bit 25 write, bits 24:16 address, 15:8 byte to write, 7:0 byte that was read |
| 0x2ac | bit 0: the slave answers. Bits 1 and 2 are set after a reset and stay |
| 0x23018 | bit 23: the I2C pins of the edge go to the slave |
| 0x48 | bit 27 clear: pin 27 is no GPIO. The start of the PON sets it, so the driver clears it again |

Order: write all 512 bytes, read them back, protect them, then 0x2ac, 0x23018 and 0x48. Off in the other order.
**The module answers before it has its data.** On an M110, 2.7 s after the start, A0h and the limits of A2h were all 0 and the live values
from 96 on right. Read again 250 s later, all was there, with valid checksums at A0h 63 and 95 (r123, 2026-12-28). Until then the
driver gave the host those zeros at each start. Now it waits for the checksum of A0h and for the limits, 15 s at most. The checksum of A2h (95) was
not valid on this module, so it says nothing.
The driver copies A2h 96 to 119 each second. The host can write A2h 128 to 247, which nothing reads. A0h byte 93
offers no control by the host.

`/sys/module/nijika_eeprom/parameters/state`: `off`, `waiting`, `on`, `failed`.

## GPON MAC

### Interrupt

Source 8 of the interrupt controller is the switch. All of its sources come on this line.

| Offset | Register |
|---|---|
| 0x1d000 | polarity, 0 |
| 0x1d00c | enable for each source, bit 10 GPON |
| 0x1d010 | pending, same bits. Write 1 to clear |
| 0x700040 | enable in the MAC: bit 1 downstream framer, bit 5 upstream framer. Working value 0x22 |
| 0x700044 | pending in the MAC, same bits |
| 0x701000 | downstream events, **cleared by a read**: bit 0 LOS, 1 LOF, 2 FEC, 3 LOM changed, 8 request for the serial number, 9 ranging request, 10 PLOAM received |
| 0x701004 | downstream enable, same bits. Working value 0x70f |
| 0x705000 | upstream events, **cleared by a read** |
| 0x705004 | upstream enable. Working value 0xa4 |
| 0x705008 | upstream state. A read clears nothing |

- Service: 0 to 0x700040, read 0x700044, read the event word of each framer that is pending,
  work, 0x22 to 0x700040, then clear bit 10 in 0x1d010.
- The upstream event word must be read, not only the state word. Otherwise the interrupt comes
  about 16000 times a second.
- One PLOAM event can stand for more than one message: read until the queue is empty.
- No interrupt is proven for each loss of signal. Read the alarm word each 100 ms too.

### Receiver

| Offset | Register |
|---|---|
| 0x22500 | bit 5 receiver on, bit 4 bit 5 is used. The start writes 0x30, 0x10, 0x30 |
| 0x225b0 | bit 15 loss of signal works. The start writes 0x4848, then 0xc848 |
| 0x22508 | the start writes 0x3000 |

**A receiver can stay without frames for ever** after a fibre was plugged in: LOS 0, LOF 1, good
light. Seen on an M110, below. A stop and start of the PON without the start of the MAC does not
help. openwrt-rtl960xc knows such a state too and turns the receiver off and on (status `owrt`).
This firmware does, when there is light but no frame for 1 s in O1: 0x22500 off for 100 ms, next
time bit 15 of 0x225b0, in turn. The seventh try starts the whole MAC again, with the laser off
until it is ready. After six tries it waits 10 s between two. The log has the number of tries. **Not
proven on a unit yet.**

Without a pull the receiver is stable: the same M110 with image `37e18a0` ran for 100 minutes on the
lab OLT, polled 697 times. LOS and LOF were 0 each time and no try was needed. The OLT deactivated
the ONU 478 times, because OMCI has no answer yet. Each time after 12.0 s in O5, and each time the
ONU was back in O5, after 0.27 s to 1.3 s. This says nothing about the fault after a pull.
Log: `log/pulls-20261226-quiet/`.

### State and alarms

| Offset | Register |
|---|---|
| 0x701008 | alarms now: bit 0 LOS, 1 LOF, 2 FEC, 3 LOM |
| 0x701010 | bits 3:0 state 1 to 7, bits 15:8 ONU-ID. The software writes the state |
| 0x701014 | downstream setup. Written back unchanged with each new burst header |
| 0x701040 | sources of LOS: bit 0 module, bit 1 its polarity, bit 2 clock, bit 3 its polarity, bit 8 module now, bit 10 clock now. Working value 3 |
| 0x701048 | superframe counter, bits 29:0 |
| 0x705010 | bits 15:8 ONU-ID for the upstream |

No ONU-ID is 0xff in both places. Write the ONU-ID before the state.

### PLOAM messages

12 bytes: ONU-ID, type, 10 bytes of content. Six words of 16 bits, first byte in bits 15:8. The
MAC makes and checks the CRC.

| Offset | Register |
|---|---|
| 0x701080 | downstream queue: bit 0 take a message off, bit 4 full, bit 5 empty |
| 0x7010a0 + 4n | downstream message, n 0 to 5 |
| 0x7050c0 | upstream queue: bit 0 send, bit 4 urgent full, bit 5 urgent empty, bit 6 normal full, bit 7 normal empty, bits 10:8 slot |
| 0x7050e0 + 4n | upstream message, n 0 to 5 |
| 0x705100 | upstream setup. The recorded start writes 3. In the capture of a ranging bit 4 goes off and on (0x3, 0x13), which empties the queue |

- Receive: check empty, read six words, write 0 and then 1 to 0x701080. After that read the empty
  bit twice: the first read can be old.
- Send: slot with bit 0 clear, wait while the urgent queue is full (limit 1 ms), six words, slot
  with bit 0 set. Slot 1 is for all messages of the software.
- **The MAC sends three messages by itself**, from slots that are filled at the start: slot 5
  Dying_Gasp, slot 6 Serial_Number_ONU, slot 7 No_Message. The software never sends the serial
  number. A new serial number means: fill slot 6 again, only in state O1.

### Burst and delay

| Offset | Register |
|---|---|
| 0x705040 | shortest answer time, bits 15:7 used below. Value 0x9132 |
| 0x705044 | delay: bits 26:24 whole frames, bits 17:0 bits in the frame |
| 0x70504c | time margins of the laser, on bits 13:8, off bits 5:0. Value 0x2028 |
| 0x705054 | burst header: bits 7:0 length in bytes, bits 11:8 repeat, value 8 |
| 0x705080 + 4n | burst header, n 0 to 8 the pattern byte, n 9 to 11 the delimiter |

- Delay: the total is the delay of the OLT in bits plus 128 times bits 15:7 of 0x705040. An
  upstream frame has 155520 bits. The whole frames go to bits 26:24, the rest to bits 17:0.
  The added part is 37120 bits.
- Before ranging, the same with the pre-assigned delay of Upstream_Overhead (256 bits for each
  step), or with 0.
- The frame part is proven for one fibre length only. **To be watched on the lab OLT.**
- Header length: 12 bytes, until the OLT sends Extended_Burst_Length in O3. Then: its count for
  the state (before or after ranging), plus the guard and type 1 and 2 bits in bytes, plus 3, at
  most 128.

### Tables for GEM ports and Alloc-IDs

| Item | GEM ports | Alloc-IDs |
|---|---|---|
| Control | 0x701100, row bits 6:0 | 0x7010c0, row bits 4:0 |
| Value to write, bits 11:0 | 0x701104 | 0x7010c4 |
| Value that was read | 0x70110c | 0x7010cc |

- Control word of both: bits 9:8 operation (1 write, 2 read, 3 clear), bit 13 row in use, bit 14
  done, bit 15 start. Write it with bit 15 clear, then with bit 15 set, then wait for bit 14
  (limit 1 ms).
- The multicast filter works the same way: control 0x704084, row bits 7:0, read 0x704090.
- 0x701400 + 4 x row: type of the GEM port. Bit 0 multicast, 1 Ethernet, 2 OMCI, 4 decrypt.
- 0x706400 + 4 x flow: GEM port of an upstream flow, bits 11:0.
- 0xf02144 bit 0: the queue of the OMCI flow may send.
- Fixed rows: GEM port row 64 is the OMCI channel, Alloc-ID row 16 is the ONU-ID. Other Alloc-IDs
  go to the free rows from 0 on.

### Upstream queues

65 queues. T-CONTs 0 to 7 share the queues 0 to 31, 8 to 15 the queues 32 to 63. OMCI has T-CONT 16
with queue 64 and flow 64.

| Offset | Register |
|---|---|
| 0xf020e4 | empty a queue: queue x 8, bit 2, bit 1 start. Bit 0 is 1 while it runs |
| 0xf0213c + 4 x n | flow on, 1 bit each |
| 0xf023a0 + 4 x T-CONT | its queues, 1 bit each, counted in its group |
| 0xf023e4 | T-CONT on, 1 bit each |

- The start of the switch leaves T-CONT 16 off and without a queue. The recorded sequence of the
  OMCI modules has 534 writes to this block, and all but three give the value that is there
  already: 0xf023e4 = 0x10000, 0xf020e4 = 0x206, 0xf023e0 = 1. This firmware does these three before
  the start of the MAC.
- `observed` without them, image `61d37d0` on an M110: the OLT asks, `omcid` answers, the network
  device takes each answer, and the OLT asks the same again until it gives up after 12 s.

### Keys

Two places for a 128-bit key: in use and next.

| Offset | Register |
|---|---|
| 0x703010 | bit 15 arm, bit 14 set when the key goes to the place in use, clear for the next one |
| 0x703014 | superframe at which the next key is used, bits 29:0 |
| 0x703020 | bits 2:0 word, bit 14 done, bit 15 start |
| 0x703024 | 16 bits of the key |

- Write 0x703010 without and then with bit 15. For each of the 8 words: value, word number, word
  number with bit 15, wait for done.
- A new key replaces one that waits. Then move the old switch time to a superframe that is past.

### Counters

43 counters, **each cleared by a read**. So only one place in the driver may read them, once a
second, and it keeps 64-bit sums.

| Place | Content |
|---|---|
| 0x701180 to 0x7011c8 | downstream: errors, FEC, PLOAM, bandwidth map, GEM. 0x701180 is the BIP count for the REI message |
| 0x7011bc | idle GEM frames of 5 bytes, all ONUs. With the superframe counter it gives the load of the PON. `verified`, see below |
| 0x704064 number, 0x704068 value | downstream GEM, 0 to 6. 6 is OMCI |
| 0x705140 number, 0x705148 value | upstream, 0 to 4: bursts and PLOAM, reports and GEM frames, PLOAM of the software, PLOAM of the MAC, bytes |

Load of the PON, `verified` on the M110, `8499acd` started from RAM, 2026-12-27: 200,888 UDP packets of 1428 bytes to the
PPPoE address are 293.9 MB on the fibre with PPPoE, Ethernet, VLAN, FCS and GEM header. `38880 - 5 x idle / frames`
gave the same 293.9 MB, after 40 bytes for each frame that an empty PON has too. No FEC on this PON, so the 2448 bytes
for FEC are not checked.

## States

As in G.984.3, table 10-1. What this chip or ODI OSS adds:

| Item | Value |
|---|---|
| TO1, for O3 and O4 together | 10 s, not started again between them |
| TO2, for O6 | 100 ms |
| Entry to O5 | stop TO1, set the delay, empty the upstream queue, set the state, 0x11018 = 0x7ef and 0x11010 = 3 (frame length of the PON port) |
| Leaving O5 | 0x11018 = 0, so that the switch sends nothing to the PON |
| Loss of signal in O5 | O6, then O1 after TO2, then O2 when the light is back |
| Password | 3 copies. 10 bytes |
| Key | a new random key for each request, 2 parts, sent 3 times in turn |
| REI | period from the OLT: frames of 125 us. 80000 frames are 10 s |
| Acknowledge | for Configure_Port-ID, Encrypted_Port-ID, Assign_Alloc-ID, BER_Interval and Key_Switching_Time. Not for Assign_Alloc-ID of type 2 |

- The OLT sends most messages three times. A copy may not change anything, but is acknowledged.
- Use a directed message only in O4 to O6 and only with the own ONU-ID.
- No log line to the serial console while the interrupt is served: a line takes about 10 ms, and
  the answer to the OLT would be late.

## What stage 4 does and does not show

- PLOAM needs no way from the PON to the CPU port. That way stays closed in stage 4.
- O5 needs no OMCI. Without an OMCI answer an OLT can turn the ONU off again after some time.
  With stage 4 alone, O5 that ends with a message of the OLT is not a fault of the MAC.
- There is no data path yet: that is stage 5.

## First start on a unit

M110 of the user in a media converter at 2.5G, image `bf908fc` in slot 0, no fibre, 2026-12-26.
Started and stopped by `/sys/module/nijika_gpon/parameters/on`.

| Item | Result |
|---|---|
| After the boot, not started yet | PON off, no interrupt. The values of the module were not read before the first start |
| ID of the laser driver | 0x6a, page of the module put back |
| Reset of the MAC, clean of the tables | complete. All tables were empty already: this was no start after a power cut |
| State | O2, then at once O1 with LOS and LOF, for 31 s. One interrupt in all |
| Light sent, laser current | 0 in each reading, also with the laser line on |
| Supply | 3.21 V with the laser line on, 3.23 V with it off |
| Temperature of the module | 70.5 degrees C at the first reading, 76.2 after 31 s with the line on, 73.2 one second after the stop |
| Stop, second start, second stop | good |
| Host port in that time | 300 pings, none missing, no write to the host SerDes |
| Reboot with the PON on | no hang, back in slot 1 |

- With it, these are `verified` on this unit: the I2C block and its pins, the ID of the laser
  driver, bytes 96 to 105 as plausible values, the reset bits of 0x70000c, the control words of the
  tables, and 0x701008 with LOS and LOF.
- The supply and the temperature follow the laser line, so GPIO 13 is the right line.
- With a fan on the stick, from 2026-12-27 on: 27 to 29 degrees C. Later that day the tape under the
  heatsink of the SoC was replaced with PTM7950: 28.8 a minute after a start, the same. This sensor is in
  the optics, not in the SoC. All values before are without one.
- 76 degrees C is hot for a module. Whether it is normal for this stick in the converter is open.

## First O5

The same M110, image `bf908fc` in slot 0, started after a power cut, on a lab OLT with fibre and
attenuator, 2026-12-26. The OLT software shows the ONU in the state "Omci".

| Item | Result |
|---|---|
| Start after a power cut | 128 GEM ports, 32 Alloc-IDs and 256 groups in the tables, all random, all cleared at the first pass |
| Light received | -7.7 dBm at first: the PON was stopped by the limit of the test. -12.4 dBm with more attenuation |
| Light sent | +2.6 dBm in O5, 0 before O3. Laser current 11.9 mA |
| Time from the start to O5 | 0.7 s |
| Delay | 97335 to 97464 bits, 0 whole frames |
| Errors in 40 s | none: BIP, PLOAM, bandwidth map, GEM |
| End of O5 | Deactivate_ONU-ID after 12.0 s, each time. 16 OMCI messages in 40 s had no answer. Back in O5 after 0.3 to 1.3 s |
| First pull of the fibre | O6, O1 after 100 ms. Back in O5 4.0 s after the first frame |
| Second pull | O6, O1. **Light back at -12.2 dBm, but no frame for more than 2 minutes** |
| Module | 62 to 69 degrees C |

- So `verified` on this unit: laser on after the start of the MAC, O5 without the sequence of the
  OMCI modules, the delay with 0 whole frames, the PLOAM queues, the interrupt.
- A shorter or longer fibre was not tried. The part of the delay with whole frames is still open.

## Nine pulls of the fibre

The same M110 and lab OLT, image `37e18a0`, 2026-12-26. Dark for 5 to 17 s each time. Logs:
`log/pulls2-20261226/`, `log/pulls2-all.txt`.

| Item | Result |
|---|---|
| Plugged in with good light, 6 times | O5 each time, 0.25, 0.39, 1.04, 1.07, 1.64 and 4.2 s after the light |
| Plugged in with weak light, 3 times | O3, no Assign_ONU-ID, no O5 until the next pull 7 to 20 s later. Received light -26.8 to -28.5 dBm, not -12 dBm: the plug was probably not fully in. TO1 ended O3 once after 10 s and the ONU tried again |
| Receiver without frames | not once in nine. The recovery was not needed, so it is still not proven |
| Host port in `auto`, mode 4 | no write to the host SerDes and no change of mode: 2 writes in total, both from the boot |

- While the plug moves, O1 and O2 change up to 40 times in 0.5 s. This ends by itself.

## Use

| File | Content |
|---|---|
| `/sys/module/nijika_gpon/parameters/on` | 1 starts, 0 stops the PON |
| `serial`, `password` there | for writing only, while the PON is off. 4 letters and 8 hex digits. Password: 1 to 10 characters, 20 hex digits, or 0x and hex digits |
| `/proc/nijika_pon` | state, laser, LOS, LOF, ONU-ID, delay, Alloc-IDs, number of messages |
| `/proc/nijika_optics` | values of the module |
| `/proc/nijika_pon_counters` | sums of the counters |
| `/proc/nijika_pon_ploam` | the last 64 messages. The same one again in the same stay in a state is counted. The key and the password are not shown |

Keys in `/etc/config/nijika/settings`: `PON` (`on`, default off), `GPON_SN`, `GPON_PLOAM_PASSWD`, and for a start of the unit
with `on`, all off by default:

| Key | Parameter | Meaning |
|---|---|---|
| `BOSA_LASER_UNVERIFIED` | `laser_unverified` | the laser goes on with a laser driver other than the GN25L95, or with none that answers |
| `GPON_KEEP_DISABLE` | `keep_disable`, `held` | O7 lasts over a restart |
| `GPON_DYING_GASP` | `dying_gasp` | Dying_Gasp (G.984.3 9.2.4.3) three times before a reboot, in O4 and O5. Not at a power cut |
| `GPON_MCAST_DROP` | `mcast_drop` | bit 0 of 0x704080 to 0 (status `odi`): the filter passes only listed groups, and its table is empty. Unicast and broadcast have bits of their own |

Tested with the register model only, not on a unit.

Without `GPON_SN` and `GPON_PLOAM_PASSWD` the values of the stock firmware on the unit are used. The files in `/proc`
are for root only: the state has the serial number, and so has one message of the list.

## Open, to check on a unit

| Question | How |
|---|---|
| Laser is off before the start and after a reset by the watchdog | GPIO direction and level, or a light meter |
| Temperature of the module | the same stick and converter with the stock firmware, and the limits in the module |
| Receiver without frames after a fibre was plugged in | seen after 1 of 2 pulls, then not in 9 more. The next time: does the recovery help, and which of the tries. The log line has the number |
| Start after a power cut | reset complete, tables clean, O5, 20 times. openwrt-rtl960xc reports a lost start of its PON SerDes on about 40 percent of cold boots |
| Delay with another fibre length | O5 with a short and a long fibre |
| 0x01106c, routing engine | stays off (`switch.md`) |
