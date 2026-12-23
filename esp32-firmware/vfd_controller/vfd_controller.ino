// GK3000 VFD controller for an ESP32-S3 (DevKitC-1 + isolated RS-485 converter,
// or the Waveshare ESP32-S3-RS485-CAN). Select the board in config.h.
// Serves the same REST API as the earlier Raspberry Pi server, so the Android
// app is unchanged. Also serves a browser control page at http://<ip>:8080/.
// Modbus RTU master on the board's isolated RS-485 port.
//
// Arduino IDE: board "ESP32S3 Dev Module" (esp32 by Espressif, core 3.x),
// Flash Size 8MB (also fine on 16 MB boards), PSRAM "Disabled" (not used), USB CDC On Boot "Disabled" (DevKitC COM port).
// Libraries (Library Manager): ArduinoJson 7.x, Adafruit SSD1306, Adafruit GFX.
//
// Safety behaviour
//  * The app POSTs /api/heartbeat every 0.5 s. If heartbeats stop for
//    HEARTBEAT_TIMEOUT_MS while the motor runs, the controller ramps it to a stop.
//  * If the controller itself hangs, the task watchdog reboots it; the drive's own
//    Modbus timeout (PC.04 / Pd-04) stops the motor meanwhile.
//  * Neither replaces the hard-wired E-stop.
//
// Saved settings
//  * The last frequency sent to the drive is kept in flash (NVS, namespace "vfd").
//    It is written back to the drive when the drive first answers after power-up
//    (setpoint only: the motor does not start), and the app and web page load it
//    from GET /api/settings each time they connect.

#include <WiFi.h>
#include <WebServer.h>
#include <ESPmDNS.h>
#include <uri/UriBraces.h>
#include <ArduinoJson.h>
#include <Preferences.h>
#include <LittleFS.h>
#include <esp_task_wdt.h>
#include <esp_system.h>
#include <Update.h>
#include <esp_ota_ops.h>
#include <Wire.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>
#include "vfd_core.h"
#include "config.h"
#include "drive_def.h"
#include "web_ui.h"

void logf(const char* fmt, ...) __attribute__((format(printf, 1, 2)));

// ------------------------------------------------------------ RS-485 port
void serveBetweenExchanges();

class EspRs485Port : public vfd::RtuPort {
 public:
  explicit EspRs485Port(HardwareSerial& s) : ser(s) {}
  void begin(uint32_t baud, uint32_t format) {
    ser.begin(baud, format, RS485_RX_PIN, RS485_TX_PIN);
    if (RS485_DE_PIN >= 0) {
      ser.setPins(RS485_RX_PIN, RS485_TX_PIN, -1, RS485_DE_PIN);  // RTS pin drives DE
      ser.setMode(UART_MODE_RS485_HALF_DUPLEX);
    }
    // else: the converter handles transmit/receive direction automatically
  }
  void flushInput() override { while (ser.available()) ser.read(); }
  void write(const uint8_t* b, size_t n) override { ser.write(b, n); ser.flush(); }
  size_t read(uint8_t* buf, size_t len, uint32_t timeoutMs) override {
    size_t n = 0;
    uint32_t start = millis();
    while (!ser.available()) {
      if (millis() - start > timeoutMs) return 0;
      delay(1);
    }
    uint32_t last = millis();
    while (n < len) {
      if (ser.available()) { buf[n++] = ser.read(); last = millis(); }
      else if (millis() - last > 6) break;   // >3.5 character times of silence = end of frame
    }
    return n;
  }
  // Called after every Modbus exchange (ms = the gap between frames): also lets the web server answer
  // waiting requests, so a status poll of a drive that needs several exchanges doesn't hold up the
  // app and browser.
  void delayMs(uint32_t ms) override {
    delay(ms);
    serveBetweenExchanges();
  }
 private:
  HardwareSerial& ser;
};

EspRs485Port port(Serial1);
vfd::ModbusMaster modbus(port, 300, 2, 10);

// ------------------------------------------------------------- the drive
// Every drive file in drives/ is built in (drive_def.h); more can be uploaded from the app or web
// page and are kept in flash (LittleFS, /drives/<id>.json). The chosen drive's id and an optional
// Modbus address override are saved in NVS (namespace "drive"); DRIVE / DRIVE_ADDRESS in config.h
// are the starting values. The drive is loaded once at start-up: choosing another restarts.
Preferences drivePrefs;
vfd::DriveDef driveDef;
std::string driveDefError;          // why the chosen drive couldn't be loaded ("" = fine)
std::string driveJsonText;          // an uploaded drive file's text (built-in ones stay in flash)
const char* driveJsonBuiltin = nullptr;
String driveSelected = DRIVE;       // the saved choice
bool driveUploaded = false;         // the active drive came from an uploaded file
uint8_t driveAddressSetting = DRIVE_ADDRESS;  // 0 = the drive file's address
bool fsReady = false;               // LittleFS mounted (uploads possible)
vfd::Drive* drive = nullptr;        // created in setup() once the drive file is loaded
const size_t MAX_DRIVE_FILE = 48 * 1024;

const BuiltinDrive* builtinDrive(const String& id) {
  for (int i = 0; i < BUILTIN_DRIVE_COUNT; i++)
    if (id == BUILTIN_DRIVES[i].id) return &BUILTIN_DRIVES[i];
  return nullptr;
}

// Ids are file names: a-z, 0-9, _ and -, up to 32 characters.
bool validDriveId(const String& id) {
  if (id.length() == 0 || id.length() > 32) return false;
  for (size_t i = 0; i < id.length(); i++) {
    char c = id[i];
    if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-')) return false;
  }
  return true;
}

String uploadedPath(const String& id) { return "/drives/" + id + ".json"; }

bool readUploaded(const String& id, std::string& out) {
  if (!fsReady || !validDriveId(id)) return false;
  File f = LittleFS.open(uploadedPath(id), "r");
  if (!f) return false;
  out.clear();
  out.reserve(f.size());
  while (f.available()) {
    char buf[256];
    size_t n = f.read((uint8_t*)buf, sizeof buf);
    out.append(buf, n);
  }
  f.close();
  return true;
}

void loadDrive() {
  drivePrefs.begin("drive", false);
  driveSelected = drivePrefs.getString("id", DRIVE);
  driveAddressSetting = drivePrefs.getUChar("addr", DRIVE_ADDRESS);
  driveDefError.clear();
  const BuiltinDrive* b = builtinDrive(driveSelected);
  bool ok = false;
  if (b) {
    driveJsonBuiltin = b->json;
    ok = vfd::loadDefinition(b->json, driveDef, driveDefError);
  } else if (readUploaded(driveSelected, driveJsonText)) {
    driveUploaded = true;
    ok = vfd::loadDefinition(driveJsonText.c_str(), driveDef, driveDefError);
  } else {
    driveDefError = std::string("the chosen drive \"") + driveSelected.c_str() +
                    "\" isn't in this firmware or the uploaded files: choose another in the app or web page";
  }
  if (!ok && driveDefError.empty()) driveDefError = "drive file error";
  // No falling back to another drive: commanding the wrong drive's registers could do anything.
  uint8_t addr = driveAddressSetting ? driveAddressSetting : driveDef.address;
  drive = new vfd::Drive(modbus, driveDef, addr ? addr : 1);
}

uint32_t serialConfig(const std::string& f) {
  if (f == "8N2") return SERIAL_8N2;
  if (f == "8E1") return SERIAL_8E1;
  if (f == "8O1") return SERIAL_8O1;
  if (f == "8E2") return SERIAL_8E2;
  if (f == "8O2") return SERIAL_8O2;
  return SERIAL_8N1;
}
WebServer server(HTTP_PORT);

// The web server is not re-entrant: requests are only answered between Modbus exchanges when no
// request is being handled already (a handler that talks to the drive must finish first).
bool serving = false;
void serveClients() {
  if (serving) return;
  serving = true;
  server.handleClient();
  serving = false;
}
void serveBetweenExchanges() { serveClients(); }
Adafruit_SSD1306 oled(128, 64, &Wire, -1);
bool oledOk = false;
bool apMode = true;          // the hotspot is running (hotspot mode, or client mode fell back to it)

// WiFi settings, kept in flash (namespace "wifi") and changed from the app or web page.
// mode "hotspot": the controller is the access point. mode "client": it joins staSsid and
// falls back to the hotspot if it can't join within 20 s (it keeps trying in the background).
// mode "both": hotspot and network together (one radio: the hotspot follows the network's channel).
Preferences wifiPrefs;
String wifiMode = WIFI_JOIN_EXISTING ? "client" : "hotspot";
String staSsid = WIFI_SSID;
String staPass = WIFI_PASSWORD;
String apIp = AP_IP;         // hotspot address; the hotspot is the /24 network around it
bool wifiFallback = false;   // client mode, but the network couldn't be joined at start-up
// version.h is written by build.sh (fw-N from GitHub, or "local", with the git commit). Builds from the
// Arduino IDE don't have it.
#if __has_include("version.h")
#include "version.h"
#endif
#ifndef FIRMWARE_VERSION
#define FIRMWARE_VERSION "unknown (built in the Arduino IDE)"
#endif
const char* const FIRMWARE_BUILT = __DATE__ " " __TIME__;   // shown on the web page, to confirm an update
uint32_t restartAt = 0;      // when set, restart at this millis() (after a WiFi change)
volatile bool staUp = false; // joined the network (for the "lost connection" log line)
void saveWifiSettings(const String& mode, const String& ssid, const String& pass, const String& ip);

