// minboot — smallest possible "is the board alive?" firmware.
//
// Purpose: bisect the reset loop seen on the boardtest build. This file touches
// nothing but the USB CDC serial port and the system clock. No PSRAM, no flash
// writes, no BLE, no CompositeHID, no custom partition usage at runtime.
//
//   * If this firmware stays alive (USB port stops re-enumerating, ticks keep
//     coming), the reset loop lives in the boardtest code path (PSRAM / flash
//     write / BLE init) and the board/board-def are fine.
//   * If this firmware also resets every ~300 ms, the problem is in the boot
//     configuration itself (flash mode / PSRAM mode / partition table).
//
// Built with ARDUINO_USB_CDC_ON_BOOT=1 so `Serial` is the native USB CDC and
// can be read from the same Type-C port the board is already plugged into.

#include <Arduino.h>

static const char *resetReasonName(int r) {
  switch (r) {
    case 0:  return "UNKNOWN";
    case 1:  return "POWERON";
    case 3:  return "SW";          // esp_restart()
    case 4:  return "OWDT";        // task watchdog
    case 5:  return "DEEPSLEEP";
    case 6:  return "BROWNOUT";    // supply sag / bad cable
    case 7:  return "SDIO";
    case 8:  return "WDT";         // interrupt watchdog
    case 9:  return "TASK_WDT";
    case 10: return "INT_WDT";
    case 11: return "CACHE_DISABLED";
    case 12: return "EXT";         // external reset pin / USB-JTAG
    case 13: return "POWER_GLITCH";
    case 14: return "CPU_LOCKUP";  // panic / hard fault
    default: return "?";
  }
}

void setup() {
  Serial.begin(115200);
  // Give the USB host time to enumerate before the first write, otherwise the
  // opening bytes are lost.
  delay(1500);

  int rr = (int)esp_reset_reason();
  Serial.println();
  Serial.println("===== MINBOOT =====");
  Serial.printf("[MINBOOT] reset_reason=%d (%s)\n", rr, resetReasonName(rr));
  Serial.printf("[MINBOOT] chip=%s cores=%d rev=%d\n",
                ESP.getChipModel(), ESP.getChipCores(), ESP.getChipRevision());
  Serial.printf("[MINBOOT] flash=%u MHz=%u heap=%u\n",
                (unsigned)ESP.getFlashChipSize(), (unsigned)getCpuFrequencyMhz(),
                (unsigned)ESP.getFreeHeap());
  Serial.println("[MINBOOT] setup done, ticking every 2s");
  Serial.flush();
}

void loop() {
  static uint32_t n = 0;
  Serial.printf("[MINBOOT] tick=%lu uptime=%lums heap=%u\n",
                (unsigned long)n++, (unsigned long)millis(), (unsigned)ESP.getFreeHeap());
  Serial.flush();
  delay(2000);
}
