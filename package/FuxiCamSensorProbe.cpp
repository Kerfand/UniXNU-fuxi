// SPDX-License-Identifier: BSD-2-Clause-Patent
// Xiaomi 13 (fuxi, SM8550) camera sensors: power-up, I2C identification, power-down. fuxi round 342.
//
// Rewritten after scyx2611/fuxi-ios (MIT) xnu/fuxi-camera/fuxi_camera.c + fuxi_camera_proto.h, which runs these four sensors
// on the real phone. Pins, rails and voltages are that driver's (taken there from the phone's live device tree):
//   wide   IMX800  (0x10)  mclk 102 reset 118 avdd 69 avdd2 66 i2c 112/113  rails bobb2 ldom4 ldom7 ldom2 ldoc2
//   front  OV32C   (0x10, AON 0x18) mclk 104 reset 120          i2c 208/209  rails ldom3 ldom5 ldom1
//   ultra  OV13B10 (0x36)  mclk 101 reset 117 avdd 91          i2c 110/111  rails bobb2 ldoc1 ldoc2
//   tele   S5K3K1  (0x2d)  mclk 103 reset 119 avdd 57          i2c 114/115  rails bobb1 bobb2 ldob14 ldoc2 ldob16 ldob11
// I2C is done by hand on the TLMM pins (open drain through the pin's pull-up), so no CCI clocks are needed to identify.
// The r33x probe (WL2866D on hub I2C, 12 rails voted at once with guessed voltages) reset the phone and found nothing.
// Rails are voted one at a time; shared rails (bob, ldob14, ldob16, ldoc2) are never switched off again.
#include <IOKit/IOLib.h>
#include <IOKit/IODeviceMemory.h>
#include <kern/thread.h>
#include <pexpert/pexpert.h>

extern "C" int fuxi_cam_rail(const char *name, uint32_t mv, uint32_t mode, int on);   // AudioProbe.cpp

