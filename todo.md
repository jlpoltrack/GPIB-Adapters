# To do

Open work after the VXI-11 conformance pass (c48f027) and the interrupt channel for SRQ events (both 2026-12-07).
The rule-by-rule status is in [gpib-core/docs/vxi11-conformance.md](gpib-core/docs/vxi11-conformance.md); check
changes against the specs (local copies in `gpib-core/docs/specs/`, see AGENTS.md) and update that checklist with
them.

## 1. VXI-11 interface links and device_docmd

Needed by vendor drivers that present the adapter as a local GPIB card (Keysight Connection Expert's "remote GPIB
interface", whose bus scan uses docmd) and for group trigger (a GET to several devices, sent through docmd on the
interface link).

- Accept a bare interface name (`gpib0`, and the `net vxi` name) as an interface link (V11.2 B.1.3).
- Interface variants of the calls (V11.2 B.4): write = SEND DATA BYTES and read = RECEIVE RESPONSE without
  addressing (B.4.2, B.4.4), clear = DCL (B.4.6), trigger = GET to the devices already addressed (B.4.8),
  remote / local / readstb = 8 (B.4.10, B.4.12, B.4.17).
- docmd on interface links (V11.2 B.5): 0x020000 send command, 0x020001 bus status (needs NDAC, TACS, LACS reads),
  0x020002 ATN, 0x020003 REN, 0x020004 pass control (5 or 17: the adapter is always the controller), 0x02000A bus
  address, 0x020010 IFC; error 5 for a bad data_in length or datasize; byte swapping by network_order and datasize
  (V11 B.6.96-B.6.105, table B.19).
- Watch the bus-sharing rules: a docmd that leaves devices addressed holds the bus like an open message.

## 2. Board test with an instrument attached

c48f027 ran on board 1 with no instrument only (calls held, timeouts, names, error codes); the interrupt channel has
run only against `vxi11_host`. Still to run:

- `gpib-core/tools/vxi11_check.py <ip> --board` (HP 3456A: `--expect '^[+-][0-9.]+E[+-][0-9]'`).
- Power up with the instrument off, start a VXI-11 call, switch the instrument on: the call goes through once the
  search ends (or times out with 15 first).
- `inst0,<addr>` and a `net vxi` name against the real instrument; the web page's start-up ID setting (`off`, then
  a reset: the ID is built from the address).
- Clear, trigger, local and remote on an instrument that shows them (front-panel remote indicator).
- SRQ events: `vxi11_check.py <ip> --board --srq-cmd <cmd>` with a command that makes the instrument request service;
  then a VISA that uses the interrupt channel (NI or Keysight VISA on Windows: `viEnableEvent` with
  `VI_EVENT_SERVICE_REQ`), and once with USB (USBTMC) in use at the same time.

## 3. Release

The VXI-11 work reaches users only in a tagged release.

- Bump the version on all three boards together (`APP_FW_VERSION`, `APP_USB_BCD`; AGENTS.md learnings).
- Before tagging, compare the dapboot copy embedded in the new release app with the last release's
  (`tools/dapboot_embedded.py`, AGENTS.md rules).
- Push the `v*` tag; CI builds the three firmwares and publishes the GitHub Release.