// A usable hotspot address: a.b.c.d with d 1-254, in a private range.
bool validApIp(const String& s, IPAddress& out) {
  if (!out.fromString(s.c_str())) return false;
  bool priv = out[0] == 10 || (out[0] == 172 && out[1] >= 16 && out[1] <= 31) || (out[0] == 192 && out[1] == 168);
  return priv && out[3] >= 1 && out[3] <= 254;
}
bool sameSubnet24(IPAddress a, IPAddress b) { return a[0] == b[0] && a[1] == b[1] && a[2] == b[2]; }

vfd::Status status;
bool online = false;
String lastError = "not polled yet";
uint32_t lastHeartbeat = 0;
// How long the app may go quiet before a running motor is stopped. Set from the app or web page
// (PUT /api/settings heartbeat_timeout_s), kept in NVS; HEARTBEAT_TIMEOUT_MS in config.h is the default.
const uint32_t HB_TIMEOUT_MIN_MS = 1000, HB_TIMEOUT_MAX_MS = 10000;
uint32_t heartbeatTimeoutMs = HEARTBEAT_TIMEOUT_MS;
uint32_t lastPoll = 0;
bool watchdogTripped = false;
uint16_t doMask = 0;

// Saved settings (NVS). Writes are delayed until the value has been steady for
// SAVE_DELAY_MS so holding an arrow key doesn't wear the flash.
Preferences prefs;
float savedHz = 0;          // last frequency sent to the drive (always >= 0)
bool savedHzDirty = false;
uint32_t savedHzChanged = 0;
bool setpointRestored = false;
const uint32_t SAVE_DELAY_MS = 3000;

void rememberHz(float hz) {
  hz = fabsf(hz);
  if (fabsf(hz - savedHz) < 0.005f) return;
  savedHz = hz;
  savedHzDirty = true;
  savedHzChanged = millis();
}

// Speed display. Motor rpm follows the output frequency (nameplate rpm at nameplate Hz). spindleRpm
// is the spindle speed at motorHz for the current belt position or Varispeed dial reading
// (0 = not set); the spindle speed shown is spindleRpm x Hz / motorHz.
float motorRpm = MOTOR_RPM, motorHz = MOTOR_HZ, spindleRpm = 0;
String spindleNote;

void loadRpmSettings() {
  motorRpm = prefs.getFloat("mrpm", MOTOR_RPM);
  motorHz = prefs.getFloat("mhz", MOTOR_HZ);
  spindleRpm = prefs.getFloat("srpm", 0);
  spindleNote = prefs.getString("snote", "");
  if (!(motorRpm >= 100 && motorRpm <= 30000)) motorRpm = MOTOR_RPM;
  if (!(motorHz >= 10 && motorHz <= 400)) motorHz = MOTOR_HZ;
  if (!(spindleRpm >= 0 && spindleRpm <= 30000)) spindleRpm = 0;
  heartbeatTimeoutMs = prefs.getUInt("hbto", HEARTBEAT_TIMEOUT_MS);
  if (heartbeatTimeoutMs < HB_TIMEOUT_MIN_MS || heartbeatTimeoutMs > HB_TIMEOUT_MAX_MS) heartbeatTimeoutMs = HEARTBEAT_TIMEOUT_MS;
}

void addRpmSettings(JsonDocument& d) {
  JsonObject r = d["rpm"].to<JsonObject>();
  r["motor_rpm"] = motorRpm;
  r["motor_hz"] = motorHz;
  r["spindle_rpm"] = spindleRpm;
  r["spindle_note"] = spindleNote;
}

void flushSettings() {
  if (!savedHzDirty || millis() - savedHzChanged < SAVE_DELAY_MS) return;
  prefs.putFloat("hz", savedHz);
  savedHzDirty = false;
  logf("Saved last frequency %.2f Hz", savedHz);
}

// ------------------------------------------------------------- helpers
// The latest value of a monitor entry by key (0 if the drive file doesn't have it).
float monitorValue(const char* key) {
  int i = driveDef.monitorIndex(key);
  return (i >= 0 && (size_t)i < status.values.size()) ? status.values[i] : 0.0f;
}

bool isRunning() { return status.valid && strncmp(status.runStatus, "running", 7) == 0; }

// Why the motor last stopped without anyone pressing STOP (heartbeat lost, drive fault, drive link
// lost, controller restart). Sent in /api/status as stop_reason with a sequence number, so the app
// and web page can alert once per event. Cleared by the next run command.
char stopReason[240] = "";
uint32_t stopSeq = 0, stopAt = 0;
void setStopReason(const char* fmt, ...) __attribute__((format(printf, 1, 2)));
void setStopReason(const char* fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(stopReason, sizeof stopReason, fmt, ap);
  va_end(ap);
  stopSeq++;
  stopAt = millis();
  logf("Shutdown: %s", stopReason);
}

// ------------------------------------------------------------- log
// Every log line goes to the serial port and into a ring buffer that the app and web page read
// through GET /api/log, so the log can be watched on a tablet or phone over WiFi.
const int LOG_LINES = 200;
const int LOG_WIDTH = 168;
char logBuf[LOG_LINES][LOG_WIDTH];
uint32_t logTime[LOG_LINES];
uint32_t logSeq = 0;  // number of lines ever logged; line n is in slot n % LOG_LINES
portMUX_TYPE logMux = portMUX_INITIALIZER_UNLOCKED;

void logf(const char* fmt, ...) {
  char line[LOG_WIDTH];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(line, sizeof line, fmt, ap);
  va_end(ap);
  uint32_t now = millis();
  Serial.printf("[%lus] %s\r\n", (unsigned long)(now / 1000), line);
  portENTER_CRITICAL(&logMux);
  uint32_t slot = logSeq % LOG_LINES;
  memcpy(logBuf[slot], line, sizeof line);
  logTime[slot] = now;
  logSeq++;
  portEXIT_CRITICAL(&logMux);
}

// Run ownership: while the motor runs, only heartbeats from the device that started it count, so
// a second device that is only watching (log, monitor) can't keep the motor alive after the
// controlling tablet drops off WiFi.
IPAddress runOwner;
bool hasRunOwner = false;

// Log what the app or web page asked for and how it went, so buttons can be tested from a
// terminal (sudo cu -l <port> -s 115200). Status polls and heartbeats are left out: they arrive
// several times a second; heartbeats are reported only when they start or stop.
void logRequest(int code, const String& reply) {
  String uri = server.uri();
  if (uri == "/api/status" || uri == "/api/heartbeat" || uri == "/api/meta" || uri == "/api/settings" ||
      uri == "/api/ping" || uri == "/api/log" || (uri == "/api/wifi" && server.method() == HTTP_GET))
    return;
  const char* method = server.method() == HTTP_GET ? "GET" : server.method() == HTTP_POST ? "POST"
                     : server.method() == HTTP_PUT ? "PUT" : server.method() == HTTP_DELETE ? "DELETE" : "?";
  String body = server.hasArg("plain") ? server.arg("plain") : String("");
  if (uri == "/api/wifi") body = "(WiFi settings)";   // never log the password
  if (uri == "/api/setup" || uri == "/api/auth") body = "(token)";
  if (uri == "/api/drive/upload") body = "(drive file, " + String(body.length()) + " bytes)";
  if (body.length() > 80) body = body.substring(0, 77) + "...";
  String result;
  if (code == 200) {
    result = "OK";
    if (reply.length() > 2 && reply.indexOf("\"ok\":true") < 0) result += " " + (reply.length() > 100 ? reply.substring(0, 97) + "..." : reply);
  } else {
    result = String("FAILED ") + code;
    int i = reply.indexOf("\"error\":\"");
    if (i >= 0) result += ": " + reply.substring(i + 9, reply.lastIndexOf('"'));
  }
  logf("%s %s %s %s -> %s", server.client().remoteIP().toString().c_str(), method, uri.c_str(), body.c_str(),
       result.c_str());
}

void sendJson(int code, JsonDocument& doc) {
  String out;
  serializeJson(doc, out);
  logRequest(code, out);
  server.send(code, "application/json", out);
}

void sendError(int code, const String& msg) {
  JsonDocument d;
  d["error"] = msg;
  sendJson(code, d);
}

void sendOk() {
  JsonDocument d;
  d["ok"] = true;
  sendJson(200, d);
}

// Translate a drive call result into an HTTP reply. Returns true if OK.
void logModbusBytes(bool always = false);

bool driveResult(vfd::Result r) {
  if (r == vfd::OK) return true;
  if (r != vfd::ERR_ARG) logModbusBytes(true);  // show what the drive actually sent
  if (r == vfd::ERR_ARG) sendError(400, drive->lastError ? drive->lastError : "Bad request");
  else sendError(502, String("Drive communication: ") + vfd::resultText(r, modbus.lastException));
  return false;
}

// ------------------------------------------------------------- token and hotspot password
// Chosen on first connection and kept in NVS (namespace "auth"); API_TOKEN / AP_PASSWORD in
// config.h (or secrets.h) are the starting values. Until a token is set, the API answers only
// GET/POST /api/setup, so the first person to connect chooses it.
Preferences authPrefs;
String apiToken;
String apPassword;

void loadAuth() {
  authPrefs.begin("auth", false);
  apiToken = authPrefs.getString("token", API_TOKEN);
  apPassword = authPrefs.getString("appass", AP_PASSWORD);
  if (apPassword.length() < 8 || apPassword.length() > 63) apPassword = AP_PASSWORD;
}

bool setupNeeded() { return apiToken.length() == 0; }

// Tokens: 8-64 printable characters, no spaces (they go in an HTTP header).
bool validToken(const String& t) {
  if (t.length() < 8 || t.length() > 64) return false;
  for (size_t i = 0; i < t.length(); i++)
    if (t[i] <= ' ' || t[i] > '~') return false;
  return true;
}

