#!/usr/bin/env python3
"""Send a line to the board's serial console and print what it answers.

    python3 测试/tools/serial_cmd.py n          # salt+1 and reboot (new identity)
    python3 测试/tools/serial_cmd.py i --read 5 # emit one HID report now
    python3 测试/tools/serial_cmd.py r --read 20

Kept separate from flash_now.py on purpose: flashing forces the ROM bootloader
(DTR/RTS pulse), which would restart the chip and lose the running state.
"""
import argparse
import glob
import sys
import time

PATTERNS = ("/dev/cu.usbmodem*", "/dev/cu.wchusbserial*", "/dev/cu.usbserial-*")


def node():
    for p in PATTERNS:
        hits = sorted(glob.glob(p))
        if hits:
            return hits[0]
    raise SystemExit("no serial node — cable plugged in?")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("cmd", help="single character, e.g. r / i / n")
    ap.add_argument("--read", type=float, default=8.0, help="seconds to listen")
    a = ap.parse_args()

    import serial

    p = node()
    print("port %s -> send %r, listen %.1fs" % (p, a.cmd, a.read))
    ser = serial.Serial(p, 115200, timeout=0.2)
    time.sleep(0.3)
    ser.reset_input_buffer()
    ser.write((a.cmd + "\n").encode())
    ser.flush()

    t0 = time.time()
    buf = ""
    while time.time() - t0 < a.read:
        chunk = ser.read(4096)
        if chunk:
            text = chunk.decode("utf-8", "replace")
            buf += text
            sys.stdout.write(text)
            sys.stdout.flush()
    ser.close()
    print("\n--- %d bytes ---" % len(buf))


if __name__ == "__main__":
    main()
