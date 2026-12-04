# Firmware

`Firmware/` runs the shared [gpib-core](../../gpib-core) on the CH32X035G8U6: the same USB interface as
USBGPIB-STM32 (USBTMC/USB488, a Prologix-compatible CDC serial port, a DFU runtime interface for detach; `!`
commands on USBTMC, `++` commands on the serial port). **State (2026-11-29): builds and passes the host tests; not
yet run on a board.**

| File | What |
|---|---|
| `src/main.c` | main loop: instrument start-up, then USB and GPIB; USB and SysTick are the only interrupts |
| `src/board.c` | 48 MHz HSI clock, SysTick, LED, watchdog, unused pins, UID, settings flash, ROM-ISP entry |
| `src/gpib_pins.h` | GPIB lines for `gpib_phy.c`: open-drain by pin mode, DIO through 256-entry tables |
| `src/gpib_lines.h` | the GPIB pin map alone (no tables), shared with `board.c` |
| `src/dcd_ch32x035.c` | TinyUSB device driver for the USBFS controller, plus USB pins, clock and 5 V PHY setup |
| `src/startup.S`, `src/trap.c` | reset (far jump from the 0x0 alias to 0x08000000), one trap entry (mtvec mode 0) |
| `ch32x035_app.ld` | app 0x08000000-0x0800F5FF; settings log in the last two 256-byte pages; 6 KB stack at the top of RAM |
| `lib/wch/` | WCH's `ch32x035.h` and `core_riscv.h`, unmodified (`SOURCE.md`) |
| `lib/tinyusb/` | TinyUSB (submodule, the commit the other boards use) |
| `test/` | host test of the pin layer on a mock GPIO, against the pin map in `hardware.md` |

Size (v0.3): 32.1 KB flash of 61.5 KB; RAM 6.9 KB data + bss and a 6 KB stack of 20 KB (`size` counts the stack
section as bss).

## Build and test

```
git submodule update --init USBGPIB-WCH/Firmware/lib/tinyusb
make -C USBGPIB-WCH/Firmware          # build/usbgpib-wch.bin, .hex, .elf, .lst
make -C USBGPIB-WCH/Firmware test     # gpib-core's host tests, then test/test_pins.c
```

Toolchain: xPack `riscv-none-elf-gcc` 15.2.0-1, found in `~/opt/xpack-riscv-none-elf-gcc-*` (or `CROSS=`), as
LANGPIB-WCH. `-Wall -Wextra -Werror`, nothing suppressed. CI (`.github/workflows/pages.yml`) builds and tests it in the
`wch` job; a `v*` tag puts `USBGPIB-WCH-<tag>.bin` in the GitHub Release (not in the web flasher, which speaks DFU).

There is no `SIM=1` build (LANGPIB-WCH has one): gpib-core's simulated instrument needs about 13 KB of RAM.
`make BENCH=1` (`build/bench/`, never ships) brings USB up with no instrument and ignores an unplugged bus, as
USBGPIB-STM32's.

## Flash and update

No bootloader of our own: WCH's ROM USB ISP (boot area, 0x1FFF0000) is the only one, so a failed update is retried,
never bricked. Updates use [wchisp](https://github.com/ch32-rs/wchisp) (CH32X035G8U6 = chip ID 86; v0.3.0 lists the
flash as 64 KB, main has the 62 KB fix) or WCH's WCHISPTool; not dfu-util.

