// VFD Modbus RTU core: CRC, master, and a drive model driven by a drive definition file
// (drives/<id>.json, embedded at build time - see docs/ADDING_A_DRIVE.md).
// Plain C++ plus ArduinoJson, so it can be unit-tested on a PC.
#pragma once
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <stdio.h>
#include <ctype.h>
#include <stdlib.h>
#include <math.h>
#include <string>
#include <cmath>
#include <vector>
#include <ArduinoJson.h>

namespace vfd {

// ---------------------------------------------------------------- transport
struct RtuPort {
  virtual void flushInput() = 0;
  virtual void write(const uint8_t* buf, size_t len) = 0;
  // Read up to len bytes, waiting at most timeoutMs for the first byte and
  // returning when the line goes quiet. Returns the number of bytes read.
  virtual size_t read(uint8_t* buf, size_t len, uint32_t timeoutMs) = 0;
  virtual void delayMs(uint32_t ms) = 0;
  virtual ~RtuPort() {}
};

inline uint16_t crc16(const uint8_t* d, size_t n) {
  uint16_t crc = 0xFFFF;
  for (size_t i = 0; i < n; i++) {
    crc ^= d[i];
    for (int b = 0; b < 8; b++) crc = (crc & 1) ? (crc >> 1) ^ 0xA001 : crc >> 1;
  }
  return crc;
}

enum Result { OK = 0, ERR_TIMEOUT, ERR_CRC, ERR_FRAME, ERR_EXCEPTION, ERR_ARG };

// ------------------------------------------------------------- RTU master
class ModbusMaster {
 public:
  ModbusMaster(RtuPort& p, uint32_t timeoutMs = 300, uint8_t retries = 2, uint32_t gapMs = 10)
      : port(p), timeout(timeoutMs), retries(retries), gap(gapMs) {}

  /** Retries per request (used to fail fast while the drive is not answering). */
  void setRetries(uint8_t n) { retries = n; }

  uint8_t lastException = 0;
  uint32_t okCount = 0, errCount = 0;
  uint32_t junkCount = 0;  // replies that had stray bytes in front (line noise)
  // The last request sent and the bytes that came back (for the diagnostic log line).
  uint8_t lastTx[16] = {0};
  size_t lastTxLen = 0;
  uint8_t lastRx[72] = {0};
  size_t lastRxLen = 0;

  // Some drives (seen on a GK3000-2S0022G) answer a multi-register read with only the first
  // register. When that happens we switch to one register per request for good.
  bool singleOnly = false;
  // Largest block to ask for in one read (serial.max_registers_per_read in the drive file).
  uint16_t maxPerRead = 8;

  Result readRegisters(uint8_t unit, uint16_t addr, uint16_t count, uint16_t* out) {
    if (count == 0 || count > 32) return ERR_ARG;
    if (count > 1 && singleOnly) return readEach(unit, addr, count, out);
    if (count > maxPerRead) {
      for (uint16_t i = 0; i < count; i += maxPerRead) {
        Result r = readRegisters(unit, addr + i, count - i < maxPerRead ? count - i : maxPerRead, out + i);
        if (r != OK) return r;
      }
      return OK;
    }
    uint8_t req[6] = {unit, 0x03, uint8_t(addr >> 8), uint8_t(addr), uint8_t(count >> 8), uint8_t(count)};
    uint8_t resp[5 + 64];
    Result r = transact(req, 6, resp, 5 + 2 * count);
    if (r != OK) {
      if (count > 1 && answeredOneRegister(unit)) {
        singleOnly = true;
        return readEach(unit, addr, count, out);
      }
      return r;
    }
    if (resp[2] != 2 * count) return ERR_FRAME;
    for (uint16_t i = 0; i < count; i++) out[i] = uint16_t(resp[3 + 2 * i] << 8 | resp[4 + 2 * i]);
    return OK;
  }

  bool echoDiffered = false;  // the last write reply carried a different value than was written

  // func 0x06 = write single register; the standard GK3000 also accepts 0x07
  // (same frame) meaning "write and save to EEPROM".
  Result writeRegister(uint8_t unit, uint16_t addr, uint16_t value, uint8_t func = 0x06) {
    uint8_t req[6] = {unit, func, uint8_t(addr >> 8), uint8_t(addr), uint8_t(value >> 8), uint8_t(value)};
    uint8_t resp[8];
    Result r = transact(req, 6, resp, 8);
    if (r != OK) return r;
    // A write reply echoes address, function and register. Some drives put a different value in the
    // echo (e.g. the resulting state rather than the command), so the value isn't compared.
    if (memcmp(resp, req, 4) != 0) return ERR_FRAME;
    echoDiffered = memcmp(resp + 4, req + 4, 2) != 0;
    return OK;
  }

