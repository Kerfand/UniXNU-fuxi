// SPDX-License-Identifier: BSD-2-Clause-Patent
// Xiaomi 13 (fuxi) GOP framebuffer and AppleKeyStore display probe for iOS 27 (24A446).
#include <IOKit/IOPlatformExpert.h>
#include <IOKit/IODeviceMemory.h>
#include <IOKit/IODeviceTreeSupport.h>
#include <IOKit/IOLib.h>
#include <IOKit/IOUserClient.h>
#include <libkern/c++/OSMetaClass.h>
#include <libkern/c++/OSSerialize.h>
#include <libkern/c++/OSData.h>
#include <kern/task.h>
#include <kern/thread.h>
#include <sys/proc.h>
#include <pexpert/pexpert.h>
#include <mach/kmod.h>
#include <machine/machine_routines.h>
#include "FuxiGpuHud.h"

extern "C" kmod_info_t g_kernel_kmod_info;
extern "C" void native_legacy_display_static_init(void) __asm__("__GLOBAL__sub_I_NativeLegacyDisplay.cpp");
extern "C" IOService *native_legacy_display_allocate(void);
extern "C" void native_gop_presenter_static_init(void) __asm__("__GLOBAL__sub_I_NativeGOPPresenter.cpp");
extern "C" IOService *native_gop_presenter_create(void);
extern "C" bool native_gop_gpu_offer(IOService *, void *display, IOMemoryDescriptor *, uint64_t stride, uint32_t width, uint32_t height, uint32_t format);
extern "C" void native_gop_presenter_set_source(IOService *presenter, IOService *nub);
extern "C" int boot_progress_pulse_anchor(uintptr_t, uint64_t, unsigned, unsigned, unsigned);
extern "C" int boot_progress_prepare_scanout(void);
extern "C" void boot_progress_cancel_scanout(void);
extern "C" void boot_progress_stage(const char *);
extern "C" const unsigned native_legacy_request_layout[6];
extern "C" void native_keystore_probe(void);
extern "C" void sheng_gpu_power_probe(void);
extern "C" volatile uint32_t native_gpu_power_stage, native_gpu_metal_stage, native_gpu_probe_done;
extern "C" int32_t native_gpu_zap[8];
extern "C" uint64_t native_gpu_zap_phys;
extern "C" volatile uint32_t native_adreno_cp_aperture[4];
extern "C" char native_gpu_coherence_row[120];
extern "C" volatile int native_gpu_addon_stage, native_gpu_addon_status;
extern "C" char boot_progress_ext[8][48];
extern "C" char boot_progress_ext_wide[2][112];
extern "C" kern_return_t OSKextLoadKextWithIdentifier(const char *);
extern "C" volatile uint32_t native_keyevents_stage, native_aks_opens, native_aks_calls;
extern "C" volatile int native_keyevents_status;
extern "C" volatile int sheng_watchdog_policy_status;
extern "C" boolean_t disableConsoleOutput;
extern "C" void proc_name(int pid, char *buf, int size);

static IOService *pendingLegacyDisplay;
static IOService *activeGOPPresenter, *activeGOPNub;
static IOService *gpuHandoffPresenter;
static IOService *activeLegacyDisplay;
static IOMemoryMap *diagnosticAnchorMapping;
static IORegistryEntry *unitScaleChosen;
static bool unitScaleAdded, unitRotationAdded;

static void finishUnitScalePolicy(bool keep) {
    if (unitScaleChosen && !keep) {
        if (unitScaleAdded) unitScaleChosen->removeProperty("display-scale");
        if (unitRotationAdded) unitScaleChosen->removeProperty("display-rotation");
    }
    OSSafeReleaseNULL(unitScaleChosen);
    unitScaleAdded = false;
    unitRotationAdded = false;
}

static bool publishOrMatchWord(IORegistryEntry *entry, const char *key, uint32_t value, bool &added) {
    OSObject *previous = entry->getProperty(key);
    if (previous) {
        OSData *data = OSDynamicCast(OSData, previous);
        uint32_t word = 0;
        if (!data || data->getLength() != sizeof(word)) return false;
        memcpy(&word, data->getBytesNoCopy(), sizeof(word));
        return word == value;
    }
    OSData *data = OSData::withBytes(&value, sizeof(value));
    bool result = data && entry->setProperty(key, data);
    OSSafeReleaseNULL(data);
    added = result;
    return result;
}