1. Enter the ROM ISP, either way:
   - fit a jumper on J2 (ISP) and plug the adapter in (D+ high at power-up, DS note 8); take it off once the ROM has
     enumerated (it only counts at power-up; left on, it loads D+ and the next power-up enters the ROM again), or
   - from a running adapter: `++dfu` on the serial port, `!reset` on USBTMC, or a DFU_DETACH
     (`dfu-util -e -d 1209:0001`). The adapter sends IFC (no device stays addressed), releases every GPIB line,
     detaches from USB, waits 500 ms, writes the BOOT keys (`FLASH_BOOT_MODEKEYR`), sets `FLASH_STATR.BOOT_MODE`
     and resets (RM 20.3.4, 20.3.10).
   The ROM enumerates as WCH's ISP device (4348:55e0 or 1a86:55e0). **While the ROM runs, its serial ISP drives PA2
   (TX, DIO2) push-pull high and reads PA3 (RX, DIO6)** (EVT reference §5); the circuit can't avoid it (PA0-PA7 are
   all DIO). Hence the IFC first. Entry by the J2 jumper at power-up is safe: no controller has addressed anyone.
2. A new chip may arrive read-protected, and then fails at verify: run `wchisp config reset` once first (wchisp
   issue #68). In production, always run it before the first flash.
3. `wchisp flash USBGPIB-WCH/Firmware/build/usbgpib-wch.bin` (erases, programs, verifies, resets into the app).

`make flash` runs step 3; `make isp` detaches a running adapter (`dfu-util -e`) and then flashes it.

The app clears `BOOT_MODE` at start-up if the ROM left it set, so a later `++rst` restarts the app, not the ROM.
SDI (J4: SWIO PC18, SWCLK PC19) stays enabled for a WCH-LinkE (`wlink`), which also clears read protection
(`wlink unprotect`) and can read `trap_last` (the last exception: mcause, mepc, mtval) after a watchdog reset.

## How the board layer works

- **Clock:** HSI 48 MHz straight to HCLK (reset runs it /6), flash latency 2 first (WCH's `SetSysClockTo48_HSI`). No
  crystal: USB runs from the HSI (±0.8 % typical), as on every WCH X035 board. `board_hse_ok()` is always true.
- **GPIB lines:** the X035 GPIO has no open-drain mode (RM 8.3.1.1: outputs are push-pull only). Every GPIB pin keeps
  OUTDR = 0; a line is driven low by making it a push-pull output and released by making it a floating input, as the
  original AVR UsbGpib did with DDR. DIO1-8 sit on PA0-PA7 in J3's lane order (PA0 DIO1, PA1 DIO5, PA2 DIO2, PA3 DIO6,
  PA4 DIO3, PA5 DIO7, PA6 DIO4, PA7 DIO8), and GPIOA's CFGLR holds nothing else, so one 32-bit write from a
  256-entry table sets all eight; reads go through a second table. Controls are read-modify-writes of GPIOB's CFGLR
  / CFGHR from the main loop only (no interrupt touches GPIOB).
- **USB at 5 V:** `AFIO_CTLR`: `USB_PHY_V33 = 0` (PHY buck), `UDP_PUE = 10b` (10 kΩ), `UDM_PUE = 00`, `USB_IOEN = 1`.
  The D+ pull-up is then switched by PC17's GPIO mode (pull-up input with OUTDR = 1: attached; floating: detached),
  as RM 8.3.2.4 describes. PC16 stays a floating input.
- **USB driver:** the X035's USBFS has the CH58x register map (EP0-3 and EP5-7 DMA, EP4 sharing EP0's buffer,
  one combined control byte per endpoint with IN response [1:0], OUT response [3:2] and toggles in bits 6 / 7), so
  `dcd_ch32x035.c` follows TinyUSB's `dcd_ch32_usbfs.c` CH58x path: toggles flipped by hand after each packet (WCH's
  X035 EVT does the same), OUT packets with a bad toggle dropped, `INT_BUSY` so the controller NAKs while an
  interrupt is pending. Task-side writes to an endpoint's control register run with the USB interrupt masked, and
  SET_ADDRESS takes effect in the ISR when its status stage is out. The DFU runtime interface advertises
  WILL_DETACH only (`APP_DFU_ATTR`): detach lands in the ROM, not a DFU device. Endpoints: 0x81-0x82/0x03
  USBTMC, 0x84/0x05/0x85 CDC.