bool authorized() {
  if (setupNeeded()) {
    JsonDocument d;
    d["error"] = "setup needed: choose an API token first";
    d["setup_required"] = true;
    sendJson(403, d);
    return false;
  }
  if (server.header("Authorization") == String("Bearer ") + apiToken) return true;
  sendError(401, "unauthorized");
  return false;
}

bool parseBody(JsonDocument& doc) {
  if (deserializeJson(doc, server.arg("plain"))) { sendError(400, "Body must be JSON"); return false; }
  return true;
}

void heartbeat() {
  IPAddress from = server.client().remoteIP();
  // While the motor runs, only the device that started it keeps it alive.
  if (isRunning() && hasRunOwner && !(from == runOwner)) return;
  if (lastHeartbeat == 0 || millis() - lastHeartbeat > heartbeatTimeoutMs)
    logf("App heartbeat started (%s)", from.toString().c_str());
  lastHeartbeat = millis();
  watchdogTripped = false;
}

// ------------------------------------------------------------- polling
// While the drive isn't answering, log the raw bytes of the failed request at most every 10 s:
// "got 0 bytes" means nothing reached GPIO18; some bytes show what the drive actually sent.
void logModbusBytes(bool always) {
  static uint32_t lastLog = 0;
  if (!always && lastLog != 0 && millis() - lastLog < 10000) return;
  lastLog = millis();
  char tx[52] = "", rx[80] = "";
  size_t p = 0;
  for (size_t i = 0; i < modbus.lastTxLen && p < sizeof tx - 4; i++) p += snprintf(tx + p, sizeof tx - p, "%02X ", modbus.lastTx[i]);
  p = 0;
  size_t shown = modbus.lastRxLen < 24 ? modbus.lastRxLen : 24;
  for (size_t i = 0; i < shown && p < sizeof rx - 4; i++) p += snprintf(rx + p, sizeof rx - p, "%02X ", modbus.lastRx[i]);
  logf("Modbus: sent %s| got %u byte(s)%s%s%s", tx, (unsigned)modbus.lastRxLen,
       modbus.lastRxLen ? ": " : "", rx, modbus.lastRxLen > shown ? "..." : "");
}

void poll() {
  if (!driveDefError.empty()) { online = false; lastError = driveDefError.c_str(); return; }
  vfd::Status s;
  bool wasRunning = isRunning(), wasOnline = online;
  uint16_t prevFault = status.faultCode;
  // While the drive is offline, try once per poll instead of three times: each attempt blocks the
  // web server for the full Modbus timeout, which made the app report the controller unreachable.
  modbus.setRetries(online ? 2 : 0);
  vfd::Result r = drive->readStatus(s);
  modbus.setRetries(2);
  if (r == vfd::OK) {
    static bool singleReported = false;
    if (modbus.singleOnly && !singleReported) {
      singleReported = true;
      logf("Drive returns one register per read request: reading them one at a time");
    }
    status = s;
    online = true;
    lastError = "";
    if (s.faultCode != 0 && prevFault == 0 && wasRunning)
      setStopReason("The drive tripped while running: %s.%s%s", s.faultText, s.faultHint ? " " : "",
                    s.faultHint ? s.faultHint : "");
    if (!setpointRestored) {
      // First answer since power-up: give the drive back its last setpoint.
      if (savedHz <= 0 || drive->setFrequencyHz(savedHz) == vfd::OK) {
        setpointRestored = true;
        if (savedHz > 0) logf("Restored setpoint %.2f Hz", savedHz);
      }
    }
  } else {
    online = false;
    lastError = vfd::resultText(r, modbus.lastException);
    logModbusBytes();
    if (wasOnline && wasRunning)
      setStopReason("The controller lost contact with the drive while the motor was running (%s). The drive "
                    "stops by itself after its comms timeout and shows a communication fault. Check the RS-485 "
                    "wiring and the drive's power.", lastError.c_str());
  }
  uint32_t age = millis() - lastHeartbeat;
  static bool hbReported = false;
  if (lastHeartbeat != 0 && age > heartbeatTimeoutMs) {
    if (!hbReported) logf("App heartbeat stopped");
    hbReported = true;
  } else {
    hbReported = false;
  }
  if (isRunning() && age > heartbeatTimeoutMs && !watchdogTripped) {
    logf("Heartbeat from %s lost for %lu ms - stopping drive",
         hasRunOwner ? runOwner.toString().c_str() : "the app", (unsigned long)age);
    if (drive->command("stop") == vfd::OK) {
      watchdogTripped = true;
      setStopReason("No heartbeat from %s for %.1f s (the limit is %.1f s): the app was closed or in the "
                    "background, the tablet went to sleep, or the WiFi dropped. If it happens while the tablet "
                    "is fine, raise the heartbeat timeout in Settings.",
                    hasRunOwner ? runOwner.toString().c_str() : "the app", age / 1000.0, heartbeatTimeoutMs / 1000.0);
    }
  }
}

// ------------------------------------------------------------- handlers
void handleStatus() {
  if (!authorized()) return;
  JsonDocument d;
  d["profile"] = driveDef.id;
  d["online"] = online;
  if (lastError.length()) d["error"] = lastError; else d["error"] = nullptr;
  if (status.valid) {
    // One value per monitor entry in the drive file; bit fields also as an object (e.g. "di").
    for (size_t i = 0; i < driveDef.monitor.size() && i < status.values.size(); i++) {
      const vfd::MonitorDef& m = driveDef.monitor[i];
      d[m.key] = roundf(status.values[i] * 10000) / 10000;
      if (!m.bits.empty()) {
        JsonObject o = d[m.object].to<JsonObject>();
        for (size_t b = 0; b < m.bits.size(); b++) o[m.bits[b]] = bool(status.raw[i] >> b & 1);
      }
    }
    d["run_status"] = status.runStatus;
    d["jogging"] = isRunning() && drive->jogging();
    d["fault_code"] = status.faultCode;
    d["fault_text"] = status.faultText;
    if (status.faultHint) d["fault_hint"] = status.faultHint;
    d["fault_active"] = status.faultCode != 0;
    if (status.commError) d["comm_error"] = status.commError;
    if (status.maxFrequency > 0) d["max_frequency"] = status.maxFrequency; else d["max_frequency"] = nullptr;
    d["freq_limit"] = FREQ_LIMIT_HZ;
    // Speed from the output frequency, so it follows the frequency at every poll.
    float hz = fabsf(monitorValue("output_frequency"));
    d["motor_rpm"] = roundf(hz * motorRpm / motorHz);
    if (spindleRpm > 0) d["spindle_rpm"] = roundf(hz * spindleRpm / motorHz); else d["spindle_rpm"] = nullptr;
  }
  addRpmSettings(d);
  d["last_hz"] = savedHz;
  if (hasRunOwner && isRunning()) d["run_owner"] = runOwner.toString(); else d["run_owner"] = nullptr;
  d["you"] = server.client().remoteIP().toString();
  d["watchdog_tripped"] = watchdogTripped;
  if (stopReason[0]) {
    d["stop_reason"] = stopReason;
    d["stop_seq"] = stopSeq;
    d["stop_age_s"] = (millis() - stopAt) / 1000;
  }
  d["heartbeat_age_s"] = min(9999.0f, (millis() - lastHeartbeat) / 1000.0f);
  d["heartbeat_timeout_s"] = heartbeatTimeoutMs / 1000.0;
  d["uptime_s"] = millis() / 1000;
  d["wifi_mode"] = apMode ? "hotspot" : "station";
  d["wifi_setting"] = wifiMode;
  d["wifi_fallback"] = wifiFallback;
  if (apMode) d["wifi_clients"] = WiFi.softAPgetStationNum();
  if (WiFi.status() == WL_CONNECTED) d["rssi_dbm"] = WiFi.RSSI();
  sendJson(200, d);
}

void handleMeta() {
  if (!authorized()) return;
  JsonDocument d;
  d["profile"] = driveDef.id;
  d["drive_name"] = driveDef.name;
  d["firmware_built"] = FIRMWARE_BUILT;
  d["firmware_version"] = FIRMWARE_VERSION;
  JsonArray cmds = d["commands"].to<JsonArray>();
  for (const vfd::Named& c : driveDef.commands) cmds.add(c.name);
  JsonArray bits = d["do_bits"].to<JsonArray>();
  for (const std::string& b : driveDef.doBits) bits.add(b);
  JsonArray aos = d["analog_outputs"].to<JsonArray>();
  for (const vfd::AnalogOut& a : driveDef.analogOuts) aos.add(a.name);
  JsonArray inits = d["init_actions"].to<JsonArray>();
  for (const vfd::Named& a : driveDef.initActions) inits.add(a.name);
  d["max_frequency_param"] = driveDef.maxFreqParam;
  if (!driveDefError.empty()) d["drive_file_error"] = driveDefError;
  d["heartbeat_timeout_s"] = heartbeatTimeoutMs / 1000.0;
  sendJson(200, d);
}

// The active drive file itself, for the app's Drive settings page, monitor labels and fault
// names, so one app works with any drive.
void handleDrive() {
  if (!authorized()) return;
  if (!driveDefError.empty()) { sendError(503, driveDefError.c_str()); return; }
  if (driveJsonBuiltin) server.send_P(200, "application/json", driveJsonBuiltin);
  else server.send(200, "application/json", driveJsonText.c_str());
}

