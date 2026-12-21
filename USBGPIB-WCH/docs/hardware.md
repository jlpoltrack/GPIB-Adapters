# Hardware

Schematic: `Hardware/USBGPIB-WCH.pdf`. Sources: CH32X035 datasheet V2.3 (DS) and reference manual V2.0 (RM), WCH's
CH32X035G8U-R0 evaluation board (openwch/ch32x035 `EVT/PUB`).

## Block diagram

```
USB-C J1 ── VBUS ─► 1N5819WS (D1) ─► +5V = VDD (about 4.7 V) ─► MCU, LED, ISP pull-up
  │ D+/D− ─► PC17/PC16 direct (no ESD array, no series R; 10k D+ pull-up inside)
  │ CC1/CC2 ─► 5K1 each to GND (R1/R2)
CH32X035G8U6 (U1, 48 MHz HSI, no crystal)
  ├─ DIO1-8 on PA0-PA7 (J3 lane order), controls on PB0/3/4/6/7/8/9/12 ──► GPIB plug J3 (direct, open-drain by pin mode, no drivers)
  ├─ PC3 ► status LED D2 (active high: PC3 ─ D2 ─ 1k ─ GND)
  ├─ J2 ISP jumper: +5V ─ 4k7 ─ J2 ─ D+ (fitted at power-up = ROM bootloader; the only bootloader)
  └─ PC18/PC19 SDI ─► debug header J4 (GND SWIO SWCLK − − − GND); no debug UART
```

## Pin map (QFN-28)

