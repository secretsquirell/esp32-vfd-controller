// Host-side test of vfd_core.h: loads each drive definition in drives/ and runs it against a
// simulated drive built from the same file.
// Build & run (from esp32-firmware/test):  make test   (or see the Makefile for the g++ line)
#include <cassert>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <map>
#include <sstream>
#include <vector>
#include "vfd_core.h"

using namespace vfd;

static std::string readFile(const std::string& path) {
  std::ifstream f(path);
  if (!f) { printf("cannot open %s\n", path.c_str()); exit(1); }
  std::stringstream ss;
  ss << f.rdbuf();
  return ss.str();
}

static uint16_t addrOf(const DriveDef& d, const char* code, bool ram = false) {
  uint16_t a; const char* e;
  bool ok = paramAddress(d, code, ram, false, a, nullptr, false, e);
  assert(ok);
  return a;
}

// A drive simulated from its own definition: registers, commands, run status, output frequency.
struct SimDrive : RtuPort {
  const DriveDef& d;
  std::map<uint16_t, uint16_t> regs;
  std::vector<uint8_t> rx;
  std::vector<std::pair<uint8_t, uint16_t>> writes;  // (func, addr)
  std::vector<uint16_t> ctrl;                        // control values written, in order
  int state = 0;                                     // 0 stopped, 1 forward, 2 reverse
  bool dropNext = false;
  bool oneRegOnly = false;                           // answer block reads with the first register only
  int junk = 0;                                      // put a noise byte (FB) before the next n replies,
  std::vector<uint8_t> later;                        // with the reply itself arriving in a later read

  explicit SimDrive(const DriveDef& def) : d(def) {
    if (!d.maxFreqParam.empty()) regs[addrOf(d, d.maxFreqParam.c_str())] = uint16_t(50.0f / d.maxFreqScale + 0.5f);  // 50 Hz
    for (const MonitorDef& m : d.monitor) regs[m.reg] = 0;
    regs[d.faultReg] = 0;
    if (d.commErrReg >= 0) regs[(uint16_t)d.commErrReg] = 0;
    if (d.runType != RUN_FROM_OUTPUT) regs[d.runReg] = 0;
  }
  void flushInput() override { rx.clear(); }
  void delayMs(uint32_t) override {}
  size_t read(uint8_t* buf, size_t len, uint32_t) override {
    if (rx.empty() && !later.empty()) { rx = later; later.clear(); }
    size_t n = rx.size() < len ? rx.size() : len;
    for (size_t i = 0; i < n; i++) buf[i] = rx[i];
    rx.erase(rx.begin(), rx.begin() + n);
    return n;
  }
  void reply(std::vector<uint8_t> f) {
    uint16_t c = crc16(f.data(), f.size());
    f.push_back(c & 0xFF); f.push_back(c >> 8);
    rx = f;
    if (junk > 0) { junk--; later = rx; rx = {0xFB}; }
  }
  float maxHz() { return regs[addrOf(d, d.maxFreqParam.c_str())] * d.maxFreqScale; }
  void refresh() {
    float hz = 0;
    if (state) {
      int16_t raw = d.freqSigned ? (int16_t)regs[d.freqReg] : 0;
      hz = d.freqPercent ? std::fabs(raw * d.freqScale) * maxHz() / 100.0f : regs[d.freqReg] * d.freqScale;
    }
    const MonitorDef& of = d.monitor[d.monitorIndex("output_frequency")];
    regs[of.reg] = uint16_t(hz / of.scale + 0.5f);
    if (d.runType == RUN_BITS) regs[d.runReg] = (state ? d.runMask : 0) | (state == 2 ? d.revMask : 0);
    if (d.runType == RUN_VALUES) regs[d.runReg] = state == 1 ? d.runFwd[0] : state == 2 ? d.runRev[0] : d.runStop[0];
  }
  void write(const uint8_t* f, size_t n) override {
    assert(crc16(f, n - 2) == uint16_t(f[n - 2] | f[n - 1] << 8));
    if (dropNext) { dropNext = false; return; }  // simulate a lost frame
    uint8_t unit = f[0], fn = f[1];
    uint16_t a = f[2] << 8 | f[3], v = f[4] << 8 | f[5];
    if (fn == 0x03) {
      refresh();
      if (oneRegOnly) v = 1;
      std::vector<uint8_t> r = {unit, fn, uint8_t(2 * v)};
      for (uint16_t i = 0; i < v; i++) {
        auto it = regs.find(a + i);
        if (it == regs.end()) { reply({unit, uint8_t(fn | 0x80), 0x02}); return; }
        r.push_back(it->second >> 8); r.push_back(it->second & 0xFF);
      }
      reply(r);
    } else if (fn == 0x06 || fn == 0x07) {
      writes.push_back({fn, a});
      if (a == d.controlReg) {
        ctrl.push_back(v);
        for (const Named& c : d.commands) {
          if (c.value != v) continue;
          if (c.name == "forward" || c.name == "jog_forward") state = 1;
          if (c.name == "reverse" || c.name == "jog_reverse") state = 2;
          if (c.name == "stop" || c.name == "coast_stop") state = 0;
          if (c.name == "fault_reset") regs[d.faultReg] = 0;
        }
      }
      regs[a] = v;
      reply(std::vector<uint8_t>(f, f + 6));
    } else {
      reply({unit, uint8_t(fn | 0x80), 0x01});
    }
  }
};

