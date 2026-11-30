/*
 * main.cpp — ESP32-S3 HID Bridge
 *
 * Stage 1: BLE HID (CompositeHID single device) + selfcheck state machine.
 * Stage 2: Wi-Fi AP + HTTP server + JSON-RPC 2.0 controlling the same HID.
 *
 * Board  : ESP32-S3-WROOM-1-N16R8 (16MB Flash DIO + 8MB Octal PSRAM)
 * Core   : Arduino core 2.0.17 (espressif32@6.7.0)
 * BLE    : NimBLE-Arduino + ESP32-BLE-CompositeHID 0.4.0 + Callback
 *
 * Wi-Fi AP : SSID=HIDBridge-AP  PASS=12345678  IP=192.168.4.1
 * Endpoints:
 *   GET  /                 same-origin web console (embedded HTML)
 *   GET  /api/status       status JSON
 *   POST /rpc              JSON-RPC 2.0 (mouse.* / keyboard.* / system.*)
 *   OPTIONS *              CORS preflight
 *
 * LOGGING: every line mirrored to both physical ports:
 *   Serial  = native USB-Serial-JTAG (ARDUINO_USB_CDC_ON_BOOT=1)
 *   Serial0 = UART0 / CH343P header
 */
#include <Arduino.h>
#include <stdarg.h>
#include <WiFi.h>
#include <WebServer.h>
#include <ArduinoJson.h>
#include <NimBLEDevice.h>
#include <BleCompositeHID.h>
#include <KeyboardDevice.h>
#include <MouseDevice.h>
#include "console_html.h"

/* ---------------- Wi-Fi AP ---------------- */
static const char *AP_SSID = "HIDBridge-AP";
static const char *AP_PASS = "12345678";
static IPAddress AP_IP(192, 168, 4, 1);
static IPAddress AP_MASK(255, 255, 255, 0);
static WebServer server(80);

/* ---------------- BLE HID ---------------- */
static KeyboardDevice *keyboard = nullptr;
static MouseDevice *mouse = nullptr;
static BleCompositeHID hid("HIDBridge-S3", "HIDBridge-S3", 100);

/* ---------------- selfcheck state ---------------- */
static int step = 0;
static unsigned long nextAt = 0;
static bool done = false;
static unsigned long lastNoConn = 0;
static unsigned long lastHeartbeat = 0;
static bool wasConnected = false;
static unsigned long bootMs = 0;

/* ---------------- logging: mirror to BOTH ports ---------------- */
static void logf(const char *fmt, ...) {
  char buf[256];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(buf, sizeof(buf), fmt, ap);
  va_end(ap);
  Serial.print("[HID-BRIDGE] ");
  Serial.println(buf);
#if ARDUINO_USB_CDC_ON_BOOT
  Serial0.print("[HID-BRIDGE] ");
  Serial0.println(buf);
#endif
}
static void logLine(const char *s) { logf("%s", s); }

/* ---------------- ASCII -> HID scancode (for keyboard.type) ---------------- */
static uint8_t asciiToHID(char c, bool *shift) {
  *shift = false;
  if (c >= 'a' && c <= 'z') return KEY_A + (c - 'a');
  if (c >= 'A' && c <= 'Z') { *shift = true; return KEY_A + (c - 'A'); }
  if (c >= '1' && c <= '9') return KEY_1 + (c - '1');
  if (c == '0') return KEY_0;
  if (c == ' ') return KEY_SPACE;
  if (c == '\n' || c == '\r') return KEY_ENTER;
  if (c == '\t') return KEY_TAB;
  if (c == '-') return KEY_MINUS;
  if (c == '=') return KEY_EQUAL;
  if (c == '[') return KEY_LEFTBRACE;
  if (c == ']') return KEY_RIGHTBRACE;
  if (c == '\\') return KEY_BACKSLASH;
  if (c == ';') return KEY_SEMICOLON;
  if (c == '\'') return KEY_APOSTROPHE;
  if (c == '`') return KEY_GRAVE;
  if (c == ',') return KEY_COMMA;
  if (c == '.') return KEY_DOT;
  if (c == '/') return KEY_SLASH;
  return 0;
}