 private:
  RtuPort& port;
  uint8_t lastFrame[72] = {0};  // the reply lined up at its first byte (lastRx keeps what arrived)
  size_t lastFrameLen = 0;
  uint32_t timeout;
  uint8_t retries;
  uint32_t gap;

  Result transact(const uint8_t* req, size_t reqLen, uint8_t* resp, size_t expect) {
    uint8_t frame[16];
    memcpy(frame, req, reqLen);
    uint16_t c = crc16(req, reqLen);
    frame[reqLen] = uint8_t(c);
    frame[reqLen + 1] = uint8_t(c >> 8);
    Result last = ERR_TIMEOUT;
    for (uint8_t attempt = 0; attempt <= retries; attempt++) {
      port.flushInput();
      port.write(frame, reqLen + 2);
      // Noise (e.g. from the drive's output while the motor runs) can put stray bytes on the line
      // before the reply. Read until a frame starting with our address and function code is in, for
      // up to three waits, then line it up at the start of resp.
      uint8_t raw[96];
      size_t want = expect + 8 < sizeof raw ? expect + 8 : sizeof raw;
      size_t got = 0, start = SIZE_MAX;
      for (int wait = 0; wait < 3 && got < want; wait++) {
        size_t k = port.read(raw + got, want - got, timeout);
        if (k == 0) break;
        got += k;
        start = frameStart(raw, got, req[0], req[1]);
        if (start != SIZE_MAX && got - start >= 2 && (raw[start + 1] & 0x80 ? got - start >= 5 : got - start >= expect)) break;
      }
      size_t n = 0;
      if (start != SIZE_MAX) {
        n = got - start < expect ? got - start : expect;
        memcpy(resp, raw + start, n);
        if (start) junkCount++;
      } else if (got) {
        n = got < expect ? got : expect;
        memcpy(resp, raw, n);   // no frame found: keep what came, for the log
      }
      memcpy(lastTx, frame, reqLen + 2);
      lastTxLen = reqLen + 2;
      lastRxLen = got < sizeof lastRx ? got : sizeof lastRx;
      memcpy(lastRx, raw, lastRxLen);
      lastFrameLen = n;
      memcpy(lastFrame, resp, n < sizeof lastFrame ? n : sizeof lastFrame);
      port.delayMs(gap);
      last = start == SIZE_MAX ? (got ? ERR_FRAME : ERR_TIMEOUT) : check(req, resp, n, expect);
      if (last == OK) { okCount++; return OK; }
      errCount++;
      if (last == ERR_EXCEPTION) return last;  // definitive answer, don't retry
    }
    return last;
  }

  // Where a reply from this unit for this function (or its exception) starts, or SIZE_MAX.
  static size_t frameStart(const uint8_t* b, size_t n, uint8_t unit, uint8_t func) {
    for (size_t i = 0; i + 1 < n; i++)
      if (b[i] == unit && (b[i + 1] == func || b[i + 1] == (func | 0x80))) return i;
    return SIZE_MAX;
  }

  // The last reply was a complete, valid read reply carrying exactly one register.
  bool answeredOneRegister(uint8_t unit) const {
    return lastFrameLen == 7 && lastFrame[0] == unit && lastFrame[1] == 0x03 && lastFrame[2] == 2 &&
           crc16(lastFrame, 5) == uint16_t(lastFrame[5] | lastFrame[6] << 8);
  }

  Result readEach(uint8_t unit, uint16_t addr, uint16_t count, uint16_t* out) {
    for (uint16_t i = 0; i < count; i++) {
      Result r = readRegisters(unit, addr + i, 1, out + i);
      if (r != OK) return r;
    }
    return OK;
  }

