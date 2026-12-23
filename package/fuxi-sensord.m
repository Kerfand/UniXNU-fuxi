// SPDX-License-Identifier: MIT
// fuxi r404: the ambient light sensor and the compass (device motion) as virtual HID services, from user space.
//
// IOHIDEventDriver cannot parse ambient light, and the compass fusion (SensorsCompass.c, 21 KB) does not fit in the kernel image, so the
// kernel only streams (FuxiSpuClient selector 7) and this daemon publishes what iOS looks for:
//   0xff00/4        ambient light events, for CoreBrightness in backboardd (auto-brightness)
//   0xff0c/8 and /4 CMDeviceMotionReport::Compass, for locationd's CLCompass7 (heading)
// iOS 27's report is 108 bytes; its first 88 bytes are the layout of iOS 16 that SensorsCompass.c builds, the rest stays zero.
#import <Foundation/Foundation.h>
#import <IOKit/IOKitLib.h>
#include <objc/message.h>
#include <dlfcn.h>
#include <mach/mach_time.h>
#include <math.h>
#include <notify.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/sysctl.h>
#include <time.h>
#include <unistd.h>
#include "SensorsCompass.h"

typedef CFTypeRef Ref;
typedef struct {   // IOKit's callback table, version 2 (__IOHIDServiceClientCreateVirtual copies 0x38 bytes)
    int64_t version;
    void (*notify)(void *target, void *context, Ref service, uint32_t type, CFDictionaryRef property);
    bool (*setProperty)(void *target, void *context, Ref service, CFStringRef key, CFTypeRef value);
    CFTypeRef (*copyProperty)(void *target, void *context, Ref service, CFStringRef key);
    Ref (*copyEvent)(void *target, void *context, Ref service, uint32_t type, Ref matching, uint32_t options);
    int (*setOutputEvent)(void *target, void *context, Ref service, Ref event);
    Ref (*copyMatchingEvent)(void *target, void *context, Ref service, CFDictionaryRef matching);
} Callbacks;
static Ref (*clientCreate)(CFAllocatorRef, int type, CFDictionaryRef);
static void (*clientQueue)(Ref, dispatch_queue_t);
static void (*clientActivate)(Ref);
static void (*clientReset)(Ref, void (*)(void *, void *, Ref), void *, void *);
static Ref (*serviceCreate)(Ref, CFDictionaryRef, const Callbacks *, void *, void *);
static bool (*dispatchEvent)(Ref, Ref);
static Ref (*lightEvent)(CFAllocatorRef, uint64_t ts, uint32_t level, uint32_t options);
static Ref (*vendorEvent)(CFAllocatorRef, uint64_t ts, uint32_t page, uint32_t usage, uint32_t version, const uint8_t *, CFIndex, uint32_t options);

typedef struct {uint64_t ts; int32_t v[4]; int32_t acc; uint32_t type;} Sample;
typedef struct {uint32_t cursor, count, light, lightCount; Sample s[64];} Poll;
enum {kLight, kMotion, kMotion9, kServices, kReportBytes = 108};
static const uint16_t kPage[kServices] = {0xff00, 0xff0c, 0xff0c}, kUsage[kServices] = {4, 8, 4};
static const char *const kName[kServices] = {"light", "motion", "motion9"};

static dispatch_queue_t gQueue;
static dispatch_source_t gTimer;
static io_connect_t gConnect;
static Ref gClient, gService[kServices];
static NSMutableDictionary *gProps[kServices];
static uint32_t gInterval[kServices], gDemand, gCursor, gLight, gLightSeen, gReports;
static uint64_t gLightAt, gPeriodMs, gSavedAt;
static SnsCompass gCompass;
static uint8_t gReport[kReportBytes];
static bool gHaveReport;
static int32_t gSavedBias[3];
static const char kBiasPath[] = "/private/var/db/fuxi-mag-bias.bin";

