// SPDX-License-Identifier: BSD-2-Clause-Patent
// fuxi (Xiaomi 13, SM8550) platform sleep (boot-arg platform-sleep=1, default on; drivers/ArmCpu/ArmCpuSleep.h),
// ported from UniXNU-sheng package/ShengSleep.cpp.
//
// Wake source: PMK8550 PON power key (SPMI arbiter PDC pin 1, SPI 481, INTID 513) via sheng_buttons_sleep_check().
// - prepare: saves AP-routed TLMM GPIO INTR_CFG enables and masks them while asleep so touch/sensors cannot spuriously wake.
// - should_wake: asks FuxiButtonProbe.cpp if the power key pressed (RT_STS | LATCHED bit 7).
// - restore: writes saved TLMM INTR_CFG values back.
// - tick: pings the Gunyah hypervisor watchdog every 10 s during WFI sleep.
// - deep wait (platform-sleep-psci, default 0x40000004 core-level power collapse): disables/re-enables Gunyah watchdog across collapse.
// - sleep/wake interest: quiesces CPUFreq/GPU/GNSS/Touch on kIOMessageSystemWillSleep and restores + requests user activity on wake.
#include <IOKit/IOLib.h>
#include <IOKit/IOService.h>
#include <IOKit/IOMemoryDescriptor.h>
#include <IOKit/IODeviceMemory.h>
#include <IOKit/IOMessage.h>
#include <IOKit/pwr_mgt/RootDomain.h>
#include <kern/thread.h>
#include <kern/clock.h>
#include <pexpert/pexpert.h>
extern "C" {
#include "ShengSleep.h"
#include "TouchBoard.h"
}

struct armcpu_sleep_board {
    void (*prepare)(void);
    int (*should_wake)(uint32_t intid);
    void (*restore)(void);
    const uint32_t *wake_spis;
    uint32_t wake_spi_count;
    void (*tick)(void);
    uint32_t tick_s;
};
struct armcpu_sleep_stats {
    uint32_t phase, entries, spurious, last_intid, last_reason, cpu_off_failures;
    uint64_t asleep_ticks;
    uint32_t masked, ticks, unarmed;
};
static_assert(sizeof(armcpu_sleep_board) == 56, "armcpu_sleep_board differs from ArmCpuSleep.h");
static_assert(sizeof(armcpu_sleep_stats) == 48, "armcpu_sleep_stats differs from ArmCpuSleep.h");

extern "C" int armcpu_sleep_register(const struct armcpu_sleep_board *) __attribute__((weak_import));
extern "C" int armcpu_sleep_register_deep(int (*)(void), void (*)(void)) __attribute__((weak_import));
extern "C" int armcpu_sleep_psci_control(int set, uint32_t value) __attribute__((weak_import));
extern "C" volatile struct armcpu_sleep_stats armcpu_sleep_stats __attribute__((weak_import));
extern "C" int sheng_buttons_sleep_check(void) __attribute__((weak_import));
extern "C" void boot_reset_watchdog_ping(void) __attribute__((weak_import));
extern "C" int boot_reset_watchdog_sleep_suspend(void) __attribute__((weak_import));
extern "C" void boot_reset_watchdog_sleep_resume(void) __attribute__((weak_import));
extern "C" void qcom_dsi_backlight_display_power(bool on) __attribute__((weak_import));
extern "C" void qcom_pmic_flash_sleep_quiesce(void) __attribute__((weak_import));
extern "C" void fuxi_cpufreq_display_power(bool on) __attribute__((weak_import));
extern "C" void fuxi_gpu_display_power(bool on) __attribute__((weak_import));
extern "C" void fuxi_gnss_display_power(bool on) __attribute__((weak_import));
extern "C" void fuxi_touch_sleep_quiesce(void) __attribute__((weak_import));
extern "C" int fuxi_touch_sleep_should_wake(void) __attribute__((weak_import));
extern "C" int fuxi_sensors_sleep_should_wake(void) __attribute__((weak_import));
extern "C" volatile uint32_t fuxi_ttw_enabled;
extern "C" volatile uint32_t fuxi_rtw_enabled;
extern "C" volatile int32_t native_buttons_stats[10] __attribute__((weak_import));

extern "C" {
volatile int32_t sheng_sleep_stats[8];
volatile uint32_t sheng_system_sleeping;
}