// The drives this controller can run: built in, and uploaded.
void handleDrives() {
  if (!authorized()) return;
  JsonDocument d;
  d["selected"] = driveSelected;
  d["active"] = driveDefError.empty() ? driveDef.id.c_str() : "";
  d["active_name"] = driveDef.name;
  if (!driveDefError.empty()) d["error"] = driveDefError;
  d["address_setting"] = driveAddressSetting;      // 0 = from the drive file
  d["address"] = drive ? drive->unit : 0;
  d["file_address"] = driveDef.address;
  d["uploads"] = fsReady;
  JsonArray a = d["drives"].to<JsonArray>();
  for (int i = 0; i < BUILTIN_DRIVE_COUNT; i++) {
    JsonObject o = a.add<JsonObject>();
    o["id"] = BUILTIN_DRIVES[i].id;
    o["name"] = BUILTIN_DRIVES[i].name;
    o["source"] = "built-in";
  }
  if (fsReady) {
    File dir = LittleFS.open("/drives");
    if (dir && dir.isDirectory()) {
      for (File f = dir.openNextFile(); f; f = dir.openNextFile()) {
        String n = f.name();
        int slash = n.lastIndexOf('/');
        if (slash >= 0) n = n.substring(slash + 1);
        if (!n.endsWith(".json")) continue;
        String id = n.substring(0, n.length() - 5);
        // Read just enough to show its name.
        JsonDocument filter;
        filter["name"] = true;
        JsonDocument meta;
        deserializeJson(meta, f, DeserializationOption::Filter(filter));
        JsonObject o = a.add<JsonObject>();
        o["id"] = id;
        o["name"] = meta["name"] | id.c_str();
        o["source"] = "uploaded";
      }
    }
  }
  sendJson(200, d);
}

// First-run state, without a token: whether setup is needed, and the drive and hotspot facts the
// setup screens show.
void handleGetSetup() {
  JsonDocument d;
  d["setup_required"] = setupNeeded();
  d["hotspot_ssid"] = AP_SSID;
  d["hotspot_password_is_default"] = apPassword == AP_PASSWORD;
  d["drive"] = driveDef.name;
  sendJson(200, d);
}

// First-run setup: {"token": "...", "hotspot_password": "..."} (password optional). Without a
// token set, anyone on the hotspot may do this once; afterwards it needs the token.
void handlePostSetup() {
  if (!setupNeeded() && !authorized()) return;
  JsonDocument b;
  if (!parseBody(b)) return;
  String token = b["token"] | "";
  String pass = b["hotspot_password"] | "";
  if (!validToken(token)) { sendError(400, "the token must be 8-64 characters, no spaces"); return; }
  if (pass.length() && (pass.length() < 8 || pass.length() > 63)) {
    sendError(400, "the hotspot password must be 8-63 characters");
    return;
  }
  apiToken = token;
  authPrefs.putString("token", token);
  bool restart = false;
  if (pass.length() && pass != apPassword) {
    apPassword = pass;
    authPrefs.putString("appass", pass);
    restart = true;
  }
  logf("Setup: API token set%s", restart ? ", hotspot password changed - restarting WiFi" : "");
  JsonDocument d;
  d["ok"] = true;
  d["restart_in_s"] = restart ? 2 : 0;
  if (restart) d["message"] = String("Restarting the hotspot: rejoin ") + AP_SSID + " with the new password.";
  sendJson(200, d);
  if (restart) restartAt = millis() + 2000;
}

// Change the token (needs the current one).
void handlePutAuth() {
  if (!authorized()) return;
  JsonDocument b;
  if (!parseBody(b)) return;
  String token = b["token"] | "";
  if (!validToken(token)) { sendError(400, "the token must be 8-64 characters, no spaces"); return; }
  apiToken = token;
  authPrefs.putString("token", token);
  logf("API token changed");
  sendOk();
}

// Choose the drive (and optionally the Modbus address), then restart with it.
void handleSelectDrive() {
  if (!authorized()) return;
  if (isRunning()) { sendError(409, "stop the motor before changing the drive"); return; }
  JsonDocument b;
  if (!parseBody(b)) return;
  String id = b["id"] | "";
  std::string text;
  if (!builtinDrive(id) && !readUploaded(id, text)) { sendError(404, "no drive \"" + id + "\""); return; }
  int addr = b["address"] | (int)driveAddressSetting;
  if (addr < 0 || addr > 247) { sendError(400, "address must be 1-247, or 0 to use the drive file's"); return; }
  drivePrefs.putString("id", id);
  drivePrefs.putUChar("addr", (uint8_t)addr);
  logf("Drive set to %s%s - restarting", id.c_str(), addr ? (" at address " + String(addr)).c_str() : "");
  JsonDocument d;
  d["ok"] = true;
  d["restart_in_s"] = 2;
  d["message"] = "Restarting with the new drive. Check the drive's own comms settings match its drive file.";
  sendJson(200, d);
  restartAt = millis() + 2000;
}

// Add (or replace) an uploaded drive file. The body is the drive file itself.
void handleUploadDrive() {
  if (!authorized()) return;
  if (!fsReady) { sendError(507, "the controller's file storage isn't available"); return; }
  const String& body = server.arg("plain");
  if (body.length() == 0) { sendError(400, "send the drive file (JSON) as the request body"); return; }
  if (body.length() > MAX_DRIVE_FILE) { sendError(413, "drive file is larger than 48 KB"); return; }
  vfd::DriveDef test;
  std::string err;
  if (!vfd::loadDefinition(body.c_str(), test, err)) { sendError(400, err.c_str()); return; }
  String id = test.id.c_str();
  if (!validDriveId(id)) { sendError(400, "the drive file's \"id\" must be 1-32 characters: a-z, 0-9, _ or -"); return; }
  if (builtinDrive(id)) { sendError(409, "\"" + id + "\" is a built-in drive: give your file a different id"); return; }
  if (test.commands.empty()) { sendError(400, "the drive file has no commands"); return; }
  LittleFS.mkdir("/drives");
  File f = LittleFS.open(uploadedPath(id), "w");
  if (!f || f.print(body) != body.length()) { if (f) f.close(); sendError(507, "couldn't save the file (storage full?)"); return; }
  f.close();
  logf("Drive file uploaded: %s (%s, %u bytes)", id.c_str(), test.name.c_str(), (unsigned)body.length());
  JsonDocument d;
  d["ok"] = true;
  d["id"] = id;
  d["name"] = test.name;
  d["active"] = id == driveSelected;   // replaced the running drive's file: restart to use it
  sendJson(200, d);
}

void handleDeleteDrive() {
  if (!authorized()) return;
  String id = server.pathArg(0);
  if (builtinDrive(id)) { sendError(400, "built-in drives can't be deleted"); return; }
  if (id == driveSelected) { sendError(409, "this is the chosen drive: choose another first"); return; }
  if (!fsReady || !validDriveId(id) || !LittleFS.exists(uploadedPath(id))) { sendError(404, "no uploaded drive \"" + id + "\""); return; }
  LittleFS.remove(uploadedPath(id));
  sendOk();
}

void handleHeartbeat() {
  if (!authorized()) return;
  heartbeat();
  sendOk();
}

void handleCommand() {
  if (!authorized()) return;
  JsonDocument b;
  if (!parseBody(b)) return;
  const char* cmd = b["command"] | "";
  if (!strcmp(cmd, "forward") || !strcmp(cmd, "reverse") || !strcmp(cmd, "jog_forward") || !strcmp(cmd, "jog_reverse")) {
    // The device that starts the motor owns it until it stops: only its heartbeats keep it running.
    IPAddress from = server.client().remoteIP();
    if (!hasRunOwner || !(from == runOwner)) logf("Run control: %s", from.toString().c_str());
    runOwner = from;
    hasRunOwner = true;
    heartbeat();  // a run command counts as a heartbeat
    stopReason[0] = 0;  // the user has seen it and is running again
  }
  if (!driveResult(drive->command(cmd))) return;
  JsonDocument d;
  d["ok"] = true;
  d["command"] = cmd;
  sendJson(200, d);
}

void handleFrequency() {
  if (!authorized()) return;
  JsonDocument b;
  if (!parseBody(b)) return;
  vfd::Result r;
  float hzSent = -1;
  if (!b["hz"].isNull()) {
    float hz = constrain(b["hz"].as<float>(), -FREQ_LIMIT_HZ, FREQ_LIMIT_HZ);
    r = drive->setFrequencyHz(hz);
    hzSent = fabsf(hz);
  } else if (!b["percent"].isNull()) {
    float pct = b["percent"].as<float>();
    if (status.maxFrequency > 0) {
      float lim = 100.0f * FREQ_LIMIT_HZ / status.maxFrequency;
      pct = constrain(pct, -lim, lim);
      hzSent = fabsf(pct) * status.maxFrequency / 100.0f;
    }
    r = drive->setFrequencyPct(pct);
  }
  else { sendError(400, "send {\"hz\": x} or {\"percent\": x}"); return; }
  if (!driveResult(r)) return;
  if (hzSent >= 0) {
    if (drive->maxFrequency() > 0) hzSent = min(hzSent, drive->maxFrequency());
    rememberHz(hzSent);
    setpointRestored = true;  // the user has set it since power-up
  }
  JsonDocument d;
  d["ok"] = true;
  d["last_hz"] = savedHz;
  sendJson(200, d);
}

void handleDigitalOut() {
  if (!authorized()) return;
  JsonDocument b;
  if (!parseBody(b)) return;
  if (!b["mask"].isNull()) {
    doMask = b["mask"].as<uint16_t>();
  } else {
    int bit = drive->doBitIndex(b["output"] | "");
    if (bit < 0) { sendError(400, "unknown output name"); return; }
    if (b["on"] | false) doMask |= (1u << bit); else doMask &= ~(1u << bit);
  }
  if (!driveResult(drive->setDigitalOutputs(doMask))) return;
  JsonDocument d;
  d["ok"] = true;
  d["mask"] = doMask;
  sendJson(200, d);
}

