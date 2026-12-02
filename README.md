# HID 桥固件（云编译）

ESP32-S3-WROOM-1-N16R8（16MB Flash + 8MB PSRAM）的 HID 桥固件：BLE HID（键盘 + 鼠标，设备名 `HID-Bridge-Test`）+ WiFi STA + 板载 Web 控制台。连上板子所在 WiFi 后，浏览器打开 `http://<板子IP>/` 即可用网页控制键鼠，无需本地代理。

## 目录结构

- `src/`：固件源码（main.cpp / console_html.h / minboot.cpp / probe.cpp）
- `lib/`：BLE HID 库（BleKeyboard / BleMouse / CompositeHID / Callback / NimBLE-Arduino）
- `boards/`：板型 JSON
- `platformio.ini`、`partitions_test.csv`：PlatformIO 工程配置
- `tests/README.md`、`tests/tools/`：详细文档与本地工具

## 编译

GitHub Actions → **Build HID bridge firmware**（`.github/workflows/build.yml`）→ **Run workflow**。

两个可填参数，烧进固件：

- `wifi_ssid`：WiFi 名称
- `wifi_pwd`：WiFi 密码

留空则回退到仓库 Secrets（`WIFI_SSID` / `WIFI_PWD`）。源码里只有占位符，真实口令不进 git 历史。

编译产物：`boardtest-firmware` artifact → `merged.bin`。

运行时也能用串口 `p <ssid> <password>` 改 WiFi，写入 NVS 掉电不丢，优先于编译期的值。

## 烧录

```bash
esptool --chip esp32s3 --port <CH343P串口> --baud 921600 write-flash 0x0 merged.bin
```

ESP32-S3 偏移：`0x0` bootloader、`0x8000` partitions、`0x10000` firmware；`merged.bin` 一次性从 `0x0` 烧入。用 CH343P UART0 口，别用原生 USB-JTAG 口（DTR/RTS 会导致复位循环）。

BLE 库补丁：BleKeyboard.cpp 的认证模式从 `ESP_LE_AUTH_REQ_SC_MITM_BOND` 改为 `ESP_LE_AUTH_BOND`，避开 ESP32-S3 重启循环（issue #152）。
