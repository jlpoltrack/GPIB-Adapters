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

Firmware versions follow the release tag: v0.5.0 reports 0.5.0 on every board (`++ver`, web page); the USB
bcdDevice holds only 0.5 (0x005x).

**Unreleased**
- **All boards, secondary addresses:** 0-30 everywhere (was 0-6): VXI-11 `gpib0,9,12`, Prologix `++addr 9 108`,
  `!addr 9 12`, and new in the LANGPIB-WCH web page's command box, `9,12`. The scan still lists primary addresses only.
- **LANGPIB-WCH web page and web flasher:** clearer start-up settings; Quiet is now "Don't contact the instrument" ([README](LANGPIB-WCH/README.md#web-page)).

**v0.5.0**
- **All boards, Quiet start-up:** for older instruments that hang on the start-up search or `*IDN?`. With
  `++autoid quiet <addr>` (`!autoid quiet <addr>` on USBTMC, the LANGPIB-WCH settings form, or the web flasher's
  Instrument tab) the adapter skips the bus search, the ID query and the REN pulse, and uses the instrument at that
  address. Only the power-up interface clear remains.
- **LANGPIB-WCH web page, bus tools (`/bus`):** scan addresses 1-30, optionally asking each instrument `*IDN?`, and
  send a write or a query to any address ([screenshots](LANGPIB-WCH/README.md#web-page)).
- **LANGPIB-WCH, VXI-11 conformance:** one event per SRQ; an open message no longer keeps other links out (B.2.4);
  docmd gets through an open message; no SRQ event when the interrupt channel opens (B.4.15); the abort channel
  closes with its core connection (B.4.5); device_remote sends LLO, so the instrument enters RWLS (B.4.9); addressed
  sequences start with MTA (IEEE 488.2 SEND SETUP); REN stays false 100 ms before going true (16.2.11.1).
- **Web flasher:** separate Firmware update and Instrument tabs, and test builds of any branch.
- **USBGPIB-STM32:** the bootloader double-blinks the LED in DFU. **Updating to v0.5.0 rewrites the bootloader once:
  don't unplug the adapter until the flasher says Done** (a power loss then needs SWD).
- Tools: `usb_update.py` for LANGPIB-WCH and USBGPIB-STM32, checks that need no instrument.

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
