// SPDX-License-Identifier: MIT
// FuxiDisplayWake.m: Enables Settings UI toggles and runtime bridging on Xiaomi 13 (fuxi, iOS 27) for:
//   1. Auto-Brightness (Settings -> Accessibility -> Display & Text Size -> Auto-Brightness)
//      via CBABModuleiOS addHIDServiceClient: registry-ID stand-in (fx-als.inc) + MobileGestalt.
//   2. Tap to Wake (Settings -> Accessibility -> Touch -> Tap to Wake)
//      via MobileGestalt WakeOnTapCapability + backboardd/SpringBoard preference sync.
//   3. Raise to Wake (Settings -> Display & Brightness -> Raise to Wake)
//      via CMWakeGestureManager +isWakeGestureAvailable + MobileGestalt DeviceSupportsRaiseToWake.
#import <Foundation/Foundation.h>
#include <dlfcn.h>
#include <mach/mach.h>
#include <objc/message.h>
#include <objc/runtime.h>
#include <os/log.h>
#include <string.h>

/* ---- 1. Auto-Brightness (CBABModuleiOS addHIDServiceClient: in backboardd) ---- */
static BOOL (*gOrigAddAls)(id, SEL, void *);

static BOOL fuxiAddAls(id self, SEL cmd, void *service) {
    static CFNumberRef (*registryID)(void *);
    static Boolean (*conforms)(void *, uint32_t, uint32_t);
    static CFMutableDictionaryRef (*idMatching)(uint64_t), (*nameMatching)(const char *);
    static uint32_t (*lookup)(uint32_t, CFDictionaryRef);
    static int (*entryID)(uint32_t, uint64_t *), (*drop)(uint32_t);
    static dispatch_once_t once;
    dispatch_once(&once, ^{
        registryID = (CFNumberRef (*)(void *))dlsym(RTLD_DEFAULT, "IOHIDServiceClientGetRegistryID");
        conforms = (Boolean (*)(void *, uint32_t, uint32_t))dlsym(RTLD_DEFAULT, "IOHIDServiceClientConformsTo");
        idMatching = (CFMutableDictionaryRef (*)(uint64_t))dlsym(RTLD_DEFAULT, "IORegistryEntryIDMatching");
        nameMatching = (CFMutableDictionaryRef (*)(const char *))dlsym(RTLD_DEFAULT, "IOServiceMatching");
        lookup = (uint32_t (*)(uint32_t, CFDictionaryRef))dlsym(RTLD_DEFAULT, "IOServiceGetMatchingService");
        entryID = (int (*)(uint32_t, uint64_t *))dlsym(RTLD_DEFAULT, "IORegistryEntryGetRegistryEntryID");
        drop = (int (*)(uint32_t))dlsym(RTLD_DEFAULT, "IOObjectRelease");
    });
    if (!service || !registryID || !conforms || !idMatching || !nameMatching || !lookup || !entryID || !drop ||
        !conforms(service, 0xff00, 4)) {
        return gOrigAddAls(self, cmd, service);
    }
    CFNumberRef *slot = (CFNumberRef *)((uint8_t *)service + 0x10);
    CFNumberRef own = registryID(service);
    uint64_t value = 0, entry = 0;
    if (own && *slot == own) CFNumberGetValue(own, kCFNumberSInt64Type, &value);
    uint32_t real = value ? lookup(0, idMatching(value)) : 0;
    uint32_t panel = real ? 0 : lookup(0, nameMatching("AppleARMBacklight"));
    if (panel) entryID(panel, &entry);
    if (real) drop(real);
    if (panel) drop(panel);
    if (!value || !entry) return gOrigAddAls(self, cmd, service);
    CFNumberRef other = CFNumberCreate(NULL, kCFNumberSInt64Type, &entry);
    *slot = other;
    BOOL ok = gOrigAddAls(self, cmd, service);
    *slot = own;
    if (other) CFRelease(other);
    return ok;
}

/* ---- 2. Raise to Wake (CMWakeGestureManager +isWakeGestureAvailable) ---- */
static BOOL fuxiWakeGestureAvailable(id self, SEL cmd) {
    (void)self; (void)cmd;
    return YES;
}

/* ---- 3. Settings Capability Hooks (AXSettings / Preferences / SpringBoard) ---- */
static BOOL (*gOrigSupportsTapToWake)(id, SEL);
static BOOL fuxiSupportsTapToWake(id self, SEL cmd) {
    (void)self; (void)cmd;
    return YES;
}

static BOOL (*gOrigSupportsAutoBrightness)(id, SEL);
static BOOL fuxiSupportsAutoBrightness(id self, SEL cmd) {
    (void)self; (void)cmd;
    return YES;
}

static id (*gOrigCopyProp)(id, SEL, id);
static id fuxiCopyProp(id self, SEL cmd, id key) {
    id res = gOrigCopyProp ? gOrigCopyProp(self, cmd, key) : nil;
    if ([key isKindOfClass:[NSString class]]) {
        NSString *k = (NSString *)key;
        if ([k isEqualToString:@"AutoBrightnessSupported"] ||
            [k isEqualToString:@"DisplayAutoBrightnessSupported"]) {
            return @YES;
        }
        if ([k isEqualToString:@"Supported"] && !res) {
            return @YES;
        }
    }
    return res;
}