  Result check(const uint8_t* req, const uint8_t* resp, size_t n, size_t expect) {
    if (n < 2) return ERR_TIMEOUT;
    if (resp[0] != req[0]) return ERR_FRAME;
    if (resp[1] == (req[1] | 0x80)) {
      if (n < 5) return ERR_FRAME;
      if (crc16(resp, 3) != uint16_t(resp[3] | resp[4] << 8)) return ERR_CRC;
      lastException = resp[2];
      return ERR_EXCEPTION;
    }
    if (n < expect) return ERR_TIMEOUT;
    if (crc16(resp, expect - 2) != uint16_t(resp[expect - 2] | resp[expect - 1] << 8)) return ERR_CRC;
    return OK;
  }
};

inline const char* resultText(Result r, uint8_t exc) {
  static char buf[48];
  switch (r) {
    case OK: return "ok";
    case ERR_TIMEOUT: return "Timeout: no response from drive";
    case ERR_CRC: return "CRC error";
    case ERR_FRAME: return "Malformed reply";
    case ERR_ARG: return "Bad argument";
    case ERR_EXCEPTION:
      snprintf(buf, sizeof buf, "Modbus exception %02XH", exc);
      return buf;
  }
  return "error";
}

// ------------------------------------------------------- drive definition
// Everything drive-specific comes from the definition file. Field meanings are documented in
// docs/ADDING_A_DRIVE.md; tools/drive_tool.py checks a file before it is embedded.

struct ParamRule {
  char letter = 'P';
  uint8_t groupMin = 0, groupMax = 15;
  uint16_t base = 0;
  int32_t ramBase = -1;      // address used for RAM (non-persistent) writes, if different
  uint8_t writeFn = 0x06;    // function code for writes
  int16_t persistFn = -1;    // function code for persistent (EEPROM) writes, if different
  bool readOnly = false;
};

struct Named { std::string name; uint16_t value; };
struct CodeText { uint16_t code; std::string text; };

struct MonitorDef {
  std::string key, label, unit, object;  // object: JSON object name for a bit field (e.g. "di")
  uint16_t reg = 0;
  float scale = 1;
  bool isSigned = false;
  bool fast = true;                      // read every poll (else in turn, on one-register drives)
  uint8_t decimals = 2;
  std::vector<std::string> bits;
};

struct AnalogOut { std::string name; uint16_t reg; uint16_t fullScale; };

enum RunType { RUN_BITS, RUN_VALUES, RUN_FROM_OUTPUT };

struct DriveDef {
  std::string id, name;
  uint32_t baud = 9600;
  std::string serialFormat = "8N1";
  uint8_t address = 1;
  uint16_t maxPerRead = 8;
  char separator = '.';
  std::vector<ParamRule> rules;
  uint16_t controlReg = 0;
  std::vector<Named> commands;
  int32_t jogStop = -1;
  uint16_t freqReg = 0;
  bool freqPercent = false;
  float freqScale = 0.01f;
  bool freqSigned = false;
  std::string maxFreqParam;
  float maxFreqScale = 0.01f;
  float maxFreqFixed = 0;
  RunType runType = RUN_FROM_OUTPUT;
  uint16_t runReg = 0, runMask = 0, revMask = 0;
  std::vector<uint16_t> runFwd, runRev, runStop;
  uint16_t faultReg = 0;
  std::vector<CodeText> faults;
  std::vector<CodeText> faultHints;   // optional: cause and fix, shown under the fault text
  std::string unknownFault = "Unknown fault";
  int32_t commErrReg = -1;
  std::vector<CodeText> commErrors;
  std::vector<MonitorDef> monitor;
  int32_t doReg = -1;
  std::vector<std::string> doBits;
  std::vector<AnalogOut> analogOuts;
  int32_t pwReg = -1, initReg = -1;
  uint16_t pwOk = 0;
  std::vector<Named> initActions;
  std::vector<std::string> resetsSettings;  // maintenance actions that also reset the max frequency

