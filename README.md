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
| WiFi / HTTP RPC | **no** — BLE demo only | **yes** — this is where the network code lives |
| Purpose | one-shot demo: draw a square, click, type `HID OK 2026` | T1–T10 self tests + serial/HTTP input channel |

> Looking for the WiFi firmware? It is **`tests/firmware/src/main.cpp`**, not
> `src/main.cpp`. The root `src/` is the older Stage-1 demo and has no WiFi code at all.
> Uploaded firmware is built by `.github/workflows/test-build.yml` →
> artifact `boardtest-firmware`.

## HTTP RPC (what a remote caller can do)

The board listens on port 80 once WiFi is up (`w`, default AP `Kaltsit`).

| Endpoint | Effect |
|---|---|
| `GET /state` | JSON: `fw/up_ms/hid/connected/ble_addr/salt/ip/rssi/ch` |
| `GET /type?t=<text>` | type an ASCII string |
| `GET /key?code=<usage>&mod=<bitmap>[&hold=1\|0]` | one key / chord |
| `GET /move?dx=&dy=[&wheel=]` | relative pointer motion |
| `GET /click?btn=left\|right\|middle[&press=1\|0]` | mouse button |
| `GET /report` | dump the ATT table to serial |

Every injection endpoint answers `409 no host connected` when no BLE host is attached,
so a caller can never mistake "queued" for "delivered".

Two clients are included:

- `tests/tools/hidrpc.py` — CLI, one line per action, exit code usable as an assertion.
- `tests/tools/webui.py` — browser console: status bar, text box, 28 shortcut keys,
  real keyboard passthrough, mouse pad, click/drag. Serves the page from 127.0.0.1 and
  reverses `/api/*` to the board so the browser is same-origin (no CORS).

## Documentation

- **`tests/README.md`** — full manual: how to build, how to flash, the serial command
  table, the HTTP RPC table, self-test list, troubleshooting table.
- `tests/tools/` — the scripts the manual refers to (`ci_build.py`, `flash_now.py`,
  `serial_cmd.py`, `hidrpc.py`, `webui.py`, host-side probes).

## Quick reference

```bash
python3 tests/tools/ci_build.py --retry 3 --interval 900 --msg "why this build"
python3 tests/tools/flash_now.py --env boardtest --read 20      # app-only, keeps NVS
python3 tests/tools/serial_cmd.py t --read 5                   # type "aaaa\r" once
python3 tests/tools/serial_cmd.py w --read 25                  # bring WiFi up
python3 tests/tools/hidrpc.py type "hello"                     # drive it over the LAN
python3 tests/tools/webui.py --open                            # browser console
```

Serial commands: `r` reboot · `i` status report · `n` new identity (salt+1) ·
`s` salt=0 · `t` type once · `T` toggle autotype · `w`/`W` WiFi on/off ·
`l` scan APs · `p <ssid> <password>` store credentials in NVS (no rebuild).

HTTP (after `w` connects, default AP `Kaltsit`): `GET /state` `/type?t=` `/key` `/move`
`/click` `/autotype` `/report`.
Verified end to end: `ip=192.168.10.106`, BLE stays encrypted (`enc=2`) while WiFi is up,
and typing through the RPC shows up on the paired host.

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