extern "C" {
volatile uint32_t native_legacy_stage;
volatile int native_legacy_meta_status = -1;
volatile uint32_t native_legacy_init_result, native_legacy_start_result, native_legacy_probe_match;
volatile uint32_t native_legacy_parent_match, native_legacy_object_size, native_legacy_released;
volatile uint64_t native_legacy_object, native_legacy_nub, native_legacy_workloop;
volatile uint32_t native_legacy_guard_slot;
volatile uint64_t native_legacy_guard_object, native_legacy_guard_caller;
volatile int native_legacy_surface_status = -1;
volatile uint32_t native_legacy_surface_found;
volatile uint64_t native_legacy_video_base, native_legacy_video_bytes;
volatile uint64_t native_legacy_gop_map, native_legacy_gop_virtual, native_legacy_gop_physical, native_legacy_gop_bytes;
volatile uint32_t native_legacy_gop_width, native_legacy_gop_height;
volatile uint32_t native_legacy_registration_calls, native_legacy_properties_length;
volatile uint32_t native_legacy_dt_attached;
volatile int native_legacy_unit_scale_status = -1;
volatile uint32_t native_legacy_unit_scale_calls, native_legacy_chosen_scale, native_legacy_chosen_rotation;
volatile uint32_t native_legacy_pm_stage, native_legacy_pm_calls, native_legacy_pm_callbacks, native_legacy_pm_ordinal;
volatile int native_legacy_pm_status = -1;
volatile uint32_t native_legacy_swap_validation_calls, native_legacy_swap_validation_result, native_legacy_swap_validation_reason;
volatile uint64_t native_legacy_swap_request, native_legacy_swap_surface;
volatile uint32_t native_legacy_transfer_calls;
volatile int native_legacy_transfer_status = -1;
volatile uint64_t native_legacy_transfer_bytes, native_legacy_transfer_request;
volatile uint32_t native_legacy_retirement_calls, native_legacy_retired_generation, native_legacy_presented_generation, native_legacy_retired_frames;
volatile uint64_t native_legacy_retired_current, native_legacy_retired_pending;
char native_legacy_properties[4096];
volatile uint32_t native_legacy_client_calls, native_legacy_client_type;
volatile int native_legacy_client_pid, native_legacy_client_status = -1;
volatile uint64_t native_legacy_client_task, native_legacy_client_object;
char native_legacy_client_class[64];
volatile uint32_t native_legacy_gpu_fallbacks, native_legacy_gpu_last_status;
volatile uint32_t native_legacy_prepare_calls, native_legacy_prepare_reason, native_legacy_prepare_attempts;
volatile uint32_t native_legacy_prepare_failures, native_legacy_prepare_retried, native_legacy_prepare_max_attempts;
volatile uint64_t native_legacy_prepare_wait_us;

static uint64_t probeNowUs(void) {
    uint64_t ns = 0;
    absolutetime_to_nanoseconds(mach_absolute_time(), &ns);
    return ns / 1000;
}

bool native_legacy_prepare_scanout(void) {
    native_legacy_prepare_calls = native_legacy_prepare_calls + 1;
    native_legacy_prepare_reason = 0;
    native_legacy_prepare_attempts = 0;
    if (ml_at_interrupt_context()) { native_legacy_prepare_reason = 1; return false; }
    if (!ml_get_interrupts_enabled()) { native_legacy_prepare_reason = 2; return false; }
    const uint64_t began = probeNowUs();
    for (unsigned attempt = 0; attempt < 100; ++attempt) {
        native_legacy_prepare_attempts = attempt + 1;
        if (boot_progress_prepare_scanout()) {
            if (attempt) {
                native_legacy_prepare_retried = native_legacy_prepare_retried + 1;
                native_legacy_prepare_wait_us = native_legacy_prepare_wait_us + (probeNowUs() - began);
                if (attempt + 1 > native_legacy_prepare_max_attempts) native_legacy_prepare_max_attempts = attempt + 1;
            }
            return true;
        }
        IOSleep(1);
    }
    native_legacy_prepare_failures = native_legacy_prepare_failures + 1;
    native_legacy_prepare_wait_us = native_legacy_prepare_wait_us + (probeNowUs() - began);
    native_legacy_prepare_reason = 3;
    boot_progress_cancel_scanout();
    return false;
}

__attribute__((noinline)) void native_legacy_display_checkpoint(void) {
    __asm__ volatile("" ::: "memory");
    if (native_legacy_stage == 10) return;
    IOLog("NativeLegacyDisplay: not published: stage %u meta %d init %u surface %d/%u probe %u start %u dt %u scale %d\n",
          native_legacy_stage, native_legacy_meta_status, native_legacy_init_result, native_legacy_surface_status,
          native_legacy_surface_found, native_legacy_probe_match, native_legacy_start_result, native_legacy_dt_attached,
          native_legacy_unit_scale_status);
}
__attribute__((noinline)) void native_legacy_gop_mapping_checkpoint(void) { __asm__ volatile("" ::: "memory"); }
__attribute__((noinline)) void native_legacy_client_checkpoint(void) { __asm__ volatile("" ::: "memory"); }

void native_legacy_pm_observed(unsigned stage, IOReturn status, unsigned long ordinal) {
    native_legacy_pm_stage = stage;
    native_legacy_pm_status = status;
    native_legacy_pm_ordinal = (uint32_t)ordinal;
    native_legacy_pm_calls = native_legacy_pm_calls + 1;
    if (stage == 3) native_legacy_pm_callbacks = native_legacy_pm_callbacks + 1;
}

__attribute__((noinline)) void native_legacy_swap_validation_checkpoint(bool, unsigned, const void *, const void *) {
    __asm__ volatile("" ::: "memory");
}

volatile uint32_t native_legacy_swap_accepted_count, native_legacy_swap_rejected_count, native_legacy_rej_reason;
volatile uint64_t native_legacy_rej_surfaces[4];
volatile uint32_t native_legacy_rej_state[3], native_legacy_rej_options[3], native_legacy_rej_size[2], native_legacy_rej_rects[2][4];
char native_legacy_rej_class[32];
volatile uint64_t native_legacy_rej_surface[7];

void native_legacy_surface_rejected(uint64_t width, uint64_t height, uint32_t format, uint32_t planes, uint64_t stride, uint64_t allocation, uint64_t bytes) {
    native_legacy_rej_surface[0] = width;
    native_legacy_rej_surface[1] = height;
    native_legacy_rej_surface[2] = format;
    native_legacy_rej_surface[3] = planes;
    native_legacy_rej_surface[4] = stride;
    native_legacy_rej_surface[5] = allocation;
    native_legacy_rej_surface[6] = bytes;
}

static void recordRejectedSwap(unsigned reason, const void *request, const void *surface) {
    const unsigned char *bytes = reinterpret_cast<const unsigned char *>(request);
    if (!bytes) return;
    const unsigned *layout = native_legacy_request_layout;
    native_legacy_rej_reason = reason;
    uint64_t surfaces[4] = {};
    memcpy(surfaces, bytes + layout[5], sizeof(surfaces));
    for (unsigned i = 0; i < 4; ++i) native_legacy_rej_surfaces[i] = surfaces[i];
    for (unsigned i = 0; i < 3; ++i) {
        uint32_t a = 0, b = 0;
        memcpy(&a, bytes + layout[2] + 4 * i, 4);
        memcpy(&b, bytes + layout[3] + 4 * i, 4);
        native_legacy_rej_state[i] = a;
        native_legacy_rej_options[i] = b;
    }
    uint32_t w = 0, h = 0;
    memcpy(&w, bytes + layout[4], 4);
    memcpy(&h, bytes + layout[4] + 4, 4);
    native_legacy_rej_size[0] = w;
    native_legacy_rej_size[1] = h;
    const unsigned rectOffsets[2] = {layout[0], layout[1]};
    for (unsigned r = 0; r < 2; ++r) {
        uint32_t rect[4] = {};
        memcpy(rect, bytes + rectOffsets[r], sizeof(rect));
        for (unsigned i = 0; i < 4; ++i) native_legacy_rej_rects[r][i] = rect[i];
    }
    char name[32] = {};
    if (surface) {
        const OSObject *object = reinterpret_cast<const OSObject *>(surface);
        const OSMetaClass *meta = object->getMetaClass();
        const char *cls = meta ? meta->getClassName() : nullptr;
        if (cls) strlcpy(name, cls, sizeof(name));
    }
    memcpy(native_legacy_rej_class, name, sizeof(name));
}

#define NATIVE_LEGACY_FRAMES 32
volatile uint32_t native_legacy_frame_count;
volatile uint32_t native_legacy_frame_kind[NATIVE_LEGACY_FRAMES];
volatile uint32_t native_legacy_frame_time[NATIVE_LEGACY_FRAMES];
volatile uint64_t native_legacy_frame_stats[NATIVE_LEGACY_FRAMES][5];
static uint64_t frameEpoch;

void native_legacy_frame_observed(unsigned kind, uint64_t count, uint64_t minx, uint64_t miny, uint64_t maxx, uint64_t maxy) {
    uint32_t n = native_legacy_frame_count;
    uint64_t now, frequency;
    __asm__ volatile("isb\n\tmrs %0, cntpct_el0" : "=r"(now));
    __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(frequency));
    if (!frameEpoch) frameEpoch = now;
    if (n < NATIVE_LEGACY_FRAMES) {
        native_legacy_frame_kind[n] = kind;
        native_legacy_frame_time[n] = frequency ? (uint32_t)((now - frameEpoch) / frequency) : 0;
        native_legacy_frame_stats[n][0] = count;
        native_legacy_frame_stats[n][1] = minx;
        native_legacy_frame_stats[n][2] = miny;
        native_legacy_frame_stats[n][3] = maxx;
        native_legacy_frame_stats[n][4] = maxy;
    }
    native_legacy_frame_count = n + 1;
    if (n < NATIVE_LEGACY_FRAMES)
        printf("fuxi-fb: frame %u kind %u: %llu lit pixels in (%llu,%llu)-(%llu,%llu)\n", n, kind, count, minx, miny, maxx, maxy);
}