  int monitorIndex(const char* key) const {
    for (size_t i = 0; i < monitor.size(); i++) if (monitor[i].key == key) return (int)i;
    return -1;
  }
};

inline bool parseHex16(JsonVariantConst v, uint16_t& out) {
  if (v.is<int>()) { long n = v.as<long>(); if (n < 0 || n > 0xFFFF) return false; out = (uint16_t)n; return true; }
  const char* s = v.as<const char*>();
  if (!s || (s[0] != '0') || (s[1] != 'x' && s[1] != 'X')) return false;
  char* end;
  unsigned long n = strtoul(s + 2, &end, 16);
  if (*end || end == s + 2 || n > 0xFFFF) return false;
  out = (uint16_t)n;
  return true;
}

inline bool parseGroups(const char* s, uint8_t& lo, uint8_t& hi) {
  auto hexd = [](char c) -> int { c = toupper(c); return isdigit((unsigned char)c) ? c - '0' : (c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1); };
  if (!s || strlen(s) != 3 || s[1] != '-') return false;
  int a = hexd(s[0]), b = hexd(s[2]);
  if (a < 0 || b < 0 || a > b) return false;
  lo = (uint8_t)a; hi = (uint8_t)b;
  return true;
}

inline void readCodes(JsonObjectConst o, std::vector<CodeText>& out) {
  for (JsonPairConst kv : o) out.push_back({(uint16_t)atoi(kv.key().c_str()), std::string(kv.value().as<const char*>() ? kv.value().as<const char*>() : "")});
}

/** Parse a drive definition. Returns false and sets err (with the field name) on a problem. */
inline bool loadDefinition(const char* json, DriveDef& d, std::string& err) {
  JsonDocument doc;
  DeserializationError je = deserializeJson(doc, json);
  if (je) { err = std::string("drive file is not valid JSON: ") + je.c_str(); return false; }
  JsonObjectConst j = doc.as<JsonObjectConst>();
  auto fail = [&](const char* what) { err = std::string("drive file: ") + what; return false; };
  if ((j["format"] | 0) != 1) return fail("format must be 1");
  d.id = j["id"] | "";
  d.name = j["name"] | d.id.c_str();
  JsonObjectConst s = j["serial"];
  d.baud = s["baud"] | 9600;
  d.serialFormat = s["format"] | "8N1";
  d.address = s["address"] | 1;
  d.maxPerRead = s["max_registers_per_read"] | 8;
  if (d.maxPerRead < 1 || d.maxPerRead > 32) return fail("serial.max_registers_per_read must be 1..32");

  JsonObjectConst pa = j["parameters"];
  const char* sep = pa["separator"] | ".";
  d.separator = sep[0] ? sep[0] : '.';
  for (JsonObjectConst r : pa["rules"].as<JsonArrayConst>()) {
    ParamRule pr;
    const char* l = r["letter"] | "";
    if (strlen(l) != 1) return fail("parameters.rules: letter must be one letter");
    pr.letter = (char)toupper(l[0]);
    if (!parseGroups(r["groups"] | "", pr.groupMin, pr.groupMax)) return fail("parameters.rules: groups must look like \"0-F\"");
    if (!parseHex16(r["base"], pr.base)) return fail("parameters.rules: bad base");
    uint16_t rb;
    if (!r["ram_base"].isNull()) { if (!parseHex16(r["ram_base"], rb)) return fail("parameters.rules: bad ram_base"); pr.ramBase = rb; }
    pr.writeFn = r["write_function"] | 6;
    pr.persistFn = r["persist_function"] | -1;
    pr.readOnly = r["read_only"] | false;
    d.rules.push_back(pr);
  }
  if (d.rules.empty()) return fail("parameters.rules is empty");

  JsonObjectConst c = j["control"];
  if (!parseHex16(c["register"], d.controlReg)) return fail("control.register");
  for (JsonPairConst kv : c["commands"].as<JsonObjectConst>()) d.commands.push_back({kv.key().c_str(), kv.value().as<uint16_t>()});
  d.jogStop = c["jog_stop"] | -1;

  JsonObjectConst f = j["frequency"];
  if (!parseHex16(f["register"], d.freqReg)) return fail("frequency.register");
  d.freqPercent = strcmp(f["units"] | "hz", "percent") == 0;
  d.freqScale = f["scale"] | 0.01f;
  d.freqSigned = f["signed"] | false;
  JsonObjectConst mf = f["max_frequency"];
  d.maxFreqFixed = mf["fixed"] | 0.0f;
  d.maxFreqParam = mf["param"] | "";
  d.maxFreqScale = mf["scale"] | 0.01f;
  if (d.maxFreqFixed <= 0 && d.maxFreqParam.empty()) return fail("frequency.max_frequency needs param or fixed");

  JsonObjectConst rs = j["run_status"];
  const char* rt = rs["type"] | "output_frequency";
  if (!strcmp(rt, "bits")) {
    d.runType = RUN_BITS;
    if (!parseHex16(rs["register"], d.runReg)) return fail("run_status.register");
    d.runMask = rs["running_mask"] | 0;
    d.revMask = rs["reverse_mask"] | 0;
  } else if (!strcmp(rt, "values")) {
    d.runType = RUN_VALUES;
    if (!parseHex16(rs["register"], d.runReg)) return fail("run_status.register");
    for (uint16_t v : rs["forward"].as<JsonArrayConst>()) d.runFwd.push_back(v);
    for (uint16_t v : rs["reverse"].as<JsonArrayConst>()) d.runRev.push_back(v);
    for (uint16_t v : rs["stopped"].as<JsonArrayConst>()) d.runStop.push_back(v);
  } else {
    d.runType = RUN_FROM_OUTPUT;
  }

  JsonObjectConst fl = j["fault"];
  if (!parseHex16(fl["register"], d.faultReg)) return fail("fault.register");
  readCodes(fl["codes"], d.faults);
  readCodes(fl["hints"], d.faultHints);
  d.unknownFault = fl["unknown"] | "Unknown fault";
  if (!j["comm_error"].isNull()) {
    uint16_t r;
    if (!parseHex16(j["comm_error"]["register"], r)) return fail("comm_error.register");
    d.commErrReg = r;
    readCodes(j["comm_error"]["codes"], d.commErrors);
  }

  for (JsonObjectConst m : j["monitor"].as<JsonArrayConst>()) {
    MonitorDef md;
    md.key = m["key"] | "";
    md.label = m["label"] | md.key.c_str();
    md.unit = m["unit"] | "";
    md.object = m["object"] | "";
    if (!parseHex16(m["register"], md.reg)) { err = "drive file: monitor " + md.key + ": bad register"; return false; }
    md.scale = m["scale"] | 1.0f;
    md.isSigned = m["signed"] | false;
    md.fast = strcmp(m["poll"] | "fast", "slow") != 0;
    md.decimals = m["decimals"] | 2;
    for (const char* b : m["bits"].as<JsonArrayConst>()) md.bits.push_back(b ? b : "");
    d.monitor.push_back(md);
  }
  if (d.monitorIndex("output_frequency") < 0) return fail("monitor must include output_frequency");
  if (d.monitor.size() > 40) return fail("monitor: at most 40 values");

  JsonObjectConst out = j["outputs"];
  if (!out["digital"].isNull()) {
    uint16_t r;
    if (!parseHex16(out["digital"]["register"], r)) return fail("outputs.digital.register");
    d.doReg = r;
    for (const char* b : out["digital"]["bits"].as<JsonArrayConst>()) d.doBits.push_back(b ? b : "");
  }
  for (JsonObjectConst a : out["analog"].as<JsonArrayConst>()) {
    AnalogOut ao;
    ao.name = a["name"] | "";
    if (!parseHex16(a["register"], ao.reg)) return fail("outputs.analog: bad register");
    ao.fullScale = a["full_scale"] | 0x7FFF;
    d.analogOuts.push_back(ao);
  }

  JsonObjectConst mt = j["maintenance"];
  if (!mt.isNull()) {
    uint16_t r;
    if (!parseHex16(mt["password_register"], r)) return fail("maintenance.password_register");
    d.pwReg = r;
    if (!parseHex16(mt["register"], r)) return fail("maintenance.register");
    d.initReg = r;
    parseHex16(mt["password_ok_value"], d.pwOk);
    for (JsonPairConst kv : mt["actions"].as<JsonObjectConst>()) d.initActions.push_back({kv.key().c_str(), kv.value().as<uint16_t>()});
    for (const char* a : mt["resets_settings"].as<JsonArrayConst>()) d.resetsSettings.push_back(a ? a : "");
  }
  err.clear();
  return true;
}

/** 'P0-10' / 'P0.10' -> register, using the drive's parameter rules. */
inline bool paramAddress(const DriveDef& d, const char* code, bool ram, bool forWrite, uint16_t& addr,
                         uint8_t* writeFn, bool persist, const char*& err) {
  static char msg[80];
  size_t n = code ? strlen(code) : 0;
  if (n < 4 || n > 6 || (code[2] != '-' && code[2] != '.')) {
    snprintf(msg, sizeof msg, "Bad parameter code. Use e.g. %c%c%c%s", d.rules[0].letter, '0', d.separator, "06");
    err = msg;
    return false;
  }
  for (const char* p = code + 3; *p; p++) if (!isdigit((unsigned char)*p)) { err = "Bad parameter index"; return false; }
  char letter = (char)toupper(code[0]);
  char g = (char)toupper(code[1]);
  int gv = isdigit((unsigned char)g) ? g - '0' : (g >= 'A' && g <= 'F' ? g - 'A' + 10 : -1);
  int idx = atoi(code + 3);
  if (gv < 0 || idx > 0xFF) { err = "Bad parameter code"; return false; }
  for (const ParamRule& r : d.rules) {
    if (r.letter != letter || gv < r.groupMin || gv > r.groupMax) continue;
    if (forWrite && r.readOnly) { err = "This parameter is read-only"; return false; }
    uint16_t base = (ram && r.ramBase >= 0) ? (uint16_t)r.ramBase : r.base;
    addr = uint16_t(base | gv << 8 | idx);
    if (writeFn) *writeFn = (persist && r.persistFn > 0) ? (uint8_t)r.persistFn : r.writeFn;
    return true;
  }
  size_t p = snprintf(msg, sizeof msg, "This drive's parameters are");
  for (const ParamRule& r : d.rules) {
    const char* hx = "0123456789ABCDEF";
    p += snprintf(msg + p, p < sizeof msg ? sizeof msg - p : 0, " %c%c..%c%c", r.letter, hx[r.groupMin], r.letter, hx[r.groupMax]);
  }
  err = msg;
  return false;
}

inline const char* lookup(const std::vector<CodeText>& t, uint16_t c) {
  for (const CodeText& x : t) if (x.code == c) return x.text.c_str();
  return nullptr;
}

// ---------------------------------------------------------------- the drive
struct Status {
  bool valid = false;
  std::vector<float> values;     // one per DriveDef::monitor entry
  std::vector<uint16_t> raw;
  const char* runStatus = "unknown";
  uint16_t faultCode = 0;
  const char* faultText = "No fault";
  const char* faultHint = nullptr;   // cause and fix from fault.hints, if the drive file has one
  const char* commError = nullptr;
  float maxFrequency = 0;
};

class Drive {
 public:
  Drive(ModbusMaster& m, const DriveDef& def, uint8_t unit)
      : mb(m), d(def), unit(unit), maxFreq(def.maxFreqFixed), maxFreqFixed(def.maxFreqFixed > 0) {
    mb.maxPerRead = def.maxPerRead;
    buildPollList();
  }