namespace {
constexpr uint32_t kIntrCfg = 0x8;
constexpr IOOptionBits kWakeEventSource = 0x1;

IOMemoryMap *gTlmmMap;
uintptr_t gTlmm;
uint32_t gSaved[SHENG_SLEEP_GPIO_COUNT], gAsleep[SHENG_SLEEP_GPIO_COUNT];
volatile int gSource;
constexpr uint32_t kTouchWakeIntid = 32u + 208u;   // ST FTM5 touch TLMM GPIO 25 (GIC SPI 208)
constexpr uint32_t kTouchGpio = 25u;
constexpr uint32_t kSensorsWakeIntid = 32u + 229u; // ADSP/SSC IPCC (GIC SPI 229) for Raise to Wake
const uint32_t kWakeSpis[] = {SHENG_SLEEP_POWER_INTID, kTouchWakeIntid, kSensorsWakeIntid};

volatile uint32_t *reg(uint32_t gpio, uint32_t offset) {
    return reinterpret_cast<volatile uint32_t *>(gTlmm + static_cast<uintptr_t>(gpio) * TB_GPIO_STRIDE + offset);
}
void barrier() {__asm__ volatile("dsb sy" ::: "memory");}

void prepare() {
    gSource = ShengWakeNone;
    const bool keepTouch = (__atomic_load_n(&fuxi_ttw_enabled, __ATOMIC_ACQUIRE) != 0);
    for (uint32_t i = 0; i < SHENG_SLEEP_GPIO_COUNT; ++i) {
        if (!sheng_sleep_pin_usable(i)) {gSaved[i] = gAsleep[i] = 0; continue;}
        const uint32_t cfg = *reg(i, kIntrCfg);
        gSaved[i] = cfg;
        const bool ours = SHENG_SLEEP_INTR_TARGET(cfg) == SHENG_SLEEP_TARGET_AP;
        const bool keep = (keepTouch && i == kTouchGpio);
        gAsleep[i] = (ours && !keep) ? (cfg & ~SHENG_SLEEP_INTR_ENABLE) : cfg;
        if (gAsleep[i] != cfg) *reg(i, kIntrCfg) = gAsleep[i];
    }
    barrier();
    sheng_sleep_stats[1] = sheng_sleep_stats[1] + 1;
}

int shouldWake(uint32_t intid) {
    if (intid == SHENG_SLEEP_POWER_INTID && sheng_buttons_sleep_check && sheng_buttons_sleep_check()) {
        gSource = ShengWakePower;
        return 1;
    }
    if (intid == kTouchWakeIntid && fuxi_touch_sleep_should_wake && fuxi_touch_sleep_should_wake()) {
        gSource = ShengWakePower;
        sheng_sleep_stats[2] = sheng_sleep_stats[2] + 1;
        return 1;
    }
    if (intid == kSensorsWakeIntid && fuxi_sensors_sleep_should_wake && fuxi_sensors_sleep_should_wake()) {
        gSource = ShengWakePower;
        sheng_sleep_stats[4] = sheng_sleep_stats[4] + 1;
        return 1;
    }
    return 0;
}

void restore() {
    for (uint32_t i = 0; i < SHENG_SLEEP_GPIO_COUNT; ++i) {
        if (sheng_sleep_pin_usable(i) && gAsleep[i] != gSaved[i]) *reg(i, kIntrCfg) = gSaved[i];
    }
    barrier();
    if (gSource == ShengWakePower) sheng_sleep_stats[3] = sheng_sleep_stats[3] + 1;
}

void tick() {
    if (boot_reset_watchdog_ping) boot_reset_watchdog_ping();
}

int tickSuspend() {return boot_reset_watchdog_sleep_suspend ? boot_reset_watchdog_sleep_suspend() : -1;}
void tickResume() {if (boot_reset_watchdog_sleep_resume) boot_reset_watchdog_sleep_resume();}

const armcpu_sleep_board gBoard = {prepare, shouldWake, restore, kWakeSpis, (uint32_t)(sizeof(kWakeSpis) / sizeof(kWakeSpis[0])), tick, 10};

uint64_t counterMs(uint64_t ticks) {
    uint64_t hz;
    __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(hz));
    return hz ? ticks / (hz / 1000) : 0;
}