void handleAnalogOut() {
  if (!authorized()) return;
  JsonDocument b;
  if (!parseBody(b)) return;
  int ch = 0;
  String name;
  if (b["channel"].is<const char*>()) {
    String c = b["channel"].as<String>();
    ch = c.toInt();
    if (ch == 0) name = c;   // a name from the drive file, e.g. "HDO"
  } else {
    ch = b["channel"] | 0;
  }
  if (driveResult(drive->setAnalogOutput(ch, b["percent"] | 0.0f, name.c_str()))) sendOk();
}

void handleGetParam() {
  if (!authorized()) return;
  String code = server.pathArg(0);
  code.toUpperCase();
  uint16_t v;
  if (!driveResult(drive->readParam(code.c_str(), v))) return;
  JsonDocument d;
  d["code"] = code;
  d["value"] = v;
  sendJson(200, d);
}

void handlePutParam() {
  if (!authorized()) return;
  String code = server.pathArg(0);
  code.toUpperCase();
  JsonDocument b;
  if (!parseBody(b)) return;
  if (b["value"].isNull()) { sendError(400, "value required"); return; }
  if (isRunning()) { sendError(409, "Stop the motor before changing drive parameters"); return; }
  if (!driveResult(drive->writeParam(code.c_str(), b["value"].as<uint16_t>(), b["persist"] | false))) return;
  // Writing the max-frequency parameter changes the speed scaling: read it again.
  String maxCode = drive->maxFrequencyParam(), mine = code;
  maxCode.toUpperCase(); maxCode.replace('-', '.'); mine.replace('-', '.');
  if (mine == maxCode) drive->readMaxFrequency(true);
  sendOk();
}

// Several parameters in one request: {"codes": ["P0.06", "P0.17", ...]}
// -> {"values": {"P0.06": 6000, ...}, "errors": {"PX.99": "..."}}
// Stops early if the drive stops answering, so a dead link can't stall the controller.
void handleReadParams() {
  if (!authorized()) return;
  JsonDocument b;
  if (!parseBody(b)) return;
  JsonArray codes = b["codes"].as<JsonArray>();
  if (codes.isNull() || codes.size() == 0) { sendError(400, "codes required"); return; }
  if (codes.size() > 64) { sendError(400, "at most 64 codes per request"); return; }
  JsonDocument d;
  JsonObject vals = d["values"].to<JsonObject>();
  JsonObject errs = d["errors"].to<JsonObject>();
  for (JsonVariant c : codes) {
    esp_task_wdt_reset();
    String code = c.as<String>();
    code.toUpperCase();
    uint16_t v;
    vfd::Result r = drive->readParam(code.c_str(), v);
    if (r == vfd::OK) { vals[code] = v; continue; }
    if (r == vfd::ERR_ARG) { errs[code] = drive->lastError ? drive->lastError : "Bad code"; continue; }
    if (r == vfd::ERR_EXCEPTION) { errs[code] = vfd::resultText(r, modbus.lastException); continue; }
    errs[code] = vfd::resultText(r, modbus.lastException);
    d["stopped_early"] = true;
    break;
  }
  sendJson(200, d);
}

// Log lines for the app and web page: GET /api/log?since=N returns lines numbered N and later
// (at most the last LOG_LINES), and "next" to pass as since on the following call.
void handleLog() {
  if (!authorized()) return;
  uint32_t since = server.hasArg("since") ? (uint32_t)server.arg("since").toInt() : 0;
  JsonDocument d;
  JsonArray lines = d["lines"].to<JsonArray>();
  portENTER_CRITICAL(&logMux);
  uint32_t end = logSeq;
  portEXIT_CRITICAL(&logMux);
  uint32_t first = end > LOG_LINES ? end - LOG_LINES : 0;
  if (since > end) since = first;  // controller restarted since the client's last call
  if (since < first) since = first;
  uint32_t last = since + 60 < end ? since + 60 : end;  // keep each reply small; "more" says ask again
  for (uint32_t n = since; n < last; n++) {
    char text[LOG_WIDTH];
    uint32_t t;
    portENTER_CRITICAL(&logMux);
    memcpy(text, logBuf[n % LOG_LINES], sizeof text);
    t = logTime[n % LOG_LINES];
    portEXIT_CRITICAL(&logMux);
    JsonObject o = lines.add<JsonObject>();
    o["n"] = n;
    o["t"] = t / 1000;
    o["s"] = text;
  }
  d["next"] = last;
  d["more"] = last < end;
  d["uptime_s"] = millis() / 1000;
  sendJson(200, d);
}

// Settings the controller keeps for the app and web page.
void handleGetSettings() {
  if (!authorized()) return;
  JsonDocument d;
  d["last_hz"] = savedHz;
  d["freq_limit"] = FREQ_LIMIT_HZ;
  d["profile"] = driveDef.id;
  if (drive->maxFrequency() > 0) d["max_frequency"] = drive->maxFrequency(); else d["max_frequency"] = nullptr;
  addRpmSettings(d);
  d["heartbeat_timeout_s"] = heartbeatTimeoutMs / 1000.0;
  d["heartbeat_timeout_default_s"] = HEARTBEAT_TIMEOUT_MS / 1000.0;
  sendJson(200, d);
}

// PUT /api/settings {"motor_rpm": 1710, "motor_hz": 60, "spindle_rpm": 2400, "spindle_note": "high range",
//                    "heartbeat_timeout_s": 2}
// Any field left out keeps its value; spindle_rpm 0 turns the spindle speed off.
void handlePutSettings() {
  if (!authorized()) return;
  JsonDocument b;
  if (!parseBody(b)) return;
  float mr = b["motor_rpm"] | motorRpm, mh = b["motor_hz"] | motorHz, sr = b["spindle_rpm"] | spindleRpm;
  String note = b["spindle_note"].is<const char*>() ? String((const char*)b["spindle_note"]) : spindleNote;
  if (!(mr >= 100 && mr <= 30000)) return sendError(400, "motor_rpm must be 100 to 30000");
  if (!(mh >= 10 && mh <= 400)) return sendError(400, "motor_hz must be 10 to 400");
  if (!(sr >= 0 && sr <= 30000)) return sendError(400, "spindle_rpm must be 0 to 30000");
  if (note.length() > 40) return sendError(400, "spindle_note is too long (40 characters)");
  float hbs = b["heartbeat_timeout_s"] | heartbeatTimeoutMs / 1000.0f;
  if (!(hbs >= HB_TIMEOUT_MIN_MS / 1000.0f && hbs <= HB_TIMEOUT_MAX_MS / 1000.0f))
    return sendError(400, "heartbeat_timeout_s must be 1 to 10");
  uint32_t hbMs = (uint32_t)lroundf(hbs * 10) * 100;   // 0.1 s steps
  if (hbMs != heartbeatTimeoutMs) {
    heartbeatTimeoutMs = hbMs;
    prefs.putUInt("hbto", heartbeatTimeoutMs);
    logf("App heartbeat timeout set to %.1f s", heartbeatTimeoutMs / 1000.0);
  }
  if (mr != motorRpm || mh != motorHz || sr != spindleRpm || note != spindleNote) {
    motorRpm = mr; motorHz = mh; spindleRpm = sr; spindleNote = note;
    prefs.putFloat("mrpm", motorRpm);
    prefs.putFloat("mhz", motorHz);
    prefs.putFloat("srpm", spindleRpm);
    prefs.putString("snote", spindleNote);
    logf("Speed display: motor %.0f rpm at %.0f Hz, spindle %.0f rpm at %.0f Hz%s%s", motorRpm, motorHz, spindleRpm,
         motorHz, spindleNote.length() ? " - " : "", spindleNote.c_str());
  }
  JsonDocument d;
  d["ok"] = true;
  addRpmSettings(d);
  d["heartbeat_timeout_s"] = heartbeatTimeoutMs / 1000.0;
  sendJson(200, d);
}

// ------------------------------------------------------------- WiFi settings API
void handleGetWifi() {
  if (!authorized()) return;
  JsonDocument d;
  d["mode"] = wifiMode;                       // what is saved: "hotspot", "client" or "both"
  d["ssid"] = staSsid == "your-wifi-name" ? "" : staSsid;
  d["has_password"] = staPass.length() > 0 && staPass != "your-wifi-password";
  d["fallback"] = wifiFallback;               // client mode, network not joined, hotspot up
  d["hotspot_active"] = apMode;
  d["hotspot_ssid"] = AP_SSID;
  d["hotspot_password_is_default"] = apPassword == AP_PASSWORD;
  d["hotspot_ip"] = apMode ? WiFi.softAPIP().toString() : "";
  d["hotspot_ip_setting"] = apIp;
  bool up = WiFi.status() == WL_CONNECTED;
  d["connected"] = up;
  d["ip"] = up ? WiFi.localIP().toString() : "";
  if (up) d["rssi_dbm"] = WiFi.RSSI();
  d["hostname"] = String(HOSTNAME) + ".local";
  d["port"] = HTTP_PORT;
  sendJson(200, d);
}

