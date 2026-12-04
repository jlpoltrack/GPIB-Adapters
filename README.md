# GPIB-Adapters

GPIB (IEEE-488) adapters that plug straight into an instrument's GPIB socket.

| Folder | What it is |
|---|---|
| [gpib-core](gpib-core) | Shared, board-independent firmware (descended from xyphro's UsbGpib) |
| [LANGPIB-WCH](LANGPIB-WCH) | GPIB to Ethernet/USB on the WCH CH32V407 (on-chip PHY), USB-powered |
| [USBGPIB-STM32](USBGPIB-STM32) | USB to GPIB on an STM32F1: USBTMC and Prologix-compatible serial |
| [USBGPIB-WCH](USBGPIB-WCH) | USB to GPIB on the WCH CH32X035, running at 5 V (designed, firmware written; no boards made yet) |

## Build

Clone with `git clone --recurse-submodules`. Each board's firmware builds against `../../gpib-core`.

```
make -C gpib-core test             # host tests
make -C USBGPIB-STM32/Firmware     # arm-none-eabi-gcc
make -C LANGPIB-WCH/Firmware       # riscv-none-elf-gcc (xPack)
make -C USBGPIB-WCH/Firmware       # riscv-none-elf-gcc (xPack)
```

Flashing and setup are in each board's README and `docs/firmware.md`.

## Releases

Firmware versions follow the release tag: v0.3.0 reports 0.3.0 on every board (`++ver`, web page); the USB
bcdDevice holds only 0.3 (0x003x).

**v0.3.0**
- Prologix: writes to a slow listener (plotters) time out per byte, not after 10 s for the whole line; stopping
  `++lon` sends the bytes already captured.
- USBTMC: an abort or clear during an SRQ poll, trigger or go-to-local no longer leaves an empty reply for the next
  read.
- Settings: the gap between automatic flash writes doubles while changes keep coming (up to an hour), so a script
  changing settings can't wear out the flash; back to a minute once left alone for an hour.
- Bus trace names every owner (RAW, PXN were wrong or out of range).
- All boards: unplug detection needs ATN low for 5 ms, so a glitch no longer resets the adapter.
- USBGPIB-STM32: firmware 3.0 is now 0.3. The bootloader rewrite checks the embedded dapboot against a CRC first
  and rewrites only pages that differ; the web flasher waits for it before saying "Done". Builds with `-Werror`.

## License

[MIT](LICENSE)