  ModbusMaster& mb;
  const DriveDef& d;
  bool commErrOff = false;  // the drive refused the optional communication-error register
  uint8_t unit;
  const char* lastError = nullptr;

  /** True after a jog command until the next non-jog command (stop, run, reset...). */
  bool jogging() const { return lastWasJog; }

  bool hasCommand(const char* name) const {
    for (const Named& c : d.commands) if (c.name == name) return true;
    return false;
  }

  Result command(const char* name) {
    for (const Named& c : d.commands) {
      if (c.name != name) continue;
      // Some drives (GK3000-2S) need JOG STOP to end a jog before the normal stop.
      if (d.jogStop >= 0 && lastWasJog && strcmp(name, "stop") == 0)
        mb.writeRegister(unit, d.controlReg, (uint16_t)d.jogStop);
      Result r = mb.writeRegister(unit, d.controlReg, c.value);
      if (r == OK) {
        bool fwd = !strcmp(name, "forward") || !strcmp(name, "jog_forward");
        bool rev = !strcmp(name, "reverse") || !strcmp(name, "jog_reverse");
        if (fwd) lastDir = 1;
        if (rev) lastDir = 2;
        lastWasJog = !strncmp(name, "jog_", 4);
      }
      return r;
    }
    lastError = "This drive has no such command";
    return ERR_ARG;
  }