/* shifted punctuation: map char -> (hidcode, needsShift) */
static uint8_t punctToHID(char c, bool *shift) {
  *shift = true;
  switch (c) {
    case '!': return KEY_1;  case '@': return KEY_2;  case '#': return KEY_3;
    case '$': return KEY_4;  case '%': return KEY_5;  case '^': return KEY_6;
    case '&': return KEY_7;  case '*': return KEY_8;  case '(': return KEY_9;
    case ')': return KEY_0;  case '_': return KEY_MINUS; case '+': return KEY_EQUAL;
    case '{': return KEY_LEFTBRACE; case '}': return KEY_RIGHTBRACE;
    case '|': return KEY_BACKSLASH;  case ':': return KEY_SEMICOLON;
    case '"': return KEY_APOSTROPHE; case '~': return KEY_GRAVE;
    case '<': return KEY_COMMA; case '>': return KEY_DOT; case '?': return KEY_SLASH;
    default: *shift = false; return 0;
  }
}

static void typeText(const char *text) {
  for (const char *p = text; *p; ++p) {
    bool shift = false;
    uint8_t kc = asciiToHID(*p, &shift);
    if (!kc) kc = punctToHID(*p, &shift);
    if (!kc) { logf("TYPE  : skip char 0x%02X", (uint8_t)*p); continue; }
    if (shift) keyboard->modifierKeyPress(KEY_MOD_LSHIFT);
    keyboard->keyPress(kc);
    keyboard->sendKeyReport();
    keyboard->keyRelease(kc);
    if (shift) keyboard->modifierKeyRelease(KEY_MOD_LSHIFT);
    keyboard->sendKeyReport();
  }
}

/* ---------------- button name -> HID bit ---------------- */
static uint8_t buttonBit(const char *name) {
  if (!name) return MOUSE_LOGICAL_LEFT_BUTTON;
  if (!strcmp(name, "left")  || !strcmp(name, "1")) return MOUSE_LOGICAL_LEFT_BUTTON;
  if (!strcmp(name, "right") || !strcmp(name, "2")) return MOUSE_LOGICAL_RIGHT_BUTTON;
  if (!strcmp(name, "middle")|| !strcmp(name, "3")) return MOUSE_LOGICAL_BUTTON_3;
  if (!strcmp(name, "4")) return MOUSE_LOGICAL_BUTTON_4;
  if (!strcmp(name, "5")) return MOUSE_LOGICAL_BUTTON_5;
  return MOUSE_LOGICAL_LEFT_BUTTON;
}

