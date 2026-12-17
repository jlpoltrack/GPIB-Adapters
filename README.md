# GPIB-Adapters

GPIB (IEEE-488) adapters that plug straight into an instrument's GPIB socket.

**Web page: <https://jlpoltrack.github.io/GPIB-Adapters/>** (Chrome or Edge). Update an adapter's firmware over
USB and talk to the instrument from the browser, with nothing to install.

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

Flashing and setup are in each board's README and `docs/firmware.md`; the [web page](https://jlpoltrack.github.io/GPIB-Adapters/)
flashes released firmware without any tools.

## Releases

Firmware versions follow the release tag: v0.4.0 reports 0.4.0 on every board (`++ver`, web page); the USB
bcdDevice holds only 0.4 (0x004x).

**v0.4.0**
- LANGPIB-WCH, VXI-11:
  - **SRQ events:** the interrupt channel (create_intr_chan, device_enable_srq) delivers service requests to VISA
    clients, also when USBTMC polls the instrument first. The channel goes to the client's own address.
  - **Interface links:** `gpib0` alone, with device_docmd: send command, bus status, ATN, REN, bus address and IFC.
    Bus scans, group trigger and interface clear (DCL) work.
  - **Conformance:** fixes checked rule by rule against VXI-11, VXI-11.2/.3, VPP-4.3 and the E5810 guide
    (`gpib-core/docs/vxi11-conformance.md`). This covers locks and their timeouts, io_timeout, oversized writes,
    `inst0,PAD`/`hpibN` names, a `net vxi` interface name, 16 links and error codes.
  - **Start-up:** VXI-11 listens from power-on. Calls made during the instrument search wait for it instead of
    failing.
  - **Vanished clients:** a client that disappears is dropped after about 45 s (was 2 h 11 min), with its locks and
    bus hold.
- LANGPIB-WCH, other:
  - **NetFinder:** Prologix NetFinder discovery (UDP 3040).
  - **Start-up ID:** a web page setting for the start-up ID query.
  - **AutoIP sooner:** with no DHCP server the address comes after 6 s of DHCP tries (was 14 s).
  - **Logging:** the instrument search is logged on the UART, and VXI-11 events go into the bus trace.
- **All boards:** `++ver` and the web page report the full X.Y.Z version (v0.3.0 reported 0.3).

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