static void setPeriod(uint64_t ms)
{
    if (ms == gPeriodMs) return;
    gPeriodMs = ms;
    dispatch_source_set_timer(gTimer, dispatch_time(DISPATCH_TIME_NOW, 0), ms * NSEC_PER_MSEC, ms * NSEC_PER_MSEC / 10);
}
static Ref makeEvent(int k)
{
    if (k == kLight) return lightEvent(NULL, mach_absolute_time(), gLight, 0);
    return gHaveReport ? vendorEvent(NULL, mach_absolute_time(), kPage[k], kUsage[k], 0, gReport, sizeof gReport, 0) : NULL;
}
static void send(int k)
{
    Ref e = gService[k] ? makeEvent(k) : NULL;
    if (!e) return;
    dispatchEvent(gService[k], e);
    CFRelease(e);
}
static void updateDemand(void)
{
    uint32_t want = 0;
    for (int k = kMotion; k < kServices; ++k)
        if (gInterval[k] && (!want || gInterval[k] < want)) want = gInterval[k];
    if (!gDemand && want) {
        FILE *f = fopen(kBiasPath, "rb");
        uint8_t b[SNS_COMPASS_PERSIST_BYTES];
        sns_compass_init(&gCompass);
        sns_compass_set_mode(&gCompass, SNS_COMPASS_MODE_FUSION);
        const bool ok = f && fread(b, 1, sizeof b, f) == sizeof b && !sns_compass_decode_persisted_bias(b, gSavedBias);
        if (ok) sns_compass_load_persisted_mag_bias(&gCompass, gSavedBias);
        if (f) fclose(f);
        gHaveReport = false;
        printf("[fuxi-sensord] compass on, %u us, saved bias %d\n", want, ok);
    } else if (gDemand && !want) printf("[fuxi-sensord] compass off after %u reports\n", gReports);
    gDemand = want;
    setPeriod(want ? 20 : 250);
}
static void onNotify(void *t, void *c, Ref s, uint32_t type, CFDictionaryRef p) {(void)t; (void)c; (void)s; (void)type; (void)p;}
static bool onSet(void *t, void *c, Ref s, CFStringRef key, CFTypeRef value)
{
    (void)c; (void)s;
    const int k = (int)(intptr_t)t;
    static unsigned logged;
    if (logged++ < 40) printf("[fuxi-sensord] %s set %s = %.60s\n", kName[k], ((__bridge NSString *)key).UTF8String, [(__bridge id)value description].UTF8String);
    if (value) gProps[k][(__bridge NSString *)key] = (__bridge id)value;
    if (CFEqual(key, CFSTR("ReportInterval")) && [(__bridge id)value isKindOfClass:NSNumber.class]) {
        gInterval[k] = [(__bridge NSNumber *)value unsignedIntValue];
        if (k == kLight) {if (gLightSeen) send(kLight);} else updateDemand();
    }
    return true;
}
static CFTypeRef onCopy(void *t, void *c, Ref s, CFStringRef key)
{
    (void)c; (void)s;
    const int k = (int)(intptr_t)t;
    id v = gProps[k][(__bridge NSString *)key];
    static NSMutableSet *asked;
    if (!asked) asked = [NSMutableSet set];
    NSString *line = [NSString stringWithFormat:@"%s asks %@", kName[k], (__bridge NSString *)key];
    if (!v && asked.count < 60 && ![asked containsObject:line]) {[asked addObject:line]; printf("[fuxi-sensord] %s: none\n", line.UTF8String);}
    return v ? CFBridgingRetain(v) : NULL;
}
static Ref onEvent(void *t, void *c, Ref s, uint32_t type, Ref m, uint32_t o)
{
    (void)c; (void)s; (void)m; (void)o;
    const int k = (int)(intptr_t)t;
    return type == (k == kLight ? 12u : 1u) ? makeEvent(k) : NULL;
}
static int onOutput(void *t, void *c, Ref s, Ref e) {(void)t; (void)c; (void)s; (void)e; return kIOReturnUnsupported;}
static Ref onMatching(void *t, void *c, Ref s, CFDictionaryRef m) {(void)c; (void)s; (void)m; return makeEvent((int)(intptr_t)t);}
static const Callbacks kCallbacks = {2, onNotify, onSet, onCopy, onEvent, onOutput, onMatching};

