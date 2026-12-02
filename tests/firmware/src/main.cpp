/*
 * boardtest — ESP32-S3-WROOM-1-N16R8 board bring-up test firmware.
 *
 * Purpose: answer "is this board healthy?" with machine-readable PASS/FAIL,
 * not by eyeballing a blinking LED.
 *
 * Output protocol (every line also tee'd to UART0 / port ①):
 *
 *   ###TEST_BEGIN fw=boardtest-v1 up=<ms>
 *   [RESET] <code> <name>
 *   [T1_CHIP] PASS key=value ...
 *   [T2_FLASH] ...
 *   [T3_FLASH_UPPER] ...
 *   [T4_PSRAM] ...
 *   [T5_HEAP] ...
 *   [T6_PART] ...
 *   [T7_BLE] ...
 *   [HID] state=WAITING|CONNECTED|SENT|DONE
 *   ###TEST_END static=<passed>/<total> hid=<state>
 *
 * The whole block is re-emitted every REPORT_PERIOD_MS so the host can attach
 * its serial reader at any moment and always get a complete picture (no reset
 * timing games needed).
 *
 * Tests deliberately target the failure modes seen on this board:
 *   - board def silently falling back to 8MB / no PSRAM   -> T2/T3/T4
 *   - PSRAM line-mode mismatch (qio_qspi vs qio_opi)      -> T4
 *   - only the first 8MB of a 16MB chip being addressable -> T3 (writes ~16MB)
 *   - BLE stack dying on boot                             -> T7
 *   - HID path broken (pairing ok but no reports)         -> T8 (dynamic)
 */
#include <Arduino.h>
#include <stdarg.h>
#include <esp_system.h>
#include <esp_partition.h>
#include <esp_mac.h>
#include <esp_heap_caps.h>
#include <BleCompositeHID.h>
#include <Preferences.h>
#include <KeyboardDevice.h>
#include <MouseDevice.h>
#include <NimBLEDevice.h>
#include <NimBLEAdvertising.h>
#include <WiFi.h>
#include <WebServer.h>
#include "console_html.h"   // full-control console, served same-origin at /

// NimBLE's ATT-database dump lives in the C stack; declaring it here keeps the
// test self-contained without pulling another NimBLE header into the sketch.
extern "C" void ble_gatts_show_local(void);
#include <vector>
#include <string>

#define FW_TAG            "boardtest-v1"
#define REPORT_PERIOD_MS  3000
#define HID_DEMO_STEP_MS  450
#define MAX_RESULTS       12

// ---------------------------------------------------------------- output -----

static void emit(const char *s) {
  // `Serial` is whatever ARDUINO_USB_CDC_ON_BOOT selects: USB CDC on port ②
  // when 1, UART0 on port ① when 0. Flush every line so a crash further down
  // still leaves everything up to that point on the wire.
  Serial.print(s);
  Serial.flush();
}

static char g_line[400];
static void emitf(const char *fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(g_line, sizeof(g_line), fmt, ap);
  va_end(ap);
  emit(g_line);
  emit("\r\n");
}

// ------------------------------------------------------ result bookkeeping ---

struct Result {
  const char *tag;
  bool        ok;
  char        detail[300];
};

static Result g_res[MAX_RESULTS];
static int    g_res_n  = 0;
static int    g_total  = 0;
static int    g_passed = 0;

static void record(bool ok, const char *tag, const char *fmt, ...) {
  g_total++;
  if (ok) g_passed++;
  if (g_res_n >= MAX_RESULTS) return;

  Result &r = g_res[g_res_n++];
  r.tag = tag;
  r.ok  = ok;
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(r.detail, sizeof(r.detail), fmt, ap);
  va_end(ap);

  emitf("[%s] %s %s", r.tag, ok ? "PASS" : "FAIL", r.detail);
}

// ------------------------------------------------------------- utilities -----

static uint32_t crc32_buf(const uint8_t *d, size_t n) {
  uint32_t crc = 0xFFFFFFFFu;
  for (size_t i = 0; i < n; i++) {
    crc ^= d[i];
    for (int k = 0; k < 8; k++) crc = (crc >> 1) ^ (0xEDB88320u & (uint32_t)(-(int32_t)(crc & 1)));
  }
  return ~crc;
}

static const char *resetName(esp_reset_reason_t r) {
  switch (r) {
    case ESP_RST_POWERON:   return "POWERON";
    case ESP_RST_EXT:       return "EXT";
    case ESP_RST_SW:        return "SW";
    case ESP_RST_PANIC:     return "PANIC";
    case ESP_RST_INT_WDT:   return "INT_WDT";
    case ESP_RST_TASK_WDT:  return "TASK_WDT";
    case ESP_RST_WDT:       return "WDT";
    case ESP_RST_DEEPSLEEP: return "DEEPSLEEP";
    case ESP_RST_BROWNOUT:  return "BROWNOUT";
    case ESP_RST_SDIO:      return "SDIO";
    default:                return "UNKNOWN";
  }
}

// ------------------------------------------------------------- T1..T6 --------

static void testChip() {
  record(true, "T1_CHIP", "model=%s cores=%u rev=%u.%u cpu=%uMHz sdk=%s heap_total=%u",
         ESP.getChipModel(), (unsigned)ESP.getChipCores(),
         (unsigned)(ESP.getChipRevision() >> 4), (unsigned)(ESP.getChipRevision() & 0xF),
         (unsigned)ESP.getCpuFreqMHz(), ESP.getSdkVersion(), (unsigned)ESP.getHeapSize());
}

static void testFlash() {
  // ESP.getFlashChipMode() HARD-CRASHES on this chip (ESP32-S3, arduino-esp32
  // 2.0.17 / IDF 4.4.7). Proven with per-call markers: the log prints
  // "    . flash.mode" and the chip reboots without ever returning. Size and
  // speed are fine, so only mode is dropped.
  //
  // The flash type is still verifiable from outside: esptool reports
  //   Flash type set in eFuse: quad (4 data lines)
  //   Detected flash size: 16MB
  // which matches board_build.flash_mode = qio in platformio.ini.
  uint32_t size  = ESP.getFlashChipSize();
  uint32_t speed = ESP.getFlashChipSpeed();

  bool ok = (size >= 16u * 1024u * 1024u);
  record(ok, "T2_FLASH", "size=%u speed=%uHz mode=skipped(api crashes) expect_size>=16777216",
         (unsigned)size, (unsigned)speed);
}

// Writes 4KB at both ends of the `testbd` partition (0x610000 .. 0x1000000).
// This is what proves the upper half of a 16MB chip is really addressable:
// ESP.getFlashChipSize() only reports what the image header claims.
static void testFlashUpper() {
  const esp_partition_t *p = esp_partition_find_first(
      ESP_PARTITION_TYPE_DATA, (esp_partition_subtype_t)0x99, "testbd");
  if (!p) {
    record(false, "T3_FLASH_UPPER", "partition 'testbd' not found in partition table");
    return;
  }

  static uint8_t wbuf[4096] __attribute__((aligned(4)));
  static uint8_t rbuf[4096] __attribute__((aligned(4)));

  const size_t offs[2] = {0, p->size - sizeof(wbuf)};
  char detail[220];
  detail[0] = '\0';
  bool ok = true;

  for (int i = 0; i < 2; i++) {
    for (size_t k = 0; k < sizeof(wbuf); k++) {
      wbuf[k] = (uint8_t)((offs[i] + k) * 7u + (size_t)i * 0x5Au);
    }
    memset(rbuf, 0, sizeof(rbuf));
    esp_err_t e1 = esp_partition_erase_range(p, offs[i], sizeof(wbuf));
    esp_err_t e2 = esp_partition_write(p, offs[i], wbuf, sizeof(wbuf));
    esp_err_t e3 = esp_partition_read(p, offs[i], rbuf, sizeof(wbuf));
    bool same = (e1 == ESP_OK && e2 == ESP_OK && e3 == ESP_OK &&
                 memcmp(wbuf, rbuf, sizeof(wbuf)) == 0);
    if (!same) ok = false;
    char piece[80];
    snprintf(piece, sizeof(piece), " @0x%06X:%s", (unsigned)(p->address + offs[i]),
             same ? "ok" : "BAD");
    strncat(detail, piece, sizeof(detail) - strlen(detail) - 1);
  }

  record(ok, "T3_FLASH_UPPER", "part=%s base=0x%06X size=%u%s",
         p->label, (unsigned)p->address, (unsigned)p->size, detail);
}

