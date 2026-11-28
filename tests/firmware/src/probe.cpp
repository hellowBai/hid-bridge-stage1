// probe — locate the boot-time crash in the boardtest firmware.
//
// boardtest dies ~300 ms after power-on, before setup() can print anything,
// while minboot (same board config, no CompositeHID) runs for minutes. The only
// code that runs before setup() in boardtest is the static constructor of the
// global `BleCompositeHID g_hid`, so that is the first suspect. This firmware
// walks the same steps at *runtime*, printing before each one, so the last line
// on the wire tells us exactly which call kills the chip:
//
//   line "PSRAM OK" printed but not "new OK"   -> BleCompositeHID ctor
//   "new OK" but not "begin OK"                -> BLE stack bring-up
//   nothing at all                             -> crash before setup (static init)
//
// Serial is the native USB CDC (ARDUINO_USB_CDC_ON_BOOT=1), so the existing
// Type-C cable shows the output.

#include <Arduino.h>
#include <esp_system.h>
#include <BleCompositeHID.h>

static void line(const char *s) {
  Serial.println(s);
  Serial.flush();
}

static const char *resetName(int r) {
  switch (r) {
    case 0:  return "UNKNOWN";
    case 1:  return "POWERON";
    case 3:  return "SW";
    case 4:  return "OWDT";
    case 5:  return "DEEPSLEEP";
    case 6:  return "BROWNOUT";
    case 7:  return "SDIO";
    case 8:  return "WDT";
    case 9:  return "TASK_WDT";
    case 10: return "INT_WDT";
    case 11: return "CACHE_DISABLED";
    case 12: return "EXT";
    case 13: return "POWER_GLITCH";
    case 14: return "CPU_LOCKUP";
    default: return "?";
  }
}

void setup() {
  Serial.begin(115200);
  // Long settle: USB CDC needs the host to enumerate before writes stop being
  // dropped, and a longer window also keeps the ROM bootloader reachable.
  delay(1200);

  line("");
  line("===== PROBE =====");
  {
    char b[192];
    int rr = (int)esp_reset_reason();
    snprintf(b, sizeof(b), "[PROBE] reset_reason=%d (%s)", rr, resetName(rr));
    line(b);
    snprintf(b, sizeof(b), "[PROBE] chip=%s cores=%d rev=%d",
             ESP.getChipModel(), ESP.getChipCores(), ESP.getChipRevision());
    line(b);
    snprintf(b, sizeof(b), "[PROBE] flash=%u heap=%u minheap=%u",
             (unsigned)ESP.getFlashChipSize(), (unsigned)ESP.getFreeHeap(),
             (unsigned)ESP.getMinFreeHeap());
    line(b);
    snprintf(b, sizeof(b), "[PROBE] psramFound=%d psramSize=%u psramFree=%u",
             (int)psramFound(), (unsigned)ESP.getPsramSize(),
             (unsigned)ESP.getFreePsram());
    line(b);
  }

  // --- step 1: the constructor that runs before setup() in boardtest -------
  line("[STEP 1] constructing BleCompositeHID ...");
  BleCompositeHID *hid = new BleCompositeHID("HID-Bridge-Test", "HID-Bridge-Test", 100);
  line("[STEP 1] ctor OK");

  // --- step 2: BLE bring-up ------------------------------------------------
  line("[STEP 2] calling begin() ...");
  hid->begin();
  line("[STEP 2] begin OK");

  line("[STEP 3] all steps done, ticking");
}

void loop() {
  static uint32_t n = 0;
  char b[128];
  snprintf(b, sizeof(b), "[PROBE] tick=%lu uptime=%lums heap=%u",
           (unsigned long)n++, (unsigned long)millis(), (unsigned)ESP.getFreeHeap());
  line(b);
  delay(2000);
}