static bool openKernel(void)
{
    NSDictionary *match = @{@"IOPropertyMatch": @{@"Product": @"Pagani Orientation"}, @"IOProviderClass": @"IOHIDDevice"};
    static time_t next;
    if (time(NULL) < next) return false;
    next = time(NULL) + 10;
    io_service_t s = IOServiceGetMatchingService(0, (CFDictionaryRef)CFBridgingRetain(match));
    if (!s) return false;
    const kern_return_t r = IOServiceOpen(s, mach_task_self(), 0x61736864 /* 'ashd' */, &gConnect);
    IOObjectRelease(s);
    static unsigned logged;
    if (logged++ < 5) printf("[fuxi-sensord] kernel link %#x\n", r);
    return r == 0;
}
static void saveBias(void)
{
    int32_t b[3];
    uint8_t out[SNS_COMPASS_PERSIST_BYTES];
    const uint64_t t = clock_gettime_nsec_np(CLOCK_MONOTONIC) / NSEC_PER_SEC;
    if (t < gSavedAt + 10) return;
    gSavedAt = t;
    if (sns_compass_get_persistable_bias(&gCompass, b) || sns_compass_bias_drift_mut(b, gSavedBias) < 2000u || sns_compass_encode_persisted_bias(b, out)) return;
    FILE *f = fopen(kBiasPath, "wb");
    if (!f) return;
    if (fwrite(out, 1, sizeof out, f) == sizeof out) memcpy(gSavedBias, b, sizeof b);
    fclose(f);
}
static void poll(void)
{
    static Poll p;
    const uint32_t in[2] = {gDemand, gCursor};
    size_t n = sizeof p;
    if (!gConnect && !openKernel()) return;
    const kern_return_t r = IOConnectCallStructMethod(gConnect, 7, in, sizeof in, &p, &n);
    static unsigned failed;
    if (r || n < 16) {if (failed++ < 5) printf("[fuxi-sensord] poll %#x\n", r); return;}
    gCursor = p.cursor;
    const uint64_t t = clock_gettime_nsec_np(CLOCK_MONOTONIC) / NSEC_PER_MSEC;
    if (p.lightCount && (p.lightCount != gLightSeen || t - gLightAt >= 1000)) {   // the sensor reports changes; CoreBrightness's filter wants a rate
        static unsigned logged;
        if (p.light != gLight && logged++ < 20) printf("[fuxi-sensord] light %u\n", p.light);
        gLight = p.light; gLightSeen = p.lightCount; gLightAt = t;
        send(kLight);
    }
    bool fresh = false;
    for (uint32_t i = 0; gDemand && i < p.count && 16 + (i + 1) * sizeof(Sample) <= n; ++i) {
        const Sample *s = &p.s[i];
        int32_t heading = 0;
        switch (s->type) {
        case 1:
            sns_compass_set_accel(&gCompass, s->v);
            if (!sns_compass_build_report(&gCompass, gReport, &heading)) fresh = true;
            break;
        case 2: sns_compass_set_gyro_ts(&gCompass, s->v, s->ts); break;
        case 3: sns_compass_set_mag(&gCompass, s->v, s->acc); break;
        case 4: sns_compass_set_mag_cal(&gCompass, s->v, s->acc); break;
        case 5: sns_compass_set_rotv(&gCompass, (const uint32_t *)s->v, s->acc); break;
        default: break;
        }
    }
    if (!fresh) return;
    gHaveReport = true;
    for (int k = kMotion; k < kServices; ++k) if (gInterval[k]) send(k);
    if (++gReports % 250 == 1)
        printf("[fuxi-sensord] heading %d.%d mag %d raw %d %d %d bias src %d (%d %d %d) cal %d disturbed %d\n", gCompass.last_heading_mdeg / 1000,
               gCompass.last_heading_mdeg / 100 % 10, gCompass.last_mag_heading_mdeg / 1000, gCompass.mag_raw[0] >> 16, gCompass.mag_raw[1] >> 16,
               gCompass.mag_raw[2] >> 16, gCompass.active_bias_src, gCompass.active_bias[0] >> 16, gCompass.active_bias[1] >> 16,
               gCompass.active_bias[2] >> 16, gCompass.mag_cal_acc, gCompass.mag_disturbed);
    saveBias();
}
static void onReset(void *t, void *c, Ref client)
{
    (void)t; (void)c; (void)client;
    printf("[fuxi-sensord] HID server restarted\n");
    exit(0);   // launchd starts the job again, and the services with it
}
static void publish(void)
{
    if (!gClient) {
        gClient = clientCreate(NULL, 1 /* monitor */, NULL);
        if (!gClient) return;
        clientReset(gClient, onReset, NULL, NULL);
        clientQueue(gClient, gQueue);
        if (clientActivate) clientActivate(gClient);
    }
    bool all = true;
    for (int k = 0; k < kServices; ++k) {
        if (gService[k]) continue;
        gProps[k] = [@{@"PrimaryUsagePage": @(kPage[k]), @"PrimaryUsage": @(kUsage[k]), @"Built-In": @YES, @"HIDDefaultBehavior": @YES,
                       @"DeviceUsagePairs": @[@{@"DeviceUsagePage": @(kPage[k]), @"DeviceUsage": @(kUsage[k])}], @"Transport": @"SPU",
                       @"Product": [NSString stringWithFormat:@"Fuxi %s", kName[k]], @"VendorID": @0, @"ProductID": @(0x200 + k),
                       @"ReportInterval": @0} mutableCopy];
        if (k == kLight) {
            gProps[k][@"Orientation"] = @1;
            gProps[k][@"Placement"] = @1;
            gProps[k][@"SensorLocation"] = @1;
        }
        gService[k] = serviceCreate(gClient, (__bridge CFDictionaryRef)gProps[k], &kCallbacks, (void *)(intptr_t)k, NULL);
        static unsigned logged;
        if (gService[k] || logged++ < 6) printf("[fuxi-sensord] service %s %s\n", kName[k], gService[k] ? "up" : "refused");
        all = all && gService[k];
    }
    if (!all) return;
    dispatch_source_set_event_handler(gTimer, ^{@autoreleasepool {poll();}});
    setPeriod(250);
}
static void askBrightness(void)
{
    dlopen("/System/Library/PrivateFrameworks/CoreBrightness.framework/CoreBrightness", RTLD_NOW);
    id c = [NSClassFromString(@"BrightnessSystemClient") new];
    for (NSString *key in @[@"BLControlAlsSupported", @"DisplayBrightnessAuto"]) {
        SEL s = NSSelectorFromString(@"copyPropertyForKey:");
        if (![c respondsToSelector:s]) break;
        CFTypeRef (*copy)(id, SEL, id) = (CFTypeRef (*)(id, SEL, id))[c methodForSelector:s];
        id v = CFBridgingRelease(copy(c, s, key));
        printf("[fuxi-sensord] %s = %.60s\n", key.UTF8String, [v description].UTF8String ?: "none");
    }
}

