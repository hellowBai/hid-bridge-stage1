/*
 * stage1_selfcheck.cpp — CompositeHID single-device BLE HID selfcheck.
 *
 * Board: ESP32-S3-WROOM-1-N16R8 (16MB Flash DIO + 8MB Octal PSRAM)
 * Framework: Arduino core 2.0.17 (espressif32@6.7.0)
 * BLE stack: NimBLE-Arduino 2.3.9 + ESP32-BLE-CompositeHID 0.4.0 + Callback
 *
 * WHY CompositeHID: two same-named Bluedroid peripherals broke macOS pairing.
 * One composite peripheral advertises keyboard+mouse together: single pairing.
 *
 * LOGGING: every line is mirrored to BOTH physical ports:
 *   - Serial  = native USB-Serial-JTAG (when ARDUINO_USB_CDC_ON_BOOT=1)
 *   - Serial0 = UART0 / CH343P header
 * so logs are readable no matter which Type-C port is plugged in.
 *
 * Acceptance: advertising -> connect -> mouse draws a 40x40 square ->
 * left click -> keyboard types "HID OK 2026" -> serial logs every step.
 */
#include <Arduino.h>
#include <stdarg.h>
#include <NimBLEDevice.h>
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
static unsigned long lastHeartbeat = 0;
static bool wasConnected = false;

/* ---- logging: mirror to BOTH ports, formatted ---- */
static void logf(const char *fmt, ...) {
  char buf[256];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(buf, sizeof(buf), fmt, ap);
  va_end(ap);
  Serial.print("[SELFCHECK] ");
  Serial.println(buf);
#if ARDUINO_USB_CDC_ON_BOOT
  Serial0.print("[SELFCHECK] ");
  Serial0.println(buf);
#endif
}

static void logLine(const char *s) { logf("%s", s); }

void setup() {
  Serial.begin(115200);
#if ARDUINO_USB_CDC_ON_BOOT
  Serial0.begin(115200);
#endif
  delay(200);
  logLine("===== boot =====");
  logLine("board   : ESP32-S3 N16R8 / CompositeHID (NimBLE) single device");
  logf("chip    : model=%s rev=%d", ESP.getChipModel(), (int)ESP.getChipRevision());
  logf("flash   : size=%d B", (int)ESP.getFlashChipSize());
  logf("psram   : size=%d B", (int)ESP.getPsramSize());
  logf("heap    : free=%d B", (int)ESP.getFreeHeap());
  logLine("init    : creating KeyboardDevice");

  KeyboardConfiguration kbCfg;
  kbCfg.setAutoReport(false);
  keyboard = new KeyboardDevice(kbCfg);
  logf("init    : KeyboardDevice %s", keyboard ? "OK" : "FAILED");
  logLine("init    : creating MouseDevice");

  MouseConfiguration msCfg;
  msCfg.setAutoReport(false);
  mouse = new MouseDevice(msCfg);
  logf("init    : MouseDevice %s", mouse ? "OK" : "FAILED");

  hid.addDevice(keyboard);
  hid.addDevice(mouse);
  logLine("init    : devices added (keyboard + mouse)");
  logLine("init    : calling hid.begin()");
  hid.begin();
  logLine("advertising as HIDBridge-S3 (composite keyboard + mouse)");

  /* Print actual BLE MAC so we can confirm random static addr took effect. */
  {
    NimBLEAddress addr = NimBLEDevice::getAddress();
    logf("BLE MAC = %s", addr.toString().c_str());
  }
  logf("setup   : done, step=%d heap=%d B", step, (int)ESP.getFreeHeap());
}

void loop() {
  const bool connected = hid.isConnected();

  /* Connection / disconnection edge events — logged once, not every loop. */
  if (connected != wasConnected) {
    logf("EVENT   : BLE %s (t=%lu ms)", connected ? "CONNECTED" : "DISCONNECTED", millis());
    wasConnected = connected;
    if (!connected) {
      /* Host dropped link: reset state machine so a reconnect replays selfcheck. */
      logf("EVENT   : resetting selfcheck state (was step=%d done=%d)", step, done ? 1 : 0);
      step = 0;
      done = false;
      nextAt = 0;
    }
  }

  /* Periodic heartbeat: proves app is alive even while waiting for pairing. */
  if (millis() - lastHeartbeat > 5000) {
    lastHeartbeat = millis();
    logf("HEARTBEAT t=%lu ms connected=%d step=%d done=%d heap=%d B",
         millis(), connected ? 1 : 0, step, done ? 1 : 0, (int)ESP.getFreeHeap());
  }

  if (!connected) {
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
      logf("STEP %d: mouseMove(0, 40) t=%lu", step, millis());
      mouse->mouseMove(0, 40); mouse->sendMouseReport();
      break;
    case 1:
      logf("STEP %d: mouseMove(40, 0) t=%lu", step, millis());
      mouse->mouseMove(40, 0); mouse->sendMouseReport();
      break;
    case 2:
      logf("STEP %d: mouseMove(0, -40) t=%lu", step, millis());
      mouse->mouseMove(0, -40); mouse->sendMouseReport();
      break;
    case 3:
      logLine("mouseMove(-40, 0) — square done");
      mouse->mouseMove(-40, 0); mouse->sendMouseReport();
      break;
    case 4:
      logf("STEP %d: mousePress(L) t=%lu", step, millis());
      mouse->mousePress(MOUSE_LOGICAL_LEFT_BUTTON); mouse->sendMouseReport();
      break;
    case 5:
      logf("STEP %d: mouseRelease(L) t=%lu", step, millis());
      mouse->mouseRelease(MOUSE_LOGICAL_LEFT_BUTTON); mouse->sendMouseReport();
      break;
    case 6:
      logLine("keyboard type HID OK 2026");
      /* CompositeHID keyPress() takes HID scancodes, not ASCII. */
      {
        static const uint8_t text[] = {
          KEY_H, KEY_I, KEY_D, KEY_SPACE,
          KEY_O, KEY_K, KEY_SPACE,
          KEY_2, KEY_0, KEY_2, KEY_6,
          KEY_ENTER
        };
        for (uint8_t kc : text) {
          logf("  key code 0x%02X", kc);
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
