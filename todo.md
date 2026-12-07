# To do

Open work after the VXI-11 conformance pass (c48f027, 2026-12-07). The rule-by-rule status is in
[gpib-core/docs/vxi11-conformance.md](gpib-core/docs/vxi11-conformance.md); check changes against the specs (local
copies in `gpib-core/docs/specs/`, see AGENTS.md) and update that checklist with them.

## 1. VXI-11 interrupt channel (SRQ events)

The biggest gap: VISA must support `VI_EVENT_SERVICE_REQ` on TCP/IP sessions (VPP-4.3 rule 5.1.54), and over VXI-11
only the interrupt channel delivers it. Today create_intr_chan and device_enable_srq answer 8, so SRQ-driven
programs fail at `viEnableEvent` and must poll `viReadSTB`.

- Per link: the enable flag and the client's handle (opaque, up to 40 bytes), kept whether or not a channel exists
  (V11 Obs B.6.21).
- Per core connection: create_intr_chan opens an outgoing lwIP TCP connection to hostAddr:hostPort. Errors: 29 if one
  exists, 6 if it can't connect, 8 for UDP, a progNum other than 0x0607B1 or a progVers other than 1
  (V11 B.6.82-B.6.89). destroy_intr_chan: 0, or 6 with none. Close it with the core connection (B.4.5).
- On an SRQ FALSE to TRUE edge (`gpib_srq()`), and when SRQ is enabled while the line is already true, send a one-way
  `device_intr_srq` (CALL, program 0x0607B1, version 1, procedure 30, the handle) to every enabled link's channel,
  without waiting for a reply (V11 B.6.110-B.6.111, V11.2 B.4.13-B.4.15).
- Check how USBTMC's interrupt endpoint uses SRQ, so the two don't fight over it.
- Tests: `test/test_vxi11.c` (a simulated device with `srq`) and `tools/vxi11_check.py`. Find a client that uses
  the channel (pyvisa-py may not; NI or Keysight VISA on Windows do).

## 2. VXI-11 interface links and device_docmd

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

## 3. Board test with an instrument attached

c48f027 ran on board 1 with no instrument only (calls held, timeouts, names, error codes). Still to run:

- `gpib-core/tools/vxi11_check.py <ip> --board` (HP 3456A: `--expect '^[+-][0-9.]+E[+-][0-9]'`).
- Power up with the instrument off, start a VXI-11 call, switch the instrument on: the call goes through once the
  search ends (or times out with 15 first).
- `inst0,<addr>` and a `net vxi` name against the real instrument; the web page's start-up ID setting (`off`, then
  a reset: the ID is built from the address).
- Clear, trigger, local and remote on an instrument that shows them (front-panel remote indicator).

## 4. Release

The VXI-11 work reaches users only in a tagged release.

- Bump the version on all three boards together (`APP_FW_VERSION`, `APP_USB_BCD`; AGENTS.md learnings).
- Before tagging, compare the dapboot copy embedded in the new release app with the last release's
  (`tools/dapboot_embedded.py`, AGENTS.md rules).
- Push the `v*` tag; CI builds the three firmwares and publishes the GitHub Release.
