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

// CRITICAL: two BLE HID devices MUST have different names. When both were
// named "HID-Bridge", macOS merged them into one entry, showed only the mouse,
// and the pairing spinner never completed. Distinct names let the host pair
// keyboard and mouse separately. (For a single pairing, use CompositeHID.)
BleKeyboard bleKeyboard("HID-Bridge-KB", "HID-Bridge-KB", 100);
BleMouse   bleMouse("HID-Bridge-MS", "HID-Bridge-MS", 100);

// Each device runs its own selfcheck independently as soon as it connects,
// so we don't have to wait for both to pair before seeing any action.
static int kbStep = 0;
static unsigned long kbNextAt = 0;
static bool kbDone = false;
static int msStep = 0;
static unsigned long msNextAt = 0;
static bool msDone = false;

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
  logLine("advertising as HID-Bridge-KB + HID-Bridge-MS");

  // Give both stacks a moment to register their GATT services before radio
  // starts; avoids the host seeing only one of the two peripherals.
  delay(300);
}

void loop() {
  const bool kbConn = bleKeyboard.isConnected();
  const bool msConn = bleMouse.isConnected();

  if (!kbConn || !msConn) {
    static unsigned long lastPrint = 0;
    if (millis() - lastPrint > 3000) {
      lastPrint = millis();
      Serial.printf("[SELFCHECK] waiting for BLE pairing (kb=%d mouse=%d)\n",
                    kbConn ? 1 : 0, msConn ? 1 : 0);
    }
  }

  // ---- mouse selfcheck: draws a square + left click when mouse connects ----
  if (msConn && !msDone && millis() >= msNextAt) {
    switch (msStep) {
      case 0: logLine("MS connected — mouse.move(0, 40)");      bleMouse.move(0, 40);  break;
      case 1: logLine("mouse.move(40, 0)");                      bleMouse.move(40, 0);  break;
      case 2: logLine("mouse.move(0, -40)");                     bleMouse.move(0, -40); break;
      case 3: logLine("mouse.move(-40, 0) — square done");       bleMouse.move(-40, 0); break;
      case 4: logLine("mouse.click(MOUSE_LEFT)");                bleMouse.click(MOUSE_LEFT); break;
      default: logLine("MOUSE SELFCHECK DONE"); msDone = true; return;
    }
    msStep++;
    msNextAt = millis() + 450;
  }

  // ---- keyboard selfcheck: types text when keyboard connects ----
  if (kbConn && !kbDone && millis() >= kbNextAt) {
    if (kbStep == 0) {
      logLine("KB connected — keyboard.print(\"HID OK 2026\\n\")");
      bleKeyboard.print("HID OK 2026\n");
      kbStep++;
      kbNextAt = millis() + 450;
    } else {
      logLine("KEYBOARD SELFCHECK DONE");
      kbDone = true;
    }
  }

  delay(100);
}