static void testPsram() {
  if (!psramFound()) {
    record(false, "T4_PSRAM", "psramFound()==false (no PSRAM initialised)");
    return;
  }

  size_t total = ESP.getPsramSize();

  // An 8 MB part never reports a full 8 MiB: ESP-IDF reserves a couple of KB
  // (PIDs / PSP bookkeeping / the startup scratch area) before handing memory
  // to the allocator, so `total` lands ~2.3 KB short of 8388608. Requiring the
  // exact number made a healthy 8 MB board report FAIL. Allow a 64 KB slack,
  // which still rejects a 4 MB part (4,194,304) or a 2 MB part outright.
  const size_t MIN_8MB = (8u * 1024u * 1024u) - (64u * 1024u);
  bool ok = (total >= MIN_8MB);

  size_t want = 2u * 1024u * 1024u;
  uint32_t *buf = (uint32_t *)ps_malloc(want);
  if (!buf) {
    record(false, "T4_PSRAM", "total=%u alloc=%u failed", (unsigned)total, (unsigned)want);
    return;
  }

  const size_t words = want / 4;

  // Address-in-address: catches aliasing (only N MB really mapped) and stuck
  // data lines far better than a plain random fill.
  for (size_t i = 0; i < words; i++) buf[i] = (uint32_t)((uintptr_t)buf + i * 4) ^ 0xA5A5A5A5u;
  size_t bad = 0;
  for (size_t i = 0; i < words; i++) {
    if (buf[i] != ((uint32_t)((uintptr_t)buf + i * 4) ^ 0xA5A5A5A5u)) bad++;
  }
  if (bad) ok = false;

  // Inverse pattern, then CRC so the host has a stable fingerprint of the bus.
  for (size_t i = 0; i < words; i++) buf[i] = ~(uint32_t)i;
  uint32_t crc = crc32_buf((const uint8_t *)buf, want);

  // Walking-1s on 4 uint32 words spread across the whole buffer.
  static const size_t probes[4] = {0, want / 4, want / 2, want - 16};
  bool walk_ok = true;
  for (int pi = 0; pi < 4 && walk_ok; pi++) {
    volatile uint32_t *v = (volatile uint32_t *)((uint8_t *)buf + probes[pi]);
    for (int bit = 0; bit < 32; bit++) {
      v[0] = (1u << bit);
      if (v[0] != (1u << bit)) { walk_ok = false; break; }
      v[0] = ~(1u << bit);
      if (v[0] != ~(1u << bit)) { walk_ok = false; break; }
    }
  }
  if (!walk_ok) ok = false;

  free(buf);

  record(ok, "T4_PSRAM", "total=%u min=%u free=%u tested=%u bad_words=%u crc=%08X walk=%s",
         (unsigned)total, (unsigned)MIN_8MB, (unsigned)ESP.getFreePsram(),
         (unsigned)want, (unsigned)bad, (unsigned)crc, walk_ok ? "ok" : "BAD");
}

static void testHeap() {
  size_t in_free = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
  size_t in_max  = heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL);
  size_t sp_free = heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
  bool ok = in_free > 64 * 1024 && in_max > 16 * 1024;
  record(ok, "T5_HEAP", "int_free=%u int_max=%u spiram_free=%u",
         (unsigned)in_free, (unsigned)in_max, (unsigned)sp_free);
}

static void testPartitions() {
  esp_partition_iterator_t it =
      esp_partition_find(ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_ANY, NULL);
  int apps = 0;
  while (it) {
    apps++;
    it = esp_partition_next(it);
  }
  esp_partition_iterator_release(it);

  const esp_partition_t *boot =
      esp_partition_find_first(ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_OTA_0, NULL);

  uint8_t hdr[2] = {0, 0};
  if (boot) esp_partition_read(boot, 0, hdr, sizeof(hdr));
  bool magic_ok = (boot != nullptr) && (hdr[0] == 0xE9);

  record(magic_ok, "T6_PART", "apps=%d app0=%s magic=0x%02X",
         apps, boot ? boot->label : "none", (unsigned)hdr[0]);
}

// ---------------------------------------------------------------- T7 BLE -----

// XORed into the BLE address by the library. Hosts cache GATT per address, so
// this is the lever that gives the board a brand-new identity (and therefore a
// forced re-discovery) without touching the hardware.
uint8_t hidBridgeAddrSalt = 0;

static void loadAddrSalt() {
  Preferences p;
  if (p.begin("hidbr", true)) {
    hidBridgeAddrSalt = p.getUChar("salt", 0);
    p.end();
  }
  emitf("[ID] addr_salt=%u\r\n", (unsigned)hidBridgeAddrSalt);
}

static KeyboardDevice  *g_kb  = nullptr;
static MouseDevice     *g_ms  = nullptr;
static BleCompositeHID  g_hid("HID-Bridge-Test", "HID-Bridge-Test", 100);

static void testBle() {
  KeyboardConfiguration kbCfg;
  kbCfg.setAutoReport(false);
  g_kb = new KeyboardDevice(kbCfg);

  MouseConfiguration msCfg;
  msCfg.setAutoReport(false);
  g_ms = new MouseDevice(msCfg);

  g_hid.addDevice(g_kb);
  g_hid.addDevice(g_ms);
  // The library defaults to GENERIC_HID (0x03C0), which no host classifies as an
  // input device. macOS then lists it under Nearby Devices with a generic
  // Bluetooth glyph and *no* Connect button, because there is no profile to
  // attach. HID_KEYBOARD (0x03C1) is what T-vK/ESP32-BLE-Keyboard uses and is
  // known to pair from macOS System Settings.
  BLEHostConfiguration hidCfg;
  hidCfg.setHidType(HID_KEYBOARD);
  g_hid.begin(hidCfg);

  record(true, "T7_BLE", "name=HID-Bridge-Test devices=2 init=ok");
}

// ------------------------------------------------------- T8 GATT db ---------
// A BLE link plus encryption says nothing about the GATT database. If the HID
// services never reached the stack, the peripheral is still connectable and
// bondable but announces no services at all: the host pairs, discovers nothing,
// and never creates an input device. Handle 0 means "not in the database".

