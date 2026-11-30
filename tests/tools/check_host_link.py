#!/usr/bin/env python3
"""Ask macOS itself whether the board is a working Bluetooth HID device.

CoreBluetooth tells you what a GATT client can see. This tells you what the
*operating system* did with the peripheral: whether it is bonded, whether it is
currently connected, and which HID profile class it was filed under (a keyboard
gets `Minor Type: Keyboard`, a generic BLE peripheral does not).

    python3 测试/tools/check_host_link.py            # one shot
    python3 测试/tools/check_host_link.py --wait 60  # poll until connected

Exit code 0 = bonded + connected + classified as a HID device.
"""
import argparse
import re
import subprocess
import sys
import time

NAME = "HID-Bridge-Test"


def snapshot():
    out = subprocess.run(["system_profiler", "SPBluetoothDataType"],
                         capture_output=True, text=True).stdout
    section = None
    entry = {}
    matched = False
    for line in out.splitlines():
        s = line.strip()
        if s in ("Connected:", "Not Connected:"):
            if matched:
                break
            section = s.rstrip(":")
            continue
        if s == NAME + ":":
            matched = True
            entry = {"section": section}
            continue
        if matched:
            # A new top-level key (no leading indent beyond the device block) ends it.
            if line.startswith("          ") and not line.startswith("              "):
                break
            m = re.match(r"^(\w[\w ]*):\s*(.+)$", s)
            if m:
                entry[m.group(1)] = m.group(2)
    return entry


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--wait", type=float, default=0, help="poll for up to N seconds")
    a = ap.parse_args()

    deadline = time.time() + a.wait
    while True:
        e = snapshot()
        if e:
            state = e.get("section", "?")
            minor = e.get("Minor Type", "-")
            addr = e.get("Address", "-")
            print("device  %s" % NAME)
            print("  address    %s" % addr)
            print("  state      %s" % state)
            print("  minor type %s" % minor)
            ok = state == "Connected" and minor.lower() in ("keyboard", "mouse", "game controller")
            if ok:
                print("PASS bonded + connected + HID class")
                return 0
        else:
            print("device %s not in the Bluetooth pane (never paired?)" % NAME)
        if time.time() >= deadline:
            print("FAIL not a connected HID device yet")
            return 1
        time.sleep(5)


if __name__ == "__main__":
    sys.exit(main())