static int passed = 0;
#define CHECK(cond, msg) do { if (!(cond)) { printf("  FAIL - %s\n", msg); return 1; } printf("  ok - %s\n", msg); passed++; } while (0)

static bool load(const std::string& dir, const char* id, std::string& json, DriveDef& def) {
  json = readFile(dir + "/" + id + ".json");
  std::string err;
  if (!loadDefinition(json.c_str(), def, err)) { printf("  FAIL - %s: %s\n", id, err.c_str()); return false; }
  return true;
}

// Checks every drive file must pass.
int common(const char* id, const DriveDef& def) {
  printf("\n== %s: common checks ==\n", id);
  SimDrive sim(def);
  ModbusMaster mb(sim, 100, 2, 0);
  Drive d(mb, def, 1);
  CHECK(d.setFrequencyHz(30) == OK, "set 30 Hz");
  CHECK(d.command("forward") == OK, "forward accepted");
  Status s;
  CHECK(d.readStatus(s) == OK, "status read");
  CHECK(strcmp(s.runStatus, "running_forward") == 0, "run status running_forward");
  CHECK(std::fabs(s.values[def.monitorIndex("output_frequency")] - 30.0f) < 0.05f, "output frequency 30 Hz");
  CHECK(std::fabs(s.maxFrequency - 50.0f) < 0.01f, "max frequency 50 Hz (read from the drive)");
  CHECK(d.command("reverse") == OK && d.readStatus(s) == OK && strcmp(s.runStatus, "running_reverse") == 0, "reverse");
  CHECK(d.command("stop") == OK && d.readStatus(s) == OK && strcmp(s.runStatus, "stopped") == 0, "stop");
  CHECK(d.command("bogus") == ERR_ARG, "unknown command rejected");
  sim.dropNext = true;
  CHECK(d.command("stop") == OK, "lost frame is retried");
  uint16_t v;
  CHECK(d.readParam("Z0.01", v) == ERR_ARG, "code outside the rules rejected");
  return 0;
}

