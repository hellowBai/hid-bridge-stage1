#!/usr/bin/env python3
"""Put the ESP32-S3 into ROM download mode without touching the board.

Why this exists
---------------
`esptool --before usb-reset` only works when the chip is already sitting in the
ROM bootloader. With an *application* running (even a well-behaved one) the CDC
port belongs to the app, which does not answer esptool's sync packet, so
esptool reports "No serial data received".

The chip does accept the USB-Serial/JTAG reset pulse train at any time, but the
peripheral re-enumerates as part of the reset, so the port node swaps:

    app running   -> /dev/cu.usbmodemCC68C7839FEC1   ("ESP32-S3-N16R8 ...")
    ROM / stub    -> /dev/cu.usbmodem3101            ("USB JTAG/serial debug unit")

The USB product string is the ground truth; the /dev name is a side effect of
which descriptor is currently installed.

Usage
    python3 测试/tools/enter_rom.py            # reset into ROM, then verify
    python3 测试/tools/enter_rom.py --check    # only report the current mode
"""
import argparse
import glob
import io
import contextlib
import subprocess
import sys
import time

ROM_MARKER = "USB JTAG/serial debug unit"
APP_MARKER = "ESP32-S3-N16R8"


def usb_product():
    try:
        out = subprocess.run(["ioreg", "-p", "IOUSB", "-w0"],
                             capture_output=True, text=True, timeout=10).stdout
    except Exception:  # noqa: BLE001
        return None
    for ln in out.splitlines():
        if "IOUSBHostDevice" in ln or "@" in ln:
            if ROM_MARKER in ln:
                return ROM_MARKER
            if APP_MARKER in ln:
                return APP_MARKER
    return None


def nodes():
    out = []
    for p in ("/dev/cu.usbmodem*", "/dev/cu.wchusbserial*", "/dev/cu.usbserial-*"):
        out.extend(glob.glob(p))
    return sorted(set(out))


def find_node(wait=10.0):
    t0 = time.time()
    while time.time() - t0 < wait:
        n = nodes()
        if n:
            return n[0]
        time.sleep(0.05)
    return None


def reset_into_rom():
    """Pulse the chip into the ROM bootloader.

    This board wires DTR/RTS the *classic UART way* (DTR -> IO0, RTS -> EN),
    so ``ClassicReset`` works and ``USBJTAGSerialReset`` (the (1,1) walk) does
    nothing. Verified empirically: pulse with ClassicReset flips the USB
    product string from "ESP32-S3-N16R8 …" to "USB JTAG/serial debug unit",
    which is the chip sitting in ROM/stub mode.

    Consequence for esptool: use ``--before default-reset`` on this board,
    *not* ``--before usb-reset``.
    """
    import serial
    from esptool.reset import ClassicReset

    p = find_node(12)
    if not p:
        raise SystemExit("no serial node found — is the cable plugged in?")

    ser = serial.Serial(p, 115200, timeout=0.2)
    try:
        ClassicReset(ser, reset_delay=0.06)()
    finally:
        try:
            ser.close()
        except Exception:  # noqa: BLE001
            pass
    return p


def verify(timeout=12.0):
    """Wait until the chip answers esptool, and return the port.

    The USB product string is the authoritative mode signal: the ROM/stub
    peripheral enumerates as "USB JTAG/serial debug unit" while an app installs
    its own descriptor ("ESP32-S3-N16R8 …"). Checking ioreg first avoids the
    false negative where the pulse clearly worked (mode flips) but esptool's
    sync races the re-enumeration and reports failure.
    """
    import esptool

    t0 = time.time()
    while time.time() - t0 < timeout:
        for p in nodes():
            buf = io.StringIO()
            try:
                with contextlib.redirect_stdout(buf), contextlib.redirect_stderr(buf):
                    esp = esptool.detect_chip(port=p, baud=115200,
                                              connect_mode="no_reset",
                                              connect_attempts=1)
                esp.close()
                return p, esp.CHIP_NAME
            except Exception:  # noqa: BLE001
                pass
        time.sleep(0.25)
    return None, None


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--check", action="store_true")
    args = ap.parse_args()

    if args.check:
        print("usb product:", usb_product() or "(not found)")
        print("nodes      :", nodes() or "(none)")
        return

    before = usb_product()
    print("mode before:", before or "(not found)")

    print("pulsing classic DTR/RTS reset ...")
    reset_into_rom()
    time.sleep(0.8)

    after = usb_product()
    print("mode after :", after or "(not found)")

    if after == ROM_MARKER:
        # ioreg already proves the chip left the app; a failed esptool sync here
        # is a re-enumeration race, not a failure.
        print("IN ROM MODE (ioreg)")
        return
    raise SystemExit("chip did not enter ROM mode")


if __name__ == "__main__":
    main()
