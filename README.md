# Stage 1 BLE HID self-check firmware (cloud build)

Target board: ESP32-S3-WROOM-1-N16R8 (16MB Flash + 8MB OPI PSRAM), user's board.

Behavior: on boot, advertise as BLE HID device `HID-Bridge` (keyboard + mouse).
After Windows pairs, run a visible self-check: mouse draws a square, left click,
then types `HID OK 2026`. Serial logs every step at 115200 baud.

Build: GitHub Actions `build.yml` → PlatformIO → merge_bin → artifact `stage1-firmware`.

Binary offsets (ESP32-S3, NOT classic ESP32):
- `0x0` bootloader.bin
- `0x8000` partitions.bin
- `0x10000` firmware.bin
- merged.bin flashes at `0x0` in one shot.

BLE libs vendored from T-vK (MIT), with one patch:
- `BleKeyboard.cpp` authentication mode changed from `ESP_LE_AUTH_REQ_SC_MITM_BOND`
  to `ESP_LE_AUTH_BOND` to avoid reboot loop on ESP32-S3 (issue #152).