// PUT {"mode":"hotspot"|"client"|"both", "ssid":"Shop", "password":"...", "hotspot_ip":"192.168.50.1"}.
// Leave out a field to keep the saved value ("" password = open network). Saves, replies, restarts.
void handlePutWifi() {
  if (!authorized()) return;
  if (isRunning()) { sendError(409, "stop the drive first: changing WiFi drops every connection"); return; }
  JsonDocument b;
  if (!parseBody(b)) return;
  String mode = b["mode"] | "";
  if (mode != "hotspot" && mode != "client" && mode != "both") {
    sendError(400, "mode must be \"hotspot\", \"client\" or \"both\"");
    return;
  }
  bool joins = mode != "hotspot";
  String ssid = b["ssid"].is<const char*>() ? String((const char*)b["ssid"]) : staSsid;
  String pass = b["password"].is<const char*>() ? String((const char*)b["password"]) : staPass;
  ssid.trim();
  if (ssid == "your-wifi-name") ssid = "";
  if (pass == "your-wifi-password") pass = "";
  if (joins && ssid.length() == 0) { sendError(400, "enter the network name (SSID)"); return; }
  String ip = b["hotspot_ip"].is<const char*>() ? String((const char*)b["hotspot_ip"]) : apIp;
  ip.trim();
  IPAddress apAddr;
  if (!validApIp(ip, apAddr)) {
    sendError(400, "hotspot address must be a private address like 192.168.50.1 (last number 1-254)");
    return;
  }
  // The hotspot and the network must not use the same addresses (e.g. a home network on 192.168.4.x).
  if (joins && WiFi.status() == WL_CONNECTED && ssid == staSsid && sameSubnet24(apAddr, WiFi.localIP())) {
    sendError(400, "the hotspot address " + ip + " is in the same range as " + ssid + " (" +
                   WiFi.localIP().toString() + "): pick another, e.g. 192.168.50.1");
    return;
  }
  if (ssid.length() > 32) { sendError(400, "network name is longer than 32 characters"); return; }
  if (pass.length() > 0 && (pass.length() < 8 || pass.length() > 63)) {
    sendError(400, "WiFi passwords are 8 to 63 characters (leave it empty for an open network)");
    return;
  }
  String apPass = b["hotspot_password"] | "";
  if (apPass.length() && (apPass.length() < 8 || apPass.length() > 63)) {
    sendError(400, "the hotspot password must be 8-63 characters");
    return;
  }
  if (apPass.length()) { apPassword = apPass; authPrefs.putString("appass", apPass); }
  saveWifiSettings(mode, ssid, pass, ip);
  JsonDocument d;
  d["ok"] = true;
  d["mode"] = mode;
  d["restart_in_s"] = 2;
  d["hotspot_ip"] = ip;
  if (mode == "both")
    d["message"] = "Restarting with the " + String(AP_SSID) + " hotspot at " + ip + " and joining " + ssid +
                   ". Use " + ip + " on the hotspot, or the controller's address on " + ssid + " (shown on its display, or " +
                   HOSTNAME + ".local).";
  else if (mode == "client")
    d["message"] = "Restarting to join " + ssid + ". Connect this device to " + ssid +
                   ", then use the address on the controller's display (or " + HOSTNAME +
                   ".local). If it can't join within 20 s the " + AP_SSID + " hotspot comes back.";
  else
    d["message"] = String("Restarting as the ") + AP_SSID + " hotspot. Join it, then use " + ip + ".";
  logf("WiFi set to %s%s%s, hotspot address %s - restarting", mode.c_str(), joins ? ", network " : "",
       joins ? ssid.c_str() : "", ip.c_str());
  sendJson(200, d);
  wifiMode = mode; staSsid = ssid; staPass = pass; apIp = ip;
  restartAt = millis() + 2000;
}

// ------------------------------------------------------------- firmware update over WiFi
// POST /api/firmware, multipart form with one file: the app image from a build
// (build/vfd_controller.ino.bin) or the full USB image from a GitHub release (vfd-controller.bin, which
// also holds the bootloader and partition table: only its app part, at 0x10000, is written). The new
// firmware goes into the other app slot and only becomes active if it arrives whole and checks out, so
// a failed upload leaves the running firmware in place. Settings, token, WiFi and drive files are kept.
// Refused while the motor runs; the drive keeps being polled during the upload.
const uint32_t FW_APP_OFFSET = 0x10000, FW_PART_TABLE = 0x8000;
struct FwUpload {
  String error;           // set on the first problem; the rest of the upload is ignored
  uint8_t* head = nullptr;  // the first bytes, held back until we know which kind of file it is
  size_t headLen = 0, received = 0, written = 0;
  bool decided = false, merged = false, started = false;
  size_t slotSize = 0;      // size of the app slot the update goes into
} fw;

void fwFail(const String& e) {
  if (!fw.error.length()) { fw.error = e; logf("Firmware update failed: %s", e.c_str()); }
  if (fw.started) { Update.abort(); fw.started = false; }
  free(fw.head); fw.head = nullptr;
}

// Write app-image bytes, starting the update with a check of the image header on the first call.
void fwWrite(const uint8_t* p, size_t n) {
  if (fw.error.length() || n == 0) return;
  if (!fw.started) {
    // ESP32 app image: magic 0xE9; chip id at byte 12 (0x0009 = ESP32-S3).
    if (n < 16 || p[0] != 0xE9) return fwFail("not an ESP32 firmware file");
    if ((p[12] | p[13] << 8) != 0x0009) return fwFail("this firmware is for a different ESP32 chip, not the ESP32-S3");
    if (!Update.begin(UPDATE_SIZE_UNKNOWN, U_FLASH)) return fwFail(String("can't start the update: ") + Update.errorString());
    fw.started = true;
  }
  if (Update.write((uint8_t*)p, n) != n) return fwFail(String("write failed: ") + Update.errorString());
  fw.written += n;
}

// Bytes as they arrive from the upload, in order. A full USB image is recognised by its partition
// table at 0x8000; then the bytes before 0x10000 are skipped.
void fwFeed(const uint8_t* p, size_t n) {
  while (n && !fw.error.length()) {
    if (!fw.decided) {
      size_t take = min(n, (size_t)(FW_PART_TABLE + 2) - fw.headLen);
      memcpy(fw.head + fw.headLen, p, take);
      fw.headLen += take; fw.received += take; p += take; n -= take;
      if (fw.headLen < FW_PART_TABLE + 2) return;
      fw.decided = true;
      fw.merged = fw.head[FW_PART_TABLE] == 0xAA && fw.head[FW_PART_TABLE + 1] == 0x50;
      if (!fw.merged) fwWrite(fw.head, fw.headLen);
      free(fw.head); fw.head = nullptr;
      continue;
    }
    if (fw.merged && fw.received < FW_APP_OFFSET) {
      size_t skip = min(n, (size_t)(FW_APP_OFFSET - fw.received));
      fw.received += skip; p += skip; n -= skip;
      continue;
    }
    if (fw.merged) {
      // A full-flash image carries the app's whole slot (mostly blank) and the data partitions after
      // it: keep only what fits the update slot and ignore the rest.
      size_t room = fw.slotSize > fw.written ? fw.slotSize - fw.written : 0;
      fwWrite(p, min(n, room));
      fw.received += n;
      return;
    }
    fwWrite(p, n);
    fw.received += n;
    return;
  }
}

void handleFirmwareUpload() {
  HTTPUpload& u = server.upload();
  esp_task_wdt_reset();
  if (u.status == UPLOAD_FILE_START) {
    free(fw.head);
    fw = FwUpload();
    if (setupNeeded() || server.header("Authorization") != String("Bearer ") + apiToken) fw.error = "unauthorized";
    else if (isRunning()) fw.error = "stop the motor first";
    else {
      const esp_partition_t* slot = esp_ota_get_next_update_partition(nullptr);
      if (!slot) fw.error = "this controller's flash has no second app slot: flash it by USB";
      else if (!(fw.head = (uint8_t*)malloc(FW_PART_TABLE + 2))) fw.error = "out of memory";
      else {
        fw.slotSize = slot->size;
        logf("Firmware update: receiving %s", u.filename.c_str());
      }
    }
  } else if (u.status == UPLOAD_FILE_WRITE) {
    fwFeed(u.buf, u.currentSize);
    // Keep talking to the drive during the upload, so its comms timeout doesn't trip it.
    if (millis() - lastPoll >= POLL_INTERVAL_MS) { lastPoll = millis(); poll(); }
  } else if (u.status == UPLOAD_FILE_END) {
    if (fw.error.length()) return;
    if (!fw.decided) {   // a file shorter than 32 KB: too small to be firmware
      return fwFail("the file is too small to be the controller firmware");
    }
    if (fw.merged && fw.received <= FW_APP_OFFSET) return fwFail("the USB image has no firmware in it");
    if (!fw.started) return fwFail("no firmware in the file");
    if (!Update.end(true)) { fw.started = false; return fwFail(String("the firmware didn't check out: ") + Update.errorString()); }
    fw.started = false;
    logf("Firmware update: %u bytes written%s - restarting", (unsigned)fw.written, fw.merged ? " (app part of the USB image)" : "");
  } else if (u.status == UPLOAD_FILE_ABORTED) {
    fwFail("the upload was interrupted");
  }
}

void handleFirmwareDone() {
  if (fw.error.length()) {
    String e = fw.error;
    sendError(e == "unauthorized" ? 401 : e == "stop the motor first" ? 409 : 400, e.c_str());
    return;
  }
  if (fw.written == 0) { sendError(400, "send the firmware file as a multipart form upload"); return; }
  JsonDocument d;
  d["ok"] = true;
  d["bytes"] = fw.written;
  d["message"] = "Firmware installed. The controller restarts now and is back in about 10 s.";
  sendJson(200, d);
  restartAt = millis() + 1000;
}

// Nearby networks for the app's and web page's network picker. Takes 2-4 s.
void handleWifiScan() {
  if (!authorized()) return;
  if (isRunning()) { sendError(409, "stop the drive first: a scan pauses the controller for a few seconds"); return; }
  bool apOnly = WiFi.getMode() == WIFI_AP;
  if (apOnly) WiFi.mode(WIFI_AP_STA);  // scanning needs the station interface; the hotspot stays up
  int n = WiFi.scanNetworks(false, false);
  JsonDocument d;
  JsonArray list = d["networks"].to<JsonArray>();
  for (int i = 0; i < n && list.size() < 20; i++) {
    String name = WiFi.SSID(i);
    if (name.length() == 0) continue;
    bool dup = false;
    for (JsonObject o : list) if (name == (const char*)o["ssid"]) { dup = true; break; }
    if (dup) continue;  // the strongest entry comes first
    JsonObject o = list.add<JsonObject>();
    o["ssid"] = name;
    o["rssi_dbm"] = WiFi.RSSI(i);
    o["secure"] = WiFi.encryptionType(i) != WIFI_AUTH_OPEN;
  }
  WiFi.scanDelete();
  if (apOnly) WiFi.mode(WIFI_AP);
  if (n < 0) { sendError(500, "scan failed"); return; }
  sendJson(200, d);
}