  Result readMaxFrequency(bool refresh = false) {
    if (maxFreqFixed || (maxFreq > 0 && !refresh)) return OK;
    uint16_t addr; const char* err;
    if (!paramAddress(d, d.maxFreqParam.c_str(), false, false, addr, nullptr, false, err)) { lastError = err; return ERR_ARG; }
    uint16_t v;
    Result r = mb.readRegisters(unit, addr, 1, &v);
    if (r == OK) maxFreq = v * d.maxFreqScale;
    return r;
  }

  float maxFrequency() const { return maxFreq; }
  const char* maxFrequencyParam() const { return d.maxFreqParam.c_str(); }

  Result setFrequencyPct(float pct) {
    if (pct > 100) pct = 100;
    if (pct < -100) pct = -100;
    if (!d.freqPercent) {
      Result r = readMaxFrequency();
      if (r != OK) return r;
      if (maxFreq <= 0) { lastError = "Max frequency is 0 - check configuration"; return ERR_ARG; }
      return writeHz(pct * maxFreq / 100.0f);
    }
    return writeScaled(pct);
  }

  Result setFrequencyHz(float hz) {
    if (!d.freqPercent) {
      readMaxFrequency();  // best effort, only used to clamp
      return writeHz(hz);
    }
    Result r = readMaxFrequency();
    if (r != OK) return r;
    if (maxFreq <= 0) { lastError = "Max frequency is 0 - check configuration"; return ERR_ARG; }
    if (hz < 0) hz = -hz;
    if (hz > maxFreq) hz = maxFreq;
    // A percent step is coarser than 0.01 Hz (0.01 % of 60 Hz = 0.006 Hz) and the drive shows its
    // frequency cut to 0.01 Hz, so the nearest step can show as 4.99 for 5.00. Take the smallest
    // step at or above the request (within a hair, so exact values stay exact): never more than
    // one step high.
    double steps = 100.0 * hz / maxFreq / d.freqScale;
    long raw = (long)std::ceil(steps - 1e-3);
    if (raw > 32767) raw = 32767;
    return mb.writeRegister(unit, d.freqReg, (uint16_t)(int16_t)raw);
  }

  Result setDigitalOutputs(uint16_t mask) {
    if (d.doReg < 0) { lastError = "This drive has no Modbus-controlled outputs"; return ERR_ARG; }
    uint16_t keep = d.doBits.size() >= 16 ? 0xFFFF : uint16_t((1u << d.doBits.size()) - 1);
    return mb.writeRegister(unit, (uint16_t)d.doReg, mask & keep);
  }

  int doBitIndex(const char* name) const {
    for (size_t i = 0; i < d.doBits.size(); i++) if (d.doBits[i] == name) return (int)i;
    return -1;
  }