volatile uint32_t native_legacy_frame_colors[8][4];
volatile uint64_t native_legacy_frame_color_counts[8][4], native_legacy_frame_color_other[8];

void native_legacy_frame_colors_observed(const uint32_t *colors, const uint64_t *counts, uint64_t other) {
    uint32_t n = native_legacy_frame_count;
    if (!n || n > 8) return;
    n -= 1;
    for (unsigned i = 0; i < 4; ++i) {
        native_legacy_frame_colors[n][i] = colors[i];
        native_legacy_frame_color_counts[n][i] = counts[i];
    }
    native_legacy_frame_color_other[n] = other;
}

struct SwapEvent { uint64_t submitted, offered, done; uint32_t number; };
static SwapEvent swapEvents[64];
static uint32_t swapEventCount;

void native_legacy_swap_stage(unsigned stage) {
    const uint64_t now = probeNowUs();
    uint32_t total = swapEventCount;
    if (stage == 0) {
        SwapEvent &e = swapEvents[total % 64];
        e = {now, 0, 0, total + 1};
        swapEventCount = total + 1;
        return;
    }
    uint32_t first = total > 64 ? total - 64 : 0;
    for (uint32_t i = first; i < total; ++i) {
        SwapEvent &e = swapEvents[i % 64];
        if (stage == 1 && !e.offered && !e.done) { e.offered = now; return; }
        if (stage == 2 && !e.done) { e.done = now; if (!e.offered) e.offered = now; return; }
    }
}

static volatile uint64_t vsyncEvents[6];
static volatile unsigned vsyncHz;

void native_legacy_vsync_observed(unsigned event, unsigned hz) {
    if (event < 6) vsyncEvents[event] = vsyncEvents[event] + 1;
    vsyncHz = hz;
}

void native_legacy_swap_validation_observed(bool accepted, unsigned reason, const void *request, const void *surface) {
    if (accepted) native_legacy_swap_stage(0);
    if (accepted) native_legacy_swap_accepted_count = native_legacy_swap_accepted_count + 1;
    else { native_legacy_swap_rejected_count = native_legacy_swap_rejected_count + 1; recordRejectedSwap(reason, request, surface); }
    native_legacy_swap_validation_calls = native_legacy_swap_validation_calls + 1;
    native_legacy_swap_validation_result = accepted;
    native_legacy_swap_validation_reason = reason;
    native_legacy_swap_request = (uintptr_t)request;
    native_legacy_swap_surface = (uintptr_t)surface;
    native_legacy_swap_validation_checkpoint(accepted, reason, request, surface);
}

volatile uint64_t native_legacy_copy_n, native_legacy_copy_last, native_legacy_copy_max, native_legacy_copy_sum, native_legacy_copy_bytes_last, native_legacy_copy_bytes_sum;

void native_legacy_copy_timing_observed(uint64_t ticks, uint64_t bytes) {
    native_legacy_copy_bytes_last = bytes;
    native_legacy_copy_bytes_sum = native_legacy_copy_bytes_sum + bytes;
    native_legacy_copy_n = native_legacy_copy_n + 1;
    native_legacy_copy_last = ticks;
    native_legacy_copy_sum = native_legacy_copy_sum + ticks;
    if (ticks > native_legacy_copy_max) native_legacy_copy_max = ticks;
    if (native_legacy_copy_n <= 32) {
        uint64_t frequency;
        __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(frequency));
        printf("fuxi-fb: copy %u: %llu bytes in %llu us\n", (unsigned)native_legacy_copy_n, bytes, frequency ? ticks * 1000000 / frequency : 0);
    }
}