| Pin | Name | Net | GPIB pin | Notes |
|---|---|---|---|---|
| 1 | PC15/CC2 | spare | | PD PHY pin; CC uses external Rd |
| 2 | VDD | +5V | | 100n + 10u (C1, C2), the board's only caps |
| 3 | PC0 | spare | | |
| 4 | PC3 | LED | | high = on, sources about 2.5 mA through D2 and R4 to GND (owner: GND is free in the pour); D2 sits under J4's west end |
| 5 | PA0 | DIO1 | 1 | DIO in J3's lane order (back / front row alternating): one GPIOA read / BSHR write |
| 6 | PA1 | DIO5 | 13 | through 256-entry tables, as LANGPIB-WCH's `gpib_pins.h` |
| 7 | PA2 | DIO2 | 2 | |
| 8 | PA3 | DIO6 | 14 | |
| 9 | PA4 | DIO3 | 3 | |
| 10 | PA5 | DIO7 | 15 | |
| 11 | PA6 | DIO4 | 4 | |
| 12 | PA7 | DIO8 | 16 | |
| 13 | PB0 | EOI | 5 | |
| 14 | PB3 | REN | 17 | |
| 15 | PB4 | DAV | 6 | |
| 16 | PB1/PB5 | spare | | bonded pair inside the G8U6 (DS note 5): input only |
| 17 | PB6 | NRFD | 7 | |
| 18 | PB7 | NDAC | 8 | |
| 19 | PB8 | IFC | 9 | |
| 20 | PB9 | SRQ | 10 | |
| 21 | PB10 | spare | | was USART1 TX: dropped at routing (owner's option), see below |
| 22 | PB11 | spare | | was USART1 RX |
| 23 | PB12 | ATN | 11 | 100k (R5) to GND: `phy_connected()` |
| 24 | PC19 | SWCLK | | SDI DCK, J4 pin 3 |
| 25 | PC18 | SWIO | | SDI DIO, J4 pin 2 |
| 26 | PC16/UDM | USB_DM | | bonded to PC11 inside (DS note 4) |
| 27 | PC17/UDP | USB_DP | | bonded to PC10; high at power-up = ROM bootloader (DS note 8) |
| 28 | PC14/CC1 | spare | | |
| EP (29) | GND | GND | | the package's only ground |

Controls scored against the placement with kicad-tools `pinmap.py`; the DIO order set by the routing plan
(2026-11-29). The MCU turns so USB faces J1, which puts SDI (fixed on PC18/PC19) on the east side too.
- **DIO:** the lanes wrap round U1's north-west corner in pin order (PA0 outermost), and J3 alternates back and front
  row (DIO1, DIO5, DIO2, ...). Giving PA0-PA7 that order puts all 16 GPIB lines on F.Cu with no crossings; only the
  five front-row lanes drop to B.Cu just above J3, to pass between the back-row pads (as USBGPIB-STM32).
- **Controls** fan south-east from the south side in pad order; ATN leaves the east side above them, through R5.
- **No debug UART** (owner: optional "if too hard to route nicely"). Its pins (PB10/PB11) sit at U1's south-east
  corner between ATN, SRQ and the SDI vias: their vias left no legal path (0.25 mm hole clearance) for ATN and SRQ.
  The other USART pin sets on this package (RM AFIO_PCFR1: USART3 PB3/PB4, USART4 PB0 + PB1) are GPIB pins. J4 keeps
  its 1x7 order with pins 5 / 6 open, so the same probe cable fits.

## Design decisions

1. **VDD from VBUS through a Schottky (D1, 1N5819WS, SOD-323).** The X035 runs at 2-5.5 V, but only 3.0-5.3 V with USB on
   (DS Table 3-2), and USB-C VBUS may reach 5.5 V (vSafe5V): D1's drop keeps VDD ≈ 4.7 V. That is its main job.
   Minor: no pin is 5 V tolerant (VIN ≤ VDD + 0.3 V, DS Table 3-1), so with VDD unpowered each instrument's 3k
   terminations feed VDD through the pin clamps (about 1.4 mA per line per instrument, VDD ≈ 3 V). Plugged into a
   switched-off host, D1 keeps that off its VBUS (most host port switches block it too); unplugged from USB, the bus
   still half-powers the MCU either way. WCH's EVT also blocks VBUS (CH213, U6; 0 Ω bypass R46 not fitted).
   Bulk: only 10u + 100n at VDD (C2, C1); none on VBUS or after D1 (owner, cost: 2026-12-04). About 7u under DC bias
   at 5 V, inside USB 2.0's 10 µF attach limit.
2. **USB at 5 V needs two register settings** (RM AFIO_CTLR): `USB_PHY_V33 = 0` (the PHY's buck limits its swing to
   ≈ 3.3 V) and `UDP_PUE = 10b` (10 kΩ internal D+ pull-up for VDD = 5 V). No external pull-up or series resistors, as
   on WCH's EVT.
3. **No crystal.** The X035 has no HSE input; USB runs from the 48 MHz HSI (±0.8 % typ, DS Table 3-9), as on every
   WCH EVT board.
4. **GPIB lines straight on the pins, open-drain by pin mode, no pulls or series R.** The X035 has no open-drain
   output mode (RM 8.3.1.1): firmware drives a line as a push-pull output at 0 and releases it as a floating input
   (`firmware.md`). The ROM's serial ISP sits on PA2 TX / PA3 RX (EVT reference §5), DIO2 / DIO6 here: while the ROM
   runs, DIO2 is driven high, so firmware sends IFC and releases the bus before entering it. At VDD ≈ 4.7 V the bus sees 5 V CMOS levels
   (VIH 2.4 V / VIL 1.1 V at 5 V). PA/PB sink 100 mA at VOL ≤ 0.5 V (DS Table 3-14); limits are 40 mA per pin and
   200 mA total (DS Table 3-1). About 1.5 mA per instrument per line, so drive is not the limit on bus size
   (the F103 board's 8 mA pins were).
5. **No bootloader of our own: WCH's ROM USB/UART ISP is the only one** (owner, 2026-11-29). A jumper on J2
   (1x2 2.54 mm header, hand-fitted; replaced a button for cost, owner 2026-12-04) pulls D+ to +5V through 4k7;
   fitted while plugging in, it starts the ROM bootloader. Remove it to run the app. Firmware enters it too (`++dfu`, `!reset`, DFU_DETACH):
   write KEY1 / KEY2 (0x45670123, 0xCDEF89AB) to `FLASH_BOOT_MODEKEYR`, set `FLASH_STATR.BOOT_MODE`, software reset
   (RM §20.3). The ROM can't be overwritten, so a failed update is retried, never bricked; the app gets the whole 62 KB.
   Updates need WCH's ISP protocol (WCHISPTool or `wchisp`), not standard DFU. Fitting the jumper while running disturbs USB.
6. **Type-C sink Rd on the board (R1/R2 5k1).** The PD PHY's own pull-downs need firmware, so without external Rd a
   Type-C source never turns VBUS on. PC14/PC15 stay free.
7. **No reset pin on QFN-28.** J4 keeps LANGPIB-WCH's 1x7 order with pin 4 (NRST) open, so the same probe cable fits;
   recovery is SDI or the J2 jumper.
8. **ATN 100k pull-down (R5)** as on the other boards: with no instrument, ATN reads low.
9. **U1 EP ground through five vias** on a paste-free cross (kicad-tools `QFN-28-..._ViaCross` footprint: the stock
   paste windows cover the whole EP, so any via there would wick paste). Paste 44 % of the EP.
10. **No USB ESD array** (owner, cost: 2026-12-04; V1.0 had an SRV05-4 and its 100n). D+ / D- and VBUS rely on the
    MCU's own pin protection and D1. J2 sits where the array was, its D+ pin 1.5 mm above the D+ line (a short stub,
    harmless at 12 Mbit/s).