static void testGatt() {
  NimBLEServer *s = NimBLEDevice::getServer();
  if (!s) { record(false, "T8_GATT", "server=null"); return; }

  // The GATT table is built by the library's own task after begin(), not by the
  // call that starts it. When this check won the race every handle read 0 and
  // the test reported FAIL on a build that was perfectly fine — a self test
  // that cries wolf is worse than no self test, so wait for the table first.
  unsigned long t0 = millis();
  while (millis() - t0 < 3000) {
    NimBLEService *h = s->getServiceByUUID(NimBLEUUID((uint16_t)0x1812));
    NimBLECharacteristic *m = h ? h->getCharacteristic(NimBLEUUID((uint16_t)0x2A4B)) : nullptr;
    if (h && h->getHandle() != 0 && m && m->getValue().size() > 0) break;
    delay(50);
  }

  NimBLEService *hid = s->getServiceByUUID(NimBLEUUID((uint16_t)0x1812));
  NimBLEService *dis = s->getServiceByUUID(NimBLEUUID((uint16_t)0x180A));
  NimBLEService *bat = s->getServiceByUUID(NimBLEUUID((uint16_t)0x180F));
  if (!hid) { record(false, "T8_GATT", "hid_service=missing"); return; }

  char detail[240];
  int  n = snprintf(detail, sizeof(detail), "hid_h=%u dis_h=%u bat_h=%u chrs=%u",
                    (unsigned)hid->getHandle(),
                    dis ? (unsigned)dis->getHandle() : 0u,
                    bat ? (unsigned)bat->getHandle() : 0u,
                    (unsigned)hid->getCharacteristics().size());

  static const struct { uint16_t uuid; const char *name; NimBLEService *svc; } want[] = {
    {0x2A4A, "hidinfo",   hid}, {0x2A4B, "reportmap", hid},
    {0x2A4C, "hidctrl",   hid}, {0x2A4E, "protmode",  hid},
    {0x2A4D, "report",    hid}, {0x2A50, "pnp",       dis},
  };
  for (size_t i = 0; i < sizeof(want) / sizeof(want[0]) && n < (int)sizeof(detail) - 24; i++) {
    NimBLECharacteristic *c = want[i].svc ? want[i].svc->getCharacteristic(NimBLEUUID(want[i].uuid)) : nullptr;
    n += snprintf(detail + n, sizeof(detail) - n, " %s=%u", want[i].name,
                  c ? (unsigned)c->getHandle() : 0u);
  }

  // Report characteristics must carry a Report Reference descriptor (0x2908)
  // so the host can map a report to an ID in the report map, and must be
  // notifiable so the host can subscribe. The CCCD (0x2902) is added by the
  // NimBLE C stack when BLE_GATT_CHR_F_NOTIFY is set, so it is not exposed as a
  // NimBLEDescriptor here - assert the NOTIFY property instead, and assert the
  // report map actually carries bytes (an empty map means the host has nothing
  // to parse and will not create an input device).
  NimBLECharacteristic *rep = hid->getCharacteristic(NimBLEUUID((uint16_t)0x2A4D));
  NimBLEDescriptor     *ref = rep ? rep->getDescriptorByUUID(NimBLEUUID((uint16_t)0x2908)) : nullptr;
  bool     notifyOn         = rep && (rep->getProperties() & NIMBLE_PROPERTY::NOTIFY);
  NimBLECharacteristic *rmap = hid->getCharacteristic(NimBLEUUID((uint16_t)0x2A4B));
  unsigned rmapLen           = rmap ? (unsigned)rmap->getValue().size() : 0u;

  if (n < (int)sizeof(detail) - 32) {
    n += snprintf(detail + n, sizeof(detail) - n, " ref2908=%u notify=%d rmap_len=%u",
                  ref ? (unsigned)ref->getHandle() : 0u, (int)notifyOn, rmapLen);
  }

  bool ok = hid->getHandle() != 0 && ref != nullptr && ref->getHandle() != 0 &&
            notifyOn && rmapLen > 0;
  // Dump the real ATT database: the only way to tell "registered" from
  // "actually present in the table the host will discover".
  emit("--- local ATT database ---\r\n");
  ble_gatts_show_local();
  emit("--- end ATT database ---\r\n");

  record(ok, "T8_GATT", detail);
}

// ------------------------------------------------------- T9 on-air adv ------
// The advertisement is all a host has before it connects. macOS decides "this
// is an HID peripheral, offer Connect" from flags + appearance + UUID 0x1812.
// addServiceUUID() silently spills into the scan-response buffer once the 31
// byte advertisement is full, so a payload that *looks* configured can still go
// on air without the HID UUID. Assert the bytes, do not print them.

static bool advContains(const std::vector<uint8_t> &p, uint8_t adType,
                        const uint8_t *val, size_t len) {
  for (size_t i = 0; i + 1 < p.size();) {
    uint8_t flen = p[i];
    if (flen == 0 || i + 1 + flen > p.size()) break;
    if (p[i + 1] == adType && (size_t)(flen - 1) >= len &&
        memcmp(&p[i + 2], val, len) == 0)
      return true;
    i += (size_t)flen + 1;
  }
  return false;
}

static void testAdvPayload() {
  NimBLEAdvertising *adv = NimBLEDevice::getAdvertising();
  if (!adv) { record(false, "T9_ADV", "adv=null"); return; }

  // The library fills the payload from its own task, and on a cold boot that
  // task can take several seconds (NimBLE init + service registration). A 3 s
  // budget made this test fail only on the very first boot after flashing -
  // flaky tests are worse than no tests, so wait for the advertisement to be
  // populated instead of guessing a duration.
  std::vector<uint8_t> pl;
  for (int i = 0; i < 120; i++) {
    pl = adv->getAdvertisementData().getPayload();
    if (pl.size() > 10 && adv->isAdvertising()) break;
    delay(100);
  }

  const uint8_t flags         = 0x06;                 // General Disc | BR/EDR not supported
  // 0x03C1 HID_KEYBOARD, little-endian on the air. macOS only offers a Connect
  // button for devices it can classify; 0x03C0 (GENERIC_HID, this library's
  // default) leaves it as an unclassified BLE peripheral with no profile to
  // attach, which is exactly "visible in Nearby Devices, no button".
  const uint8_t appearance[2] = {0xC1, 0x03};
  const uint8_t hidSvc[2]     = {0x12, 0x18};         // 0x1812 HID
  const char   *name          = "HID-Bridge-Test";

  bool hasFlags = advContains(pl, 0x01, &flags, 1);
  bool hasApp   = advContains(pl, 0x19, appearance, 2);
  bool hasHid   = advContains(pl, 0x03, hidSvc, 2) || advContains(pl, 0x02, hidSvc, 2);
  bool hasName  = advContains(pl, 0x09, (const uint8_t *)name, strlen(name));

  char d[160];
  snprintf(d, sizeof(d), "len=%u flags=%d appearance=%d hid1812=%d name=%d",
           (unsigned)pl.size(), (int)hasFlags, (int)hasApp, (int)hasHid, (int)hasName);
  record(hasFlags && hasApp && hasHid && hasName, "T9_ADV", d);
}

// ------------------------------------------------------- T10 identity -------
// macOS keys devices by BLE address. A random address that changes on every
// boot turns one board into a new "HID-Bridge-Test" row per power cycle, and
// every stale row shows no Connect button. The address must be derived from the
// efuse MAC (deterministic) and be a legal random-static address (top two bits
// of the MSB = 11).

static void testAddr() {
  uint8_t mac[6] = {0};
  esp_read_mac(mac, ESP_MAC_BT);
  mac[0] ^= hidBridgeAddrSalt;
  mac[0] |= 0xC0;

  char want[24];
  snprintf(want, sizeof(want), "%02x:%02x:%02x:%02x:%02x:%02x",
           mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);

  NimBLEAddress own = NimBLEDevice::getAddress();
  std::string   got = own.toString();

  bool derivedStaticBits = (mac[0] & 0xC0) == 0xC0;
  bool match            = (got == want);

  char d[160];
  snprintf(d, sizeof(d), "own=%s want=%s type=%u static_bits=%d",
           got.c_str(), want, (unsigned)own.getType(), (int)derivedStaticBits);
  record(match && derivedStaticBits, "T10_ADDR", d);
}

// ------------------------------------------------------- T7b adv diag --------
// macOS lists the board under "Nearby Devices" but offers no Connect button.
// Two things decide that: the own address type (random => a new MAC every boot
// => one ghost row per flash) and the actual advertisement payload (appearance
// 0x03C0 + HID service 0x1812 must be inside). Dump both, verbatim.

static void dumpAdvField(const char *tag, const std::vector<uint8_t> &p) {
  char hex[3 * 64 + 4];
  int  n = 0;
  for (size_t i = 0; i < p.size() && n < (int)sizeof(hex) - 4; i++)
    n += snprintf(hex + n, sizeof(hex) - n, "%02X ", p[i]);
  if (n) hex[n - 1] = '\0'; else hex[0] = '\0';
  emitf("[ADV] %s len=%u %s", tag, (unsigned)p.size(), hex);
}

// ------------------------------------------------------------ GAP tap --------
// Taps every BLE GAP event so a failed connect leaves a reason code on the wire
// instead of just a silent spinner in the host UI.
//
// Counters are kept because a serial reader is usually attached *after* the
// user clicked Connect. Re-emitting a running tally in every period report means
// the evidence is never missed, no matter when the port is opened.

static volatile uint32_t g_gap_total = 0;
static volatile int      g_gap_conn  = 0;
static volatile int      g_gap_disc  = 0;
static volatile int      g_gap_enc   = 0;
static volatile int      g_gap_last_type   = -1;
static volatile int      g_gap_last_status = -1;