static uint32_t gopRowBytes;

static bool gpuHudEnabled(void) {
    static int cached = -1;
    if (cached < 0) {
        unsigned v = 0;
        PE_parse_boot_argn("gpu-hud", &v, sizeof(v));
        cached = (v == 1) ? 1 : 0;
    }
    return cached != 0;
}

// Compact 5x7 ASCII glyph table (columns, LSB = top row) for ASCII 0x20..0x5F (lowercase folds to upper).
static const uint8_t kHudFont5x7[64][5] = {
    {0x00,0x00,0x00,0x00,0x00}, // ' '
    {0x00,0x00,0x5f,0x00,0x00}, // '!'
    {0x00,0x07,0x00,0x07,0x00}, // '"'
    {0x14,0x7f,0x14,0x7f,0x14}, // '#'
    {0x24,0x2a,0x7f,0x2a,0x12}, // '$'
    {0x23,0x13,0x08,0x64,0x62}, // '%'
    {0x36,0x49,0x55,0x22,0x50}, // '&'
    {0x00,0x05,0x03,0x00,0x00}, // '''
    {0x00,0x1c,0x22,0x41,0x00}, // '('
    {0x00,0x41,0x22,0x1c,0x00}, // ')'
    {0x14,0x08,0x3e,0x08,0x14}, // '*'
    {0x08,0x08,0x3e,0x08,0x08}, // '+'
    {0x00,0x50,0x30,0x00,0x00}, // ','
    {0x08,0x08,0x08,0x08,0x08}, // '-'
    {0x00,0x60,0x60,0x00,0x00}, // '.'
    {0x20,0x10,0x08,0x04,0x02}, // '/'
    {0x3e,0x51,0x49,0x45,0x3e}, // '0'
    {0x00,0x42,0x7f,0x40,0x00}, // '1'
    {0x42,0x61,0x51,0x49,0x46}, // '2'
    {0x21,0x41,0x45,0x4b,0x31}, // '3'
    {0x18,0x14,0x12,0x7f,0x10}, // '4'
    {0x27,0x45,0x45,0x45,0x39}, // '5'
    {0x3c,0x4a,0x49,0x49,0x30}, // '6'
    {0x01,0x71,0x09,0x05,0x03}, // '7'
    {0x36,0x49,0x49,0x49,0x36}, // '8'
    {0x06,0x49,0x49,0x29,0x1e}, // '9'
    {0x00,0x36,0x36,0x00,0x00}, // ':'
    {0x00,0x56,0x36,0x00,0x00}, // ';'
    {0x08,0x14,0x22,0x41,0x00}, // '<'
    {0x14,0x14,0x14,0x14,0x14}, // '='
    {0x00,0x41,0x22,0x14,0x08}, // '>'
    {0x02,0x01,0x51,0x09,0x06}, // '?'
    {0x32,0x49,0x79,0x41,0x3e}, // '@'
    {0x7e,0x11,0x11,0x11,0x7e}, // 'A'
    {0x7f,0x49,0x49,0x49,0x36}, // 'B'
    {0x3e,0x41,0x41,0x41,0x22}, // 'C'
    {0x7f,0x41,0x41,0x22,0x1c}, // 'D'
    {0x7f,0x49,0x49,0x49,0x41}, // 'E'
    {0x7f,0x09,0x09,0x09,0x01}, // 'F'
    {0x3e,0x41,0x49,0x49,0x7a}, // 'G'
    {0x7f,0x08,0x08,0x08,0x7f}, // 'H'
    {0x00,0x41,0x7f,0x41,0x00}, // 'I'
    {0x20,0x40,0x41,0x3f,0x01}, // 'J'
    {0x7f,0x08,0x14,0x22,0x41}, // 'K'
    {0x7f,0x40,0x40,0x40,0x40}, // 'L'
    {0x7f,0x02,0x0c,0x02,0x7f}, // 'M'
    {0x7f,0x04,0x08,0x10,0x7f}, // 'N'
    {0x3e,0x41,0x41,0x41,0x3e}, // 'O'
    {0x7f,0x09,0x09,0x09,0x06}, // 'P'
    {0x3e,0x41,0x51,0x21,0x5e}, // 'Q'
    {0x7f,0x09,0x19,0x29,0x46}, // 'R'
    {0x46,0x49,0x49,0x49,0x31}, // 'S'
    {0x01,0x01,0x7f,0x01,0x01}, // 'T'
    {0x3f,0x40,0x40,0x40,0x3f}, // 'U'
    {0x1f,0x20,0x40,0x20,0x1f}, // 'V'
    {0x3f,0x40,0x38,0x40,0x3f}, // 'W'
    {0x63,0x14,0x08,0x14,0x63}, // 'X'
    {0x07,0x08,0x70,0x08,0x07}, // 'Y'
    {0x61,0x51,0x49,0x45,0x43}, // 'Z'
    {0x00,0x7f,0x41,0x41,0x00}, // '['
    {0x02,0x04,0x08,0x10,0x20}, // '\'
    {0x00,0x41,0x41,0x7f,0x00}, // ']'
    {0x04,0x02,0x01,0x02,0x04}, // '^'
    {0x40,0x40,0x40,0x40,0x40}, // '_'
};