/* ---------------- JSON-RPC dispatch ---------------- */
static String rpcDispatch(const String &method, JsonObject params) {
  if (method == "mouse.move") {
    int dx = params["dx"] | 0, dy = params["dy"] | 0;
    if (dx < -127) dx = -127; if (dx > 127) dx = 127;
    if (dy < -127) dy = -127; if (dy > 127) dy = 127;
    mouse->mouseMove((signed char)dx, (signed char)dy);
    mouse->sendMouseReport();
    logf("RPC   : mouse.move dx=%d dy=%d", dx, dy);
    return "{\"ok\":true,\"method\":\"mouse.move\"}";
  }
  if (method == "mouse.wheel") {
    int delta = params["delta"] | 0;
    if (delta < -127) delta = -127; if (delta > 127) delta = 127;
    mouse->mouseMove(0, 0, 0, (signed char)delta);
    mouse->sendMouseReport();
    logf("RPC   : mouse.wheel delta=%d", delta);
    return "{\"ok\":true,\"method\":\"mouse.wheel\"}";
  }
  if (method == "mouse.down" || method == "mouse.up" || method == "mouse.click") {
    const char *bn = params["button"] | "left";
    uint8_t bit = buttonBit(bn);
    if (method == "mouse.down") { mouse->mousePress(bit); mouse->sendMouseReport(); }
    else if (method == "mouse.up") { mouse->mouseRelease(bit); mouse->sendMouseReport(); }
    else { mouse->mouseClick(bit); }
    logf("RPC   : %s button=%s(0x%02X)", method.c_str(), bn, bit);
    String r = "{\"ok\":true,\"method\":\""; r += method; r += "\"}";
    return r;
  }
  if (method == "mouse.reset") {
    mouse->resetButtons(); mouse->sendMouseReport();
    logLine("RPC   : mouse.reset");
    return "{\"ok\":true,\"method\":\"mouse.reset\"}";
  }
  if (method == "keyboard.press" || method == "keyboard.release") {
    int key = params["key"] | 0;
    int mods = params["mods"] | 0;
    uint8_t m = 0;
    if (mods & 1) m |= KEY_MOD_LCTRL;
    if (mods & 2) m |= KEY_MOD_LSHIFT;
    if (mods & 4) m |= KEY_MOD_LALT;
    if (mods & 8) m |= KEY_MOD_LMETA;
    if (method == "keyboard.press") {
      if (m) keyboard->modifierKeyPress(m);
      keyboard->keyPress((uint8_t)key);
    } else {
      keyboard->keyRelease((uint8_t)key);
      if (m) keyboard->modifierKeyRelease(m);
    }
    keyboard->sendKeyReport();
    logf("RPC   : %s key=0x%02X mods=0x%02X", method.c_str(), (uint8_t)key, m);
    String r = "{\"ok\":true,\"method\":\""; r += method; r += "\"}";
    return r;
  }
  if (method == "keyboard.type") {
    const char *text = params["text"] | "";
    logf("RPC   : keyboard.type \"%s\"", text);
    typeText(text);
    return "{\"ok\":true,\"method\":\"keyboard.type\"}";
  }
  if (method == "keyboard.combo") {
    JsonArray keys = params["keys"].as<JsonArray>();
    String list;
    for (JsonVariant v : keys) {
      uint8_t kc = (uint8_t)(v | 0);
      keyboard->keyPress(kc);
      list += String(kc) + ",";
    }
    keyboard->sendKeyReport();
    for (JsonVariant v : keys) keyboard->keyRelease((uint8_t)(v | 0));
    keyboard->sendKeyReport();
    logf("RPC   : keyboard.combo [%s]", list.c_str());
    return "{\"ok\":true,\"method\":\"keyboard.combo\"}";
  }
  if (method == "system.status") {
    String r = "{";
    r += "\"wifi\":\"ap\",\"ip\":\"" + WiFi.softAPIP().toString() + "\",\"rssi\":0";
    r += ",\"ble_connected\":"; r += hid.isConnected() ? "true" : "false";
    r += ",\"keyboard_connected\":"; r += hid.isConnected() ? "true" : "false";
    r += ",\"mouse_connected\":"; r += hid.isConnected() ? "true" : "false";
    r += ",\"uptime\":"; r += String((millis() - bootMs) / 1000);
    r += ",\"fw\":\"stage2-ap/1.0\",\"protocol\":\"json-rpc-2.0\"}";
    logLine("RPC   : system.status");
    return r;
  }
  if (method == "system.ping") {
    const char *echo = params["echo"] | "";
    String r = "{\"ts\":" + String(millis()) + ",\"echo\":\"" + String(echo) + "\"}";
    logf("RPC   : system.ping echo=%s", echo);
    return r;
  }
  if (method == "system.config") {
    logLine("RPC   : system.config (noop, AP mode)");
    return "{\"ok\":true,\"method\":\"system.config\",\"applied\":true}";
  }
  logf("RPC   : method not found: %s", method.c_str());
  return "";
}

/* ---------------- HTTP handlers ---------------- */
static void sendCORS() {
  server.sendHeader("Access-Control-Allow-Origin", "*");
  server.sendHeader("Access-Control-Allow-Headers", "Content-Type, X-Token");
  server.sendHeader("Access-Control-Allow-Methods", "GET, POST, OPTIONS");
}

static void hRoot() {
  sendCORS();
  server.send_P(200, "text/html; charset=utf-8", CONSOLE_HTML);
  logLine("HTTP  : GET / -> console");
}

static void hStatus() {
  sendCORS();
  String body = rpcDispatch("system.status", JsonObject());
  server.send(200, "application/json; charset=utf-8", body);
}

