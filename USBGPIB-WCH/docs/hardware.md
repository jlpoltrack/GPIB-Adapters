# Hardware

Schematic: `Hardware/USBGPIB-WCH.pdf`. Sources: CH32X035 datasheet V2.3 (DS) and reference manual V2.0 (RM), WCH's
CH32X035G8U-R0 evaluation board (openwch/ch32x035 `EVT/PUB`).

## Block diagram

```
USB-C J1 ── VBUS ─► B5819W (D1) ─► +5V = VDD (about 4.7 V) ─► MCU, LED, ISP pull-up
  │ D+/D− ─► ESD (U2 SRV05-4) ─► PC17/PC16 direct (no series R; 10k D+ pull-up inside)
  │ CC1/CC2 ─► 5K1 each to GND (R1/R2)
CH32X035G8U6 (U1, 48 MHz HSI, no crystal)
  ├─ DIO1-8 on PA0-PA7 (DIO4/5 swapped), controls on PB0/3/4/6/7/8/9/12 ──► GPIB plug J3 (direct, open-drain, no drivers)
  ├─ PC3 ► status LED D2 (active low, 1k from +5V)
  ├─ SW1 ISP: +5V ─ 4k7 ─ SW1 ─ D+ (ROM bootloader at power-up; the only bootloader)
  └─ PC18/PC19 SDI + PB10/PB11 USART1 ─► debug header J4 (GND SWIO SWCLK − RX TX GND)
```

## Pin map (QFN-28)

| Pin | Name | Net | GPIB pin | Notes |
|---|---|---|---|---|
| 1 | PC15/CC2 | spare | | PD PHY pin; CC uses external Rd |
| 2 | VDD | +5V | | 100n + 10u (C4, C5); 10u (C3) at D1 |
| 3 | PC0 | spare | | |
| 4 | PC3 | LED_N | | sinks the LED current (about 2 mA; PC sinks 32 mA); D2 sits straight above |
| 5–7 | PA0–PA2 | DIO1–DIO3 | 1–3 | |
| 8 | PA3 | DIO5 | 13 | DIO4 / DIO5 swapped for routing: one GPIOA read / BSHR write through a 256-entry table, as LANGPIB-WCH |
| 9 | PA4 | DIO4 | 4 | |
| 10–12 | PA5–PA7 | DIO6–DIO8 | 14–16 | |
| 13 | PB0 | EOI | 5 | |
| 14 | PB3 | REN | 17 | |
| 15 | PB4 | DAV | 6 | |
| 16 | PB1/PB5 | spare | | bonded pair inside the G8U6 (DS note 5): input only |
| 17 | PB6 | NRFD | 7 | |
| 18 | PB7 | NDAC | 8 | |
| 19 | PB8 | IFC | 9 | |
| 20 | PB9 | SRQ | 10 | |
| 21 | PB10 | UART_TX | | USART1 TX, J4 pin 6 |
| 22 | PB11 | UART_RX | | USART1 RX, J4 pin 5 |
| 23 | PB12 | ATN | 11 | 100k (R5) to GND: `phy_connected()` |
| 24 | PC19 | SWCLK | | SDI DCK, J4 pin 3 |
| 25 | PC18 | SWIO | | SDI DIO, J4 pin 2 |
| 26 | PC16/UDM | USB_DM | | bonded to PC11 inside (DS note 4) |
| 27 | PC17/UDP | USB_DP | | bonded to PC10; high at power-up = ROM bootloader (DS note 8) |
| 28 | PC14/CC1 | spare | | |
| EP (29) | GND | GND | | the package's only ground |

Scored against the placement with kicad-tools `pinmap.py` (2026-11-29). The MCU turns so USB faces the ESD chip;
SDI (fixed on PC18/PC19) and USART1 then share its east side and reach J4 on B.Cu. Free choices: DIO in any order on
PA0-PA7 (the only PA pins on QFN-28), controls on any PB pin that can drive. The GPIB lines went from 10 crossing pairs
(REN in six of them) and 3 wraps to 1 crossing (DIO8 / EOI, which J3's layer change takes) and 3 wraps (DIO1-3 leave the north
side, unavoidable with USB east). USART alternatives on this package (RM AFIO_PCFR1): USART3 PB3/PB4, USART4 TX PB0
with RX on the input-only PB1; neither shortened the J4 run, and dropping the UART scored the same.

## Design decisions

1. **VDD from VBUS through a Schottky (D1, B5819W).** The X035 runs at 2-5.5 V, but only 3.0-5.3 V with USB on
   (DS Table 3-2), and USB-C VBUS may reach 5.5 V. The pins are not 5 V tolerant (VIN ≤ VDD + 0.3 V, DS Table 3-1):
   with the adapter unplugged from USB and plugged into a live bus, each instrument's 3k terminations feed VDD through
   the clamps (about 1.4 mA per line per instrument). D1 keeps that off the host's VBUS. VDD ≈ 4.7 V.
   Bulk: 10u on VBUS ahead of D1 (C2), 10u after it (C3), 10u + 100n at VDD (C5, C4) (owner, 2026-11-29). That is 30u
   nominal (about 20u under DC bias at 5 V) charged at attach, above USB 2.0's 10 µF attach limit; hosts tolerate it
   in practice. If a hub or host trips on inrush, C2 is the one to drop.
2. **USB at 5 V needs two register settings** (RM AFIO_CTLR): `USB_PHY_V33 = 0` (the PHY's buck limits its swing to
   ≈ 3.3 V) and `UDP_PUE = 10b` (10 kΩ internal D+ pull-up for VDD = 5 V). No external pull-up or series resistors, as
   on WCH's EVT.
3. **No crystal.** The X035 has no HSE input; USB runs from the 48 MHz HSI (±0.8 % typ, DS Table 3-9), as on every
   WCH EVT board.
4. **GPIB lines straight on the pins, open-drain, no pulls or series R.** At VDD ≈ 4.7 V the bus sees 5 V CMOS levels
   (VIH 2.4 V / VIL 1.1 V at 5 V). PA/PB sink 100 mA at VOL ≤ 0.5 V (DS Table 3-14); limits are 40 mA per pin and
   200 mA total (DS Table 3-1). About 1.5 mA per instrument per line, so drive is not the limit on bus size
   (the F103 board's 8 mA pins were).
5. **No bootloader of our own: WCH's ROM USB/UART ISP is the only one** (owner, 2026-11-29). SW1 pulls D+ to +5V
   through 4k7; held while plugging in, it starts the ROM bootloader. Firmware enters it too (`++dfu`, `!reset`, DFU_DETACH):
   write KEY1 / KEY2 (0x45670123, 0xCDEF89AB) to `FLASH_BOOT_MODEKEYR`, set `FLASH_STATR.BOOT_MODE`, software reset
   (RM §20.3). The ROM can't be overwritten, so a failed update is retried, never bricked; the app gets the whole 62 KB.
   Updates need WCH's ISP protocol (WCHISPTool or `wchisp`), not standard DFU. Pressing SW1 while running disturbs USB.
6. **Type-C sink Rd on the board (R1/R2 5k1).** The PD PHY's own pull-downs need firmware, so without external Rd a
   Type-C source never turns VBUS on. PC14/PC15 stay free.
7. **No reset pin on QFN-28.** J4 keeps LANGPIB-WCH's 1x7 order with pin 4 (NRST) open, so the same probe cable fits;
   recovery is SDI or SW1.
8. **ATN 100k pull-down (R5)** as on the other boards: with no instrument, ATN reads low.