static void fuxiHudPutLine(uint8_t *fb, uint64_t fbBytes, uint32_t width, uint32_t height, uint32_t rowBytes,
                           uint32_t y0, const char *text, uint32_t fg, uint32_t bg) {
    const uint32_t scale = 2;
    const uint32_t bandH = 8 * scale;
    if (y0 + bandH > height) return;
    for (uint32_t dy = 0; dy < bandH; ++dy) {
        const uint64_t off = (uint64_t)(y0 + dy) * rowBytes;
        if (off + (uint64_t)width * 4 > fbBytes) return;
        uint32_t *dst = reinterpret_cast<uint32_t *>(fb + off);
        for (uint32_t x = 0; x < width; ++x) dst[x] = bg;
    }
    uint32_t x0 = 12;
    for (unsigned idx = 0; text[idx] && x0 + 6 * scale <= width; ++idx, x0 += 6 * scale) {
        unsigned char c = static_cast<unsigned char>(text[idx]);
        if (c >= 'a' && c <= 'z') c = static_cast<unsigned char>(c - 'a' + 'A');
        if (c < 0x20 || c > 0x5f) c = '?';
        const uint8_t *glyph = kHudFont5x7[c - 0x20];
        for (uint32_t col = 0; col < 5; ++col) {
            const uint8_t bits = glyph[col];
            for (uint32_t row = 0; row < 7; ++row) {
                if (!((bits >> row) & 1)) continue;
                for (uint32_t sy = 0; sy < scale; ++sy) {
                    const uint64_t off = (uint64_t)(y0 + row * scale + sy) * rowBytes + (uint64_t)(x0 + col * scale) * 4;
                    if (off + scale * 4 > fbBytes) continue;
                    uint32_t *dst = reinterpret_cast<uint32_t *>(fb + off);
                    for (uint32_t sx = 0; sx < scale; ++sx) dst[sx] = fg;
                }
            }
        }
    }
}

static void fuxiDrawGpuHud(void) {
    if (!gpuHudEnabled()) return;
    const uint64_t va = native_legacy_gop_virtual;
    const uint64_t bytes = native_legacy_gop_bytes;
    const uint32_t w = native_legacy_gop_width;
    const uint32_t h = native_legacy_gop_height;
    const uint32_t rb = gopRowBytes ? gopRowBytes : (w * 4);
    if (!va || !bytes || w < 320 || h < 400 || rb < w * 4) return;
    uint8_t *fb = reinterpret_cast<uint8_t *>(static_cast<uintptr_t>(va));
    const uint32_t bg = 0xFF0C1424u;
    const uint32_t yStart = 120;
    char line[96];
    snprintf(line, sizeof(line), "GPU ST=%x M=%u D=%u AD=%d/%x Z=%d(%d,%d,%d,%d) XF=%u FB=%u",
             (unsigned)native_gpu_power_stage, (unsigned)native_gpu_metal_stage, (unsigned)native_gpu_probe_done,
             (int)native_gpu_addon_stage, (unsigned)native_gpu_addon_status,
             (int)native_gpu_zap[0], (int)native_gpu_zap[1], (int)native_gpu_zap[3], (int)native_gpu_zap[5], (int)native_gpu_zap[7],
             (unsigned)native_legacy_transfer_calls, (unsigned)native_legacy_gpu_fallbacks);
    fuxiHudPutLine(fb, bytes, w, h, rb, yStart, line, 0xFFFFFF40u, bg);
    for (unsigned slot = 2; slot < 8; ++slot) {
        snprintf(line, sizeof(line), "%u: %.47s", slot, boot_progress_ext[slot][0] ? boot_progress_ext[slot] : "-");
        fuxiHudPutLine(fb, bytes, w, h, rb, yStart + (slot - 1) * 16, line, 0xFFFFFFFFu, bg);
    }
    snprintf(line, sizeof(line), "W0: %.80s", boot_progress_ext_wide[0][0] ? boot_progress_ext_wide[0] : "-");
    fuxiHudPutLine(fb, bytes, w, h, rb, yStart + 7 * 16, line, 0xFF80FF80u, bg);
    snprintf(line, sizeof(line), "W1: %.80s", boot_progress_ext_wide[1][0] ? boot_progress_ext_wide[1] : "-");
    fuxiHudPutLine(fb, bytes, w, h, rb, yStart + 8 * 16, line, 0xFF80FFFFu, bg);
    snprintf(line, sizeof(line), "ZAP Z=%d PA=%llX X0=%08X X1=%08X AP=%X/%X/%X/%X",
             (int)native_gpu_zap[0], (unsigned long long)native_gpu_zap_phys,
             (unsigned)native_gpu_zap[2], (unsigned)native_gpu_zap[4],
             (unsigned)native_adreno_cp_aperture[0], (unsigned)native_adreno_cp_aperture[1],
             (unsigned)native_adreno_cp_aperture[2], (unsigned)native_adreno_cp_aperture[3]);
    fuxiHudPutLine(fb, bytes, w, h, rb, yStart + 9 * 16, line, 0xFFFFFF40u, bg);
    if (native_gpu_coherence_row[0]) {
        fuxiHudPutLine(fb, bytes, w, h, rb, yStart + 10 * 16, native_gpu_coherence_row, 0xFF80FFFFu, bg);
    }
    FuxiGpuHud gpu;
    if (fuxi_adreno_copy_hud(gpu)) {
        const char *rows[] = {
            gpu.open[0][0] ? gpu.open[0] : "OPEN BACKBOARDD -",
            gpu.open[1][0] ? gpu.open[1] : "OPEN OTHER -",
            gpu.hang[0] ? gpu.hang : "HANG -",
            gpu.recovery[0] ? gpu.recovery : "REC -",
            gpu.check[0] ? gpu.check : "CHECK -",
        };
        for (unsigned i = 0; i < sizeof rows / sizeof rows[0]; ++i)
            fuxiHudPutLine(fb, bytes, w, h, rb, yStart + (11 + i) * 16, rows[i], 0xFFFFFFFFu, bg);
    }
    __asm__ volatile("dsb sy" ::: "memory");
}

__attribute__((noinline)) void native_legacy_transfer_observed(IOReturn status, const void *request, uint64_t bytes) {
    native_legacy_transfer_calls = native_legacy_transfer_calls + 1;
    if (status == kIOReturnSuccess) native_legacy_swap_stage(2);
    native_legacy_transfer_status = status;
    native_legacy_transfer_request = (uintptr_t)request;
    native_legacy_transfer_bytes = bytes;
    if (status != kIOReturnSuccess) {
        char message[120];
        snprintf(message, sizeof(message), "DISPLAY COPY FAILED status=%08x prepare=%u tries=%u",
                 (unsigned)status, native_legacy_prepare_reason, native_legacy_prepare_attempts);
        boot_progress_stage(message);
    }
    fuxiDrawGpuHud();
}

