#!/usr/bin/env python3
"""TC-ADDR-02: the BLE address must survive a reboot.

macOS keys paired devices by BLE address. The ESP32 has no public BLE address,
so NimBLE generates a fresh random one on every boot unless the firmware pins it
from the efuse MAC. When it drifts, every power cycle becomes a new
"HID-Bridge-Test" row in the Bluetooth pane and the stale rows show no Connect
button.

This resets the board over the USB-serial bridge (ClassicReset: the DTR/RTS lines
on this board are wired the classic way, USB-JTAG sequences do nothing) and
compares the address printed at each boot.

Usage:  check_addr_stable.py [boots]     default 3 boots
Exit:   0 = stable, 1 = address changed or unreadable
"""
import glob
import re
import sys
import time

import serial

PAT = re.compile(r"own_addr=([0-9a-fA-F:]{17})")
BOOTS = int(sys.argv[1]) if len(sys.argv) > 1 else 3


def find_port(timeout=15.0):
    t0 = time.time()
    while time.time() - t0 < timeout:
        n = glob.glob("/dev/cu.usbmodem*")
        if n:
            return n[0]
        time.sleep(0.2)
    return None


def reboot():
    """Ask the firmware to reboot itself ("r" on the console).

    Deliberately not an electrical DTR/RTS pulse: on this board the classic
    reset sequence pulls IO0 low while releasing EN, which parks the chip in the
    ROM bootloader where the app console never comes back. The firmware command
    is a clean esp_restart() and also exercises the real reboot path.
    """
    p = find_port()
    if not p:
        raise SystemExit("no serial port for reboot")
    ser = serial.Serial(p, 115200, timeout=0.3)
    try:
        ser.dtr = True      # native USB CDC only transmits while DTR is asserted
        ser.rts = False
        time.sleep(0.1)
        ser.write(b"r")
        ser.flush()
        time.sleep(0.3)
    finally:
        try:
            ser.close()
        except Exception:
            pass


def read_boot_addr(timeout=14.0):
    """Reopen after the reset and grab the first [ADV] own_addr of this boot."""
    t0 = time.time()
    while time.time() - t0 < timeout:
        p = find_port(2.0)
        if not p:
            continue
        try:
            ser = serial.Serial(p, 115200, timeout=0.3)
        except Exception:
            time.sleep(0.3)
            continue
        try:
            ser.dtr = True
            ser.rts = False
        except Exception:
            pass
        buf = ""
        t1 = time.time()
        while time.time() - t1 < 8.0:
            try:
                c = ser.read(2048)
            except Exception:
                break
            if c:
                buf += c.decode("utf-8", "replace")
                m = PAT.findall(buf)
                if m:
                    ser.close()
                    return m[-1]
        try:
            ser.close()
        except Exception:
            pass
    return None


def main():
    addrs = []
    for i in range(BOOTS):
        # Always reboot: [ADV] own_addr is printed once at boot, so a board that
        # has been running for a while cannot report its address any more.
        reboot()
        time.sleep(1.0)
        a = read_boot_addr()
        print("boot %d: %s" % (i + 1, a or "UNREADABLE"), flush=True)
        addrs.append(a)

    if any(a is None for a in addrs):
        print("FAIL: could not read the address on every boot")
        return 1
    if len(set(addrs)) != 1:
        print("FAIL: address drifted across reboots -> %s" % sorted(set(addrs)))
        return 1
    print("PASS: address stable at %s over %d boots" % (addrs[0], BOOTS))
    return 0


if __name__ == "__main__":
    sys.exit(main())