- **Settings flash:** the X035 only programs and erases whole 256-byte pages (fast mode, RM 20.4.4-20.4.6), the same
  size as gpib-core's settings record, so `BOARD_FLASH_PAGE_SIZE` is 256 and the log alternates between two pages.
  Interrupts are off for the ~4 ms of an erase and write. An erased word reads 0xFFFFFFFF (RM 20.4.6; LANGPIB-WCH's
  V407 reads 0xE339E339).
- **Watchdog:** IWDG from HSI/1024 (about 47 kHz) / 64, 2500 counts: about 3.4 s; stopped while a debugger halts
  the core, and by the reset into the ROM (RM 5.2.1).
- **Pins not used:** pins the QFN-28 doesn't bond out are pull-up inputs (WCH's `GPIO_IPD_Unused()` for G8U);
  the bonded spares (PB1/PB5, PB10, PB11, PC0, PC14/PC15 with their CC Rd) are analog inputs.
- **No UART:** `++trace` is accepted and the trace is dropped.

## Bring-up checklist (first board)

Nothing below has run on silicon yet; in order:

1. **Power:** VBUS and VDD with the adapter idle and with USB enumerated (D1 drop: expect VDD ≈ 4.7 V, within the
   3.0-5.3 V USB range). Inrush with 10 µF at attach.
2. **SDI wire mode:** on a cold-powered board, check the probe (WCH-LinkE or the RP2350 probe) gets 2-wire answers
   straight away. The CH32V407 powers up in 1-wire mode (measured, not in WCH's docs); the X035 DS §1.4.22 lists
   2-wire only, but if it ignores 2-wire, send the 1-wire "select 2-wire" writes on SWIO (PC18) first.
3. **Flash:** jumper on J2, plug in; `wchisp info` must see the chip at VDD ≈ 4.7 V (WCH's boards run the ROM at
   3.3 V; with the jumper on, D+ sits near 3.8 V against the host's 15k). Check whether the ROM also enumerates with
   the jumper left on, and that the app does once it's off. Then `wchisp config reset`, `wchisp flash`.
4. **Boot:** the LED blinks 250/500 ms with no GPIB cable (`LED_NO_BUS`); the adapter stays off USB until an
   instrument is found (as USBGPIB-STM32).
5. **GPIB:** with an instrument, check each line low and released on a scope (open-drain by mode: falling edges
   driven, rising edges from the terminations), REN asserted, ATN read low with no bus (R5).
6. **USB enumeration on HSI:** USBTMC (`*IDN?` via PyVISA) and the CDC port (`++ver`), at room temperature and warm;
   watch for CRC / toggle errors (`dmesg`, or a USB analyser) that would point to the HSI tolerance or the toggles.
7. **ROM entry from the app:** `++dfu`, `!reset` and `dfu-util -e` must each bring up 4348:55e0 (or 1a86:55e0) at
   4.7 V; then `wchisp flash` and a return to the app. Check that `++rst` afterwards restarts the app. In ROM mode,
   scope PA2 (DIO2) with 1k to GND: expect it driven high (the ROM's UART TX), and the other lines released.
8. **Settings:** change `++addr` (or `!autoid`), power-cycle, check it stuck; repeat past the two-page wrap.
9. **Back-feed:** adapter on a live bus with USB unplugged: VDD level (the bus terminations feed it through the pin
   clamps, `hardware.md` decision 1); the firmware should never drive a line high, which the pin test checks.

## Open risks

- Execution from 0x08000000 (WCH's own projects link at the 0x0 alias): if the far jump in `startup.S` faults,
  link at 0x00000000 instead (one line in `ch32x035_app.ld`).
- The USBFS toggle handling is TinyUSB's CH58x scheme on a part TinyUSB doesn't list; enumeration and bulk
  traffic are the first thing to check.
- HSI accuracy for USB full speed (WCH relies on it; the USB spec asks for ±0.25 %).
- The ROM ISP's behaviour at VDD ≈ 4.7 V with `USB_PHY_V33` at its reset value (1): the ROM, not our code, sets up
  its USB.