bool native_legacy_gpu_offer(void *display, IOMemoryDescriptor *memory, uint64_t stride, uint32_t width, uint32_t height, uint32_t format) {
    return gpuHandoffPresenter && native_gop_gpu_offer(gpuHandoffPresenter, display, memory, stride, width, height, format);
}

void native_legacy_gpu_fallback_observed(int status) {
    native_legacy_gpu_last_status = (uint32_t)status;
    native_legacy_gpu_fallbacks = native_legacy_gpu_fallbacks + 1;
}

__attribute__((noinline)) void native_legacy_retirement_observed(IOService *display) {
    const unsigned char *bytes = reinterpret_cast<const unsigned char *>(display);
    uint64_t current = 0, pending = 0;
    memcpy(&current, bytes + 6720, 8);
    memcpy(&pending, bytes + 6728, 8);
    native_legacy_retired_current = current;
    native_legacy_retired_pending = pending;
    native_legacy_retirement_calls = native_legacy_retirement_calls + 1;
}

void native_legacy_registration_observed(IOService *display) {
    native_legacy_registration_calls = native_legacy_registration_calls + 1;
    OSSerialize *xml = OSSerialize::withCapacity(2048);
    if (xml && display->serializeProperties(xml)) {
        unsigned size = xml->getLength();
        if (size >= sizeof(native_legacy_properties)) size = sizeof(native_legacy_properties) - 1;
        memcpy(native_legacy_properties, xml->text(), size);
        native_legacy_properties[size] = 0;
        native_legacy_properties_length = size;
    }
    OSSafeReleaseNULL(xml);
}

void native_legacy_client_enter(task_t task, uint32_t type) {
    native_legacy_client_calls = native_legacy_client_calls + 1;
    native_legacy_client_task = (uintptr_t)task;
    native_legacy_client_type = type;
    native_legacy_client_pid = task ? proc_pid((proc_t)get_bsdtask_info(task)) : 0;
}

void native_legacy_client_observed(IOReturn status, IOUserClient *client) {
    native_legacy_client_status = status;
    native_legacy_client_object = (uintptr_t)client;
    if (client) strlcpy(native_legacy_client_class, client->getMetaClass()->getClassName(), sizeof(native_legacy_client_class));
    native_legacy_client_checkpoint();
}

__attribute__((noinline)) bool native_legacy_gop_mapping_observed(IOService *object, IOMemoryMap *mapping, uint32_t width, uint32_t height) {
    if ((uintptr_t)object != native_legacy_object) panic("NativeLegacyDisplay: wrong mapping owner");
    native_legacy_gop_map = (uintptr_t)mapping;
    native_legacy_gop_virtual = mapping->getVirtualAddress();
    native_legacy_gop_physical = mapping->getPhysicalAddress();
    native_legacy_gop_bytes = mapping->getLength();
    native_legacy_gop_width = width;
    native_legacy_gop_height = height;
    {
        PE_Video rowVideo = {};
        if (!PE_current_console(&rowVideo) && rowVideo.v_rowBytes >= width * 4 && rowVideo.v_rowBytes <= 65536)
            gopRowBytes = (uint32_t)rowVideo.v_rowBytes;
        else
            gopRowBytes = width * 4;
    }
    if (!diagnosticAnchorMapping) {
        PE_Video anchorVideo = {};
        if (!PE_current_console(&anchorVideo) && anchorVideo.v_depth == 32 &&
            anchorVideo.v_rowBytes <= 65536 &&
            anchorVideo.v_width == width && anchorVideo.v_height == height &&
            anchorVideo.v_baseAddr == mapping->getPhysicalAddress() && !anchorVideo.v_rotate) {
            mapping->retain();
            if (boot_progress_pulse_anchor(mapping->getVirtualAddress(), mapping->getLength(), width, height,
                                           (unsigned)anchorVideo.v_rowBytes))
                diagnosticAnchorMapping = mapping;
            else
                mapping->release();
        }
    }
    native_legacy_gop_mapping_checkpoint();
    unsigned enabled = 0;
    PE_parse_boot_argn("offline-legacy-unit-scale", &enabled, sizeof(enabled));
    if (!enabled) return true;
    native_legacy_unit_scale_calls = native_legacy_unit_scale_calls + 1;
    native_legacy_unit_scale_status = 1;
    unsigned phase = 0;
    PE_parse_boot_argn("offline-legacy-phase", &phase, sizeof(phase));
    PE_Video video = {};
    if (enabled < 1 || enabled > 3 || phase != 4 || unitScaleChosen || PE_current_console(&video) ||
        video.v_width != width || video.v_height != height || video.v_rotate ||
        mapping->getPhysicalAddress() != video.v_baseAddr) return false;
    unitScaleChosen = IORegistryEntry::fromPath("/chosen", gIODTPlane);
    if (!unitScaleChosen || !publishOrMatchWord(unitScaleChosen, "display-scale", enabled, unitScaleAdded) ||
        !publishOrMatchWord(unitScaleChosen, "display-rotation", video.v_rotate, unitRotationAdded)) {
        finishUnitScalePolicy(false);
        return false;
    }
    OSData *scale = OSDynamicCast(OSData, unitScaleChosen->getProperty("display-scale"));
    OSData *rotation = OSDynamicCast(OSData, unitScaleChosen->getProperty("display-rotation"));
    uint32_t actualScale = 0, actualRotation = 0;
    if (!scale || !rotation || scale->getLength() != 4 || rotation->getLength() != 4) {
        finishUnitScalePolicy(false);
        return false;
    }
    memcpy(&actualScale, scale->getBytesNoCopy(), 4);
    memcpy(&actualRotation, rotation->getBytesNoCopy(), 4);
    native_legacy_chosen_scale = actualScale;
    native_legacy_chosen_rotation = actualRotation;
    native_legacy_unit_scale_status = actualScale == enabled && actualRotation == video.v_rotate ? 0 : 2;
    if (native_legacy_unit_scale_status) { finishUnitScalePolicy(false); return false; }
    return true;
}