typedef struct {
    uint32_t version, seq, valid, status, tech_mask;
    uint32_t sv_reported, sv_tracked, sv_used, max_snr_x10, has_alt;
    uint64_t utc_ms, lat_bits, lon_bits;
    uint32_t hacc_bits, alt_bits, vacc_bits, speed_bits, heading_bits, reserved;
} FuxiGnssFix;

typedef struct { double latitude; double longitude; } FuxiCoord2D;
static dispatch_source_t gGnssTimer;

static void gnssBridgeStart(void)
{
    dispatch_queue_t q = dispatch_queue_create("org.unixnu.fuxi.gnss", DISPATCH_QUEUE_SERIAL);
    gGnssTimer = dispatch_source_create(DISPATCH_SOURCE_TYPE_TIMER, 0, 0, q);
    __block io_service_t gnssSvc = 0;
    __block uint32_t lastSeq = 0;
    __block uint32_t fedCount = 0;
    __block bool svLogged = false;
    __block id simMgr = nil;
    __block bool simStarted = false;
    dispatch_source_set_timer(gGnssTimer, dispatch_time(DISPATCH_TIME_NOW, 15 * NSEC_PER_SEC), 1 * NSEC_PER_SEC, 200 * NSEC_PER_MSEC);
    dispatch_source_set_event_handler(gGnssTimer, ^{@autoreleasepool {
        if (!gnssSvc) {
            gnssSvc = IOServiceGetMatchingService(0, IOServiceNameMatching("FuxiGnss"));
            if (!gnssSvc) return;
            printf("[fuxi-sensord] gnss: connected to FuxiGnss IOService\n");
            dlopen("/System/Library/Frameworks/CoreLocation.framework/CoreLocation", RTLD_NOW);
            Class simCls = NSClassFromString(@"CLSimulationManager");
            if (simCls) simMgr = [simCls new];
            if (simMgr) {
                SEL setDeliv = NSSelectorFromString(@"setLocationDeliveryBehavior:");
                if ([simMgr respondsToSelector:setDeliv]) ((void (*)(id, SEL, uint8_t))objc_msgSend)(simMgr, setDeliv, 2);
                SEL setRep = NSSelectorFromString(@"setLocationRepeatBehavior:");
                if ([simMgr respondsToSelector:setRep]) ((void (*)(id, SEL, uint8_t))objc_msgSend)(simMgr, setRep, 0);
                printf("[fuxi-sensord] gnss: CLSimulationManager ready\n");
            }
        }
        CFTypeRef prop = IORegistryEntryCreateCFProperty(gnssSvc, CFSTR("fuxi-gnss-fix"), kCFAllocatorDefault, 0);
        if (!prop) return;
        if (CFGetTypeID(prop) != CFDataGetTypeID() || CFDataGetLength((CFDataRef)prop) != (CFIndex)sizeof(FuxiGnssFix)) {
            CFRelease(prop);
            return;
        }
        FuxiGnssFix fix;
        CFDataGetBytes((CFDataRef)prop, CFRangeMake(0, sizeof fix), (UInt8 *)&fix);
        CFRelease(prop);
        if (fix.seq == lastSeq) return;
        lastSeq = fix.seq;
        if (!svLogged && fix.sv_reported > 0) {
            svLogged = true;
            printf("[fuxi-sensord] gnss: SV stream active (trk=%u/%u max_snr=%u.%u)\n",
                   fix.sv_tracked, fix.sv_reported, fix.max_snr_x10 / 10u, fix.max_snr_x10 % 10u);
        }
        if (!fix.valid) return;
        if (!simMgr) {
            dlopen("/System/Library/Frameworks/CoreLocation.framework/CoreLocation", RTLD_NOW);
            Class simCls = NSClassFromString(@"CLSimulationManager");
            if (simCls) simMgr = [simCls new];
            if (!simMgr) {
                static bool warned = false;
                if (!warned) { warned = true; printf("[fuxi-sensord] gnss: CLSimulationManager unavailable\n"); }
                return;
            }
            SEL setDeliv = NSSelectorFromString(@"setLocationDeliveryBehavior:");
            if ([simMgr respondsToSelector:setDeliv]) ((void (*)(id, SEL, uint8_t))objc_msgSend)(simMgr, setDeliv, 2);
            SEL setRep = NSSelectorFromString(@"setLocationRepeatBehavior:");
            if ([simMgr respondsToSelector:setRep]) ((void (*)(id, SEL, uint8_t))objc_msgSend)(simMgr, setRep, 0);
        }
        Class locCls = NSClassFromString(@"CLLocation");
        if (!locCls) return;
        double lat = 0, lon = 0;
        float hacc = 10.0f, alt = 0.0f, vacc = -1.0f, speed = -1.0f, heading = -1.0f;
        memcpy(&lat, &fix.lat_bits, sizeof lat);
        memcpy(&lon, &fix.lon_bits, sizeof lon);
        if (fix.hacc_bits) memcpy(&hacc, &fix.hacc_bits, sizeof hacc);
        if (fix.has_alt) {
            memcpy(&alt, &fix.alt_bits, sizeof alt);
            if (fix.vacc_bits) memcpy(&vacc, &fix.vacc_bits, sizeof vacc);
            else vacc = 10.0f;
        }
        if (fix.speed_bits) memcpy(&speed, &fix.speed_bits, sizeof speed);
        if (fix.heading_bits) memcpy(&heading, &fix.heading_bits, sizeof heading);
        FuxiCoord2D coord = {lat, lon};
        NSDate *ts = fix.utc_ms ? [NSDate dateWithTimeIntervalSince1970:(double)fix.utc_ms / 1000.0] : [NSDate date];
        SEL initSel = NSSelectorFromString(@"initWithCoordinate:altitude:horizontalAccuracy:verticalAccuracy:course:speed:timestamp:");
        id loc = ((id (*)(id, SEL, FuxiCoord2D, double, double, double, double, double, id))objc_msgSend)(
            [locCls alloc], initSel, coord, (double)alt, (double)hacc, (double)vacc, (double)heading, (double)speed, ts);
        if (!loc) return;
        SEL clrSel = NSSelectorFromString(@"clearSimulatedLocations");
        SEL appSel = NSSelectorFromString(@"appendSimulatedLocation:");
        SEL startSel = NSSelectorFromString(@"startLocationSimulation");
        SEL flushSel = NSSelectorFromString(@"flush");
        if ([simMgr respondsToSelector:clrSel]) ((void (*)(id, SEL))objc_msgSend)(simMgr, clrSel);
        if ([simMgr respondsToSelector:appSel]) ((void (*)(id, SEL, id))objc_msgSend)(simMgr, appSel, loc);
        if (!simStarted && [simMgr respondsToSelector:startSel]) {
            ((void (*)(id, SEL))objc_msgSend)(simMgr, startSel);
            simStarted = true;
        }
        if ([simMgr respondsToSelector:flushSel]) ((void (*)(id, SEL))objc_msgSend)(simMgr, flushSel);
        if (++fedCount <= 5 || fedCount % 30 == 0) {
            /* NEVER print raw lat/lon coordinates! */
            printf("[fuxi-sensord] gnss->CoreLocation fix #%u seq=%u sv_used=%u hacc=%.1fm\n",
                   fedCount, fix.seq, fix.sv_used, (double)hacc);
        }
    }});
    dispatch_activate(gGnssTimer);
}