static void fuxiSyncKernelWake(int ttw, int rtw) {
    typedef CFMutableDictionaryRef (*MatchFn)(const char *);
    typedef uint32_t (*GetSvcFn)(uint32_t, CFDictionaryRef);
    typedef int (*OpenFn)(uint32_t, uint32_t, uint32_t, uint32_t *);
    typedef int (*CallFn)(uint32_t, uint32_t, const uint64_t *, uint32_t, uint64_t *, uint32_t *);
    typedef int (*CloseFn)(uint32_t);
    typedef int (*RelFn)(uint32_t);
    static MatchFn matchFn; static GetSvcFn getSvcFn; static OpenFn openFn;
    static CallFn callFn; static CloseFn closeFn; static RelFn relFn;
    static dispatch_once_t once;
    dispatch_once(&once, ^{
        void *h = dlopen("/System/Library/Frameworks/IOKit.framework/IOKit", RTLD_LAZY);
        if (!h) h = RTLD_DEFAULT;
        matchFn = (MatchFn)dlsym(h, "IOServiceMatching");
        getSvcFn = (GetSvcFn)dlsym(h, "IOServiceGetMatchingService");
        openFn = (OpenFn)dlsym(h, "IOServiceOpen");
        callFn = (CallFn)dlsym(h, "IOConnectCallScalarMethod");
        closeFn = (CloseFn)dlsym(h, "IOServiceClose");
        relFn = (RelFn)dlsym(h, "IOObjectRelease");
    });
    if (!matchFn || !getSvcFn || !openFn || !callFn || !closeFn || !relFn) return;
    uint32_t svc = getSvcFn(0, matchFn("NativeHidInput"));
    if (!svc) return;
    uint32_t conn = 0;
    if (openFn(svc, mach_task_self(), 'ashd', &conn) == 0 && conn) {
        uint64_t in[2] = { ttw >= 0 ? (uint64_t)(ttw ? 1 : 0) : 0xFFFFFFFFull,
                           rtw >= 0 ? (uint64_t)(rtw ? 1 : 0) : 0xFFFFFFFFull };
        uint64_t out[2] = {0, 0};
        uint32_t outCnt = 2;
        callFn(conn, 9, in, 2, out, &outCnt);
        closeFn(conn);
    }
    relFn(svc);
}

static void (*gOrigSetTapToWake)(id, SEL, id, id);
static void fuxiSetTapToWake(id self, SEL cmd, id val, id spec) {
    if (gOrigSetTapToWake) gOrigSetTapToWake(self, cmd, val, spec);
    if ([val respondsToSelector:@selector(boolValue)]) {
        fuxiSyncKernelWake([val boolValue] ? 1 : 0, -1);
    }
}

static void hookInstance(const char *clsName, const char *selName, IMP repl, IMP *origOut) {
    Class c = objc_getClass(clsName);
    if (!c) return;
    Method m = class_getInstanceMethod(c, sel_registerName(selName));
    if (!m) return;
    IMP cur = method_getImplementation(m);
    if (cur == repl) return;
    IMP prev = method_setImplementation(m, repl);
    if (origOut && !*origOut) *origOut = prev;
}

static void hookClass(const char *clsName, const char *selName, IMP repl) {
    Class c = objc_getClass(clsName);
    if (!c) return;
    Method m = class_getClassMethod(c, sel_registerName(selName));
    if (!m) return;
    method_setImplementation(m, repl);
}

static void installHooks(void) {
    const char *prog = getprogname();
    if (!prog) return;

    /* CoreBrightness ALS stand-in in backboardd */
    if (strcmp(prog, "backboardd") == 0) {
        hookInstance("CBABModuleiOS", "addHIDServiceClient:", (IMP)fuxiAddAls, (IMP *)&gOrigAddAls);
    }

    /* Raise to Wake availability in SpringBoard, Preferences, backboardd */
    hookClass("CMWakeGestureManager", "isWakeGestureAvailable", (IMP)fuxiWakeGestureAvailable);
    hookClass("CMWakeGestureManager", "isWakeGestureOverrideEnabled", (IMP)fuxiWakeGestureAvailable);

    /* Tap to Wake & Auto-Brightness Settings visibility */
    dlopen("/System/Library/PrivateFrameworks/AccessibilityUtilities.framework/AccessibilityUtilities", RTLD_LAZY);
    dlopen("/System/Library/PrivateFrameworks/CoreBrightness.framework/CoreBrightness", RTLD_LAZY);
    hookInstance("AXSettings", "tapToWakeSupported", (IMP)fuxiSupportsTapToWake, (IMP *)&gOrigSupportsTapToWake);
    hookClass("AXSettings", "tapToWakeSupported", (IMP)fuxiSupportsTapToWake);
    hookInstance("BrightnessSystemClient", "isAutoBrightnessSupported", (IMP)fuxiSupportsAutoBrightness, (IMP *)&gOrigSupportsAutoBrightness);
    hookInstance("BrightnessSystemClient", "copyPropertyForKey:", (IMP)fuxiCopyProp, (IMP *)&gOrigCopyProp);
    hookInstance("AXTouchAndReachability", "setTapToWake:specifier:", (IMP)fuxiSetTapToWake, (IMP *)&gOrigSetTapToWake);
}

__attribute__((constructor))
static void fuxi_display_wake_init(void) {
    installHooks();
    [[NSNotificationCenter defaultCenter] addObserverForName:NSBundleDidLoadNotification
                                                      object:nil
                                                       queue:nil
                                                  usingBlock:^(__unused NSNotification *note) {
        installHooks();
    }];
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(2 * NSEC_PER_SEC)),
                   dispatch_get_main_queue(), ^{
        installHooks();
    });
}