__attribute__((noreturn, noinline)) void native_legacy_backend_guard(unsigned slot, void *object, void *caller) {
    native_legacy_guard_slot = slot;
    native_legacy_guard_object = (uintptr_t)object;
    native_legacy_guard_caller = (uintptr_t)caller;
    panic("NativeLegacyDisplay: leaf=%u caller=%llx stage=%u PM=%u swap=%u/%u copy=%08x bytes=%llu retire=%u handoff=%u/%u",
          slot, (uint64_t)(uintptr_t)caller, native_legacy_stage, native_legacy_pm_stage,
          native_legacy_swap_validation_result, native_legacy_swap_validation_reason,
          (unsigned)native_legacy_transfer_status, native_legacy_transfer_bytes, native_legacy_retirement_calls,
          native_legacy_prepare_reason, native_legacy_prepare_attempts);
}

void native_legacy_display_probe(void) {
    if (native_legacy_stage) return;
    native_legacy_stage = 1;
    void *handle = OSMetaClass::preModLoad(g_kernel_kmod_info.name);
    if (!handle) { native_legacy_display_checkpoint(); return; }
    native_legacy_display_static_init();
    native_gop_presenter_static_init();
    native_legacy_meta_status = OSMetaClass::postModLoad(handle);
    if (native_legacy_meta_status) { native_legacy_display_checkpoint(); return; }
    PE_Video video = {};
    native_legacy_stage = 2;
    if (PE_current_console(&video) || !video.v_baseAddr || !video.v_width || !video.v_height || video.v_depth != 32 ||
        video.v_rotate || video.v_width > 16384 || video.v_height > 16384 || video.v_rowBytes < video.v_width * 4 ||
        video.v_rowBytes > UINT64_MAX / video.v_height) {
        native_legacy_display_checkpoint();
        return;
    }
    IOService *display = native_legacy_display_allocate();
    native_legacy_object = (uintptr_t)display;
    if (!display) { native_legacy_display_checkpoint(); return; }
    native_legacy_object_size = display->getMetaClass()->getClassSize();
    native_legacy_parent_match = (display->metaCast("IOMobileFramebufferLegacy") && display->metaCast("IOMobileFramebuffer") && display->metaCast("IOService"));
    native_legacy_stage = 3;
    native_legacy_init_result = display->init();
    unsigned phase = 1;
    PE_parse_boot_argn("offline-legacy-phase", &phase, sizeof(phase));
    if (native_legacy_init_result && (phase == 2 || phase == 3 || phase == 4)) {
        pendingLegacyDisplay = display;
        return;
    }
    native_legacy_stage = 7;
    display->release();
    native_legacy_released = 1;
    native_legacy_stage = 8;
    native_legacy_display_checkpoint();
}

static void fuxiDisplayDiagThread(void *, wait_result_t) {
    // Periodically refresh the GOP GPU HUD overlay when gpu-hud=1 (covers idle screens and pre-transfer boot).
    for (unsigned sec = 0; sec < 180; ++sec) {
        fuxiDrawGpuHud();
        IOSleep(1000);
        if ((sec == 45 || sec == 75) && native_legacy_transfer_calls == 0) {
            if (sec == 45) {
                disableConsoleOutput = FALSE;
                PE_initialize_console(nullptr, kPETextMode);
            }
            PE_Video v = {};
            int vrc = PE_current_console(&v);
            printf("\n=== fuxi-display-diag (t=%us, xfer=0) ===\n", sec);
            printf("display: stage=%u meta=%d init=%u surf=%d/%u dt=%u probe=%u start=%u scale=%d\n",
                   native_legacy_stage, native_legacy_meta_status, native_legacy_init_result,
                   native_legacy_surface_status, native_legacy_surface_found, native_legacy_dt_attached,
                   native_legacy_probe_match, native_legacy_start_result, native_legacy_unit_scale_status);
            printf("video: rc=%d base=%llx disp=%lu row=%lu %lux%lu depth=%lu gop=%llx/%llu (%ux%u)\n",
                   vrc, (unsigned long long)v.v_baseAddr, (unsigned long)v.v_display, (unsigned long)v.v_rowBytes,
                   (unsigned long)v.v_width, (unsigned long)v.v_height, (unsigned long)v.v_depth,
                   (unsigned long long)native_legacy_gop_physical, (unsigned long long)native_legacy_gop_bytes,
                   native_legacy_gop_width, native_legacy_gop_height);
            printf("aks: stage=%u status=0x%x opens=%u calls=%u | watchdog_policy=%d\n",
                   native_keyevents_stage, (unsigned)native_keyevents_status,
                   native_aks_opens, native_aks_calls, sheng_watchdog_policy_status);
            printf("gpu: stage=0x%x metal=%u done=%u addon=%d/0x%x zap=%d(%d,%d,%d,%d)\n",
                   native_gpu_power_stage, native_gpu_metal_stage, native_gpu_probe_done,
                   native_gpu_addon_stage, (unsigned)native_gpu_addon_status,
                   native_gpu_zap[0], native_gpu_zap[1], native_gpu_zap[3], native_gpu_zap[5], native_gpu_zap[7]);
            for (unsigned slot = 2; slot < 8; ++slot) {
                if (boot_progress_ext[slot][0]) printf("gpu-row[%u]: %.47s\n", slot, boot_progress_ext[slot]);
            }
        }
    }
    thread_terminate(current_thread());
}

