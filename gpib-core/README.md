# gpib-core

The board-independent firmware of the GPIB adapters, shared by
[USBGPIB-STM32](../USBGPIB-STM32), [LANGPIB-WCH](../LANGPIB-WCH) and [USBGPIB-WCH](../USBGPIB-WCH)
(`GPIB_CORE := ../../gpib-core` in their Makefiles). Descended from
[xyphro's UsbGpib](https://github.com/xyphro/UsbGpib) (MIT).

| File | What |
|---|---|
| `gpib_phy`, `gpib_bus` | IEEE 488 handshake; controller operations as non-blocking jobs, shared by the front ends |
| `instr` | the instrument: start-up auto-ID, ID string, read termination, `!` commands (`miniparser`) |
| `usbtmc`, `usb_descriptors`, `cdc_port` | USBTMC/USB488 class driver and composite descriptors on TinyUSB |
| `prologix` | Prologix-compatible `++` protocol on a byte stream (`port.h`), one instance per port (CDC, TCP 1234) |
| `scpi_raw` | raw SCPI socket protocol (TCP 5025): lines to the instrument, a query's reply back |
| `vxi11`, `xdr.h` | VXI-11 server (portmapper, core, abort) as a transport-independent protocol layer |
| `vxi11_lwip`, `sockets_lwip` | VXI-11, and raw SCPI 5025 + Prologix 1234 (one client each) + HTTP 80 (three), on lwIP raw TCP; NetFinder on UDP 3040 |
| `netfinder` | Prologix NetFinder discovery (UDP 3040): answers the identify request only, never the settings change |
| `settings`, `trace` | CRC-checked settings log in flash; GPIB bus trace, with front-end events (`trace_note()`) |
| `netcfg` | network settings (DHCP / static, hostname, VXI-11 interface name, update password from USB only): `!net` and `++net`; the board's network code reads them |
| `http` | web page (`/`), LXI identification (`/lxi/identification`, schema 1.0), a settings form, the bus tools (`/bus`) and, with the board's `board_update_*()` hooks, a firmware upload (`POST /update`); on any `port_t` |
| `webbus` | the web page's bus tools: listener scan (with `*IDN?` if asked), one write or query, as non-blocking jobs of their own bus owner |
| `mdns_lwip` | mDNS on lwIP: `<hostname>.local`, `_vxi-11._tcp`, `_scpi-raw._tcp`, `_lxi._tcp`, `_http._tcp` (with `LWIP_MDNS_RESPONDER`) |

## What a board provides

In its own `src/`, ahead of `gpib-core/src` on the include path:

- `board_hw.h`: device header, `BOARD_FLASH_PAGE_SIZE`, inline `board_watchdog_feed()`, and `BOARD_FLASH_ERASED` if an
  erased flash word doesn't read 0xFFFFFFFF (WCH: 0xE339E339); included by `board.h`.
- `board.c`: the functions declared in [src/board.h](src/board.h).
- `gpib_pins.h`: the GPIB line macros and `gpib_pins_init()` used by `gpib_phy.c`.
- `app_config.h`: `APP_USB_VID/PID/BCD`, `APP_USB_MANUFACTURER`, `APP_USB_PRODUCT`, `APP_PROLOGIX_VERSION`; optional
  `APP_FW_VERSION` ("X.Y.Z", else the web page derives it from bcdDevice), `APP_DFU_ATTR` (DFU runtime attributes, default `WILL_DETACH | CAN_DOWNLOAD`).
- `tusb_config.h`, `main.c` (main loop, USB interrupt), linker script, startup.

The board Makefile includes `gpib-core.mk` and adds `$(GPIB_CORE_SRC)` (plus `$(GPIB_CORE_VXI_SRC)` and
`$(GPIB_CORE_LWIP_SRC)` with Ethernet: the board's network code calls `vxi11_lwip_*()`, `sockets_lwip_*()` and
`mdns_lwip_*()`, applies `settings.net_*` at start-up and provides `board_net_status()` for the `net` query).

## Tests

```
make test   # host unit tests on a simulated bus: settings, bus, Prologix, instr, VXI-11, NetFinder and more
make host   # build/host/vxi11_host: VXI-11, raw SCPI 5025, Prologix 1234, web page on 8080, NetFinder, a simulated instrument
python3 -m venv .venv && .venv/bin/pip install -r tools/requirements.txt
build/host/vxi11_host & .venv/bin/python tools/vxi11_check.py   # PyVISA-py + python-vxi11 checks, SRQ events
.venv/bin/python tools/sockets_check.py                          # raw SCPI and Prologix over TCP
.venv/bin/python tools/netfinder_check.py                        # Prologix NetFinder discovery (UDP 3040)
tools/web_screenshots.sh                                         # web page screenshots into LANGPIB-WCH/docs/web (Chrome)
```

Builds use `-Wall -Wextra -Werror`, nothing suppressed.

VXI-11 against the specs, rule by rule, and what is still open: [`docs/vxi11-conformance.md`](docs/vxi11-conformance.md).

## Workflow

Fix or extend here, run `make test`, then build each board's firmware and commit them together.

## License

[MIT](../LICENSE). Derived from UsbGpib by Kai Gossner (MIT).
