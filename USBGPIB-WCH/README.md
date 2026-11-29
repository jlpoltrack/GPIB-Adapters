# USBGPIB-WCH

GPIB-to-USB adapter on the WCH CH32X035G8U6 (QFN-28), the 5 V counterpart of USBGPIB-STM32: the MCU runs from USB 5 V
through a Schottky, so it drives the GPIB lines at 5 V logic with no drivers. It will run the shared `gpib-core` firmware.

**Status:** schematic only (V1.0, ERC clean): `Hardware/USBGPIB-WCH.pdf`. No board layout or firmware yet.

- Hardware and pin map: [docs/hardware.md](docs/hardware.md)
- State and next steps: [docs/handoff.md](docs/handoff.md)
