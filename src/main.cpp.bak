/*
 * stage1_selfcheck.ino
 *
 * Stage 1 firmware: BLE HID only, no WiFi / no RPC.
 * Derived from the open-source project johnmerm/hid_bridge (MIT),
 * esp32/hd_bridge_variants/hid_bridge.ino — we reuse its BleKeyboard/BleMouse
 * setup and HID calls instead of writing a new stack.
 *
 * Acceptance criterion (see vault doc 三阶段落地路线.md §1.7):
 *   advertising -> connected -> mouse draws a square -> left click ->
 *   keyboard types "HID OK 2026" -> serial logs every step.
 *
 * Board: ESP32-S3-WROOM-1-N16R8 (user's board).
 * Build settings (MUST match, see 硬件规格.md §5):
 *   esp32:esp32@2.0.17  (Bluedroid; core 3.x switches S3 to NimBLE and breaks these libs)
 *   Board: ESP32S3 Dev Module
 *   Flash Size: 16MB (128Mb); PSRAM: OPI PSRAM
 *   USB CDC On Boot: Enabled; USB Mode: Hardware CDC and JTAG
 *
 * STATUS: NOT COMPILED OR FLASHED YET. There is no local toolchain and the
 * user has not authorized uploading source to a cloud compiler. Compile and
 * flash only after that authorization. Serving as a ready-to-build artifact.
 */

#include <Arduino.h>
#include <BleKeyboard.h>
#include <BleMouse.h>

// Two independent BLE HID devices, same as hid_bridge.
// Windows will pair them as keyboard + mouse. For a single pairing, switch to
// ESP32-BLE-CompositeHID + NimBLE-Arduino 2.x (requires core 3.x) instead.
BleKeyboard bleKeyboard("HID-Bridge", "HID-Bridge", 100);
BleMouse   bleMouse("HID-Bridge", "HID-Bridge", 100);

static int step = 0;
static unsigned long nextAt = 0;
static bool done = false;

static void logLine(const char *s) {
  Serial.print("[SELFCHECK] ");
  Serial.println(s);
}

void setup() {
  Serial.begin(115200);
  delay(200);
  logLine("boot — ESP32-S3 N16R8 / BLE HID only");
  bleKeyboard.begin();
  bleMouse.begin();
  logLine("advertising as HID-Bridge (keyboard + mouse)");
}

void loop() {
  const bool connected = bleKeyboard.isConnected() && bleMouse.isConnected();

  if (!connected) {
    static unsigned long lastPrint = 0;
    if (millis() - lastPrint > 3000) {
      lastPrint = millis();
      Serial.printf("[SELFCHECK] waiting for BLE pairing (kb=%d mouse=%d)\n",
                    bleKeyboard.isConnected() ? 1 : 0,
                    bleMouse.isConnected() ? 1 : 0);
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
      logLine("connected — mouse.move(0, 40)");
      bleMouse.move(0, 40);
      break;
    case 1:
      logLine("mouse.move(40, 0)");
      bleMouse.move(40, 0);
      break;
    case 2:
      logLine("mouse.move(0, -40)");
      bleMouse.move(0, -40);
      break;
    case 3:
      logLine("mouse.move(-40, 0) — square done");
      bleMouse.move(-40, 0);
      break;
    case 4:
      logLine("mouse.click(MOUSE_LEFT)");
      bleMouse.click(MOUSE_LEFT);
      break;
    case 5:
      logLine("keyboard.print(\"HID OK 2026\\n\")");
      bleKeyboard.print("HID OK 2026\n");
      break;
    default:
      logLine("ALL DONE — stage 1 PASS if cursor moved and text appeared");
      done = true;
      return;
  }
  step++;
  nextAt = millis() + 450;
}