static int gapLog(ble_gap_event *ev, void *arg) {
  g_gap_total++;
  g_gap_last_type = (int)ev->type;
  switch (ev->type) {
    case BLE_GAP_EVENT_CONNECT:
      g_gap_conn++;
      g_gap_last_status = ev->connect.status;
      emitf("[GAP] CONNECT status=%d", ev->connect.status);
      break;
    case BLE_GAP_EVENT_DISCONNECT:
      g_gap_disc++;
      g_gap_last_status = ev->disconnect.reason;
      emitf("[GAP] DISCONNECT reason=0x%02X", ev->disconnect.reason);
      break;
    case BLE_GAP_EVENT_ADV_COMPLETE:
      emit("[GAP] ADV_COMPLETE\r\n");
      break;
    case BLE_GAP_EVENT_CONN_UPDATE:
      // this NimBLE build carries only status + conn_handle in the event
      g_gap_last_status = ev->conn_update.status;
      emitf("[GAP] CONN_UPDATE status=%d", ev->conn_update.status);
      break;
    case BLE_GAP_EVENT_ENC_CHANGE:
      g_gap_enc++;
      g_gap_last_status = ev->enc_change.status;
      emitf("[GAP] ENC_CHANGE status=%d", ev->enc_change.status);
      break;
    case BLE_GAP_EVENT_PASSKEY_ACTION:
      g_gap_last_status = ev->passkey.params.action;
      emitf("[GAP] PASSKEY action=%d", ev->passkey.params.action);
      break;
    case BLE_GAP_EVENT_REPEAT_PAIRING:
      emit("[GAP] REPEAT_PAIRING\r\n");
      break;
    case BLE_GAP_EVENT_MTU:
      emitf("[GAP] MTU value=%u", ev->mtu.value);
      break;
    case BLE_GAP_EVENT_SUBSCRIBE:
      emitf("[GAP] SUBSCRIBE attr=%u", ev->subscribe.attr_handle);
      break;
    default:
      emitf("[GAP] type=%d", (int)ev->type);
      break;
  }
  return 0;
}

static void diagAdv() {
  // begin() spawns the GATT server from inside its own task, so at this point
  // the server may still be null. Dereferencing that null pointer is a hard
  // panic on this board (it is what the previous build did — 10 boots in a row
  // died right after ">>> enter diagAdv").
  NimBLEServer *srv = nullptr;
  for (int i = 0; i < 40 && (srv = NimBLEDevice::getServer()) == nullptr; i++) delay(50);
  emit("[ADV] -- step: server wait done\r\n");
  if (srv == nullptr) {
    emit("[ADV] server=null after 2s, cannot inspect advertising\r\n");
    return;
  }

  NimBLEAddress own = NimBLEDevice::getAddress();
  std::string   sa  = own.toString();
  // getType(): 0=public 1=random-static 2=rnd-non-resolvable 3=rnd-resolvable
  emitf("[ADV] own_addr=%s addr_type=%u", sa.c_str(), (unsigned)own.getType());
  emit("[ADV] -- step: address done\r\n");

  NimBLEAdvertising *adv = srv->getAdvertising();
  if (adv == nullptr) {
    emit("[ADV] adv=null\r\n");
    return;
  }
  emitf("[ADV] advertising=%d", (int)adv->isAdvertising());
  dumpAdvField("adv", adv->getAdvertisementData().getPayload());
  dumpAdvField("scanrsp", adv->getScanData().getPayload());
  emit("[ADV] -- step: payload done\r\n");

  // -------------------------------------------------------------- identity --
  // The address is now pinned inside BleCompositeHID::start(), before the server
  // starts advertising, so the advertisement is continuous from the first packet
  // and the board keeps one identity across reboots.
  //
  // Do NOT stop/restart advertising here: doing that at runtime left the host
  // advertising flag true while no packets were actually on the air, so macOS
  // showed the device and spun forever on "connecting" without ever issuing a
  // CONNECT_IND — the board logged zero GAP events for 45 s straight.
  emitf("[ID] adv_unchanged=%d", (int)adv->isAdvertising());

  // Bypass listener: ble_gap_event_listener_register() taps the event stream
  // without replacing BLECompositeHID's own handler, so this cannot break
  // onConnect/onDisconnect.
  NimBLEDevice::setCustomGapHandler(gapLog, nullptr);
  emit("[ID] gap_listener=on\r\n");
}

// ------------------------------------------------------------- T8 HID --------

static const char *g_hid_state = "WAITING";
static int           g_step    = 0;
static unsigned long g_next_at = 0;
static bool          g_was_connected = false;

static void hidDemoStep() {
  switch (g_step) {
    case 0: g_ms->mouseMove(0, 40);  g_ms->sendMouseReport(); break;
    case 1: g_ms->mouseMove(40, 0);  g_ms->sendMouseReport(); break;
    case 2: g_ms->mouseMove(0, -40); g_ms->sendMouseReport(); break;
    case 3: g_ms->mouseMove(-40, 0); g_ms->sendMouseReport(); break;
    case 4: g_ms->mousePress(MOUSE_LOGICAL_LEFT_BUTTON);   g_ms->sendMouseReport(); break;
    case 5: g_ms->mouseRelease(MOUSE_LOGICAL_LEFT_BUTTON); g_ms->sendMouseReport(); break;
    case 6: {
      static const uint8_t text[] = {KEY_T, KEY_E, KEY_S, KEY_T, KEY_SPACE,
                                     KEY_O, KEY_K, KEY_ENTER};
      for (uint8_t kc : text) {
        g_kb->keyPress(kc);   g_kb->sendKeyReport();
        g_kb->keyRelease(kc); g_kb->sendKeyReport();
      }
      break;
    }
    default:
      g_hid_state = "DONE";
      emit("[EVT] hid demo finished (square + click + \"TEST OK\")\r\n");
      return;
  }
  g_step++;
  g_next_at = millis() + HID_DEMO_STEP_MS;
}

// Manual typing, driven from the host over the serial command channel.
//
// Typing must NOT be baked into loop(): a firmware that starts hammering keys
// on its own is untestable (you cannot tell "the host received it" from "the
// board kept going") and it makes every capture noisy. The host asks, the
// board types — one request, one action, same shape as `i` or `n`.
static bool          g_autotype    = false;
static unsigned long g_autotype_at = 0;

static void typeAaaa() {
  static const uint8_t seq[] = {KEY_A, KEY_A, KEY_A, KEY_A, KEY_ENTER};
  for (uint8_t kc : seq) {
    g_kb->keyPress(kc);   g_kb->sendKeyReport();
    delay(15);
    g_kb->keyRelease(kc); g_kb->sendKeyReport();
    delay(20);
  }
}

// ------------------------------------------------------- BLE visibility ------
//
// "Can a host even see it?" is a different question from "does typing work",
// and it is the one that actually bites: a stale bond, or advertising that
// stopped after a disconnect, makes the board invisible with nothing on the
// input path to blame. So visibility is remote-controllable as well:
//
//   GET /adv?on=1   -> be discoverable again
//   GET /adv?on=0   -> stop advertising (hidden from every scanner)
//   GET /close      -> drop the current host so another one can find us
//   GET /ident?new=1 -> salt+1 and reboot (become a different device)
//   GET /ident?new=0 -> salt=0 and reboot (back to the factory address)
//
// The guard has to run from loop() rather than only at the call site: the
// library restarts advertising on every disconnect (that fix lives in
// BleConnectionStatus), so a one-shot stop() would be undone by the next
// disconnect and "hidden" would quietly stop being true.
static bool          g_adv_wanted = true;
static unsigned long g_adv_tick   = 0;

static void advApply() {
  NimBLEAdvertising *a = NimBLEDevice::getAdvertising();
  if (!a) return;
  if (g_hid.isConnected()) return;   // nothing to advertise while a link is up
  bool on = a->isAdvertising();
  if (g_adv_wanted && !on) {
    a->start();
    emit("[ADV] re-advertising\r\n");
  } else if (!g_adv_wanted && on) {
    a->stop();
    emit("[ADV] advertising stopped (hidden)\r\n");
  }
}

static void advGuard() {
  if (millis() - g_adv_tick < 300) return;
  g_adv_tick = millis();
  advApply();
}

// A BLE peripheral serves exactly one host at a time, and while a link is up it
// does not advertise — so a board that is "already connected" to some other
// machine is invisible to every scanner. That is the single most confusing
// failure mode in practice ("Windows can't find it" while a Mac/phone holds the
// link), and it is not solvable from the scanner side.
//
// /close drops whoever holds the link; the disconnect callback restarts
// advertising, so the device becomes discoverable within one guard tick.
static int dropHosts() {
  NimBLEServer *s = NimBLEDevice::getServer();
  if (!s) return -1;
  int n = 0;
  std::vector<uint16_t> peers = s->getPeerDevices();
  for (uint16_t h : peers) {
    if (s->disconnect(h)) n++;
  }
  emitf("[ADV] dropped %d host link(s)", n);
  return n;
}

