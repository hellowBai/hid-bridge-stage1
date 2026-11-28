/*
 * stage1_selfcheck.cpp — CompositeHID single-device BLE HID selfcheck.
 *
 * Board: ESP32-S3-WROOM-1-N16R8 (16MB Flash DIO + 8MB Octal PSRAM)
 * Framework: Arduino core 2.0.17 (espressif32@6.7.0)
 * BLE stack: NimBLE-Arduino 2.1.2 + ESP32-BLE-CompositeHID 0.4.0 + Callback
 *
 * WHY CompositeHID: the previous two-device approach (T-vK BleKeyboard +
 * BleMouse, both named "HID-Bridge") caused macOS to show only one device,
 * the pairing spinner never completed, and the radio threw
 * "BT_HCI: CC evt: op=0x2022, status=0x2" from two simultaneous BLE instances.
 * One composite peripheral advertises keyboard+mouse together: single pairing.
 *
 * Acceptance: advertising -> connect -> mouse draws a 40x40 square ->
 * left click -> keyboard types "HID OK 2026" -> serial logs every step.
 * Serial goes to UART0 (CH343P port ①): ARDUINO_USB_CDC_ON_BOOT=0.
 */
#include <Arduino.h>
#include <BleCompositeHID.h>
#include <KeyboardDevice.h>
#include <MouseDevice.h>

static KeyboardDevice *keyboard = nullptr;
static MouseDevice *mouse = nullptr;
static BleCompositeHID hid("HIDBridge-S3", "HIDBridge-S3", 100);

static int step = 0;
static unsigned long nextAt = 0;
static bool done = false;
static unsigned long lastNoConn = 0;

static void logLine(const char *s) {
  Serial.print("[SELFCHECK] ");
  Serial.println(s);
}

void setup() {
  Serial.begin(115200);
  delay(200);
  logLine("boot — ESP32-S3 N16R8 / CompositeHID (NimBLE) single device");

  KeyboardConfiguration kbCfg;
  kbCfg.setAutoReport(false);
  keyboard = new KeyboardDevice(kbCfg);

  MouseConfiguration msCfg;
  msCfg.setAutoReport(false);
  mouse = new MouseDevice(msCfg);

  hid.addDevice(keyboard);
  hid.addDevice(mouse);
  hid.begin();
  logLine("advertising as HIDBridge-S3 (composite keyboard + mouse)");
  // 打印实际 BLE 地址，便于确认随机静态地址生效
  {
    NimBLEAddress addr = NimBLEDevice::getAddress();
    Serial.printf("[SELFCHECK] BLE MAC = %s\n", addr.toString().c_str());
  }
}

void loop() {
  if (!hid.isConnected()) {
    if (millis() - lastNoConn > 3000) {
      lastNoConn = millis();
      logLine("waiting for BLE pairing...");
    }
    delay(200);
    return;
  }

  if (done) {
    delay(1000);
    return;
  }
  if (millis() < nextAt) return;

  switch (step) {
    case 0:
      logLine("connected — mouseMove(0, 40)");
      mouse->mouseMove(0, 40); mouse->sendMouseReport();
      break;
    case 1:
      logLine("mouseMove(40, 0)");
      mouse->mouseMove(40, 0); mouse->sendMouseReport();
      break;
    case 2:
      logLine("mouseMove(0, -40)");
      mouse->mouseMove(0, -40); mouse->sendMouseReport();
      break;
    case 3:
      logLine("mouseMove(-40, 0) — square done");
      mouse->mouseMove(-40, 0); mouse->sendMouseReport();
      break;
    case 4:
      logLine("mousePress(L)");
      mouse->mousePress(MOUSE_LOGICAL_LEFT_BUTTON); mouse->sendMouseReport();
      break;
    case 5:
      logLine("mouseRelease(L)");
      mouse->mouseRelease(MOUSE_LOGICAL_LEFT_BUTTON); mouse->sendMouseReport();
      break;
    case 6:
      logLine("keyboard type HID OK 2026");
      // CompositeHID keyPress() takes HID scancodes, not ASCII.
      {
        static const uint8_t text[] = {
          KEY_H, KEY_I, KEY_D, KEY_SPACE,
          KEY_O, KEY_K, KEY_SPACE,
          KEY_2, KEY_0, KEY_2, KEY_6,
          KEY_ENTER
        };
        for (uint8_t kc : text) {
          keyboard->keyPress(kc);
          keyboard->sendKeyReport();
          keyboard->keyRelease(kc);
          keyboard->sendKeyReport();
        }
      }
      break;
    default:
      logLine("ALL DONE — stage 1 PASS if cursor square + text appeared");
      done = true;
      return;
  }
  step++;
  nextAt = millis() + 450;
}
