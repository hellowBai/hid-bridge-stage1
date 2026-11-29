#!/usr/bin/env python3
"""Flash a firmware from 测试/build/ and print what it says on the wire.

One command, the whole loop:

    python3 测试/tools/flash_now.py --env boardtest --read 25

What it does, in order:

  1. Finds the serial node and forces the chip into the ROM bootloader with a
     *classic* DTR/RTS pulse. This board wires DTR->IO0 and RTS->EN like a UART
     bridge; the USB-Serial/JTAG pulse train does nothing here. Because it is a
     hardware reset it works even while the running firmware is stuck in a
     ~300 ms crash loop -- that is the whole point.
  2. `esptool write-flash --before default-reset --after watchdog-reset`.
     `--after hard-reset` is *not* enough on this board: the RTS pulse does not
     reboot it, so the chip stays in the stub and looks "alive but silent".
     A watchdog reset always reboots it into the new app.
  3. Optionally listens on the freshly enumerated USB CDC port and prints /
     saves the log to 测试/logs/.

Options
    --env NAME     boardtest | minboot | nopsram | psramqspi | probe
    --bin PATH     explicit image instead of --env
    --read N       seconds to listen after flashing (0 = don't)
    --baud N       flash baud, default 460800
    --list         show which images exist
"""
import argparse
import glob
import os
import subprocess
import sys
import time

ROOT = "/Users/allen/Documents/project/鼠标模拟"
BUILD = os.path.join(ROOT, "测试", "build")
LOGS = os.path.join(ROOT, "测试", "logs")

# Default: write the *app image only*, at the ota_0 offset from
# 测试/firmware/partitions_test.csv.
#
# The merged image starts at 0x0 and therefore also rewrites the NVS partition
# (0x9000) and otadata (0xE000). NVS is where the BLE bonding keys and our
# address salt live, so every merged flash silently unpaired the board while the
# Mac kept its half of the bond -- the host then answers
# "Peer removed pairing information" and refuses to connect. Use --full only
# when you actually want a clean slate.
IMAGES = {
    "boardtest": ("boardtest-firmware.bin", "0x10000"),
    "minboot": ("minboot-firmware.bin", "0x10000"),
    "nopsram": ("nopsram-firmware.bin", "0x10000"),
    "psramqspi": ("psramqspi-firmware.bin", "0x10000"),
    "probe": ("probe-firmware.bin", "0x10000"),
}

# Everything, bootloader and partition table included — wipes NVS.
MERGED = {
    "boardtest": "merged.bin",
    "minboot": "minboot-merged.bin",
    "nopsram": "nopsram-merged.bin",
    "psramqspi": "psramqspi-merged.bin",
    "probe": "probe-merged.bin",
}

NODE_PATTERNS = ("/dev/cu.usbmodem*", "/dev/cu.wchusbserial*", "/dev/cu.usbserial-*")


def nodes():
    out = []
    for p in NODE_PATTERNS:
        out.extend(glob.glob(p))
    return sorted(set(out))


def find_node(wait=12.0):
    t0 = time.time()
    while time.time() - t0 < wait:
        n = nodes()
        if n:
            return n[0]
        time.sleep(0.05)
    return None


def usb_mode():
    """'ROM' once the chip is in the bootloader/stub, 'APP' while an app runs."""
    try:
        out = subprocess.run(["ioreg", "-p", "IOUSB", "-w0"],
                             capture_output=True, text=True, timeout=10).stdout
    except Exception:  # noqa: BLE001
        return "?"
    if "USB JTAG/serial debug unit" in out:
        return "ROM"
    if "ESP32-S3" in out:
        return "APP"
    return "?"


def pulse_bootloader():
    """Classic DTR/RTS reset -> ROM bootloader. Returns True if it took."""
    import serial
    from esptool.reset import ClassicReset

    p = find_node(12)
    if not p:
        print("no serial node — cable plugged in?")
        return False
    ser = serial.Serial(p, 115200, timeout=0.2)
    try:
        ClassicReset(ser, reset_delay=0.06)()
    except Exception as e:  # noqa: BLE001
        print("pulse error: %r" % (e,))
        return False
    finally:
        try:
            ser.close()
        except Exception:  # noqa: BLE001
            pass
    time.sleep(0.6)
    return usb_mode() == "ROM"


