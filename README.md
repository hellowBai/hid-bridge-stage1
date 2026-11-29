# HID-Bridge: ESP32-S3 WiFi/serial → BLE HID bridge

Target board: ESP32-S3-WROOM-1-N16R8 (16 MB Flash + 8 MB OPI PSRAM).

A host drives this board over **serial** or **HTTP**, and the board replays the input
into the paired computer through **BLE HID** (keyboard + mouse). No driver on the target.

## Two firmwares

| | `build.yml` | `test-build.yml` |
|---|---|---|
| Name | Stage 1 self-check | **board test (the one you want)** |
| Source | `src/` | `tests/firmware/` |
| Artifact | `stage1-firmware` | `boardtest-firmware` |
| Purpose | one-shot demo: draw a square, click, type `HID OK 2026` | T1–T10 self tests + serial/HTTP input channel |

## Documentation

- **`tests/README.md`** — full manual: how to build, how to flash, the serial command
  table, the HTTP RPC table, self-test list, troubleshooting table.
- `tests/tools/` — the scripts the manual refers to (`ci_build.py`, `flash_now.py`,
  `serial_cmd.py`, host-side probes).

## Quick reference

```bash
python3 tests/tools/ci_build.py --retry 3 --interval 900 --msg "why this build"
python3 tests/tools/flash_now.py --env boardtest --read 20      # app-only, keeps NVS
python3 tests/tools/serial_cmd.py t --read 5                   # type "aaaa\r" once
```

Serial commands: `r` reboot · `i` status report · `n` new identity (salt+1) ·
`s` salt=0 · `t` type once · `T` toggle autotype · `w`/`W` WiFi on/off ·
`l` scan APs · `p <ssid> <password>` store credentials in NVS (no rebuild).

HTTP (after `w` connects, default AP `Kaltsit`): `GET /state` `/type` `/autotype` `/report`.
Verified end to end: `ip=192.168.10.106`, BLE stays encrypted (`enc=2`) while WiFi is up.

## Flashing

Binary offsets (ESP32-S3, NOT classic ESP32):

- `0x0` bootloader.bin
- `0x8000` partitions.bin
- `0x10000` firmware.bin (app — **preferred, keeps the NVS bond + address salt**)
- `merged.bin` flashes at `0x0` and **erases NVS**

Flashing `merged.bin` wipes the BLE bonding keys, so the host then reports
`Peer removed pairing information`. Use the app-only path unless the partition
table itself changed.

## BLE libs

Vendored from T-vK (MIT) and Mystfit, with these patches:

- `BleKeyboard.cpp` authentication `ESP_LE_AUTH_REQ_SC_MITM_BOND` → `ESP_LE_AUTH_BOND`
  (reboot loop on ESP32-S3, issue #152).
- `BleCompositeHID`: call `startServices()` before advertising (otherwise the GATT
  database stays empty and no host ever sees service `0x1812`).
- `BleConnectionStatus`: restart advertising on disconnect, and call
  `NimBLEDevice::startSecurity()` on connect (HID must run on an encrypted link).
- Appearance `0x03C1` (HID keyboard) instead of `0x03C0`, otherwise macOS gives the
  device no Connect button.
- Address salt (`hidBridgeAddrSalt`) so the BLE address can be rotated on demand:
  hosts cache the GATT table per address, so adding services requires a new identity.