static void hRpc() {
  sendCORS();
  String raw = server.arg("plain");
  logf("HTTP  : POST /rpc %d bytes", raw.length());
  StaticJsonDocument<2048> doc;
  DeserializationError err = deserializeJson(doc, raw);
  if (err) {
    server.send(400, "application/json; charset=utf-8",
                "{\"jsonrpc\":\"2.0\",\"error\":{\"code\":-32700,\"message\":\"parse error\"},\"id\":null}");
    logf("HTTP  : parse error %s", err.c_str());
    return;
  }
  JsonVariant root = doc.as<JsonVariant>();
  if (root.is<JsonArray>()) {
    String out = "[";
    bool first = true;
    for (JsonVariant req : root.as<JsonArray>()) {
      int id = req["id"] | 0;
      String method = req["method"] | "";
      JsonObject params = req["params"].as<JsonObject>();
      String result = rpcDispatch(method, params);
      if (!first) out += ",";
      first = false;
      if (result.length() == 0) {
        out += "{\"jsonrpc\":\"2.0\",\"error\":{\"code\":-32601,\"message\":\"Method not found\"},\"id\":";
        out += String(id); out += "}";
      } else {
        out += "{\"jsonrpc\":\"2.0\",\"result\":" + result + ",\"id\":" + String(id) + "}";
      }
    }
    out += "]";
    server.send(200, "application/json; charset=utf-8", out);
  } else {
    int id = root["id"] | 0;
    String method = root["method"] | "";
    JsonObject params = root["params"].as<JsonObject>();
    String result = rpcDispatch(method, params);
    if (result.length() == 0) {
      server.send(200, "application/json; charset=utf-8",
                  "{\"jsonrpc\":\"2.0\",\"error\":{\"code\":-32601,\"message\":\"Method not found\"},\"id\":"
                  + String(id) + "}");
    } else {
      server.send(200, "application/json; charset=utf-8",
                  "{\"jsonrpc\":\"2.0\",\"result\":" + result + ",\"id\":" + String(id) + "}");
    }
  }
}

static void hNotFound() {
  sendCORS();
  server.send(404, "application/json; charset=utf-8", "{\"error\":\"not found\"}");
}

/* ---------------- setup ---------------- */
void setup() {
  bootMs = millis();
  Serial.begin(115200);
#if ARDUINO_USB_CDC_ON_BOOT
  Serial0.begin(115200);
#endif
  delay(200);
  logLine("===== boot =====");
  logLine("board   : ESP32-S3 N16R8 / CompositeHID (NimBLE) + Wi-Fi AP + JSON-RPC");
  logf("chip    : model=%s rev=%d", ESP.getChipModel(), (int)ESP.getChipRevision());
  logf("flash   : size=%d B", (int)ESP.getFlashChipSize());
  logf("psram   : size=%d B", (int)ESP.getPsramSize());
  logf("heap    : free=%d B", (int)ESP.getFreeHeap());

  /* Wi-Fi AP */
  logf("WIFI    : starting AP ssid=%s", AP_SSID);
  WiFi.mode(WIFI_AP);
  WiFi.softAPConfig(AP_IP, AP_IP, AP_MASK);
  bool apOk = WiFi.softAP(AP_SSID, AP_PASS);
  logf("WIFI    : softAP %s ip=%s clients=%d", apOk ? "OK" : "FAIL",
       WiFi.softAPIP().toString().c_str(), WiFi.softAPgetStationNum());

  /* HTTP routes */
  server.on("/", HTTP_GET, hRoot);
  server.on("/api/status", HTTP_GET, hStatus);
  server.on("/rpc", HTTP_POST, hRpc);
  server.onNotFound(hNotFound);
  server.begin();
  logLine("HTTP    : server listening on port 80");

  /* BLE HID */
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
  {
    NimBLEAddress addr = NimBLEDevice::getAddress();
    logf("BLE MAC = %s", addr.toString().c_str());
  }
  logf("setup   : done, step=%d heap=%d B", step, (int)ESP.getFreeHeap());
}

/* ---------------- loop ---------------- */
void loop() {
  server.handleClient();

  const bool connected = hid.isConnected();
  if (connected != wasConnected) {
    logf("EVENT   : BLE %s (t=%lu ms)", connected ? "CONNECTED" : "DISCONNECTED", millis());
    wasConnected = connected;
    if (!connected) {
      logf("EVENT   : resetting selfcheck state (was step=%d done=%d)", step, done ? 1 : 0);
      step = 0; done = false; nextAt = 0;
    }
  }
  if (millis() - lastHeartbeat > 5000) {
    lastHeartbeat = millis();
    logf("HEARTBEAT t=%lu ms connected=%d step=%d done=%d heap=%d B wifi_clients=%d",
         millis(), connected ? 1 : 0, step, done ? 1 : 0,
         (int)ESP.getFreeHeap(), WiFi.softAPgetStationNum());
  }
  if (!connected) {
    if (millis() - lastNoConn > 3000) {
      lastNoConn = millis();
      logLine("waiting for BLE pairing...");
    }
    delay(20);
    return;
  }
  if (done) { delay(1000); return; }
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