// ------------------------------------------------------- RPC primitives -----
//
// Everything below is what a remote caller is allowed to do to the host: press
// a key, type a string, move the pointer, click. They are deliberately dumb and
// synchronous — one HTTP request = one completed action — because the assertion
// side ("did the host receive it?") needs the request to return only after the
// HID reports have actually gone out. Making them async would only mean the
// caller has to poll, and polling a keyboard is how you get flaky tests.

// US layout only. Non-ASCII (CJK) needs an IME on the host and cannot be sent
// as a HID usage code at all, so it is dropped instead of typed as garbage.
static bool asciiToKey(char c, uint8_t *code, bool *shift) {
  if (c >= 'a' && c <= 'z') { *code = KEY_A + (c - 'a'); *shift = false; return true; }
  if (c >= 'A' && c <= 'Z') { *code = KEY_A + (c - 'A'); *shift = true;  return true; }
  if (c >= '1' && c <= '9') { *code = KEY_1 + (c - '1'); *shift = false; return true; }
  switch (c) {
    case '0':  *code = KEY_0;         *shift = false; return true;
    case '\n':
    case '\r': *code = KEY_ENTER;     *shift = false; return true;
    case '\t': *code = KEY_TAB;       *shift = false; return true;
    case '\b': *code = KEY_BACKSPACE; *shift = false; return true;
    case 0x1b: *code = KEY_ESC;       *shift = false; return true;
    case ' ':  *code = KEY_SPACE;     *shift = false; return true;
    case '-':  *code = KEY_MINUS;     *shift = false; return true;
    case '_':  *code = KEY_MINUS;     *shift = true;  return true;
    case '=':  *code = KEY_EQUAL;     *shift = false; return true;
    case '+':  *code = KEY_EQUAL;     *shift = true;  return true;
    case '[':  *code = KEY_LEFTBRACE; *shift = false; return true;
    case '{':  *code = KEY_LEFTBRACE; *shift = true;  return true;
    case ']':  *code = KEY_RIGHTBRACE;*shift = false; return true;
    case '}':  *code = KEY_RIGHTBRACE;*shift = true;  return true;
    case '\\': *code = KEY_BACKSLASH; *shift = false; return true;
    case '|':  *code = KEY_BACKSLASH; *shift = true;  return true;
    case ';':  *code = KEY_SEMICOLON; *shift = false; return true;
    case ':':  *code = KEY_SEMICOLON; *shift = true;  return true;
    case '\'': *code = KEY_APOSTROPHE;*shift = false; return true;
    case '"':  *code = KEY_APOSTROPHE;*shift = true;  return true;
    case '`':  *code = KEY_GRAVE;     *shift = false; return true;
    case '~':  *code = KEY_GRAVE;     *shift = true;  return true;
    case ',':  *code = KEY_COMMA;     *shift = false; return true;
    case '<':  *code = KEY_COMMA;     *shift = true;  return true;
    case '.':  *code = KEY_DOT;       *shift = false; return true;
    case '>':  *code = KEY_DOT;       *shift = true;  return true;
    case '/':  *code = KEY_SLASH;     *shift = false; return true;
    case '?':  *code = KEY_SLASH;     *shift = true;  return true;
    case '!':  *code = KEY_1;         *shift = true;  return true;
    case '@':  *code = KEY_2;         *shift = true;  return true;
    case '#':  *code = KEY_3;         *shift = true;  return true;
    case '$':  *code = KEY_4;         *shift = true;  return true;
    case '%':  *code = KEY_5;         *shift = true;  return true;
    case '^':  *code = KEY_6;         *shift = true;  return true;
    case '&':  *code = KEY_7;         *shift = true;  return true;
    case '*':  *code = KEY_8;         *shift = true;  return true;
    case '(':  *code = KEY_9;         *shift = true;  return true;
    case ')':  *code = KEY_0;         *shift = true;  return true;
    default: return false;
  }
}

// One tap. `mod` is the HID modifier bitmap (1=LCtrl 2=LShift 4=LAlt 8=LGui,
// 16/32/64/128 = the right-hand variants), so /key?code=12&mod=1 is Ctrl+I.
static void tapKey(uint8_t code, uint8_t mod, uint16_t hold_ms) {
  if (mod) g_kb->modifierKeyPress(mod);
  g_kb->keyPress(code);
  g_kb->sendKeyReport();
  delay(hold_ms);
  g_kb->keyRelease(code);
  if (mod) g_kb->modifierKeyRelease(mod);
  g_kb->sendKeyReport();
}

static size_t typeAscii(const String &s, uint16_t per_char_ms) {
  size_t sent = 0;
  for (size_t i = 0; i < s.length(); i++) {
    uint8_t code;
    bool sh;
    if (!asciiToKey(s[i], &code, &sh)) continue;
    tapKey(code, sh ? KEY_MOD_LSHIFT : 0, per_char_ms);
    delay(per_char_ms);
    sent++;
  }
  return sent;
}

// DX/DY arrive as int but the HID report can only carry one byte per axis, so
// a 1000 px jump is chunked into 127 px reports. Without this a large move
// silently wraps around and the pointer lands somewhere random.
static void mouseMoveChunked(long dx, long dy, long wheel) {
  do {
    signed char sx = (signed char)(dx > 127 ? 127 : (dx < -127 ? -127 : dx));
    signed char sy = (signed char)(dy > 127 ? 127 : (dy < -127 ? -127 : dy));
    signed char sw = (signed char)(wheel > 127 ? 127 : (wheel < -127 ? -127 : wheel));
    if (sx || sy || sw) {
      g_ms->mouseMove(sx, sy, 0, sw);
      g_ms->sendMouseReport();
      delay(2);
    }
    dx -= sx; dy -= sy; wheel -= sw;
  } while (dx || dy || wheel);
}

static uint8_t mouseButtonFrom(const String &name) {
  if (name.equalsIgnoreCase("right"))  return MOUSE_LOGICAL_RIGHT_BUTTON;
  if (name.equalsIgnoreCase("middle")) return MOUSE_LOGICAL_BUTTON_3;
  if (name.equalsIgnoreCase("back"))   return MOUSE_LOGICAL_BUTTON_4;
  if (name.equalsIgnoreCase("forward"))return MOUSE_LOGICAL_BUTTON_5;
  return MOUSE_LOGICAL_LEFT_BUTTON;
}

// ------------------------------------------------------------ WiFi + RPC ---
//
// The board is expected to live on the configured WiFi network so the host can drive
// it over HTTP instead of a serial cable. Serial stays the transport of record
// (it works even when WiFi does not), but everything a test runner wants to
// poke repeatedly — type a key, read the HID link state, force a report — is
// also a plain GET, so the assertion side never needs a tty.
//
// Connecting is deliberately non-blocking. The self tests above must not wait
// on DHCP, and four wrong passwords must not delay boot by 4 x 12 s: the state
// machine below walks the candidate passwords from loop() instead.
//
// No real credentials in source. Values are injected at compile time by
// GitHub Actions from repository Secrets (BOARD_WIFI_SSID / BOARD_WIFI_PWD),
// so neither the source nor git history carries the passphrase. Locally the
// placeholders keep `pio run` working; the runtime `p <ssid> <password>`
// command can still override these and store credentials in NVS.
#ifndef BOARD_WIFI_SSID
#define BOARD_WIFI_SSID "YOUR_WIFI_SSID"
#endif
#ifndef BOARD_WIFI_PWD
#define BOARD_WIFI_PWD "YOUR_WIFI_PASSWORD"
#endif
static const char    *WIFI_SSID   = BOARD_WIFI_SSID;
static const char    *WIFI_PWDS[] = {BOARD_WIFI_PWD};
static const uint8_t  WIFI_NPWD   = 1;
static const uint32_t WIFI_TRY_MS = 12000;

static int           g_wifi_idx     = -1;    // -1 = never started
static bool          g_wifi_up      = false;
static bool          g_wifi_dead    = false; // gave up / explicitly disabled
static bool          g_wifi_running = false; // bring-up task in flight
static unsigned long g_wifi_t0      = 0;
static bool          g_http_started = false;
static WebServer     g_http(80);