IOReturn sleepWake(void *, void *, natural_t message, IOService *, void *, vm_size_t) {
    IOPMrootDomain *root = IOService::getPMRootDomain();
    switch (message) {
    case kIOMessageSystemWillSleep:
        __atomic_store_n(&sheng_system_sleeping, 1u, __ATOMIC_RELEASE);
        if (fuxi_touch_sleep_quiesce) fuxi_touch_sleep_quiesce();
        if (&qcom_pmic_flash_sleep_quiesce) qcom_pmic_flash_sleep_quiesce();
        if (&qcom_dsi_backlight_display_power) qcom_dsi_backlight_display_power(false);
        if (fuxi_cpufreq_display_power) fuxi_cpufreq_display_power(false);
        if (fuxi_gpu_display_power) fuxi_gpu_display_power(false);
        if (fuxi_gnss_display_power) fuxi_gnss_display_power(false);
        sheng_sleep_stats[6] = sheng_sleep_stats[6] + 1;
        printf("[fuxi-sleep] sleeping; wake by power key %s (intid %u)\n",
               (&native_buttons_stats && native_buttons_stats[0] == 3 && sheng_buttons_sleep_check) ? "yes" : "NO",
               SHENG_SLEEP_POWER_INTID);
        break;
    case kIOMessageSystemWillNotSleep:
        __atomic_store_n(&sheng_system_sleeping, 0u, __ATOMIC_RELEASE);
        if (&qcom_dsi_backlight_display_power) qcom_dsi_backlight_display_power(true);
        if (fuxi_cpufreq_display_power) fuxi_cpufreq_display_power(true);
        if (fuxi_gpu_display_power) fuxi_gpu_display_power(true);
        if (fuxi_gnss_display_power) fuxi_gnss_display_power(true);
        break;
    case kIOMessageSystemWillPowerOn:
        if (root && gSource == ShengWakePower) root->claimSystemWakeEvent(root, kWakeEventSource, "fuxi power");
        break;
    case kIOMessageSystemHasPoweredOn: {
        __atomic_store_n(&sheng_system_sleeping, 0u, __ATOMIC_RELEASE);
        if (&qcom_dsi_backlight_display_power) qcom_dsi_backlight_display_power(true);
        if (fuxi_cpufreq_display_power) fuxi_cpufreq_display_power(true);
        if (fuxi_gpu_display_power) fuxi_gpu_display_power(true);
        if (fuxi_gnss_display_power) fuxi_gnss_display_power(true);
        sheng_sleep_stats[7] = sheng_sleep_stats[7] + 1;
        if (&armcpu_sleep_stats) {
            const volatile struct armcpu_sleep_stats &st = armcpu_sleep_stats;
            printf("[fuxi-sleep] woke by %s (intid %u) after %llu ms; sleeps=%u spurious=%u masked=%u ticks=%u unarmed=%u cpu_off_fail=%u phase=%u\n",
                   sheng_sleep_woke_by(st.last_reason, gSource), st.last_intid, (unsigned long long)counterMs(st.asleep_ticks),
                   st.entries, st.spurious, st.masked, st.ticks, st.unarmed, st.cpu_off_failures, st.phase);
        }
        if (root && gSource == ShengWakePower) root->requestUserActive(root, "fuxi power");
        break;
    }
    default:
        break;
    }
    return kIOReturnSuccess;
}

void sleepThread(void *, wait_result_t) {
    thread_set_thread_name(current_thread(), "fuxi-sleep");
    int rc = -1;
    for (unsigned tries = 0; tries <= 240; ++tries) {
        rc = armcpu_sleep_register(&gBoard);
        if (rc == 0) break;
        IOSleep(250);
    }
    sheng_sleep_stats[5] = rc;
    if (rc) {
        sheng_sleep_stats[0] = -3;
        printf("[fuxi-sleep] ArmCpu refused wake sources (%d)\n", rc);
        return;
    }
    if (armcpu_sleep_register_deep) (void)armcpu_sleep_register_deep(tickSuspend, tickResume);
    // Default platform-sleep PSCI deep wait to core-level 0x40000004 (cluster collapse 0x41000044 resets to fastboot on SM8550).
    uint32_t psciArg = 0;
    if (!PE_parse_boot_argn("platform-sleep-psci", &psciArg, sizeof psciArg) && armcpu_sleep_psci_control)
        (void)armcpu_sleep_psci_control(1, 0x40000004u);
    IONotifier *notifier = nullptr;
    for (unsigned tries = 0; tries <= 240 && !notifier; ++tries) {
        if (IOService::getPMRootDomain()) notifier = registerSleepWakeInterest(sleepWake, nullptr, nullptr);
        if (!notifier) IOSleep(250);
    }
    sheng_sleep_stats[0] = notifier ? 2 : -4;
    printf("[fuxi-sleep] ready: wake power (intid %u), psci=0x40000004, interest=%d\n",
           SHENG_SLEEP_POWER_INTID, notifier != nullptr);
}
}  // namespace

extern "C" void fuxi_sleep_probe(void) {
    unsigned enabled = 1;
    PE_parse_boot_argn("platform-sleep", &enabled, sizeof enabled);
    if (enabled != 1 || sheng_sleep_stats[0]) return;
    sheng_sleep_stats[0] = 1;
    if (!armcpu_sleep_register) {sheng_sleep_stats[0] = -1; return;}
    IODeviceMemory *memory = IODeviceMemory::withRange(TB_TLMM_BASE, static_cast<IOByteCount>(SHENG_SLEEP_GPIO_COUNT) * TB_GPIO_STRIDE);
    gTlmmMap = memory ? memory->map(kIOMapAnywhere | kIOMapInhibitCache) : nullptr;
    if (memory) memory->release();
    gTlmm = gTlmmMap ? static_cast<uintptr_t>(gTlmmMap->getVirtualAddress()) : 0;
    if (!gTlmm) {sheng_sleep_stats[0] = -2; return;}
    thread_t thread = nullptr;
    if (kernel_thread_start(sleepThread, nullptr, &thread) == KERN_SUCCESS) thread_deallocate(thread);
    else sheng_sleep_stats[0] = -5;
}