static void ensurePurpleBuddyComplete(void);

void fxSensorsStart(void)
{
    ensurePurpleBuddyComplete();
    gnssBridgeStart();
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 40 * NSEC_PER_SEC), dispatch_get_global_queue(0, 0), ^{@autoreleasepool {askBrightness();}});
    void *h = dlopen("/System/Library/Frameworks/IOKit.framework/IOKit", RTLD_NOW);
#define SYM(v, n) *(void **)&v = h ? dlsym(h, n) : NULL
    SYM(clientCreate, "IOHIDEventSystemClientCreateWithType");
    SYM(clientQueue, "IOHIDEventSystemClientSetDispatchQueue");
    SYM(clientActivate, "IOHIDEventSystemClientActivate");
    SYM(clientReset, "IOHIDEventSystemClientRegisterResetCallback");
    SYM(serviceCreate, "IOHIDVirtualServiceClientCreateWithCallbacks");
    SYM(dispatchEvent, "IOHIDVirtualServiceClientDispatchEvent");
    SYM(lightEvent, "IOHIDEventCreateAmbientLightSensorEvent");
    SYM(vendorEvent, "IOHIDEventCreateVendorDefinedEvent");
#undef SYM
    const bool ok = clientCreate && clientQueue && clientReset && serviceCreate && dispatchEvent && lightEvent && vendorEvent;
    printf("[fuxi-sensord] start, HID interface %s\n", ok ? "found" : "missing");
    if (!ok) return;
    gQueue = dispatch_queue_create("org.unixnu.fuxi.sensord", DISPATCH_QUEUE_SERIAL);
    gTimer = dispatch_source_create(DISPATCH_SOURCE_TYPE_TIMER, 0, 0, gQueue);
    dispatch_source_set_event_handler(gTimer, ^{@autoreleasepool {publish();}});
    setPeriod(1000);
    dispatch_activate(gTimer);
}

