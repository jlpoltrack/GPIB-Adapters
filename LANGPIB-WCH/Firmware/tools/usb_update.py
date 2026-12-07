#!/usr/bin/env python3
"""Update a LANGPIB-WCH over USB (dfu-util) and confirm the flash, with or without an instrument attached.

  python3 tools/usb_update.py [FILE.dfu] [--serial UID] [--log CSV]     (default: build/langpib.dfu)

The board may run its app (dfu-util detaches it) or sit in DFU. Pass = dfu-util ends with the bootloader's OK after
manifestation, which it gives only once the CRC over the image in flash matches the header (boot.c), and the board
then doesn't come back in DFU within 15 s: it runs the app (no USB without an instrument). Keep it powered until the
result: the app may rewrite the bootloader on its first boot. A row per board goes to docs/production-log.csv.
"""
import argparse
import csv
import datetime
import os
import re
import struct
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
FIRMWARE = os.path.dirname(HERE)
VIDPID = "1209:0001"


def dfu_devices():
    out = subprocess.run(["dfu-util", "-l"], capture_output=True, text=True, timeout=30).stdout
    return re.findall(r'Found DFU: \[%s\] ver=(\w+),.*serial="(\w*)"' % VIDPID, out)


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("dfu", nargs="?", default=os.path.join(FIRMWARE, "build", "langpib.dfu"))
    ap.add_argument("--serial", default="", help="the board's UID (USB serial), if several are connected")
    ap.add_argument("--log", default=os.path.join(FIRMWARE, "..", "docs", "production-log.csv"))
    a = ap.parse_args()

    data = open(a.dfu, "rb").read()
    magic, _, length, crc, version = struct.unpack_from("<5I", data, 0)
    if magic != 0x4C475042:
        sys.exit("%s: not a LANGPIB-WCH .dfu" % a.dfu)

    serials = sorted({s for _, s in dfu_devices() if a.serial in s})
    if len(serials) != 1:
        sys.exit("need exactly one board (DFU or running app with USB): found %s" % (serials or "none"))
    uid = serials[0]
    print("board %s: %s (app 0x%04x, %d bytes, crc %08x)" % (uid, os.path.basename(a.dfu), version, length, crc))

    r = subprocess.run(["dfu-util", "-w", "-d", VIDPID, "-S", uid, "-a", "0", "-D", a.dfu],
                       capture_output=True, text=True, timeout=180)
    out = r.stdout + r.stderr
    manifest_ok = re.search(r"dfuMANIFEST, status\(0\)", out) and "Done!" in out and r.returncode == 0
    error = ""
    if not manifest_ok:
        tail = [l for l in out.splitlines() if l.strip()][-3:]
        error = "dfu-util: " + " / ".join(tail)
    else:
        time.sleep(15)  # the bootloader resets 3 s after manifestation; a bad header would bring DFU back
        if any(s == uid and ver.lower() == "df10" for ver, s in dfu_devices()):
            error = "back in DFU after the download: the app didn't pass the bootloader's check"
    result = "OK" if not error else "FAIL"
    print("%s %s%s" % (result, uid, (": " + error) if error else ": image verified, app running"))

    row = {"time": datetime.datetime.now().isoformat(timespec="seconds"), "result": result, "uid": uid,
           "app_version": "%04x" % version, "app_crc": "%08x" % crc, "error": error}
    with open(a.log, newline="") as f:
        fields = next(csv.reader(f))
    with open(a.log, "a", newline="") as f:
        csv.DictWriter(f, fieldnames=fields, extrasaction="ignore").writerow(row)
    sys.exit(0 if result == "OK" else 1)


if __name__ == "__main__":
    main()