int runStandardOrCt(const char* id, const DriveDef& def) {
  bool ct = !strcmp(id, "gk3000_ct");
  printf("\n== %s ==\n", id);
  SimDrive sim(def);
  ModbusMaster mb(sim, 100, 2, 0);
  Drive d(mb, def, 1);
  CHECK(d.setFrequencyHz(30) == OK && sim.regs[def.freqReg] == 6000, "30 Hz of 50 Hz max -> 6000 (0.01 %)");
  CHECK(d.setFrequencyPct(-25) == OK && sim.regs[def.freqReg] == uint16_t(int16_t(-2500)), "negative setpoint is two's complement");
  CHECK(d.command("forward") == OK && sim.ctrl.back() == 1, "forward writes 1");
  int bit = d.doBitIndex("RELAY1");
  CHECK(bit == 2 && d.setDigitalOutputs(1u << bit) == OK && sim.regs[(uint16_t)def.doReg] == 4, "RELAY1 -> bit2");
  CHECK(d.setAnalogOutput(1, 50) == OK && sim.regs[def.analogOuts[0].reg] == 0x4000, "AO1 50% -> 4000H");
  CHECK(d.setAnalogOutput(0, 100, "hdo") == OK && sim.regs[def.analogOuts[2].reg] == 0x7FFF, "HDO 100% -> 7FFFH");
  const char* code = ct ? "P0-17" : "P0.17";
  CHECK(d.writeParam(code, 100, false) == OK, "RAM write accepted");
  if (ct) CHECK(sim.writes.back() == std::make_pair(uint8_t(6), uint16_t(0x0011)), "CT RAM write -> 0011H");
  else CHECK(sim.writes.back() == std::make_pair(uint8_t(6), uint16_t(0xF011)), "standard RAM write -> func 06 @ F011H");
  d.writeParam(code, 100, true);
  if (ct) CHECK(sim.writes.back() == std::make_pair(uint8_t(6), uint16_t(0xF011)), "CT EEPROM write -> F011H");
  else CHECK(sim.writes.back() == std::make_pair(uint8_t(7), uint16_t(0xF011)), "standard EEPROM write -> func 07 @ F011H");
  uint16_t v = 0;
  CHECK(d.readParam(code, v) == OK && v == 100, "read back parameter");
  sim.regs[def.faultReg] = ct ? 0x0A : 0x09;
  Status s;
  d.readStatus(s);
  CHECK(s.faultCode != 0 && strstr(s.faultText, "overload"), "fault decoded");
  CHECK(d.command("fault_reset") == OK && sim.ctrl.back() == 7, "fault reset writes 7");
  CHECK(d.readParam(ct ? "U0-99" : "P0.99", v) == ERR_EXCEPTION && mb.lastException == 2, "unknown register -> exception 02");
  if (ct) {
    CHECK(d.writeParam("U0-11", 1, true) == ERR_ARG, "U0 is read-only");
    CHECK(d.init("clear_records") == OK && sim.regs[0x1F01] == 2, "CT init clear_records -> 1F01H=2");
  } else {
    CHECK(d.init("factory_reset") == ERR_ARG, "standard has no remote init");
  }
  return 0;
}