void handleUnlock() {
  if (!authorized()) return;
  JsonDocument b;
  if (!parseBody(b)) return;
  bool ok = false;
  if (!driveResult(drive->unlock(b["password"] | 0, ok))) return;
  JsonDocument d;
  d["ok"] = ok;
  sendJson(200, d);
}

void handleInit() {
  if (!authorized()) return;
  JsonDocument b;
  if (!parseBody(b)) return;
  const char* action = b["action"] | "";
  if (!strcmp(action, "factory_reset") && !ALLOW_FACTORY_RESET) { sendError(403, "factory_reset disabled in config.h"); return; }
  if (isRunning()) { sendError(409, "stop the drive first"); return; }
  if (driveResult(drive->init(action))) sendOk();
}

// ------------------------------------------------------------- WiFi
// Start the access point on its saved address. WiFi.mode() must already include AP.
void beginAccessPoint() {
  IPAddress ip;
  if (!validApIp(apIp, ip)) { apIp = AP_IP; validApIp(apIp, ip); }
  WiFi.softAPConfig(ip, ip, IPAddress(255, 255, 255, 0));
  bool ok = WiFi.softAP(AP_SSID, apPassword.c_str(), AP_CHANNEL, false, AP_MAX_CLIENTS);
  apMode = true;
  if (ok) logf("Hotspot %s started at %s", AP_SSID, WiFi.softAPIP().toString().c_str());
  else logf("Hotspot %s FAILED to start - check the hotspot password is 8-63 characters", AP_SSID);
}

void startHotspot() {
  WiFi.mode(WIFI_AP);
  beginAccessPoint();
}

void loadWifiSettings() {
  wifiPrefs.begin("wifi", false);
  wifiMode = wifiPrefs.getString("mode", wifiMode);
  staSsid = wifiPrefs.getString("ssid", staSsid);
  staPass = wifiPrefs.getString("pass", staPass);
  apIp = wifiPrefs.getString("apip", apIp);
  if (wifiMode != "client" && wifiMode != "hotspot" && wifiMode != "both") wifiMode = "hotspot";
  if (wifiMode != "hotspot" && (staSsid.length() == 0 || staSsid == "your-wifi-name")) {
    logf("No network name saved - using the hotspot only");
    wifiMode = "hotspot";
  }
}

void saveWifiSettings(const String& mode, const String& ssid, const String& pass, const String& ip) {
  wifiPrefs.putString("mode", mode);
  wifiPrefs.putString("ssid", ssid);
  wifiPrefs.putString("pass", pass);
  wifiPrefs.putString("apip", ip);
}

void startWifi() {
  // Report tablets and laptops joining or leaving the hotspot, and the network link.
  WiFi.onEvent([](WiFiEvent_t event, WiFiEventInfo_t info) {
    if (event == ARDUINO_EVENT_WIFI_AP_STAIPASSIGNED)
      logf("Device joined the hotspot: %s", IPAddress(info.wifi_ap_staipassigned.ip.addr).toString().c_str());
    else if (event == ARDUINO_EVENT_WIFI_AP_STADISCONNECTED)
      logf("Device left the hotspot");
    else if (event == ARDUINO_EVENT_WIFI_STA_GOT_IP) {
      staUp = true;
      IPAddress got(info.got_ip.ip_info.ip.addr), ap;
      logf("Joined %s, IP %s", staSsid.c_str(), got.toString().c_str());
      if (apMode && validApIp(apIp, ap) && sameSubnet24(got, ap))
        logf("WARNING: the hotspot (%s) uses the same address range as %s - change the hotspot address",
             apIp.c_str(), staSsid.c_str());
    } else if (event == ARDUINO_EVENT_WIFI_STA_DISCONNECTED && staUp) {
      staUp = false;
      logf("Lost the connection to %s - retrying", staSsid.c_str());
    }
  });
  WiFi.setHostname(HOSTNAME);
  if (wifiMode == "client") {
    WiFi.mode(WIFI_STA);
    WiFi.setAutoReconnect(true);
    WiFi.begin(staSsid.c_str(), staPass.c_str());
    Serial.printf("Joining %s", staSsid.c_str());
    uint32_t t0 = millis();
    while (WiFi.status() != WL_CONNECTED && millis() - t0 < 20000) { delay(250); Serial.print('.'); }
    Serial.print("\r\n");
    if (WiFi.status() == WL_CONNECTED) {
      apMode = false;
    } else {
      // Keep trying the network in the background, with the hotspot up so the WiFi
      // settings can be fixed from the app or web page.
      logf("Could not join %s - starting the hotspot as well (still trying the network)", staSsid.c_str());
      wifiFallback = true;
      WiFi.mode(WIFI_AP_STA);
      beginAccessPoint();
    }
  } else if (wifiMode == "both") {
    // Hotspot first, so it is up at once; the network is joined in the background.
    WiFi.mode(WIFI_AP_STA);
    beginAccessPoint();
    WiFi.setAutoReconnect(true);
    WiFi.begin(staSsid.c_str(), staPass.c_str());
    logf("Joining %s in the background", staSsid.c_str());
  } else {
    startHotspot();
  }
  WiFi.setSleep(false);  // lower latency
  if (MDNS.begin(HOSTNAME)) MDNS.addService("http", "tcp", HTTP_PORT);
}

// ------------------------------------------------------------- OLED
void startDisplay() {
  if (!OLED_ENABLED) return;
  Wire.begin(OLED_SDA_PIN, OLED_SCL_PIN);
  // The SSD1306 library reports success even with no display attached, so check that something
  // answers at the display's address first; otherwise every refresh would log I2C errors.
  Wire.beginTransmission(OLED_I2C_ADDR);
  if (Wire.endTransmission() != 0) {
    logf("OLED not found at 0x%02X (SDA GPIO%d, SCL GPIO%d) - continuing without display",
         OLED_I2C_ADDR, OLED_SDA_PIN, OLED_SCL_PIN);
    oledOk = false;
    return;
  }
  oledOk = oled.begin(SSD1306_SWITCHCAPVCC, OLED_I2C_ADDR);
  if (!oledOk) { logf("OLED not found - continuing without display"); return; }
  oled.setTextColor(SSD1306_WHITE);
  oled.setTextSize(1);
  oled.clearDisplay();
  oled.setCursor(0, 0);
  oled.print("VFD controller\nstarting...");
  oled.display();
}

// One 21-character line of the 6x8 font at text row r (0..7)
void oledLine(int r, const String& text) {
  oled.setCursor(0, r * 8);
  oled.print(text.substring(0, 21));
}

void updateDisplay() {
  if (!oledOk) return;
  oled.clearDisplay();

  // Row 0: inverted header with the WiFi mode
  oled.fillRect(0, 0, 128, 9, SSD1306_WHITE);
  oled.setTextColor(SSD1306_BLACK);
  oledLine(0, wifiFallback ? " HOTSPOT (fallback)" : wifiMode == "both" ? " HOTSPOT + NETWORK"
              : apMode ? " WiFi HOTSPOT" : " WiFi CONNECTED");
  oled.setTextColor(SSD1306_WHITE);

  bool appOk = (millis() - lastHeartbeat) < heartbeatTimeoutMs + 1000 && lastHeartbeat != 0;
  if (wifiMode == "both") {
    bool up = WiFi.status() == WL_CONNECTED;
    oledLine(1, String("AP  ") + AP_SSID);
    oledLine(2, "    " + WiFi.softAPIP().toString());
    oledLine(3, "NET " + (up ? WiFi.localIP().toString() : String("joining ") + staSsid));
    oledLine(4, String("Tablets ") + WiFi.softAPgetStationNum() + (appOk ? "  App OK" : "  No app"));
  } else if (apMode) {
    oledLine(1, String("SSID ") + AP_SSID);
    oledLine(2, String("PASS ") + (OLED_SHOW_PASSWORD ? apPassword : String("********")));
    oledLine(3, "IP   " + WiFi.softAPIP().toString());
    oledLine(4, String("Tablets ") + WiFi.softAPgetStationNum() + (appOk ? "  App OK" : "  No app"));
  } else {
    bool up = WiFi.status() == WL_CONNECTED;
    oledLine(1, String("SSID ") + staSsid);
    oledLine(2, "IP   " + (up ? WiFi.localIP().toString() : String("(reconnecting)")));
    oledLine(3, String("RSSI ") + (up ? String(String(WiFi.RSSI()) + " dBm") : String("--")));
    oledLine(4, appOk ? "App OK" : "No app");
  }
  oled.drawFastHLine(0, 41, 128, SSD1306_WHITE);

  // Rows 6-7: drive state
  if (!online) {
    oledLine(6, "DRIVE OFFLINE");
    oledLine(7, lastError);
  } else if (status.faultCode) {
    oledLine(6, String("FAULT ") + status.faultCode);
    oledLine(7, status.faultText);
  } else {
    bool jog = isRunning() && drive->jogging();
    String run = strcmp(status.runStatus, "running_forward") == 0 ? (jog ? "JOG FWD" : "RUN FWD")
               : strcmp(status.runStatus, "running_reverse") == 0 ? (jog ? "JOG REV" : "RUN REV")
               : strcmp(status.runStatus, "running") == 0 ? "RUNNING" : "STOPPED";
    oledLine(6, run + "  " + String(monitorValue("output_frequency"), 2) + " Hz");
    if (watchdogTripped) oledLine(7, "Stopped: app lost");
    else {
      String l7;
      if (driveDef.monitorIndex("output_current") >= 0) l7 += String(monitorValue("output_current"), 2) + " A  ";
      if (driveDef.monitorIndex("bus_voltage") >= 0) l7 += String(monitorValue("bus_voltage"), 0) + " V bus";
      oledLine(7, l7);
    }
  }
  oled.display();
}