def flash(bin_path, baud, offset="0x0", attempts=3):
    for i in range(1, attempts + 1):
        p = find_node(12)
        if not p:
            raise SystemExit("no serial node — cable plugged in?")
        mode = usb_mode()
        print("[%d/%d] %s on %s (mode=%s)"
              % (i, attempts, os.path.basename(bin_path), p, mode), flush=True)

        # An app that answers nothing (or is crash-looping) cannot be flashed
        # directly: pulse it into the bootloader first, then talk to it with
        # --before no-reset. `--before default-reset` alone is not enough --
        # esptool opens the port and the running app eats the sync packet.
        if mode != "ROM":
            print("    pulsing into bootloader ...", flush=True)
            if not pulse_bootloader():
                print("    pulse did not reach ROM mode, retrying anyway")
            p = find_node(12)
            if not p:
                time.sleep(1.0)
                continue

        cmd = [sys.executable, "-m", "esptool", "--chip", "esp32s3", "-p", p,
               "--before", "no-reset", "--after", "watchdog-reset",
               "-b", str(baud), "write-flash",
               "--flash-size", "16MB", offset, bin_path]
        r = subprocess.run(cmd, capture_output=True, text=True)
        tail = (r.stdout + r.stderr).strip().splitlines()
        for ln in tail[-6:]:
            print("   ", ln)
        if r.returncode == 0 and "Hash of data verified" in (r.stdout + r.stderr):
            return True
        print("    -> failed, retrying")
        time.sleep(1.0)
    return False


def read_log(seconds, hint=None):
    import serial

    os.makedirs(LOGS, exist_ok=True)
    stamp = time.strftime("%Y%m%d-%H%M%S")
    path = os.path.join(LOGS, "run-%s.log" % stamp)

    buf = bytearray()
    ser = None
    t0 = time.time()
    print("\n--- serial (%.0fs) ---" % seconds, flush=True)
    while time.time() - t0 < seconds:
        if ser is None:
            for p in ([hint] if hint else []) + nodes():
                if not p or not os.path.exists(p):
                    continue
                try:
                    ser = serial.Serial(p, 115200, timeout=0.3)
                    # DTR high tells USBCDC the host is listening; RTS stays low
                    # so the EN pin is not pulled and the chip is not reset.
                    ser.dtr = True
                    ser.rts = False
                    print("[open] %s" % p, flush=True)
                    break
                except Exception:  # noqa: BLE001
                    ser = None
            if ser is None:
                time.sleep(0.2)
                continue
        try:
            chunk = ser.read(4096)
        except Exception:  # noqa: BLE001
            ser = None
            continue
        if chunk:
            buf += chunk
            sys.stdout.write(chunk.decode("utf-8", "replace"))
            sys.stdout.flush()

    if ser is not None:
        try:
            ser.close()
        except Exception:  # noqa: BLE001
            pass
    with open(path, "wb") as f:
        f.write(buf)
    print("\n[log %d bytes] %s" % (len(buf), path), flush=True)
    return path, bytes(buf)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--env", choices=sorted(IMAGES))
    ap.add_argument("--bin")
    ap.add_argument("--read", type=int, default=0)
    ap.add_argument("--baud", type=int, default=460800)
    ap.add_argument("--list", action="store_true")
    ap.add_argument("--full", action="store_true",
                    help="flash the merged image from 0x0 (also wipes NVS/bonds)")
    args = ap.parse_args()

    if args.list:
        for env, (name, off) in sorted(IMAGES.items()):
            p = os.path.join(BUILD, name)
            size = "%9d B" % os.path.getsize(p) if os.path.exists(p) else "  (missing)"
            print("%-11s %-26s @%-8s %s" % (env, name, off, size))
        return

    offset = "0x0"
    if args.bin:
        bin_path = args.bin
    elif args.env:
        name, offset = IMAGES[args.env]
        if args.full:
            name, offset = MERGED[args.env], "0x0"
        bin_path = os.path.join(BUILD, name)
    else:
        raise SystemExit("need --env or --bin (try --list)")
    if not os.path.exists(bin_path):
        raise SystemExit("image not found: %s" % bin_path)

    print("mode:", usb_mode(), "| nodes:", nodes() or "none")
    print("writing %s -> %s%s"
          % (os.path.basename(bin_path), offset,
             "   (FULL: NVS and bonds are wiped)" if offset == "0x0" else "   (app only: NVS kept)"))
    if not flash(bin_path, args.baud, offset):
        raise SystemExit("flash failed — try holding BOOT while tapping RST, then rerun")

    if args.read:
        time.sleep(1.2)
        read_log(args.read)


if __name__ == "__main__":
    main()