int runSP(const DriveDef& def) {
  printf("\n== gk3000_sp ==\n");
  SimDrive sim(def);
  sim.regs[0x0006] = 6000;  // P0.06 = 60.00 Hz
  sim.regs[0x0A02] = 100;
  ModbusMaster mb(sim, 100, 2, 0);
  Drive d(mb, def, 1);
  CHECK(d.setFrequencyHz(42.5f) == OK && sim.regs[0x2001] == 4250, "42.5 Hz -> 2001H = 4250 (0.01 Hz)");
  CHECK(d.setFrequencyHz(75) == OK && sim.regs[0x2001] == 6000, "clamped to P0.06 = 60 Hz");
  CHECK(d.setFrequencyPct(50) == OK && sim.regs[0x2001] == 3000, "50 % of 60 Hz -> 3000");
  CHECK(d.command("forward") == OK && sim.ctrl.back() == 2, "forward -> 2000H = 2 (FWD)");
  sim.regs[0x2104] = 52; sim.regs[0x2105] = 311; sim.regs[0x2107] = 870;
  Status s;
  CHECK(d.readStatus(s) == OK && strcmp(s.runStatus, "running_forward") == 0, "status bits -> running_forward");
  CHECK(std::fabs(s.values[def.monitorIndex("output_frequency")] - 30.0f) < 0.01f &&
        std::fabs(s.values[def.monitorIndex("output_current")] - 5.2f) < 0.01f, "output 30.00 Hz, 5.2 A");
  CHECK(s.values[def.monitorIndex("bus_voltage")] == 311 && s.values[def.monitorIndex("running_speed")] == 870 &&
        std::fabs(s.maxFrequency - 60) < 0.01f, "bus 311 V, 870 rpm, max 60 Hz");
  CHECK(d.command("reverse") == OK && sim.ctrl.back() == 3 && d.readStatus(s) == OK &&
        strcmp(s.runStatus, "running_reverse") == 0, "reverse -> 3, status reverse");
  CHECK(d.command("stop") == OK && sim.ctrl.back() == 7, "stop -> 7 (decelerate)");
  CHECK(d.command("jog_forward") == OK && sim.ctrl.back() == 5, "jog forward -> 5");
  size_t n = sim.ctrl.size();
  CHECK(d.command("stop") == OK && sim.ctrl.size() == n + 2 && sim.ctrl[n] == 9 && sim.ctrl[n + 1] == 7,
        "stop after jog -> 9 (JOG STOP) then 7");
  CHECK(d.command("coast_stop") == OK && sim.ctrl.back() == 8, "coast stop -> 8");
  sim.junk = 1;
  CHECK(d.command("forward") == OK && sim.ctrl.back() == 2 && mb.junkCount == 1, "noise byte before the reply: skipped");
  sim.junk = 3;
  CHECK(d.readStatus(s) == OK && strcmp(s.runStatus, "running_forward") == 0, "status reads with noise bytes in front");
  CHECK(d.command("coast_stop") == OK, "coast stop again");
  sim.regs[0x2100] = 9;
  CHECK(d.readStatus(s) == OK && s.faultCode == 9 && strcmp(s.faultText, "E-09") == 0, "fault 9 -> E-09");
  CHECK(d.command("fault_reset") == OK && sim.ctrl.back() == 10, "fault reset -> 0AH");
  uint16_t v = 0;
  CHECK(d.writeParam("P3.11", 10, true) == OK && sim.regs[0x030B] == 10, "P3.11 -> 030BH");
  CHECK(d.readParam("PA.02", v) == OK, "PA.02 -> 0A02H readable");
  CHECK(d.setDigitalOutputs(1) == ERR_ARG && d.setAnalogOutput(1, 50) == ERR_ARG, "no DO/AO registers -> rejected");

  printf("\n== gk3000_sp, drive that returns one register per read ==\n");
  SimDrive one(def);
  one.oneRegOnly = true;
  one.regs[0x0006] = 6000;
  ModbusMaster mb1(one, 100, 2, 0);
  Drive d1(mb1, def, 1);
  one.regs[0x2001] = 3000; one.state = 1; one.regs[0x2104] = 41; one.regs[0x2105] = 320;
  CHECK(d1.readStatus(s) == OK && mb1.singleOnly, "short reply detected -> one register per request");
  CHECK(std::fabs(s.values[def.monitorIndex("output_frequency")] - 30.0f) < 0.01f &&
        std::fabs(s.values[def.monitorIndex("output_current")] - 4.1f) < 0.01f &&
        s.values[def.monitorIndex("bus_voltage")] == 320, "values correct after the switch");
  one.regs[0x2104] = 55; one.state = 0;
  CHECK(d1.readStatus(s) == OK && std::fabs(s.values[def.monitorIndex("output_current")] - 5.5f) < 0.01f &&
        strcmp(s.runStatus, "stopped") == 0, "next poll reads the changing values one by one");
  return 0;
}

// A drive that refuses an optional communication-error register next to the fault register
// (GK3000 8001H with PC.05 = 1) must still be read, not reported offline.
int commErrRefused(const DriveDef& base) {
  printf("\n== refused communication-error register ==\n");
  DriveDef def = base;
  def.commErrReg = def.faultReg + 1;
  SimDrive sim(def);
  sim.regs.erase((uint16_t)def.commErrReg);
  ModbusMaster mb(sim, 100, 2, 0);
  Drive d(mb, def, 1);
  Status s;
  CHECK(d.readStatus(s) == OK, "status read although the drive refuses the comm-error register");
  CHECK(d.setFrequencyHz(20) == OK && d.command("forward") == OK && d.readStatus(s) == OK &&
        std::fabs(s.values[def.monitorIndex("output_frequency")] - 20.0f) < 0.05f, "and the drive still runs");
  return 0;
}