// ------------------------------------------------------------- setup / loop
const char* resetReasonText() {
  switch (esp_reset_reason()) {
    case ESP_RST_POWERON:  return "power-on";
    case ESP_RST_SW:       return "software restart";
    case ESP_RST_PANIC:    return "CRASH (panic)";
    case ESP_RST_INT_WDT:
    case ESP_RST_TASK_WDT:
    case ESP_RST_WDT:      return "watchdog";
    case ESP_RST_BROWNOUT: return "BROWNOUT (supply voltage dipped - use a better 5 V supply or USB port)";
    case ESP_RST_DEEPSLEEP:return "deep sleep";
    case ESP_RST_EXT:      return "reset pin";
    default:               return "other";
  }
}

void setup() {
  Serial.begin(115200);
  delay(300);
  Serial.print("\r\n\r\n");
  logf("VFD controller starting (firmware %s, built %s; reset reason: %s)", FIRMWARE_VERSION, FIRMWARE_BUILT,
       resetReasonText());
  {
    esp_reset_reason_t rr = esp_reset_reason();
    if (rr == ESP_RST_PANIC || rr == ESP_RST_INT_WDT || rr == ESP_RST_TASK_WDT || rr == ESP_RST_WDT ||
        rr == ESP_RST_BROWNOUT)
      setStopReason("The controller restarted unexpectedly (%s). If the motor was running, the drive stopped it "
                    "when the controller went quiet.", resetReasonText());
  }
  prefs.begin("vfd", false);
  savedHz = constrain(prefs.getFloat("hz", 0.0f), 0.0f, FREQ_LIMIT_HZ);
  loadRpmSettings();
  loadAuth();
  fsReady = LittleFS.begin(true);   // formats the storage partition the first time
  if (!fsReady) logf("File storage unavailable: drive files can't be uploaded");
  loadDrive();
  startDisplay();
  if (driveDefError.empty())
    logf("Drive: %s (%s%s, %lu baud %s, address %u)", driveDef.name.c_str(), driveSelected.c_str(),
         driveUploaded ? ", uploaded" : "", (unsigned long)driveDef.baud, driveDef.serialFormat.c_str(),
         (unsigned)drive->unit);
  else
    logf("DRIVE ERROR (%s): %s", driveSelected.c_str(), driveDefError.c_str());
  if (setupNeeded()) logf("No API token yet: open the app or http://%s:%d/ to set one up", AP_IP, HTTP_PORT);
  port.begin(driveDef.baud, serialConfig(driveDef.serialFormat));
  loadWifiSettings();
  startWifi();
  pinMode(0, INPUT_PULLUP);   // BOOT button: hold 5 s to go back to the hotspot

  const char* headers[] = {"Authorization"};
  server.collectHeaders(headers, 1);
  // Browser control page (same API and token as the app)
  server.on("/", HTTP_GET, [] { server.send_P(200, "text/html", WEB_UI_HTML); });
  server.on("/index.html", HTTP_GET, [] { server.send_P(200, "text/html", WEB_UI_HTML); });
  server.on("/favicon.ico", HTTP_GET, [] { server.send(204); });
  server.on("/api/ping", HTTP_GET, [] { sendOk(); });
  server.on("/api/status", HTTP_GET, handleStatus);
  server.on("/api/meta", HTTP_GET, handleMeta);
  server.on("/api/drive", HTTP_GET, handleDrive);
  server.on("/api/drives", HTTP_GET, handleDrives);
  server.on("/api/drive/select", HTTP_PUT, handleSelectDrive);
  server.on("/api/drive/upload", HTTP_POST, handleUploadDrive);
  server.on("/api/firmware", HTTP_POST, handleFirmwareDone, handleFirmwareUpload);
  server.on(UriBraces("/api/drive/{}"), HTTP_DELETE, handleDeleteDrive);
  server.on("/api/setup", HTTP_GET, handleGetSetup);
  server.on("/api/setup", HTTP_POST, handlePostSetup);
  server.on("/api/auth", HTTP_PUT, handlePutAuth);
  server.on("/api/heartbeat", HTTP_POST, handleHeartbeat);
  server.on("/api/command", HTTP_POST, handleCommand);
  server.on("/api/frequency", HTTP_POST, handleFrequency);
  server.on("/api/outputs/digital", HTTP_POST, handleDigitalOut);
  server.on("/api/outputs/analog", HTTP_POST, handleAnalogOut);
  server.on(UriBraces("/api/param/{}"), HTTP_GET, handleGetParam);
  server.on(UriBraces("/api/param/{}"), HTTP_PUT, handlePutParam);
  server.on("/api/params/read", HTTP_POST, handleReadParams);
  server.on("/api/settings", HTTP_GET, handleGetSettings);
  server.on("/api/settings", HTTP_PUT, handlePutSettings);
  server.on("/api/log", HTTP_GET, handleLog);
  server.on("/api/wifi", HTTP_GET, handleGetWifi);
  server.on("/api/wifi", HTTP_PUT, handlePutWifi);
  server.on("/api/wifi/scan", HTTP_GET, handleWifiScan);
  server.on("/api/unlock", HTTP_POST, handleUnlock);
  server.on("/api/init", HTTP_POST, handleInit);
  server.onNotFound([] { sendError(404, "not found"); });
  server.begin();

  esp_task_wdt_config_t wdt = {.timeout_ms = 8000, .idle_core_mask = 0, .trigger_panic = true};
  esp_task_wdt_reconfigure(&wdt);
  esp_task_wdt_add(NULL);
}

void loop() {
  esp_task_wdt_reset();
  serveClients();
  // Poll every POLL_INTERVAL_MS while the drive answers; every 3 s while it is offline so the
  // web server stays responsive.
  if (millis() - lastPoll >= (online ? POLL_INTERVAL_MS : 3000u)) {
    lastPoll = millis();
    poll();
  }
  flushSettings();
  static uint32_t lastDisplay = 0;
  if (millis() - lastDisplay >= OLED_REFRESH_MS) {
    lastDisplay = millis();
    updateDisplay();
  }
  // One status line on the serial port every 10 s, so a terminal shows the controller is alive.
  static uint32_t lastLog = 0;
  if (millis() - lastLog >= 10000) {
    lastLog = millis();
    uint32_t hbAge = millis() - lastHeartbeat;
    logf("%s, %s, app heartbeat %s, drive %s%s",
                  wifiFallback ? "hotspot (fallback)" : wifiMode == "both" ? "hotspot + network" : apMode ? "hotspot" : "station",
                  apMode ? (String(WiFi.softAPgetStationNum()) + " connected").c_str()
                         : (WiFi.status() == WL_CONNECTED ? WiFi.localIP().toString().c_str() : "not joined"),
                  lastHeartbeat == 0 ? "never" : (hbAge < heartbeatTimeoutMs ? "OK" : "lost"),
                  online ? "online" : "OFFLINE: ",
                  online ? "" : lastError.c_str());
    // Line noise (usually from the drive's output while the motor runs) shows up as stray bytes.
    static uint32_t junkSeen = 0, errSeen = 0;
    if (modbus.junkCount != junkSeen || modbus.errCount != errSeen) {
      logf("RS-485: %lu repl%s with noise in front (cleaned up), %lu failed exchange%s in the last 10 s",
           (unsigned long)(modbus.junkCount - junkSeen), modbus.junkCount - junkSeen == 1 ? "y" : "ies",
           (unsigned long)(modbus.errCount - errSeen), modbus.errCount - errSeen == 1 ? "" : "s");
      junkSeen = modbus.junkCount; errSeen = modbus.errCount;
    }
  }
  static uint32_t lastReconnect = 0;
  if (wifiMode != "hotspot" && WiFi.status() != WL_CONNECTED && millis() - lastReconnect > 15000) {
    lastReconnect = millis();
    WiFi.reconnect();
  }
  // The BOOT button, for when no device can reach the controller:
  //   held 5-15 s, then released: back to the hotspot (the saved network is wrong or gone);
  //   held 15 s: also clears the API token and restores the starting hotspot password
  //   (forgotten token), then the app or web page asks for a new token.
  static uint32_t bootDown = 0;
  static bool bootDone = false;
  if (digitalRead(0) == LOW) {
    if (bootDown == 0) bootDown = millis();
    if (!bootDone && millis() - bootDown > 15000 && restartAt == 0 && !isRunning()) {
      logf("BOOT held 15 s: hotspot, token cleared, hotspot password back to the starting one");
      saveWifiSettings("hotspot", staSsid, staPass, apIp);
      authPrefs.remove("token");
      authPrefs.remove("appass");
      authPrefs.putString("token", "");
      bootDone = true;
      restartAt = millis() + 500;
    }
  } else {
    if (bootDown && !bootDone && millis() - bootDown > 5000 && restartAt == 0 && !isRunning()) {
      logf("BOOT held 5 s: switching WiFi to the %s hotspot", AP_SSID);
      saveWifiSettings("hotspot", staSsid, staPass, apIp);
      restartAt = millis() + 500;
    }
    bootDown = 0;
    bootDone = false;
  }
  if (restartAt != 0 && (int32_t)(millis() - restartAt) >= 0) {
    if (isRunning()) drive->command("stop");
    delay(100);
    ESP.restart();
  }
  delay(1);
}
