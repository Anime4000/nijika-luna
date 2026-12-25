# Board: clone of the V2802RH (ONT box, 2.5G copper)

A DIY board with the RTL9601D, one 2.5G port and one 1G port. According to the user it is a
clone of the V2802RH, made by a Chinese team. It is a board of its own: it is not shown that
it is wired like the Z110 or like an original V2802RH.

**Nothing on this page was checked on a unit.** All facts have the status `schematic`: read in
the design files of the board (EasyEDA project of 2025-01-08, its PCB netlist, and the parts
list). The status is used on this page only. No driver write uses such a fact before a read on
a unit confirms it. The design files are not part of this repository.

## Parts

| Part | Type | Note |
|---|---|---|
| SoC | RTL9601D, QFN88 | DDR2 RAM and the 1.05 V and 1.8 V supplies are inside. RAM size is not given |
| Flash | ZB25VQ32B, SPI NOR, SO-8 wide | **4 MB**, see "Flash" |
| 2.5G PHY | RTL8221B in the schematic, RTL8226B in the parts list | read the PHY ID to know |
| Laser driver and receiver | GN25L95 | on I2C |
| EEPROM | AT24C08, 1 KB | on a second I2C bus, behind the GN25L95 |
| Optics | BOSA for 2.5G GPON | part number not given |
| Input | 12 V, DC jack or USB-C | 12 V to 3.3 V, and 12 V to 0.95 V for the PHY |

## SoC pins

| Pin | GPIO | Net | Function |
|---|---|---|---|
| 83 | 5 | MDC | 2.5G PHY management clock |
| 85 | 10 | MDIO | 2.5G PHY management data, 1.5 kOhm to 3.3 V |
| 73 | 27 | PHY reset | active low, 4.7 kOhm to 3.3 V, so the PHY runs by default |
| 70 | 31 | SDA | I2C port 1, GN25L95 |
| 71 | 30 | SCL | I2C port 1, GN25L95. No pull-up on the board: a note says that the SoC has them |
| 65 | 13 | TX disable | 4.7 kOhm to 3.3 V, so the laser is off until the pin is driven low |
| 66 | 14 | TX signal detect | from the GN25L95 |
| 68 | 36 | TX fault | from the GN25L95, 4.7 kOhm to 3.3 V |
| 48 | - | receive signal detect | from the GN25L95, 4.7 kOhm to 3.3 V |
| 44 | - | burst enable | to the GN25L95, 10 kOhm to ground |
| 67 | 0 | laser supply switch | no function as fitted, see "Optics" |
| 28 | 19 | button | also pin 7 of the flash, see "Button" |
| 24, 25 | 18, 44 | UART0 TXD, RXD | header H1 |
| 13 | - | power fail input | input voltage x 10/78, 1.54 V at 12 V |

GPIO5 and GPIO10 are JTAG pins (TDO and reset) in the pin names of the SoC, and no MDIO function
is named there. It is open whether the hardware MDIO controller reaches them or whether they
must be driven as GPIO.

## LEDs

All are active low: 3.3 V, 470 Ohm, LED, pin.

| LED | GPIO | Label |
|---|---|---|
| LED6, green | 41 | power |
| LED7, green | 35 | PON link |
| LED8, green | 40 | 1G port |
| LED10, red | 26 | LOS |
| LED9, green | none | 2.5G port, driven by LED0 of the PHY |

## Header H1 (UART, 3.3 V)

| Pin | 1 | 2 | 3 | 4 |
|---|---|---|---|---|
| Signal | 3.3 V | ground | TXD of the SoC | RXD of the SoC |

## Button

The button pulls GPIO19 to ground. The same net is pin 7 of the flash (HOLD or RESET), with 10 kOhm
to 3.3 V and 100 nF to ground. The resistor between button and net (R105) is 220 Ohm in the parts
list and not fitted in the PCB file. With it fitted, a press can stop or reset the flash while the system
reads it. So the button cannot be treated as a normal input before this was tested.

## Ethernet

| Port | Path |
|---|---|
| RJ4, 2.5G | SoC host SerDes (pins 32, 33, 35, 36), 100 nF each, PHY, RJ45 |
| RJ5, 1G | internal PHY of the SoC (pins 3 to 11), RJ45 |

- The PHY has the MDIO address 7 (three straps to 3.3 V).
- The interrupt output of the PHY is not connected to the SoC: the driver must poll the link.
- Both option straps of the PHY (CFG_OPT0 and CFG_OPT1) are low. The SerDes mode after
  reset is not known from this.
- The PHY has its own 25 MHz crystal and gives no clock to the SoC.
- **The two RJ45 ports have no transformer.** Each line has a 100 nF capacitor of 50 V and a
  common mode choke. The page with the name "Transformer" has only these parts.

## Optics

- The GN25L95 is on I2C port 1. The EEPROM is on the bus of the GN25L95 and
  not on the bus of the SoC. Its address pins are low and its write protection is off. It is
  probably the place of the calibration data. Read and save it before any write to the
  GN25L95.
- The receiver has no high voltage supply. The bias pin of the BOSA goes to the RSSI input of
  the GN25L95 only, and the APD control output is open. So there is no APD voltage to
  set, and the receiver is probably a PIN type.
- The laser supply is always on: a 0 Ohm part (CFB3) bridges the switch, and the gate resistor
  (CR302) is not fitted. The laser is controlled by TX disable and burst enable only.

## Flash

The flash has 4 MB. The table in `flash.md` needs 8 MB: 512 KB for U-Boot, environment and
settings, and 3840 KB for each slot. One slot alone ends at 4352 KB, more than 4096 KB. So
this firmware does not fit the board as designed, not even with one slot. An 8 MB SPI NOR in the
same package and pinout is needed. The unit in `flash.md` has the ID C22017.

## Straps

| Strap | Fitted | Meaning in the schematic |
|---|---|---|
| BTUP_TYP, pin 15 | 1 kOhm to ground | 0: SPI NOR. 1: SPI NAND |
| EN_VDDLSWR, pin 16 | 1 kOhm to 3.3 V | 1: internal 1.05 V supply on |
| SPIF4BEN, pin 26 (flash clock) | not clear | 0: 3-byte address. 1: 4-byte address. Default 1 |
| DDR_TYPE, EN_CPU, pins 81 and 82 | open | - |

SPIF4BEN: the PCB file has 1 kOhm to ground (R11), the parts list says not fitted, and a note
in the schematic says open. Open means 4-byte addresses, which does not fit a 4 MB
or 8 MB flash. Clear this before a board is made: the wrong value can stop the boot.

## Open

| Item | How to find it |
|---|---|
| RAM size | boot log of a finished board |
| U-Boot and stock firmware for this board | flash dump of a finished board |
| PHY type | PHY ID over MDIO at address 7 |
| SerDes mode between SoC and PHY | registers of `host-serdes.md` on a running board |
| BOSA type and calibration method | the maker of the board |
| Same wiring as the Z110 or an original V2802RH | compare with a unit |
