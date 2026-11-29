#!/usr/bin/env python3
"""Flash the board test firmware and grade its serial self-test report.

Usage:
    python3 测试/tools/run_board_test.py                 # flash 测试/build/merged.bin, then grade
    python3 测试/tools/run_board_test.py --no-flash      # just read serial and grade
    python3 测试/tools/run_board_test.py --port /dev/cu.usbmodem3101
    python3 测试/tools/run_board_test.py --hid-wait 60   # wait up to 60s for a BLE host to connect

Writes 测试/logs/boardtest-<ts>.log and 测试/logs/boardtest-<ts>.json.
Exit code 0 = all static tests PASS, 1 = something failed, 2 = harness error.
"""
import argparse
import glob
import json
import os
import re
import subprocess
import sys
import time

ROOT = "/Users/allen/Documents/project/鼠标模拟"
BIN = os.path.join(ROOT, "测试", "build", "merged.bin")
LOGDIR = os.path.join(ROOT, "测试", "logs")

LINE_RE = re.compile(r"^\[(?P<tag>[A-Z0-9_]+)\] (?P<verdict>PASS|FAIL) ?(?P<detail>.*)$")
END_RE = re.compile(r"^###TEST_END static=(?P<p>\d+)/(?P<t>\d+) hid=(?P<hid>\S+)")


def find_port():
    for pat in ("/dev/cu.usbmodem*", "/dev/cu.wchusbserial*", "/dev/cu.SLAB_USBtoUART*"):
        hits = sorted(glob.glob(pat))
        if hits:
            return hits[0]
    return None


def open_serial(timeout=30):
    """Open the log port once and keep it.

    Port preference: CH343P UART (port ①, /dev/cu.wchusbserial*) first, then the
    native USB (/dev/cu.usbmodem*).

    Do NOT assert DTR on the USB-Serial/JTAG port: on ESP32-S3 the USB-JTAG
    peripheral maps DTR/RTS onto reset/boot, so asserting DTR resets the chip,
    the node disappears, and a reopen loop turns into a permanent reset loop
    ("Device not configured" / 0 bytes forever).
    """
    import serial

    t0 = time.time()
    last = None
    while time.time() - t0 < timeout:
        cands = (sorted(glob.glob("/dev/cu.wchusbserial*")) +
                 sorted(glob.glob("/dev/cu.SLAB_USBtoUART*")) +
                 sorted(glob.glob("/dev/cu.usbmodem*")))
        for p in cands:
            try:
                ser = serial.Serial()
                ser.port = p
                ser.baudrate = 115200
                ser.timeout = 0.3
                ser.dtr = False       # before open: avoid the USB-JTAG reset trap
                ser.rts = False
                ser.open()
                ser.reset_input_buffer()
            except Exception as e:  # noqa: BLE001
                last = "%s: %s" % (p, e)
                time.sleep(0.3)
                continue

            print("serial:", p)
            return ser, p

        time.sleep(0.5)
    raise SystemExit("cannot open serial port within %ds (last: %s)" % (timeout, last))


def flash(port):
    if not os.path.isfile(BIN):
        raise SystemExit("missing %s — run publish_and_build.py first" % BIN)
    print("flashing %s -> %s" % (os.path.basename(BIN), port))
    cmd = [sys.executable, "-m", "esptool", "--chip", "esp32s3",
           "-p", port, "-b", "921600",
           "write_flash", "--flash_size", "16MB", "0x0", BIN]
    r = subprocess.run(cmd, capture_output=True, text=True)
    tail = "\n".join((r.stdout + r.stderr).strip().splitlines()[-12:])
    print(tail)
    if r.returncode != 0:
        raise SystemExit("flash failed (exit %d)" % r.returncode)
    time.sleep(2.0)  # USB re-enumeration


def read_report(hid_wait, timeout=90):
    ser, port = open_serial()

    buf = ""
    results = {}
    end = None
    hid = None
    t0 = time.time()
    print("reading serial (up to %ds)..." % timeout)
    try:
        while time.time() - t0 < timeout:
            chunk = ser.read(4096)
            if chunk:
                buf += chunk.decode("utf-8", "replace")
            # grade the newest complete block
            if "###TEST_END" in buf:
                for raw in buf.splitlines():
                    line = raw.strip()
                    m = LINE_RE.match(line)
                    if m:
                        results[m.group("tag")] = (m.group("verdict"), m.group("detail"))
                    m = END_RE.match(line)
                    if m:
                        end = m
                if end and hid_wait <= 0:
                    break
                if end:
                    hid = end.group("hid")
                    if hid in ("DONE",):
                        break
            if hid_wait > 0 and time.time() - t0 > hid_wait:
                break
    finally:
        ser.close()

    if not end:
        raise SystemExit("no ###TEST_END seen on %s — firmware not running?" % port)

    return buf, results, end, hid, port


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--port")
    ap.add_argument("--no-flash", action="store_true")
    ap.add_argument("--hid-wait", type=int, default=0,
                    help="seconds to wait for a BLE host to connect (0 = don't wait)")
    args = ap.parse_args()

    if not args.no_flash:
        port = args.port or find_port()
        if not port:
            raise SystemExit("no USB serial port found (board plugged in?)")
        print("port:", port)
        flash(port)

    buf, results, end, hid, port = read_report(args.hid_wait)

    os.makedirs(LOGDIR, exist_ok=True)
    ts = time.strftime("%Y%m%d-%H%M%S")
    logpath = os.path.join(LOGDIR, "boardtest-%s.log" % ts)
    with open(logpath, "w", encoding="utf-8") as f:
        f.write(buf)
    print("\nlog ->", os.path.relpath(logpath, ROOT))

    print("\n%-18s %-6s %s" % ("TEST", "RESULT", "DETAIL"))
    print("-" * 96)
    failed = []
    for tag in sorted(results):
        verdict, detail = results[tag]
        if verdict == "FAIL":
            failed.append(tag)
        print("%-18s %-6s %s" % (tag, verdict, detail[:64]))

    passed, total = int(end.group("p")), int(end.group("t"))
    print("-" * 96)
    print("static: %d/%d passed   hid: %s" % (passed, total, hid))

    report = {
        "ts": ts, "port": port,
        "static_passed": passed, "static_total": total,
        "hid": hid,
        "failed": failed,
        "results": {k: {"verdict": v[0], "detail": v[1]} for k, v in results.items()},
    }
    jpath = os.path.join(LOGDIR, "boardtest-%s.json" % ts)
    with open(jpath, "w", encoding="utf-8") as f:
        json.dump(report, f, ensure_ascii=False, indent=2)
    print("report ->", os.path.relpath(jpath, ROOT))

    if failed or passed != total:
        print("\nRESULT: FAIL (%s)" % ", ".join(failed or ["count mismatch"]))
        return 1
    print("\nRESULT: PASS")
    return 0


if __name__ == "__main__":
    sys.exit(main())