void native_legacy_display_late_probe(void) {
    {
        thread_t thread = nullptr;
        if (kernel_thread_start(fuxiDisplayDiagThread, nullptr, &thread) == KERN_SUCCESS) thread_deallocate(thread);
    }
    native_keystore_probe();
    IOService *display = pendingLegacyDisplay;
    if (!display) { native_legacy_display_checkpoint(); return; }
    pendingLegacyDisplay = nullptr;
    native_legacy_surface_status = OSKextLoadKextWithIdentifier("com.apple.iokit.IOSurface");
    OSDictionary *matching = OSDictionary::withCapacity(1);
    {
        const OSObject *names[] = {OSString::withCString("IOCoreSurfaceRoot"), OSString::withCString("IOSurfaceRoot")};
        OSArray *list = names[0] && names[1] ? OSArray::withObjects(names, 2) : nullptr;
        if (!matching || !list || !matching->setObject(gIONameMatchKey, list)) OSSafeReleaseNULL(matching);
        OSSafeReleaseNULL(list);
        for (const OSObject *name : names) if (name) name->release();
    }
    IOService *surface = matching ? IOService::waitForMatchingService(matching, 5000000000ULL) : nullptr;
    native_legacy_surface_found = surface != nullptr;
    OSSafeReleaseNULL(surface);
    OSSafeReleaseNULL(matching);
    PE_Video video = {};
    if (!native_legacy_surface_status && native_legacy_surface_found && !PE_current_console(&video) &&
        video.v_baseAddr && video.v_width && video.v_height && video.v_depth == 32 &&
        !video.v_rotate && video.v_width <= 16384 && video.v_height <= 16384 &&
        video.v_rowBytes >= video.v_width * 4 && video.v_rowBytes <= UINT64_MAX / video.v_height) {
        native_legacy_video_base = video.v_baseAddr;
        native_legacy_video_bytes = video.v_rowBytes * video.v_height;
        native_legacy_stage = 4;
        IOService *nub = new IOService;
        native_legacy_nub = (uintptr_t)nub;
        bool nubAttached = false, nubStarted = false, attached = false, started = false;
        IORegistryEntry *displayTreeParent = nullptr;
        bool dtAttached = false;
        IOService *parent = IOService::getResourceService();
        IODeviceMemory *memory = IODeviceMemory::withRange(video.v_baseAddr, video.v_rowBytes * video.v_height);
        OSArray *ranges = OSArray::withCapacity(1);
        if (nub && memory && ranges && parent && nub->init()) {
            ranges->setObject(memory);
            nub->setDeviceMemory(ranges);
            nub->setName("NativeGOPFramebuffer");
            nubAttached = nub->attach(parent);
            if (nubAttached) nubStarted = nub->start(parent);
            if (nubStarted) {
                unsigned phase = 0;
                PE_parse_boot_argn("offline-legacy-phase", &phase, sizeof(phase));
                if (phase == 4) {
                    displayTreeParent = IORegistryEntry::fromPath("/arm-io", gIODTPlane);
                    const char type[] = "display-subsystem";
                    OSData *data = OSData::withBytes(type, sizeof(type));
                    if (displayTreeParent && data && nub->setProperty("device_type", data)) {
                        nub->setName("gop-display", gIODTPlane);
                        dtAttached = nub->attachToParent(displayTreeParent, gIODTPlane);
                    }
                    OSSafeReleaseNULL(data);
                    native_legacy_dt_attached = dtAttached;
                }
                if (phase == 3) {
                    IOService *presenter = native_gop_presenter_create();
                    bool presenterAttached = false;
                    if (presenter && presenter->init() && (presenterAttached = presenter->attach(nub)) && presenter->start(nub)) {
                        activeGOPPresenter = presenter;
                        activeGOPNub = nub;
                        nub = nullptr;
                        nubAttached = false;
                        nubStarted = false;
                    } else {
                        if (presenterAttached) presenter->detach(nub);
                        OSSafeReleaseNULL(presenter);
                    }
                } else {
                    SInt32 score = 0;
                    native_legacy_probe_match = (phase != 4 || dtAttached) && display->probe(nub, &score) == display;
                    if (native_legacy_probe_match) attached = display->attach(nub);
                    if (attached) {
                        native_legacy_stage = 5;
                        started = display->start(nub);
                        native_legacy_start_result = started;
                    }
                    if (started && phase == 4) {
                        activeLegacyDisplay = display;
                        activeGOPNub = nub;
                        native_legacy_stage = 10;
                        {
                            unsigned gpu = 0;
                            PE_parse_boot_argn("fb-gpu", &gpu, sizeof gpu);
                            if (gpu == 1) {
                                IOService *handoff = native_gop_presenter_create();
                                IOService *home = IOService::getResourceService();
                                bool handoffAttached = false;
                                if (handoff && home) native_gop_presenter_set_source(handoff, nub);
                                if (handoff && home && handoff->init() && (handoffAttached = handoff->attach(home)) && handoff->start(home))
                                    gpuHandoffPresenter = handoff;
                                else {
                                    if (handoffAttached) handoff->detach(home);
                                    OSSafeReleaseNULL(handoff);
                                }
                            }
                        }
                        finishUnitScalePolicy(true);
                        OSSafeReleaseNULL(displayTreeParent);
                        native_legacy_display_checkpoint();
                        // Bring up Adreno 740 and publish AGXAccelerator BEFORE launchd/backboardd starts
                        // so CARenderServer discovers Metal on its very first IOServiceMatching("IOAcceleratorES").
                        sheng_gpu_power_probe();
                        for (unsigned tick = 0; tick < 32 && !native_gpu_probe_done && native_gpu_metal_stage < 5; ++tick) {
                            fuxiDrawGpuHud();
                            IOSleep(250);
                        }
                        fuxiDrawGpuHud();
                        return;
                    }
                }
            }
        }
        native_legacy_stage = 6;
        finishUnitScalePolicy(false);
        if (started) display->stop(nub);
        if (attached) display->detach(nub);
        if (dtAttached) nub->detachFromParent(displayTreeParent, gIODTPlane);
        if (nubStarted) nub->stop(parent);
        if (nubAttached) nub->detach(parent);
        OSSafeReleaseNULL(ranges);
        OSSafeReleaseNULL(memory);
        OSSafeReleaseNULL(nub);
        OSSafeReleaseNULL(displayTreeParent);
    }
    native_legacy_stage = 7;
    display->release();
    native_legacy_released = 1;
    native_legacy_stage = 8;
    native_legacy_display_checkpoint();
}
}
