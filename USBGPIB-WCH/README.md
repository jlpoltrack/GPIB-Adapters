# USBGPIB-WCH

GPIB-to-USB adapter on the WCH CH32X035G8U6 (QFN-28), the 5 V counterpart of USBGPIB-STM32: the MCU runs from USB 5 V
through a Schottky, so it drives the GPIB lines at 5 V logic with no drivers. It will run the shared `gpib-core` firmware.

**Status:** schematic and board V1.1 (cost-down: no USB ESD array, ISP jumper instead of a button) on a 57.15 x 28 mm
board, routed (DRC clean), production files in `Hardware/production/`; not yet ordered. Firmware v0.3 builds and passes its host tests; not yet run on a board.

- Hardware and pin map: [docs/hardware.md](docs/hardware.md)
- Firmware (build, flashing with wchisp, bring-up): [docs/firmware.md](docs/firmware.md)
- State and next steps: [docs/handoff.md](docs/handoff.md)
- 3D-printed snap-fit case (3MF to print, STEP for CAD; not printed yet): [Enclosure/](Enclosure/README.md)
