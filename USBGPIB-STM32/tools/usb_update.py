#!/usr/bin/env python3
"""Update a USBGPIB-STM32 over USB (dfu-util to dapboot) and confirm the flash, with or without an instrument attached.

  python3 tools/usb_update.py [APP.bin] [--serial UID]     (default: Firmware/build/usbgpib.bin)

The board may sit in dapboot (SW1 held while plugging in) or run its app with an instrument (dfu-util detaches it).
Pass = every block downloaded (dapboot reads each half-word back and fails the block with errVERIFY otherwise),
dfu-util's harmless "unable to read DFU status" at the reset aside, and the board doesn't come back in dapboot within
10 s. Keep it powered until the result: the app may rewrite dapboot on its first boot.
"""
import argparse
import os
import re
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
BOARD = os.path.dirname(HERE)


def dfu_devices():
    out = subprocess.run(["dfu-util", "-l"], capture_output=True, text=True, timeout=30).stdout
    return re.findall(r'Found DFU: \[1209:(0001|db42)\] ver=(\w+),.*serial="(\w*)"', out)


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("bin", nargs="?", default=os.path.join(BOARD, "Firmware", "build", "usbgpib.bin"))
    ap.add_argument("--serial", default="", help="the board's USB serial, if several are connected")
    a = ap.parse_args()

    size = os.path.getsize(a.bin)
    serials = sorted({s for _, _, s in dfu_devices() if a.serial in s})
    if len(serials) != 1:
        sys.exit("need exactly one board (dapboot, or the app with an instrument): found %s" % (serials or "none"))
    uid = serials[0]
    print("board %s: %s (%d bytes)" % (uid, os.path.basename(a.bin), size))

    r = subprocess.run(["dfu-util", "-w", "-d", "1209:0001,1209:db42", "-S", uid, "-a", "0", "-D", a.bin],
                       capture_output=True, text=True, timeout=180)
    out = r.stdout + r.stderr
    sent = re.findall(r"(\d+) bytes", out)
    error = ""
    if "Download done" not in out or re.search(r"status\((?!0\))\d+\)|Error during download", out) or \
            (sent and int(sent[-1]) != size) or r.returncode not in (0, 74):
        tail = [l for l in out.splitlines() if l.strip()][-3:]
        error = "dfu-util: " + " / ".join(tail)
    else:
        time.sleep(10)
        if any(s == uid and pid == "db42" for pid, _, s in dfu_devices()):
            error = "back in dapboot after the download: the app didn't start"
    print("%s %s%s" % ("OK" if not error else "FAIL", uid, (": " + error) if error else ": image verified, app running"))
    sys.exit(1 if error else 0)


if __name__ == "__main__":
    main()
