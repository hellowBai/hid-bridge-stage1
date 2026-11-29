#!/usr/bin/env python3
"""Scan BLE advertisements and dump everything macOS exposes about HID-Bridge-Test.

Purpose: find out why macOS shows the device without a "Connect" button.
We need to see, per advertisement:
  - address + address_type  (random static => MAC changes every boot => ghost rows)
  - local_name
  - service_uuids           (must contain 00001812-0000-1000-8000-00805f9b34fb = HID)
  - kCBAdvDataIsConnectable (must be True, else macOS greys out the row)
  - manufacturer / service data, tx power, rssi
"""
import asyncio
import sys

from bleak import BleakScanner

HID_SVC = "00001812-0000-1000-8000-00805f9b34fb"
TARGET = "hid-bridge-test"


def on_detect(device, adv):
    name = (adv.local_name or device.name or "").strip()
    if TARGET not in name.lower():
        return
    print("-" * 68)
    print(f"name        : {name!r}")
    print(f"address     : {device.address}   (macOS uuid, opaque)")
    print(f"rssi        : {adv.rssi} dBm")
    print(f"service_uuids: {adv.service_uuids}")
    print(f"  HID 0x1812 present : {HID_SVC in [u.lower() for u in adv.service_uuids]}")
    print(f"service_data: {dict(adv.service_data)}")
    print(f"manufacturer: {dict(adv.manufacturer_data)}")
    print(f"tx_power    : {adv.tx_power}")
    extra = getattr(adv, "platform_data", None)
    print(f"platform_data: {extra}")
    if extra:
        conn = extra.get("kCBAdvDataIsConnectable")
        print(f"  >>> kCBAdvDataIsConnectable = {conn}")
    sys.stdout.flush()


async def main(seconds: float = 8.0):
    print(f"scanning {seconds:.0f}s for {TARGET} ...")
    scanner = BleakScanner(detection_callback=on_detect)
    await scanner.start()
    await asyncio.sleep(seconds)
    await scanner.stop()
    devs = await scanner.get_discovered_devices()
    print("-" * 68)
    print(f"total discovered: {len(devs)}")
    hits = [d for d in devs if TARGET in (d.name or "").lower()]
    print(f"matching {TARGET}: {len(hits)}")
    for d in hits:
        print(f"   {d.address}  name={d.name!r}")
    if not hits:
        print("!! device not advertising right now, or scan blocked (Bluetooth permission?)")


if __name__ == "__main__":
    secs = float(sys.argv[1]) if len(sys.argv) > 1 else 8.0
    asyncio.run(main(secs))