namespace {
constexpr uint64_t kGccWindow = 0x124000ULL;   // GCC 0x100000 + 0x24000
constexpr uint32_t kGccCamAhb = 0x2004u, kGccCamXo = 0x2028u;
constexpr uint64_t kTlmmBase = 0x0f100000ULL;
constexpr uint64_t kCamCcBase = 0x0ade0000ULL;
constexpr uint32_t kTitanGdscr = 0x14058u, kGdscClk = 0x1419cu;
constexpr uint32_t kHpm = 7, kBobAuto = 6;
constexpr unsigned kNone = 0xffffu;

struct Rail {const char *name; uint32_t mv, mode; bool shared;};
struct Sensor {
    const char *name; uint8_t slave, aon; unsigned mclk, reset, avdd, avdd2, sda, scl, mclkMa; uint32_t mclkRcg, mclkCbcr;
    uint16_t idReg; uint8_t idBytes; unsigned rails; Rail rail[6];
};
const Sensor kSensors[4] = {
    {"wide-imx800", 0x10, 0, 102, 118, 69, 66, 112, 113, 6, 0x15260u, 0x1538cu, 0x0016, 2, 5,
     {{"bobb2", 3104, kBobAuto, true}, {"ldom4", 3104, kHpm, false}, {"ldom7", 3104, kHpm, false}, {"ldom2", 1104, kHpm, false},
      {"ldoc2", 1800, kHpm, true}}},
    {"front-ov32c", 0x10, 0x18, 104, 120, kNone, kNone, 208, 209, 4, 0x154c0u, 0x155ecu, 0x300a, 3, 3,
     {{"ldom3", 2800, kHpm, false}, {"ldom5", 1800, kHpm, false}, {"ldom1", 1104, kHpm, false}}},
    {"ultra-ov13b10", 0x36, 0, 101, 117, 91, kNone, 110, 111, 6, 0x15130u, 0x1525cu, 0x300a, 3, 3,
     {{"bobb2", 3104, kBobAuto, true}, {"ldoc1", 1200, kHpm, false}, {"ldoc2", 1800, kHpm, true}}},
    {"tele-s5k3k1", 0x2d, 0, 103, 119, 57, kNone, 114, 115, 6, 0x15390u, 0x154bcu, 0x0000, 2, 6,
     {{"bobb1", 3600, kBobAuto, true}, {"bobb2", 3104, kBobAuto, true}, {"ldob14", 3104, kHpm, true}, {"ldoc2", 1800, kHpm, true},
      {"ldob16", 3104, kHpm, true}, {"ldob11", 1056, kHpm, false}}},
};

struct Region {IOMemoryMap *map = nullptr; uintptr_t va = 0;};
bool mapRegion(uint64_t pa, uint64_t bytes, Region &r) {
    IODeviceMemory *d = IODeviceMemory::withRange(pa, bytes);
    r.map = d ? d->map(kIOMapAnywhere | kIOMapInhibitCache) : nullptr;
    OSSafeReleaseNULL(d);
    r.va = r.map ? r.map->getVirtualAddress() : 0;
    return r.va != 0;
}
void unmapRegion(Region &r) {OSSafeReleaseNULL(r.map); r.va = 0;}
inline uint32_t rd32(uintptr_t b, uint32_t o) {uint32_t v = *reinterpret_cast<volatile uint32_t *>(b + o); __asm__ volatile("dsb ld" ::: "memory"); return v;}
inline void wr32(uintptr_t b, uint32_t o, uint32_t v) {__asm__ volatile("dsb st" ::: "memory"); *reinterpret_cast<volatile uint32_t *>(b + o) = v; __asm__ volatile("dsb st" ::: "memory");}
bool waitBits(uintptr_t b, uint32_t o, uint32_t mask, uint32_t want, unsigned us) {
    for (unsigned t = 0; t < us; t += 10) {if ((rd32(b, o) & mask) == want) return true; IODelay(10);}
    return (rd32(b, o) & mask) == want;
}

// TLMM: CTL +0 (pull [1:0], func [5:2], drive [8:6], OE 9, eGPIO present 11 / enable 12), IO +4 (IN 0, OUT 1).
uintptr_t gTlmm;
uint32_t ctlOf(unsigned g) {return rd32(gTlmm, g * 0x1000u);}
uint32_t pinCtl(uint32_t found, unsigned func, unsigned ma, unsigned pull, bool out) {
    const uint32_t egpio = (found & (1u << 11)) ? (1u << 11) | (1u << 12) : 0u;
    return egpio | (out ? 1u << 9 : 0u) | (((ma / 2u - 1u) & 7u) << 6) | (func & 0xfu) << 2 | (pull & 3u);
}
void pinOut(unsigned g, bool high) {
    wr32(gTlmm, g * 0x1000u + 4, high ? 2u : 0u);
    wr32(gTlmm, g * 0x1000u, pinCtl(ctlOf(g), 0, 2, 0, true));
}
// I2C line: released = input with pull-up, low = output 0.
void line(unsigned g, bool high) {wr32(gTlmm, g * 0x1000u, pinCtl(ctlOf(g), 0, 2, 3, !high));}
bool level(unsigned g) {return rd32(gTlmm, g * 0x1000u + 4) & 1u;}

struct Bus {unsigned sda, scl; unsigned stuck;};
void half() {IODelay(5);}
bool sclHigh(Bus &b) {line(b.scl, true); for (unsigned w = 0; !level(b.scl); ++w) {if (w > 200) {b.stuck++; return false;} half();} return true;}
void start(Bus &b) {line(b.sda, true); sclHigh(b); half(); line(b.sda, false); half(); line(b.scl, false); half();}
void stop(Bus &b) {line(b.sda, false); half(); sclHigh(b); half(); line(b.sda, true); half();}
int bit(Bus &b, int out) {line(b.sda, out); half(); if (!sclHigh(b)) return -1; half(); const int in = level(b.sda); line(b.scl, false); return in;}
int writeByte(Bus &b, uint8_t v) {for (int i = 7; i >= 0; --i) if (bit(b, (v >> i) & 1) < 0) return -1; const int a = bit(b, 1); return a < 0 ? -1 : !a;}
int readByte(Bus &b, bool more) {unsigned v = 0; for (int i = 0; i < 8; ++i) {const int x = bit(b, 1); if (x < 0) return -1; v = v << 1 | (unsigned)x;} return bit(b, !more) < 0 ? -1 : (int)v;}
bool idle(Bus &b) {line(b.sda, true); line(b.scl, true); half(); return level(b.sda) && level(b.scl);}
// Probe by address-only write (the EEPROM range 0x50-0x5f is never probed).
bool ack(Bus &b, uint8_t a) {if (!idle(b)) return false; start(b); const int r = writeByte(b, (uint8_t)(a << 1)); stop(b); return r == 1;}
bool read16(Bus &b, uint8_t a, uint16_t reg, uint8_t *in, unsigned n) {
    if (!idle(b)) return false;
    start(b);
    bool ok = writeByte(b, (uint8_t)(a << 1)) == 1 && writeByte(b, (uint8_t)(reg >> 8)) == 1 && writeByte(b, (uint8_t)reg) == 1;
    if (ok) {start(b); ok = writeByte(b, (uint8_t)(a << 1 | 1)) == 1;}
    for (unsigned i = 0; ok && i < n; ++i) {const int v = readByte(b, i + 1 < n); if (v < 0) ok = false; else in[i] = (uint8_t)v;}
    stop(b);
    return ok;
}
bool write16(Bus &b, uint8_t a, uint16_t reg, uint8_t v) {
    if (!idle(b)) return false;
    start(b);
    const bool ok = writeByte(b, (uint8_t)(a << 1)) == 1 && writeByte(b, (uint8_t)(reg >> 8)) == 1 && writeByte(b, (uint8_t)reg) == 1 &&
        writeByte(b, v) == 1;
    stop(b);
    return ok;
}

bool branchOn(uintptr_t base, uint32_t o) {
    const uint32_t v = rd32(base, o);
    if ((v & 2u) ? (v & 1u) : !(v & (1u << 31))) return true;   // hw-gated branches only need ENABLE
    wr32(base, o, v | 1u);
    return (rd32(base, o) & 2u) ? true : waitBits(base, o, 1u << 31, 0, 2000);
}

void probeOne(const Sensor &s, uintptr_t gcc, uintptr_t camcc) {
    const uint32_t saved[6] = {ctlOf(s.mclk), ctlOf(s.reset), ctlOf(s.sda), ctlOf(s.scl),
                               s.avdd != kNone ? ctlOf(s.avdd) : 0, s.avdd2 != kNone ? ctlOf(s.avdd2) : 0};
    int rc[6] = {9, 9, 9, 9, 9, 9};
    pinOut(s.reset, false);
    IOSleep(1);
    bool railsOk = true;
    for (unsigned i = 0; i < s.rails && railsOk; ++i) {
        IOLog("[fuxi-cam] %s rail %s %u mV\n", s.name, s.rail[i].name, s.rail[i].mv);
        IOSleep(30);   // let the line reach the host before the vote, so a reset shows which rail did it
        rc[i] = fuxi_cam_rail(s.rail[i].name, s.rail[i].mv, s.rail[i].mode, 1);
        railsOk = rc[i] == 0;
        IOSleep(2);
    }
    if (railsOk) {
        if (s.avdd != kNone) pinOut(s.avdd, true);
        if (s.avdd2 != kNone) pinOut(s.avdd2, true);
        IOSleep(2);
    }
    const bool clk = railsOk && branchOn(gcc, kGccCamAhb) && branchOn(gcc, kGccCamXo) && branchOn(camcc, kGdscClk);
    bool gdsc = false, mclk = false;
    uint32_t gdscFound = 0;
    if (clk) {
        gdscFound = rd32(camcc, kTitanGdscr);
        wr32(camcc, kTitanGdscr, gdscFound & ~1u);
        gdsc = waitBits(camcc, kTitanGdscr + 4, 1u << 16, 1u << 16, 100000);
        if (gdsc) wr32(camcc, kTitanGdscr, rd32(camcc, kTitanGdscr) | (1u << 11));
    }
    const uint32_t cfg = gdsc ? rd32(camcc, s.mclkRcg + 4) : 0;
    if (gdsc) {
        wr32(camcc, s.mclkRcg + 4, (cfg & ~0x371fu) | 1u);   // XO 19.2 MHz, divider 1
        wr32(camcc, s.mclkRcg, rd32(camcc, s.mclkRcg) | 1u);
        mclk = waitBits(camcc, s.mclkRcg, 1u, 0, 10000);
        if (mclk) {wr32(camcc, s.mclkCbcr, rd32(camcc, s.mclkCbcr) | 1u); mclk = waitBits(camcc, s.mclkCbcr, 1u << 31, 0, 10000);}
        wr32(gTlmm, s.mclk * 0x1000u, pinCtl(saved[0], 1, s.mclkMa, 0, false));
        IOSleep(4);
        pinOut(s.reset, true);
        IOSleep(20);
    }
    // Identify: the documented slave, then its chip ID register.
    Bus b = {s.sda, s.scl, 0};
    wr32(gTlmm, s.sda * 0x1000u + 4, 0);
    wr32(gTlmm, s.scl * 0x1000u + 4, 0);
    line(s.sda, true); line(s.scl, true); IODelay(50);
    const bool busIdle = mclk && idle(b);
    bool aonWoken = false;
    bool hit = busIdle && ack(b, s.slave);
    if (busIdle && !hit && s.aon && ack(b, s.aon)) {   // OV32C sits behind its always-on core until woken
        aonWoken = write16(b, s.aon, 0x1000, 0x00) && write16(b, s.aon, 0x1001, 0x04);
        IOSleep(5);
        hit = ack(b, s.slave);
    }
    uint8_t id[3] = {0, 0, 0};
    const bool idOk = hit && read16(b, s.slave, s.idReg, id, s.idBytes);
    char acks[48] = "";
    if (busIdle && !hit) {   // nothing at the documented address: list who answers (bounded, one line)
        unsigned at = 0;
        for (unsigned a = 0x08; a <= 0x77 && at + 6 < sizeof acks; ++a)
            if ((a < 0x50 || a > 0x5f) && ack(b, (uint8_t)a)) at += (unsigned)snprintf(acks + at, sizeof acks - at, " %02x", a);
    }
    IOLog("[fuxi-cam] %s rails %d%d%d%d%d%d clk %d gdsc %d(%x) mclk %d idle %d aon %d slave %02x ack %d id %d=%02x%02x%02x stuck %u%s%s\n",
          s.name, rc[0], rc[1], rc[2], rc[3], rc[4], rc[5], clk, gdsc, gdscFound, mclk, busIdle, aonWoken, s.slave, hit, idOk,
          id[0], id[1], id[2], b.stuck, acks[0] ? " acks" : "", acks);
    // Power down in reverse; the titan GDSC goes back to how it was found.
    pinOut(s.reset, false);
    IOSleep(1);
    if (mclk) wr32(camcc, s.mclkCbcr, rd32(camcc, s.mclkCbcr) & ~1u);
    if (gdsc) {wr32(camcc, s.mclkRcg + 4, cfg); wr32(camcc, s.mclkRcg, rd32(camcc, s.mclkRcg) | 1u);}
    if (gdsc && (gdscFound & 1u)) wr32(camcc, kTitanGdscr, rd32(camcc, kTitanGdscr) | 1u);
    if (s.avdd2 != kNone) pinOut(s.avdd2, false);
    if (s.avdd != kNone) pinOut(s.avdd, false);
    for (int i = (int)s.rails - 1; i >= 0; --i)
        if (rc[i] == 0 && !s.rail[i].shared) {fuxi_cam_rail(s.rail[i].name, 0, 0, 0); IOSleep(2);}
    wr32(gTlmm, s.mclk * 0x1000u, saved[0]);
    wr32(gTlmm, s.reset * 0x1000u, saved[1]);
    wr32(gTlmm, s.sda * 0x1000u, saved[2]);
    wr32(gTlmm, s.scl * 0x1000u, saved[3]);
    if (s.avdd != kNone) wr32(gTlmm, s.avdd * 0x1000u, saved[4]);
    if (s.avdd2 != kNone) wr32(gTlmm, s.avdd2 * 0x1000u, saved[5]);
}

void probeThread(void *, wait_result_t) {
    IOSleep(30000);   // after boot settles; the hardware watchdog brings the phone back to fastboot if a step hangs
    Region gcc, tlmm, camcc;
    if (!mapRegion(kGccWindow, 0x4000, gcc) || !mapRegion(kTlmmBase, 0x100000, tlmm) || !mapRegion(kCamCcBase, 0x20000, camcc)) {
        IOLog("[fuxi-cam] map failed\n");
    } else {
        gTlmm = tlmm.va;
        for (const Sensor &s : kSensors) probeOne(s, gcc.va, camcc.va);
        IOLog("[fuxi-cam] done\n");
    }
    unmapRegion(camcc); unmapRegion(tlmm); unmapRegion(gcc);
    thread_terminate(current_thread());
}
}   // namespace

extern "C" void fuxi_cam_sensor_probe(void) {
    unsigned disable = 0;
    if (PE_parse_boot_argn("no-cam-probe", &disable, sizeof disable) && disable) return;
    thread_t th = nullptr;
    if (kernel_thread_start(probeThread, nullptr, &th) == KERN_SUCCESS) thread_deallocate(th);
}