/* Ensure bluetoothd / audioaccessoryd / sharingd do not stay stuck in
 * BYSetupAssistantNeedsToRun()==true / buddyHasNotCompleted==true on persistent
 * Data volumes seeded without ForceNoBuddy / SetupLastExit. */
static int queryBuddyNeedsToRun(void)
{
    static int (*fn)(void);
    static bool resolved;
    if (!resolved) {
        resolved = true;
        void *h = dlopen("/System/Library/PrivateFrameworks/SetupAssistant.framework/SetupAssistant", RTLD_LAZY);
        if (h) *(void **)&fn = dlsym(h, "BYSetupAssistantNeedsToRun");
    }
    return fn ? (fn() ? 1 : 0) : -1;
}

static bool bootArgWantsSetup(void)
{
    char bootargs[1024] = {0};
    size_t len = sizeof(bootargs) - 1;
    if (sysctlbyname("kern.bootargs", bootargs, &len, NULL, 0) != 0) return false;
    return strstr(bootargs, "setup=1") != NULL || strstr(bootargs, "data-reset=2") != NULL;
}

static void syncPurpleBuddyPrefs(NSDate *exitDate)
{
    const CFStringRef domain = CFSTR("com.apple.purplebuddy");
    const CFStringRef users[2] = {CFSTR("mobile"), kCFPreferencesCurrentUser};
    for (int i = 0; i < 2; i++) {
        CFStringRef user = users[i];
        CFPreferencesSetValue(CFSTR("ForceNoBuddy"), kCFBooleanTrue, domain, user, kCFPreferencesAnyHost);
        CFPreferencesSetValue(CFSTR("SetupDone"), kCFBooleanTrue, domain, user, kCFPreferencesAnyHost);
        CFPreferencesSetValue(CFSTR("SetupFinishedAllSteps"), kCFBooleanTrue, domain, user, kCFPreferencesAnyHost);
        CFPreferencesSetValue(CFSTR("SetupVersion"), (__bridge CFNumberRef)@27, domain, user, kCFPreferencesAnyHost);
        CFPreferencesSetValue(CFSTR("UserChoseLanguage"), kCFBooleanTrue, domain, user, kCFPreferencesAnyHost);
        CFPreferencesSetValue(CFSTR("SetupLastExit"), (__bridge CFDateRef)exitDate, domain, user, kCFPreferencesAnyHost);
        CFPreferencesSetValue(CFSTR("daemonizeNeedsToRun"), kCFBooleanFalse, domain, user, kCFPreferencesAnyHost);
        CFPreferencesSetValue(CFSTR("SetupState"), NULL, domain, user, kCFPreferencesAnyHost);
        CFPreferencesSynchronize(domain, user, kCFPreferencesAnyHost);
    }
}