// Percent setpoints: the drive shows its frequency cut to 0.01 Hz, so 5 Hz must not land on the
// step just below (833 = 4.998 Hz shows as 4.99 at a 60 Hz maximum).
int percentSteps(const DriveDef& def) {
  printf("\n== percent setpoint steps ==\n");
  SimDrive sim(def);
  sim.regs[addrOf(def, def.maxFreqParam.c_str())] = 6000;  // 60.00 Hz
  ModbusMaster mb(sim, 100, 2, 0);
  Drive d(mb, def, 1);
  CHECK(d.setFrequencyHz(5) == OK && sim.regs[def.freqReg] == 834, "5 Hz -> 834 (5.004 Hz, shows 5.00)");
  CHECK(d.setFrequencyHz(7) == OK && sim.regs[def.freqReg] == 1167, "7 Hz -> 1167");
  CHECK(d.setFrequencyHz(30) == OK && sim.regs[def.freqReg] == 5000, "30 Hz exact -> 5000");
  CHECK(d.setFrequencyHz(60) == OK && sim.regs[def.freqReg] == 10000, "60 Hz -> 10000");
  CHECK(d.setFrequencyHz(0) == OK && sim.regs[def.freqReg] == 0, "0 Hz -> 0");
  return 0;
}

// Fault hints: the cause and fix from fault.hints follows the fault code, and is absent with no fault.
int faultHints(const DriveDef& def) {
  printf("\n== fault hints ==\n");
  SimDrive sim(def);
  ModbusMaster mb(sim, 100, 2, 0);
  Drive d(mb, def, 1);
  Status s;
  sim.regs[def.faultReg] = 13;
  CHECK(d.readStatus(s) == OK && s.faultHint && strstr(s.faultHint, "E-stop"), "E-13 has its hint");
  sim.regs[def.faultReg] = 0;
  CHECK(d.readStatus(s) == OK && s.faultHint == nullptr, "no hint without a fault");
  return 0;
}

int main(int argc, char** argv) {
  std::string dir = argc > 1 ? argv[1] : "../../drives";
  assert(crc16((const uint8_t*)"\x01\x03\x00\x00\x00\x01", 6) == 0x0A84);
  std::string jsp, jstd, jct;
  DriveDef sp, std_, ct;
  if (!load(dir, "gk3000_sp", jsp, sp) || !load(dir, "gk3000_standard", jstd, std_) || !load(dir, "gk3000_ct", jct, ct)) return 1;
  assert(addrOf(ct, "P0-16") == 0xF010);
  assert(addrOf(ct, "P0-16", true) == 0x0010);
  assert(addrOf(ct, "AC-08") == 0xAC08);
  assert(addrOf(ct, "AC-08", true) == 0x4C08);
  assert(addrOf(ct, "U0-11") == 0x700B);
  assert(addrOf(std_, "P6.10") == 0xF60A);
  assert(addrOf(std_, "PB.16") == 0xFB10);
  assert(addrOf(std_, "PC.02") == 0xFC02);   // comms group (manual: groups P0-PF map to F0-FF)
  assert(addrOf(sp, "P0.06") == 0x0006);
  assert(addrOf(sp, "P3.09") == 0x0309);
  assert(addrOf(sp, "PA.01") == 0x0A01);
  printf("CRC and address rules match the manual examples\n");
  if (common("gk3000_sp", sp) || common("gk3000_standard", std_) || common("gk3000_ct", ct)) return 1;
  if (runStandardOrCt("gk3000_standard", std_) || runStandardOrCt("gk3000_ct", ct) || runSP(sp)) return 1;
  if (commErrRefused(std_) || percentSteps(std_) || faultHints(std_)) return 1;
  printf("\nALL %d CHECKS PASSED\n", passed);
  return 0;
}