  /** channel: 1-based index into outputs.analog, or its name (e.g. "HDO"). */
  Result setAnalogOutput(int channel, float pct, const char* name = nullptr) {
    const AnalogOut* ao = nullptr;
    if (name && *name) {
      for (const AnalogOut& a : d.analogOuts) if (strcasecmp(a.name.c_str(), name) == 0) ao = &a;
    } else if (channel >= 1 && channel <= (int)d.analogOuts.size()) {
      ao = &d.analogOuts[channel - 1];
    }
    if (d.analogOuts.empty()) { lastError = "This drive has no Modbus-controlled analog outputs"; return ERR_ARG; }
    if (!ao) { lastError = "No such analog output"; return ERR_ARG; }
    if (pct < 0) pct = 0;
    if (pct > 100) pct = 100;
    return mb.writeRegister(unit, ao->reg, (uint16_t)(pct / 100.0f * ao->fullScale + 0.5f));
  }

  Result readStatus(Status& s) {
    Result r = pollRegisters();
    if (r != OK) return r;
    readMaxFrequency();
    s.values.assign(d.monitor.size(), 0.0f);
    s.raw.assign(d.monitor.size(), 0);
    for (size_t i = 0; i < d.monitor.size(); i++) {
      const MonitorDef& m = d.monitor[i];
      uint16_t v = cached(m.reg);
      s.raw[i] = v;
      s.values[i] = (m.isSigned ? (float)(int16_t)v : (float)v) * m.scale;
    }
    if (d.runType == RUN_BITS) {
      uint16_t st = cached(d.runReg);
      bool running = st & d.runMask, reverse = d.revMask && (st & d.revMask);
      s.runStatus = !running ? "stopped" : reverse ? "running_reverse" : "running_forward";
    } else if (d.runType == RUN_VALUES) {
      uint16_t st = cached(d.runReg);
      s.runStatus = contains(d.runFwd, st) ? "running_forward" : contains(d.runRev, st) ? "running_reverse"
                  : contains(d.runStop, st) ? "stopped" : "unknown";
    } else {
      int oi = d.monitorIndex("output_frequency");
      bool running = oi >= 0 && fabsf(s.values[oi]) > 0.0f;
      s.runStatus = !running ? "stopped" : lastDir == 1 ? "running_forward" : lastDir == 2 ? "running_reverse" : "running";
    }
    s.faultCode = cached(d.faultReg);
    const char* t = lookup(d.faults, s.faultCode);
    s.faultText = t ? t : (s.faultCode == 0 ? "No fault" : d.unknownFault.c_str());
    s.faultHint = s.faultCode ? lookup(d.faultHints, s.faultCode) : nullptr;
    s.commError = nullptr;
    if (d.commErrReg >= 0 && !commErrOff) {
      uint16_t ce = cached((uint16_t)d.commErrReg);
      if (ce) s.commError = lookup(d.commErrors, ce);
    }
    s.maxFrequency = maxFreq;
    s.valid = true;
    return OK;
  }

  Result readParam(const char* code, uint16_t& value) {
    uint16_t addr; const char* err;
    if (!paramAddress(d, code, false, false, addr, nullptr, false, err)) { lastError = err; return ERR_ARG; }
    return mb.readRegisters(unit, addr, 1, &value);
  }

  // persist=false writes to RAM where the drive has a separate RAM address or function code
  // (lost at power-off, no EEPROM wear).
  Result writeParam(const char* code, uint16_t value, bool persist) {
    uint16_t addr; const char* err; uint8_t fn = 6;
    if (!paramAddress(d, code, !persist, true, addr, &fn, persist, err)) { lastError = err; return ERR_ARG; }
    return mb.writeRegister(unit, addr, value, fn);
  }

  bool hasMaintenance() const { return d.initReg >= 0; }

  Result unlock(uint16_t password, bool& ok) {
    if (d.pwReg < 0) { lastError = "This drive file has no password register"; return ERR_ARG; }
    Result r = mb.writeRegister(unit, (uint16_t)d.pwReg, password);
    if (r != OK) return r;
    uint16_t v;
    ok = mb.readRegisters(unit, (uint16_t)d.pwReg, 1, &v) != OK || v == d.pwOk;
    return OK;
  }

  Result init(const char* action) {
    if (d.initReg < 0) { lastError = "Remote initialisation isn't available for this drive; use the keypad"; return ERR_ARG; }
    for (const Named& a : d.initActions) {
      if (a.name != action) continue;
      Result r = mb.writeRegister(unit, (uint16_t)d.initReg, a.value);
      for (const std::string& x : d.resetsSettings)
        if (r == OK && x == action && !maxFreqFixed) maxFreq = 0;
      return r;
    }
    lastError = "Unknown init action";
    return ERR_ARG;
  }