static void ensurePurpleBuddyComplete(void)
{
    if (bootArgWantsSetup()) {
        printf("[fuxi-buddy] skipped (setup=1 boot-arg)\n");
        return;
    }
    const int before = queryBuddyNeedsToRun();
    NSString *mobilePath = @"/private/var/mobile/Library/Preferences/com.apple.purplebuddy.plist";
    NSMutableDictionary *d = [NSMutableDictionary dictionaryWithContentsOfFile:mobilePath];
    if (!d) d = [NSMutableDictionary dictionary];
    NSNumber *ver = d[@"SetupVersion"];
    BOOL badState = [d[@"SetupState"] isKindOfClass:[NSNumber class]];
    BOOL needsUpdate = (![d[@"ForceNoBuddy"] boolValue] || ![d[@"SetupDone"] boolValue] ||
                        ![d[@"SetupFinishedAllSteps"] boolValue] || !ver ||
                        [ver integerValue] < 27 || !d[@"SetupLastExit"] || badState);
    NSDate *exitDate = [d[@"SetupLastExit"] isKindOfClass:[NSDate class]] ? d[@"SetupLastExit"] : [NSDate date];
    if (needsUpdate || before == 1) {
        d[@"ForceNoBuddy"] = @YES;
        d[@"SetupDone"] = @YES;
        d[@"SetupFinishedAllSteps"] = @YES;
        d[@"SetupVersion"] = @27;
        d[@"UserChoseLanguage"] = @YES;
        d[@"SetupLastExit"] = exitDate;
        d[@"daemonizeNeedsToRun"] = @NO;
        if (badState) [d removeObjectForKey:@"SetupState"];
        NSData *bin = [NSPropertyListSerialization dataWithPropertyList:d
                                                                 format:NSPropertyListBinaryFormat_v1_0
                                                                options:0
                                                                  error:nil];
        if (bin) {
            if ([bin writeToFile:mobilePath atomically:YES]) {
                (void)chown([mobilePath fileSystemRepresentation], 501, 501);
                (void)chmod([mobilePath fileSystemRepresentation], 0644);
            }
            NSString *rootPath = @"/private/var/root/Library/Preferences/com.apple.purplebuddy.plist";
            if ([bin writeToFile:rootPath atomically:YES]) {
                (void)chmod([rootPath fileSystemRepresentation], 0644);
            }
        }
        syncPurpleBuddyPrefs(exitDate);
        notify_post("com.apple.purplebuddy.setupdone");
    }
    const int after = queryBuddyNeedsToRun();
    printf("[fuxi-buddy] ensure updated=%d needsToRun before=%d after=%d\n",
           needsUpdate || before == 1, before, after);
    /* Re-post once after cfprefsd and bluetoothd have registered their setupdone listeners. */
    const int delays[2] = {15, 50};
    for (int i = 0; i < 2; i++) {
        int sec = delays[i];
        dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)sec * NSEC_PER_SEC),
                       dispatch_get_global_queue(0, 0), ^{@autoreleasepool {
            syncPurpleBuddyPrefs(exitDate);
            notify_post("com.apple.purplebuddy.setupdone");
            printf("[fuxi-buddy] recheck t=%ds needsToRun=%d\n", sec, queryBuddyNeedsToRun());
        }});
    }
}

#ifdef FUXI_SENSORD_STANDALONE
int main(void)
{
    @autoreleasepool {
        setvbuf(stdout, NULL, _IOLBF, 0);
        ensurePurpleBuddyComplete();
        fxSensorsStart();
        dispatch_main();
    }
    return 0;
}
#endif
