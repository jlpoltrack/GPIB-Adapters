`ch32x035.h` and `core_riscv.h` are unmodified copies from WCH's official repo https://github.com/openwch/ch32x035
(commit af1c85f, 2026-11-02, `EVT/EXAM/SRC`): register definitions only, none of WCH's peripheral library.
`ch32x035_conf.h` and `system_ch32x035.h` are ours, standing in for WCH's.
WCH notice: "This software (modified or not) and binary are used for microcontroller manufactured by Nanjing Qinheng
Microelectronics."

`ch32x035_usb.h` (USBFS bit names) is not vendored: its generic `USB_*` macros would clash with TinyUSB's, so
`src/dcd_ch32x035.c` defines the few bits it needs, with the same values.
