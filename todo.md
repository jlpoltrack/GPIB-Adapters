# To do

Open work after the VXI-11 conformance pass (c48f027), the interrupt channel for SRQ events and interface links with
device_docmd (all 2026-12-07). The rule-by-rule status is in
[gpib-core/docs/vxi11-conformance.md](gpib-core/docs/vxi11-conformance.md); check changes against the specs (local
copies in `gpib-core/docs/specs/`, see AGENTS.md) and update that checklist with them.

## 1. Board test with an instrument attached

### Bench setup (2026-12-07)

- Board 1 (langpib-92ce, UID 5739...) cabled to the Mac's built-in Ethernet (en0, link-local): adapter
  169.254.207.146, Mac 169.254.222.98; find it with `dns-sd -G v4 langpib-92ce.local`. Network updates open (no
  password): `make -C LANGPIB-WCH/Firmware netdfu HOST=169.254.207.146`.
- One instrument: an Agilent 66332A supply on the adapter's plug, GPIB 5. Its output stays off: the checks use its
  status registers only (to raise SRQ: `*CLS;*ESE 1;*SRE 32;*OPC`; afterwards `*CLS;*SRE 0;*ESE 0`).
- SDI probe (RP2350-Zero) on J4; UART log without a reset: `cd LANGPIB-WCH/Firmware && python3 tools/uart_log.py
  <file>`. `++trace on` over TCP 1234 (or USB) adds the bus trace and VXI-11 events; it is off after every reset.
- Clients: `gpib-core/.venv/bin/python` (pyvisa-py, python-vxi11). Send `++rst` from Python with the socket held
  open a moment: `nc` closes before the adapter reads it.
- Settings as left: start-up ID `*IDN?`, no `net vxi` name.

### Done on board 1 with the 66332A (8d8b97e and later, 2026-12-07)

- `gpib-core/tools/vxi11_check.py 169.254.207.146 --board --srq-cmd "*CLS;*ESE 1;*SRE 32;*OPC"`: all passed, SRQ
  events at enable and on the edge (stb 0x60).
- `inst0`, `gpib0,5`, `inst0,5`, `hpib7,5` and a `net vxi` name (`lan5,5`, any case; `lan6,5` refused with 3) reach
  it.
- device_local and device_remote turn its RMT annunciator off and on.
- A `gpib0,5` query sent while the adapter searched with the supply off was answered once it was switched on (12.8 s).
- Start-up ID `off`, then a reset: the ID is built from the address (`GPIB_05_<UID>`), the search takes 117 ms, and
  `inst0` and `lan5,5` still work.

- Interface links (293a927, flashed by `netdfu`): `vxi11_check.py --board` all passed, its interface section
  included (bus scan through `gpib0` found GPIB 5 in 0.3 s, a query through the interface, a device link after the
  scan, IFC). A scan's leftover addressing kept a Prologix query (TCP 1234) waiting; closing the interface link
  released it at once.

- Clear and trigger (output off, CURR restored): SDC on `inst0` and DCL on `gpib0` each dropped a pending `*IDN?`
  reply; a device trigger and a group trigger (UNL UNT MTA LAD5, then device_trigger on `gpib0`) each applied an armed
  `CURR:TRIG` (`INIT:NAME TRAN`; bare `INIT` is refused); a GET with nobody addressed did nothing.
- SRQ with USBTMC in use: SRQ raised over USB never reached a VXI-11 client, as USBTMC serial-polled it away before
  VXI-11 saw the line; fixed (an RQS poll now counts as an edge), then 3/3 events, no duplicates, and
  `vxi11_check.py --board` all passed again.
- Address drop after a reset: the board has its AutoIP address 14-16 s after a reset (DHCP tries cut from 14 to
  6 s); RFC 3927 rules out keeping it without probing. The longer gaps seen from the Mac are macOS's ARP hold with
  a direct cable (LANGPIB-WCH `docs/firmware.md`, DHCP item).

- HP 3456A at GPIB 6 (a non-488.2 instrument; start-up ID `GPIB_06_<UID>`): `vxi11_check.py --board --expect
  '^[+-][0-9.]+E[+-][0-9]' --srq-cmd SM020QQ9` all passed (stb 0x50; bus scan found GPIB 6 in 0.3 s). `SM004` (SRQ
  on data ready) is no SRQ test: in free run the next conversion clears the request before readstb gets there.

### Still to run

- Interface links with a vendor driver: Keysight Connection Expert's "remote GPIB interface" (Windows): add the
  adapter, scan, query the 66332A; and a group trigger (send command UNL + listen addresses, then device_trigger on
  `gpib0`). Watch whether Connection Expert leaves instruments addressed while idle: that keeps USBTMC and Prologix
  off the bus until it unaddresses or closes the link.
- SRQ events with a VISA that uses the interrupt channel (NI or Keysight VISA on Windows: `viEnableEvent` with
  `VI_EVENT_SERVICE_REQ`).
- v0.5.0 on board 1 (not yet on hardware): Quiet start-up with the HP 3456A (log shows no search; VISA and the
  page still reach it), `/bus` scan with and without `*IDN?`, a query and a write, and a browser tab closed during a
  scan (the next one starts). On a USBGPIB-STM32: `++autoid quiet 6` from the web flasher's Instrument tab.
- Secondary addresses 0-30 (after v0.5.0, not yet on hardware): a query to an instrument that needs one, from `/bus`
  (`9,12`), VXI-11 (`gpib0,9,12`) and Prologix (`++addr 9 108`).
- USBGPIB-WCH V1.1 (ordered at JLC 2026-12-10): first bring-up (`USBGPIB-WCH/docs/firmware.md`). D2 was turned to
  the silk in JLC's preview: drive PC3 over SDI to check it lights, and record the result in Tools-KiCad's
  `docs/gotchas/jlc.md` (C2297).

## 2. Release

Released as v0.5.0 (2026-12-21; v0.4.0 2026-12-07). Kept as the checklist for the next release.

- Pre-release review done (2026-12-07, [docs/reviews.md](docs/reviews.md)); its fixes checked on board 1 with the
  HP 3456A, as are the owner's choices that followed (keepalive ~45 s, interrupt channel to the client's own
  address) and the nits; what stays open, and why, is in the same file.
- Bump the version on all three boards together (`APP_FW_VERSION`, `APP_USB_BCD`; AGENTS.md learnings).
- Before tagging, compare the dapboot copy embedded in the new release app with the last release's
  (`tools/dapboot_embedded.py`, AGENTS.md rules). v0.5.0 differs from v0.4.0 on purpose (the DFU double blink,
  `src/dapboot_led.h`): every STM32 board rewrites its bootloader once on that update.
- Squash the commits since the last tag into one `GPIB-Adapters vX.Y.Z` commit (AGENTS.md rules), then push the `v*` tag;
  CI builds the three firmwares and publishes the GitHub Release.