// Credentials can be overridden at runtime (`p <ssid> <password>`), stored in
// NVS and tried before the built-in candidates. This keeps the real passphrase
// out of the repository and out of every rebuild.
static String        g_ssid_ovr;
static String        g_pwd_ovr;

static void loadWifiCreds() {
  Preferences p;
  if (p.begin("wifi", true)) {
    g_ssid_ovr = p.getString("ssid", "");
    g_pwd_ovr  = p.getString("pwd", "");
    p.end();
  }
  if (g_ssid_ovr.length()) {
    emitf("[WIFI] stored creds ssid=\"%s\" pw_len=%u",
          g_ssid_ovr.c_str(), (unsigned)g_pwd_ovr.length());
  }
}

static void saveWifiCreds(const String &ssid, const String &pwd) {
  Preferences p;
  if (!p.begin("wifi", false)) { emit("[WIFI] nvs open failed"); return; }
  p.putString("ssid", ssid);
  p.putString("pwd", pwd);
  p.end();
  g_ssid_ovr = ssid;
  g_pwd_ovr  = pwd;
  emitf("[WIFI] saved ssid=\"%s\" pw_len=%u (survives reboot, not in git)",
        ssid.c_str(), (unsigned)pwd.length());
}

// Defined further down, next to the rest of the report machinery.
static void emitReport();

static void httpRoutes() {
  // The whole web UI lives in flash and is served from the board itself, so
  // the browser talks to /state, /ble, /type ... on this very origin. No CORS,
  // no Python proxy: anyone on the same network just opens http://<board-ip>/.
  g_http.on("/", HTTP_GET, []() {
    g_http.send_P(200, "text/html; charset=utf-8", CONSOLE_HTML);
  });

  g_http.on("/state", HTTP_GET, []() {
    std::string addr = NimBLEDevice::getAddress().toString();
    char b[320];
    snprintf(b, sizeof(b),
             "{\"fw\":\"%s\",\"up_ms\":%lu,\"hid\":\"%s\",\"connected\":%s,"
             "\"ble_addr\":\"%s\",\"salt\":%u,\"ip\":\"%s\",\"rssi\":%d,\"ch\":%d}",
             FW_TAG, (unsigned long)millis(), g_hid_state,
             g_hid.isConnected() ? "true" : "false",
             addr.c_str(), (unsigned)hidBridgeAddrSalt,
             WiFi.localIP().toString().c_str(), WiFi.RSSI(), WiFi.channel());
    g_http.send(200, "application/json", b);
  });

  // --- /type?t=<text>  : type a string (defaults to the old "aaaa\r" probe) --
  //
  // &ms=<n> sets the per-character hold/gap in ms (default 8). A host behind an
  // input method, a remote desktop session or a slow USB stack can swallow keys
  // typed at 60 chars/s; raising this is the cure and costs nothing else.
  g_http.on("/type", HTTP_GET, []() {
    if (!g_hid.isConnected()) {
      g_http.send(409, "text/plain", "no host connected\n");
      return;
    }
    String t = g_http.arg("t");
    if (!t.length()) t = "aaaa\r";
    int ms = 8;
    if (g_http.hasArg("ms")) {
      ms = g_http.arg("ms").toInt();
      if (ms < 2)   ms = 2;
      if (ms > 250) ms = 250;
    }
    size_t n = typeAscii(t, (uint16_t)ms);
    char b[96];
    snprintf(b, sizeof(b), "typed %u/%u chars (ms=%d)\n", (unsigned)n,
             (unsigned)t.length(), ms);
    g_http.send(200, "text/plain", b);
  });

  // --- /key?code=<hid usage>&mod=<bitmap>[&hold=<0|1>] -----------------------
  // hold omitted -> tap (press + release). hold=1 -> press only, hold=0 -> release
  // only, so a caller can build chord/held-key scenarios by hand.
  g_http.on("/key", HTTP_GET, []() {
    if (!g_hid.isConnected()) {
      g_http.send(409, "text/plain", "no host connected\n");
      return;
    }
    long code = strtol(g_http.arg("code").c_str(), nullptr, 0);
    long mod  = strtol(g_http.arg("mod").c_str(),  nullptr, 0);
    if (code < 1 || code > 0xFF) {
      g_http.send(400, "text/plain", "bad code (1..255)\n");
      return;
    }
    String hold = g_http.arg("hold");
    if (hold == "1") {
      if (mod) g_kb->modifierKeyPress((uint8_t)mod);
      g_kb->keyPress((uint8_t)code);
      g_kb->sendKeyReport();
    } else if (hold == "0") {
      g_kb->keyRelease((uint8_t)code);
      if (mod) g_kb->modifierKeyRelease((uint8_t)mod);
      g_kb->sendKeyReport();
    } else {
      tapKey((uint8_t)code, (uint8_t)mod, 15);
    }
    char b[80];
    snprintf(b, sizeof(b), "key code=0x%02X mod=0x%02X ok\n",
             (unsigned)code, (unsigned)mod);
    g_http.send(200, "text/plain", b);
  });

  // --- /move?dx=&dy=&wheel= : relative pointer motion ------------------------
  g_http.on("/move", HTTP_GET, []() {
    if (!g_hid.isConnected()) {
      g_http.send(409, "text/plain", "no host connected\n");
      return;
    }
    long dx    = strtol(g_http.arg("dx").c_str(),    nullptr, 10);
    long dy    = strtol(g_http.arg("dy").c_str(),    nullptr, 10);
    long wheel = strtol(g_http.arg("wheel").c_str(), nullptr, 10);
    mouseMoveChunked(dx, dy, wheel);
    char b[96];
    snprintf(b, sizeof(b), "moved dx=%ld dy=%ld wheel=%ld\n", dx, dy, wheel);
    g_http.send(200, "text/plain", b);
  });

  // --- /click?btn=left|right|middle[&press=1|0] ------------------------------
  g_http.on("/click", HTTP_GET, []() {
    if (!g_hid.isConnected()) {
      g_http.send(409, "text/plain", "no host connected\n");
      return;
    }
    uint8_t btn = mouseButtonFrom(g_http.arg("btn"));
    String  pr  = g_http.arg("press");
    if (pr == "1") {
      g_ms->mousePress(btn);
      g_ms->sendMouseReport();
    } else if (pr == "0") {
      g_ms->mouseRelease(btn);
      g_ms->sendMouseReport();
    } else {
      g_ms->mousePress(btn);
      g_ms->sendMouseReport();
      delay(30);
      g_ms->mouseRelease(btn);
      g_ms->sendMouseReport();
    }
    char b[64];
    snprintf(b, sizeof(b), "btn=0x%02X ok\n", (unsigned)btn);
    g_http.send(200, "text/plain", b);
  });

  g_http.on("/autotype", HTTP_GET, []() {
    g_autotype    = !g_autotype;
    g_autotype_at = millis();
    g_http.send(200, "text/plain", g_autotype ? "autotype ON\n" : "autotype OFF\n");
  });

  g_http.on("/report", HTTP_GET, []() {
    emitReport();
    g_http.send(200, "text/plain", "report printed to serial\n");
  });

  // --- BLE visibility / identity --------------------------------------------
  g_http.on("/ble", HTTP_GET, []() {
    NimBLEAdvertising *a = NimBLEDevice::getAdvertising();
    NimBLEServer      *s = NimBLEDevice::getServer();
    char b[360];
    snprintf(b, sizeof(b),
             "{\"name\":\"HID-Bridge-Test\",\"addr\":\"%s\",\"adv\":%d,"
             "\"wanted\":%d,\"connected\":%s,\"conns\":%d,"
             "\"enc_events\":%d,\"salt\":%u,\"hidden\":%s}",
             NimBLEDevice::getAddress().toString().c_str(),
             a ? (int)a->isAdvertising() : -1,
             (int)g_adv_wanted,
             g_hid.isConnected() ? "true" : "false",
             s ? (int)s->getConnectedCount() : -1,
             g_gap_enc, (unsigned)hidBridgeAddrSalt,
             (a && !a->isAdvertising() && !g_hid.isConnected()) ? "true" : "false");
    g_http.send(200, "application/json", b);
  });

  g_http.on("/adv", HTTP_GET, []() {
    String v = g_http.arg("on");
    if (v == "0")      g_adv_wanted = false;
    else if (v == "1") g_adv_wanted = true;
    else {
      g_http.send(400, "text/plain", "use /adv?on=1 or on=0\n");
      return;
    }
    advApply();   // act now instead of waiting for the next guard tick
    g_http.send(200, "text/plain",
                g_adv_wanted ? "advertising ON (discoverable)\n"
                             : "advertising OFF (hidden)\n");
  });

  // Release the current host so another machine can discover the board.
  g_http.on("/close", HTTP_GET, []() {
    int n = dropHosts();
    if (n < 0) {
      g_http.send(500, "text/plain", "no ble server\n");
      return;
    }
    if (n == 0) {
      g_http.send(409, "text/plain", "no host connected\n");
      return;
    }
    advApply();   // advertise again right away, don't wait for the guard
    char b[64];
    snprintf(b, sizeof(b), "closed %d host link(s)\n", n);
    g_http.send(200, "text/plain", b);
  });

  // Reboots on purpose: the BLE address is computed in the library's task at
  // begin(), so a new salt cannot take effect on a live stack. The HTTP reply
  // is written first and given 200 ms to leave the socket.
  g_http.on("/ident", HTTP_GET, []() {
    String v = g_http.arg("new");
    uint8_t next = 0;
    if (v == "1") {
      Preferences p;
      if (p.begin("hidbr", false)) {
        next = (uint8_t)(p.getUChar("salt", 0) + 1);
        if (next == 0) next = 1;
        p.putUChar("salt", next);
        p.end();
      }
    } else if (v == "0") {
      Preferences p;
      if (p.begin("hidbr", false)) { p.putUChar("salt", 0); p.end(); }
    } else {
      g_http.send(400, "text/plain", "use /ident?new=1 or new=0\n");
      return;
    }
    char b[96];
    snprintf(b, sizeof(b), "salt=%u, rebooting (re-pair on the host)\n",
             (unsigned)next);
    g_http.send(200, "text/plain", b);
    delay(200);
    esp_restart();
  });

  g_http.onNotFound([]() {
    g_http.send(404, "application/json", "{\"error\":\"unknown path\"}");
  });

  g_http.begin();
  g_http_started = true;
  emit("[WIFI] http rpc listening on :80\r\n");
  emit("       GET /               (web console)\r\n");
  emit("       GET /state\r\n");
  emit("       GET /type?t=<text>\r\n");
  emit("       GET /key?code=<usage>&mod=<bitmap>[&hold=1|0]\r\n");
  emit("       GET /move?dx=<n>&dy=<n>[&wheel=<n>]\r\n");
  emit("       GET /click?btn=left|right|middle[&press=1|0]\r\n");
  emit("       GET /report  GET /autotype\r\n");
  emit("       GET /ble  GET /adv?on=0|1  GET /close  GET /ident?new=0|1\r\n");
}