 private:
  struct PollReg { uint16_t reg; bool fast; };
  std::vector<PollReg> polls;            // every register the status needs, sorted, unique
  std::vector<uint16_t> cache;           // last value read for each entry of polls
  bool cacheFilled = false;
  size_t rotate = 0;

  static bool contains(const std::vector<uint16_t>& v, uint16_t x) {
    for (uint16_t y : v) if (y == x) return true;
    return false;
  }

  void addPoll(uint16_t reg, bool fast) {
    for (PollReg& p : polls) if (p.reg == reg) { p.fast = p.fast || fast; return; }
    polls.push_back({reg, fast});
  }

  void buildPollList() {
    addPoll(d.faultReg, true);
    if (d.runType != RUN_FROM_OUTPUT) addPoll(d.runReg, true);
    if (d.commErrReg >= 0) addPoll((uint16_t)d.commErrReg, true);
    for (const MonitorDef& m : d.monitor) addPoll(m.reg, m.fast || m.key == "output_frequency");
    for (size_t i = 1; i < polls.size(); i++)  // sort by register (small list)
      for (size_t j = i; j > 0 && polls[j - 1].reg > polls[j].reg; j--) { PollReg t = polls[j]; polls[j] = polls[j - 1]; polls[j - 1] = t; }
    cache.assign(polls.size(), 0);
  }

  void dropPoll(uint16_t reg) {
    for (size_t i = 0; i < polls.size(); i++)
      if (polls[i].reg == reg) { polls.erase(polls.begin() + i); cache.erase(cache.begin() + i); break; }
    cacheFilled = false;
  }

  uint16_t cached(uint16_t reg) const {
    for (size_t i = 0; i < polls.size(); i++) if (polls[i].reg == reg) return cache[i];
    return 0;
  }

  // Read every needed register in as few requests as possible: contiguous runs as blocks. On a
  // drive that only returns one register per request, read the fast ones every poll and one slow
  // one in turn, so a poll stays short.
  Result pollRegisters() {
    if (!mb.singleOnly || !cacheFilled) {
      size_t i = 0;
      while (i < polls.size()) {
        size_t j = i;
        while (j + 1 < polls.size() && polls[j + 1].reg == polls[j].reg + 1 && j + 1 - i < 32) j++;
        uint16_t n = uint16_t(j - i + 1);
        uint16_t buf[32];
        Result r = mb.readRegisters(unit, polls[i].reg, n, buf);
        if (r == ERR_EXCEPTION && d.commErrReg >= 0 && !commErrOff && (uint16_t)d.commErrReg >= polls[i].reg &&
            (uint16_t)d.commErrReg < polls[i].reg + n) {
          // The optional communication-error register is refused (GK3000: 8001H is only readable
          // with PC.05 = 0). Stop reading it rather than treat the drive as offline.
          dropPoll((uint16_t)d.commErrReg);
          commErrOff = true;
          return pollRegisters();
        }
        if (r != OK) return r;
        for (uint16_t k = 0; k < n; k++) cache[i + k] = buf[k];
        i = j + 1;
        if (mb.singleOnly) {  // switched part-way: the rest one at a time
          for (; i < polls.size(); i++) {
            Result r2 = mb.readRegisters(unit, polls[i].reg, 1, &cache[i]);
            if (r2 != OK) return r2;
          }
        }
      }
      cacheFilled = true;
      return OK;
    }
    std::vector<size_t> slow;
    for (size_t i = 0; i < polls.size(); i++) {
      if (!polls[i].fast) { slow.push_back(i); continue; }
      Result r = mb.readRegisters(unit, polls[i].reg, 1, &cache[i]);
      if (r != OK) return r;
    }
    if (!slow.empty()) {
      size_t i = slow[rotate++ % slow.size()];
      Result r = mb.readRegisters(unit, polls[i].reg, 1, &cache[i]);
      if (r != OK) return r;
    }
    return OK;
  }

  Result writeHz(float hz) {
    if (hz < 0) hz = -hz;  // direction comes from FWD/REV, not the sign
    if (maxFreq > 0 && hz > maxFreq) hz = maxFreq;
    return writeScaled(hz);
  }

  Result writeScaled(float v) {
    if (!d.freqSigned && v < 0) v = -v;
    long raw = lroundf(v / d.freqScale);
    if (d.freqSigned) {
      if (raw > 32767) raw = 32767;
      if (raw < -32768) raw = -32768;
      return mb.writeRegister(unit, d.freqReg, (uint16_t)(int16_t)raw);
    }
    if (raw > 65535) raw = 65535;
    return mb.writeRegister(unit, d.freqReg, (uint16_t)raw);
  }

  float maxFreq;
  bool maxFreqFixed;
  int lastDir = 0;  // drives without a run-status register
  bool lastWasJog = false;
};

}  // namespace vfd