// WiFi bring-up runs in its own task.
//
// The first attempt called WiFi.mode() straight from loop() and panicked the
// chip: the Arduino loop task carries an 8 KB stack and esp_wifi_init walks far
// deeper than that. Every step is announced *before* it runs, so if it dies
// again the last line on the wire names the guilty call instead of leaving a
// bare "RESET 4 PANIC".
static void wifiTask(void *) {
  emitf("[WIFI] heap before: int=%u psram=%u",
        (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
        (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));

  emit("[WIFI] step 1: mode=STA");
  WiFi.mode(WIFI_STA);
  emitf("[WIFI] step 1: ok heap=%u",
        (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));

  // NOTE: WiFi.setSleep(false) is deliberately NOT called here.
  // It was the call that killed the chip on the previous build: the last line
  // on the wire was "step 2: sleep=off" and the USB CDC node vanished, i.e. a
  // panic inside esp_wifi_set_ps() before the interface was ever started.
  // Modem sleep only costs latency on the control channel, which serial already
  // covers, so it is not worth a crash.

  const String ssid = g_ssid_ovr.length() ? g_ssid_ovr : String(WIFI_SSID);

  // Runtime credential first, then the historical guesses. The guesses stay
  // only so a fresh board still has a chance before anyone types anything.
  std::vector<String> pwds;
  if (g_pwd_ovr.length()) pwds.push_back(g_pwd_ovr);
  for (uint8_t i = 0; i < WIFI_NPWD; i++) {
    if (g_pwd_ovr == WIFI_PWDS[i]) continue;
    pwds.push_back(String(WIFI_PWDS[i]));
  }

  for (size_t i = 0; i < pwds.size(); i++) {
    g_wifi_idx = (int)i;
    emitf("[WIFI] try %u/%u ssid=\"%s\" pw=\"%s\" heap=%u", (unsigned)(i + 1),
          (unsigned)pwds.size(), ssid.c_str(), pwds[i].c_str(),
          (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
    WiFi.begin(ssid.c_str(), pwds[i].c_str());
    emit("[WIFI] begin returned");

    unsigned long t0 = millis();
    while (millis() - t0 < WIFI_TRY_MS) {
      if (WiFi.status() == WL_CONNECTED) {
        g_wifi_up = true;
        emitf("[WIFI] CONNECTED pw=\"%s\" ip=%s rssi=%d ch=%d",
              pwds[i].c_str(), WiFi.localIP().toString().c_str(),
              WiFi.RSSI(), WiFi.channel());
        if (!g_http_started) httpRoutes();
        g_wifi_running = false;
        vTaskDelete(nullptr);
        return;
      }
      vTaskDelay(pdMS_TO_TICKS(200));
    }
    emitf("[WIFI] pw=\"%s\" timed out", pwds[i].c_str());
    WiFi.disconnect(true);
    vTaskDelay(pdMS_TO_TICKS(400));
  }

  g_wifi_dead    = true;
  g_wifi_running = false;
  emitf("[WIFI] FAILED all %u passwords for ssid=\"%s\"",
        (unsigned)pwds.size(), ssid.c_str());
  vTaskDelete(nullptr);
}

static void wifiKick() {
  if (g_wifi_running) { emit("[CMD] wifi already starting"); return; }
  g_wifi_running = true;
  g_wifi_dead    = false;
  g_wifi_up      = false;
  g_wifi_idx     = 0;
  // 12 KB: esp_wifi_init + lwIP DHCP does not fit in the default 8 KB.
  xTaskCreate(wifiTask, "wifi", 12288, nullptr, 1, nullptr);
}

// Scan for visible APs.
//
// "All four passwords timed out" has two very different causes — the AP is not
// in range, or the password is wrong — and the board gave no way to tell them
// apart. A scan answers it from the device's own radio, so the operator never
// has to walk over with a phone.
//
// Runs in its own task for the same reason WiFi bring-up does: scanNetworks()
// blocks for seconds and the loop task only has 8 KB of stack.
static void scanTask(void *) {
  WiFi.mode(WIFI_STA);
  emit("[WIFI] scan start");
  int n = WiFi.scanNetworks(false, true);
  emitf("[WIFI] scan found=%d", n);
  for (int i = 0; i < n; i++) {
    bool want = WiFi.SSID(i).indexOf("altsit") >= 0;
    emitf("  [%2d] %-24s rssi=%4d ch=%2d %s%s", i, WiFi.SSID(i).c_str(),
          WiFi.RSSI(i), WiFi.channel(i),
          WiFi.encryptionType(i) == WIFI_AUTH_OPEN ? "open" : "enc",
          want ? "   <== target" : "");
  }
  WiFi.scanDelete();
  emit("[WIFI] scan done");
  vTaskDelete(nullptr);
}

static void wifiScanKick() {
  xTaskCreate(scanTask, "scan", 8192, nullptr, 1, nullptr);
}

static void wifiPoll() {
  if (g_http_started && g_wifi_up) g_http.handleClient();
}

// ---------------------------------------------------------------- report -----

static void emitReport() {
  emitf("\r\n###TEST_BEGIN fw=%s up=%lums", FW_TAG, (unsigned long)millis());

  esp_reset_reason_t rr = esp_reset_reason();
  emitf("[RESET] %d %s", (int)rr, resetName(rr));

  for (int i = 0; i < g_res_n; i++) {
    emitf("[%s] %s %s", g_res[i].tag, g_res[i].ok ? "PASS" : "FAIL", g_res[i].detail);
  }

  emitf("[HID] state=%s", g_hid_state);
  // Running GAP tally: this is the line to look at when the host spinner says
  // "connecting" — if total stays 0, no CONNECT_IND ever reached the controller.
  emitf("[GAPT] total=%u conn=%d disc=%d enc=%d last=%d st=%d",
        (unsigned)g_gap_total, g_gap_conn, g_gap_disc, g_gap_enc,
        g_gap_last_type, g_gap_last_status);
  // Is the peripheral actually on the air right now? NimBLE stops advertising
  // the moment a central connects and the library never used to restart it, so
  // after one connection the board went silent until reboot - from another
  // host's point of view the device simply stops being connectable.
  {
    NimBLEAdvertising *a = NimBLEDevice::getAdvertising();
    NimBLEServer      *s = NimBLEDevice::getServer();
    emitf("[ADVS] adv=%d conns=%d",
          a ? (int)a->isAdvertising() : -1,
          s ? (int)s->getConnectedCount() : -1);
  }
  emitf("###TEST_END static=%d/%d hid=%s", g_passed, g_total, g_hid_state);
}

// ----------------------------------------------------------------- setup -----

void setup() {
  Serial.begin(115200);
  // 1200 ms: USB CDC needs the host to finish enumeration or the first lines
  // are dropped (minboot/probe both use this value and their banners survive).
  delay(1200);

  emitf("\r\n===== %s boot =====", FW_TAG);
  emitf("[ENV] build=%s %s", __DATE__, __TIME__);
  emitf("[ENV] log port: native USB CDC 115200 (port 2)");

  // Each step is announced *before* it runs, so a hard crash (cache error,
  // panic, watchdog) still names the guilty test instead of leaving a silent
  // reset loop.
#define STEP(fn) do { emitf(">>> enter " #fn); fn(); emitf("<<< leave " #fn); } while (0)

  STEP(testChip);
  STEP(testFlash);
  STEP(testPsram);
  STEP(testHeap);
  STEP(testPartitions);
  loadAddrSalt();   // must run before begin(): the library reads it in its task
  loadWifiCreds();  // NVS-stored ssid/password, if `p` was ever used
  STEP(testBle);
  STEP(diagAdv);
  STEP(testGatt);
  STEP(testAdvPayload);
  STEP(testAddr);

#undef STEP

  emitf("[SUM] core tests: %d/%d passed", g_passed, g_total);
  emitReport();

  // Destructive-ish test last: if the flash write wedges the chip, everything
  // above is already on the wire.
  emit(">>> enter testFlashUpper\r\n");
  testFlashUpper();
  emitReport();

  // WiFi comes up on its own at every boot. Leaving it behind a manual `w` meant
  // every reboot silently took the HTTP control surface away, and "the network
  // is down" then looked identical to a crash — the single most reported
  // symptom in this project.
  //
  // Credentials come from NVS when present, otherwise the built-in candidate
  // list is walked (wifiTask already prefers the stored one). `w` still forces a
  // retry, `W` still stops it.
  //
  // Started only now, after the flash/PSRAM tests, because those hammer the same
  // flash and radio path the WiFi stack needs.
  emit("[WIFI] auto-start on boot (NVS creds first, then built-in candidates)");
  wifiKick();
}

// ----------------------------------------------------------------- loop ------

static unsigned long g_last_report = 0;

void loop() {
  // One-letter control channel, so the test runner never has to poke DTR/RTS.
  // Electrical reset on this board is a minefield: the classic sequence parks
  // the chip in the ROM bootloader and it then ignores further EN pulses, which
  // is exactly how a "reset the board" helper ends up bricking the session.
  //   r = reboot (address-stability test needs several real boots)
  //   i = print a status report now
  //   n = bump the address salt and reboot (become a new device)
  //   s = reset the address salt to 0 and reboot (back to the bonded identity)
  //   t = type "aaaa\r" once, now (only when a host is connected)
  //   T = toggle continuous typing, 1 line/s
  //   w = start WiFi (walks the password candidates)
  //   W = stop WiFi
  //   l = scan and list visible APs (is the target SSID even in range?)
  while (Serial.available() > 0) {
    int c = Serial.read();
    if (c == 'r') {
      emit("[CMD] reboot requested\r\n");
      delay(150);
      esp_restart();
    } else if (c == 'i') {
      emitReport();
    } else if (c == 'n') {
      // New identity: hosts cache the GATT table per address, so after a
      // firmware change that adds services the only reliable way to make an
      // already-paired host re-discover is a new address.
      Preferences p;
      uint8_t next = 1;
      if (p.begin("hidbr", false)) {
        next = (uint8_t)(p.getUChar("salt", 0) + 1);
        if (next == 0) next = 1;
        p.putUChar("salt", next);
        p.end();
      }
      emitf("[CMD] new identity salt=%u, rebooting\r\n", (unsigned)next);
      delay(150);
      esp_restart();
    } else if (c == 's') {
      // Back to the factory address (salt 0). A host keeps its bond keyed on
      // the address, so once macOS has paired us as a Keyboard the way to test
      // it again is to become that same keyboard, not a new device.
      Preferences p;
      if (p.begin("hidbr", false)) {
        p.putUChar("salt", 0);
        p.end();
      }
      emit("[CMD] salt=0 (factory address), rebooting\r\n");
      delay(150);
      esp_restart();
    } else if (c == 't') {
      // One typing burst, on demand. The host asserts on this: send `t`,
      // expect the bytes to land in a text field on the other side.
      if (!g_hid.isConnected()) {
        emit("[CMD] type ignored: no host connected\r\n");
      } else {
        typeAaaa();
        emit("[CMD] typed \"aaaa\\r\" once\r\n");
      }
    } else if (c == 'T') {
      // Toggle continuous typing (1 line/s) so a human can watch a text field
      // without the operator having to resend the command.
      g_autotype = !g_autotype;
      g_autotype_at = millis();
      emitf("[CMD] autotype %s\r\n", g_autotype ? "ON" : "OFF");
    } else if (c == 'w') {
      emit("[CMD] wifi connect requested\r\n");
      wifiKick();
    } else if (c == 'l') {
      emit("[CMD] wifi scan requested\r\n");
      wifiScanKick();
    } else if (c == 'p') {
      // p <ssid> <password>   — store new credentials, then start WiFi.
      // Lets the operator set the real passphrase without putting it in git or
      // rebuilding; it lands in NVS and survives reboots.
      String line = Serial.readStringUntil('\n');
      line.trim();
      int sp = line.indexOf(' ');
      if (sp <= 0) {
        emit("[CMD] usage: p <ssid> <password>\r\n");
      } else {
        String ssid = line.substring(0, sp);
        String pwd  = line.substring(sp + 1);
        saveWifiCreds(ssid, pwd);
        emit("[CMD] starting wifi with new creds\r\n");
        wifiKick();
      }
    } else if (c == 'W') {
      emit("[CMD] wifi off\r\n");
      g_wifi_dead    = true;
      g_wifi_running = false;
      g_wifi_up      = false;
      WiFi.disconnect(true);
      WiFi.mode(WIFI_OFF);
    }
  }

  bool conn = g_hid.isConnected();

  if (conn && !g_was_connected) {
    g_was_connected = true;
    g_hid_state = "CONNECTED";
    emitf("[EVT] ble connected after %lums\r\n", (unsigned long)millis());
  } else if (!conn && g_was_connected) {
    g_was_connected = false;
    emit("[EVT] ble disconnected\r\n");
    if (g_hid_state[0] != 'D') g_hid_state = "WAITING";
  }

  if (conn && g_hid_state[0] != 'D') {
    g_hid_state = "SENT";
    if (millis() >= g_next_at) hidDemoStep();
  }

  // Continuous typing, only while the host asked for it AND a host is attached.
  if (g_autotype) {
    if (!conn) {
      g_autotype = false;
      emit("[CMD] autotype stopped: link dropped\r\n");
    } else if ((long)(millis() - g_autotype_at) >= 0) {
      typeAaaa();
      g_autotype_at = millis() + 1000;
    }
  }

  if (millis() - g_last_report >= REPORT_PERIOD_MS) {
    g_last_report = millis();
    emitReport();
  }

  wifiPoll();   // no-op until `w` is sent
  advGuard();   // keeps "hidden" hidden across the library's auto-restart

  delay(20);
}
