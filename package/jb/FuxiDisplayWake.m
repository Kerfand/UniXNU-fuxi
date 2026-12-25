// SPDX-License-Identifier: MIT
// FuxiDisplayWake.m: Enables Settings UI toggles and runtime bridging on Xiaomi 13 (fuxi, iOS 27) for:
//   1. Auto-Brightness (Settings -> Accessibility -> Display & Text Size -> Auto-Brightness)
//   2. Tap to Wake (Settings -> Accessibility -> Touch -> Tap to Wake)
//   3. Raise to Wake (Settings -> Display & Brightness -> Raise to Wake)
#import <Foundation/Foundation.h>
#include <dlfcn.h>
#include <objc/message.h>
#include <objc/runtime.h>
#include <os/log.h>
#include <string.h>
#include <sys/sysctl.h>

static NSString * const kFuxiWakeDomain = @"org.unixnu.fuxi.displaywake";

/* ---- Kernel sysctl bridge (works from sandboxed Preferences / SpringBoard / backboardd) ---- */
static int fuxiReadKernelWake(const char *name, int fallback) {
    int val = fallback;
    size_t len = sizeof(val);
    if (sysctlbyname(name, &val, &len, NULL, 0) == 0) {
        return val ? 1 : 0;
    }
    return fallback;
}

static void fuxiWriteKernelWake(const char *name, int val) {
    int v = val ? 1 : 0;
    (void)sysctlbyname(name, NULL, NULL, &v, sizeof(v));
}

static void fuxiSavePref(NSString *key, BOOL on) {
    CFPreferencesSetAppValue((__bridge CFStringRef)key,
                             on ? kCFBooleanTrue : kCFBooleanFalse,
                             (__bridge CFStringRef)kFuxiWakeDomain);
    CFPreferencesAppSynchronize((__bridge CFStringRef)kFuxiWakeDomain);
}

static BOOL fuxiLoadPref(NSString *key, BOOL defVal) {
    Boolean exists = false;
    Boolean v = CFPreferencesGetAppBooleanValue((__bridge CFStringRef)key,
                                                (__bridge CFStringRef)kFuxiWakeDomain,
                                                &exists);
    return exists ? (v ? YES : NO) : defVal;
}

/* ---- Auto-Brightness bridge (CoreBrightness BrightnessSystemClient + backboardd BKEnableALS) ---- */
static id fuxiBrightnessClient(void) {
    static id client = nil;
    static dispatch_once_t once;
    dispatch_once(&once, ^{
        dlopen("/System/Library/PrivateFrameworks/CoreBrightness.framework/CoreBrightness", RTLD_LAZY);
        Class cls = objc_getClass("BrightnessSystemClient");
        if (cls) client = [[cls alloc] init];
    });
    return client;
}

static BOOL fuxiReadAutoBrightness(void) {
    id client = fuxiBrightnessClient();
    if (client) {
        SEL copySel = sel_registerName("copyPropertyForKey:");
        if ([client respondsToSelector:copySel]) {
            id val = ((id (*)(id, SEL, id))objc_msgSend)(client, copySel, @"DisplayAutoBrightnessEnabled");
            if (!val) val = ((id (*)(id, SEL, id))objc_msgSend)(client, copySel, @"AutoBrightnessEnabled");
            if ([val respondsToSelector:@selector(boolValue)]) return [val boolValue];
        }
    }
    Boolean exists = false;
    Boolean bk = CFPreferencesGetAppBooleanValue(CFSTR("BKEnableALS"), CFSTR("com.apple.backboardd"), &exists);
    if (exists) return bk ? YES : NO;
    return fuxiLoadPref(@"AutoBrightness", YES);
}

static void fuxiWriteAutoBrightness(BOOL on) {
    fuxiSavePref(@"AutoBrightness", on);
    CFPreferencesSetAppValue(CFSTR("BKEnableALS"),
                             on ? kCFBooleanTrue : kCFBooleanFalse,
                             CFSTR("com.apple.backboardd"));
    CFPreferencesAppSynchronize(CFSTR("com.apple.backboardd"));
    id client = fuxiBrightnessClient();
    if (client) {
        SEL setSel = sel_registerName("setProperty:forKey:");
        if ([client respondsToSelector:setSel]) {
            NSNumber *num = on ? @YES : @NO;
            ((BOOL (*)(id, SEL, id, id))objc_msgSend)(client, setSel, num, @"DisplayAutoBrightnessEnabled");
            ((BOOL (*)(id, SEL, id, id))objc_msgSend)(client, setSel, num, @"AutoBrightnessEnabled");
        }
    }
    os_log(OS_LOG_DEFAULT, "FuxiDisplayWake: Auto-Brightness set to %d", on ? 1 : 0);
}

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

/* ---- 2. Capability Hooks (CMWakeGestureManager / AXSettings / BrightnessSystemClient) ---- */
static BOOL fuxiReturnYes(id self, SEL cmd) {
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

/* ---- 3. Settings Switch Handlers & Dynamic Specifier Injection (Preferences) ---- */
static BOOL fuxiIsZhLocale(void) {
    NSArray<NSString *> *langs = [NSLocale preferredLanguages];
    NSString *first = langs.firstObject;
    return first && [first hasPrefix:@"zh"];
}

static void fuxiHandleSpecifierWrite(id spec, id val) {
    if (!spec || ![val respondsToSelector:@selector(boolValue)]) return;
    BOOL on = [val boolValue];
    NSString *ident = [spec respondsToSelector:sel_registerName("identifier")]
        ? ((id (*)(id, SEL))objc_msgSend)(spec, sel_registerName("identifier")) : nil;
    NSString *key = [spec respondsToSelector:sel_registerName("propertyForKey:")]
        ? ((id (*)(id, SEL, id))objc_msgSend)(spec, sel_registerName("propertyForKey:"), @"key") : nil;
    NSString *name = [spec respondsToSelector:sel_registerName("name")]
        ? ((id (*)(id, SEL))objc_msgSend)(spec, sel_registerName("name")) : nil;
    NSString *all = [NSString stringWithFormat:@"%@|%@|%@", ident ?: @"", key ?: @"", name ?: @""];
    if ([all rangeOfString:@"RAISE_TO_WAKE" options:NSCaseInsensitiveSearch].location != NSNotFound ||
        [all rangeOfString:@"RaiseToWake" options:NSCaseInsensitiveSearch].location != NSNotFound ||
        [all rangeOfString:@"WakeOnRaise" options:NSCaseInsensitiveSearch].location != NSNotFound ||
        [all rangeOfString:@"抬起唤醒"].location != NSNotFound ||
        [all rangeOfString:@"Raise to Wake" options:NSCaseInsensitiveSearch].location != NSNotFound) {
        fuxiWriteKernelWake("kern.fuxi_rtw", on ? 1 : 0);
        fuxiSavePref(@"RaiseToWake", on);
    } else if ([all rangeOfString:@"TAP_TO_WAKE" options:NSCaseInsensitiveSearch].location != NSNotFound ||
               [all rangeOfString:@"TapToWake" options:NSCaseInsensitiveSearch].location != NSNotFound ||
               [all rangeOfString:@"WakeOnTap" options:NSCaseInsensitiveSearch].location != NSNotFound ||
               [all rangeOfString:@"轻点唤醒"].location != NSNotFound ||
               [all rangeOfString:@"Tap to Wake" options:NSCaseInsensitiveSearch].location != NSNotFound) {
        fuxiWriteKernelWake("kern.fuxi_ttw", on ? 1 : 0);
        fuxiSavePref(@"TapToWake", on);
    } else if ([all rangeOfString:@"AUTO_BRIGHTNESS" options:NSCaseInsensitiveSearch].location != NSNotFound ||
               [all rangeOfString:@"AutoBrightness" options:NSCaseInsensitiveSearch].location != NSNotFound ||
               [all rangeOfString:@"BKEnableALS" options:NSCaseInsensitiveSearch].location != NSNotFound ||
               [all rangeOfString:@"自动亮度"].location != NSNotFound ||
               [all rangeOfString:@"Auto-Brightness" options:NSCaseInsensitiveSearch].location != NSNotFound) {
        fuxiWriteAutoBrightness(on);
    }
}

static id fuxiGetRaiseToWake(id self, SEL cmd, id spec) {
    (void)self; (void)cmd; (void)spec;
    return @(fuxiReadKernelWake("kern.fuxi_rtw", fuxiLoadPref(@"RaiseToWake", YES) ? 1 : 0) != 0);
}

static void fuxiSetRaiseToWakeMethod(id self, SEL cmd, id val, id spec) {
    (void)self; (void)cmd; (void)spec;
    if ([val respondsToSelector:@selector(boolValue)]) {
        BOOL on = [val boolValue];
        fuxiWriteKernelWake("kern.fuxi_rtw", on ? 1 : 0);
        fuxiSavePref(@"RaiseToWake", on);
    }
}

static id fuxiGetTapToWake(id self, SEL cmd, id spec) {
    (void)self; (void)cmd; (void)spec;
    return @(fuxiReadKernelWake("kern.fuxi_ttw", fuxiLoadPref(@"TapToWake", YES) ? 1 : 0) != 0);
}

static void fuxiSetTapToWakeMethod(id self, SEL cmd, id val, id spec) {
    (void)self; (void)cmd; (void)spec;
    if ([val respondsToSelector:@selector(boolValue)]) {
        BOOL on = [val boolValue];
        fuxiWriteKernelWake("kern.fuxi_ttw", on ? 1 : 0);
        fuxiSavePref(@"TapToWake", on);
    }
}

static id fuxiGetAutoBrightness(id self, SEL cmd, id spec) {
    (void)self; (void)cmd; (void)spec;
    return @(fuxiReadAutoBrightness());
}

static void fuxiSetAutoBrightnessMethod(id self, SEL cmd, id val, id spec) {
    (void)self; (void)cmd; (void)spec;
    if ([val respondsToSelector:@selector(boolValue)]) {
        fuxiWriteAutoBrightness([val boolValue]);
    }
}

static id fuxiMakeSwitchSpecifier(NSString *title, NSString *ident, id target, SEL getter, SEL setter) {
    Class psSpecCls = objc_getClass("PSSpecifier");
    if (!psSpecCls) return nil;
    SEL createSel = sel_registerName("preferenceSpecifierNamed:target:set:get:detail:cell:edit:");
    if (![psSpecCls respondsToSelector:createSel]) return nil;
    // PSSwitchCell == 6
    id spec = ((id (*)(id, SEL, id, id, SEL, SEL, Class, long long, Class))objc_msgSend)(
        psSpecCls, createSel, title, target, setter, getter, Nil, 6, Nil);
    if (spec && [spec respondsToSelector:sel_registerName("setIdentifier:")]) {
        ((void (*)(id, SEL, id))objc_msgSend)(spec, sel_registerName("setIdentifier:"), ident);
    }
    return spec;
}

static void fuxiInjectMissingSpecifiers(id controller) {
    if (!controller || ![controller respondsToSelector:sel_registerName("specifiers")]) return;
    id raw = ((id (*)(id, SEL))objc_msgSend)(controller, sel_registerName("specifiers"));
    if (![raw isKindOfClass:[NSArray class]]) return;
    NSArray *arr = (NSArray *)raw;
    if (arr.count == 0) return;

    NSString *clsName = NSStringFromClass([controller class]) ?: @"";
    BOOL isDisplayBrightness = NO, isTouch = NO, isDisplayText = NO;
    BOOL hasRaiseToWake = NO, hasTapToWake = NO, hasAutoBrightness = NO;
    id afterAutoLock = nil, afterReachability = nil;

    if ([clsName rangeOfString:@"DisplayAndBrightness" options:NSCaseInsensitiveSearch].location != NSNotFound ||
        [clsName isEqualToString:@"DBSSettingsController"]) {
        isDisplayBrightness = YES;
    }
    if ([clsName rangeOfString:@"TouchAndReachability" options:NSCaseInsensitiveSearch].location != NSNotFound ||
        [clsName rangeOfString:@"AXTouch" options:NSCaseInsensitiveSearch].location != NSNotFound) {
        isTouch = YES;
    }
    if ([clsName rangeOfString:@"DisplayText" options:NSCaseInsensitiveSearch].location != NSNotFound ||
        [clsName rangeOfString:@"AXDisplayController" options:NSCaseInsensitiveSearch].location != NSNotFound) {
        isDisplayText = YES;
    }

    for (id s in arr) {
        NSString *ident = [s respondsToSelector:sel_registerName("identifier")]
            ? ((id (*)(id, SEL))objc_msgSend)(s, sel_registerName("identifier")) : nil;
        NSString *name = [s respondsToSelector:sel_registerName("name")]
            ? ((id (*)(id, SEL))objc_msgSend)(s, sel_registerName("name")) : nil;
        NSString *u = ident ?: @"";
        NSString *n = name ?: @"";

        /* Detect Display & Brightness pane */
        if ([u isEqualToString:@"AUTOLOCK"] || [u isEqualToString:@"AUTO_LOCK"] ||
            [n rangeOfString:@"自动锁定"].location != NSNotFound ||
            [n rangeOfString:@"Auto-Lock" options:NSCaseInsensitiveSearch].location != NSNotFound) {
            isDisplayBrightness = YES;
            afterAutoLock = s;
        }
        if ([u isEqualToString:@"BRIGHTNESS"] || [u isEqualToString:@"NIGHT_SHIFT"] ||
            [u isEqualToString:@"TRUE_TONE"] || [u isEqualToString:@"APPEARANCE_GROUP"]) {
            isDisplayBrightness = YES;
        }
        if ([u rangeOfString:@"RAISE_TO_WAKE" options:NSCaseInsensitiveSearch].location != NSNotFound ||
            [u rangeOfString:@"RaiseToWake" options:NSCaseInsensitiveSearch].location != NSNotFound ||
            [n rangeOfString:@"抬起唤醒"].location != NSNotFound ||
            [n rangeOfString:@"Raise to Wake" options:NSCaseInsensitiveSearch].location != NSNotFound) {
            hasRaiseToWake = YES;
        }

        /* Detect Accessibility -> Touch pane */
        if ([u isEqualToString:@"REACHABILITY"] || [u isEqualToString:@"Reachability"] ||
            [n rangeOfString:@"便捷访问"].location != NSNotFound ||
            [n rangeOfString:@"Reachability" options:NSCaseInsensitiveSearch].location != NSNotFound) {
            isTouch = YES;
            afterReachability = s;
        }
        if ([u isEqualToString:@"ASSISTIVE_TOUCH"] || [u isEqualToString:@"AssistiveTouch"] ||
            [u isEqualToString:@"HAPTIC_TOUCH"] || [u isEqualToString:@"TOUCH_ACCOMMODATIONS"] ||
            [u isEqualToString:@"BACK_TAP"] ||
            [n rangeOfString:@"辅助触控"].location != NSNotFound ||
            [n rangeOfString:@"触控调节"].location != NSNotFound) {
            isTouch = YES;
        }
        if ([u rangeOfString:@"TAP_TO_WAKE" options:NSCaseInsensitiveSearch].location != NSNotFound ||
            [u rangeOfString:@"TapToWake" options:NSCaseInsensitiveSearch].location != NSNotFound ||
            [n rangeOfString:@"轻点唤醒"].location != NSNotFound ||
            [n rangeOfString:@"Tap to Wake" options:NSCaseInsensitiveSearch].location != NSNotFound) {
            hasTapToWake = YES;
        }

        /* Detect Accessibility -> Display & Text Size pane */
        if ([u isEqualToString:@"REDUCE_WHITE_POINT"] || [u isEqualToString:@"ReduceWhitePoint"] ||
            [u isEqualToString:@"WHITE_POINT"] || [u isEqualToString:@"SMART_INVERT"] ||
            [u isEqualToString:@"INVERT_COLORS"] || [u isEqualToString:@"DIFFERENTIATE_WITHOUT_COLOR"] ||
            [u isEqualToString:@"REDUCE_TRANSPARENCY"] ||
            [n rangeOfString:@"降低白点值"].location != NSNotFound ||
            [n rangeOfString:@"智能反转"].location != NSNotFound ||
            [n rangeOfString:@"Reduce White Point" options:NSCaseInsensitiveSearch].location != NSNotFound) {
            isDisplayText = YES;
        }
        if ([u rangeOfString:@"AUTO_BRIGHTNESS" options:NSCaseInsensitiveSearch].location != NSNotFound ||
            [u rangeOfString:@"AutoBrightness" options:NSCaseInsensitiveSearch].location != NSNotFound ||
            [n rangeOfString:@"自动亮度"].location != NSNotFound ||
            [n rangeOfString:@"Auto-Brightness" options:NSCaseInsensitiveSearch].location != NSNotFound) {
            hasAutoBrightness = YES;
        }
    }

    SEL insertAfterSel = sel_registerName("insertSpecifier:afterSpecifier:animated:");
    SEL addSel = sel_registerName("addSpecifier:animated:");

    if (isDisplayBrightness && !hasRaiseToWake) {
        NSString *title = fuxiIsZhLocale() ? @"抬起唤醒" : @"Raise to Wake";
        id spec = fuxiMakeSwitchSpecifier(title, @"FUXI_RAISE_TO_WAKE", controller,
                                          @selector(fuxiGetRaiseToWake:),
                                          @selector(fuxiSetRaiseToWake:specifier:));
        if (spec) {
            if (afterAutoLock && [controller respondsToSelector:insertAfterSel]) {
                ((void (*)(id, SEL, id, id, BOOL))objc_msgSend)(controller, insertAfterSel, spec, afterAutoLock, NO);
            } else if ([controller respondsToSelector:addSel]) {
                ((void (*)(id, SEL, id, BOOL))objc_msgSend)(controller, addSel, spec, NO);
            }
        }
    }

    if (isTouch && !hasTapToWake) {
        NSString *title = fuxiIsZhLocale() ? @"轻点唤醒" : @"Tap to Wake";
        id spec = fuxiMakeSwitchSpecifier(title, @"FUXI_TAP_TO_WAKE", controller,
                                          @selector(fuxiGetTapToWake:),
                                          @selector(fuxiSetTapToWake:specifier:));
        if (spec) {
            if (afterReachability && [controller respondsToSelector:insertAfterSel]) {
                ((void (*)(id, SEL, id, id, BOOL))objc_msgSend)(controller, insertAfterSel, spec, afterReachability, NO);
            } else if ([controller respondsToSelector:addSel]) {
                ((void (*)(id, SEL, id, BOOL))objc_msgSend)(controller, addSel, spec, NO);
            }
        }
    }

    if (isDisplayText && !hasAutoBrightness) {
        NSString *title = fuxiIsZhLocale() ? @"自动亮度调节" : @"Auto-Brightness";
        id spec = fuxiMakeSwitchSpecifier(title, @"FUXI_AUTO_BRIGHTNESS", controller,
                                          @selector(fuxiGetAutoBrightness:),
                                          @selector(fuxiSetAutoBrightness:specifier:));
        if (spec && [controller respondsToSelector:addSel]) {
            ((void (*)(id, SEL, id, BOOL))objc_msgSend)(controller, addSel, spec, NO);
        }
    }
}

static void (*gOrigViewWillAppear)(id, SEL, BOOL);
static void fuxiViewWillAppear(id self, SEL cmd, BOOL animated) {
    if (gOrigViewWillAppear) gOrigViewWillAppear(self, cmd, animated);
    fuxiInjectMissingSpecifiers(self);
}

static id (*gOrigPerformSetter)(id, SEL, id);
static id fuxiPerformSetter(id self, SEL cmd, id val) {
    id res = gOrigPerformSetter ? gOrigPerformSetter(self, cmd, val) : nil;
    fuxiHandleSpecifierWrite(self, val);
    return res;
}

static void (*gOrigSetPrefVal)(id, SEL, id, id);
static void fuxiSetPrefVal(id self, SEL cmd, id val, id spec) {
    if (gOrigSetPrefVal) gOrigSetPrefVal(self, cmd, val, spec);
    fuxiHandleSpecifierWrite(spec, val);
}

static void (*gOrigSetRaiseToWake)(id, SEL, id, id);
static void fuxiSetRaiseToWake(id self, SEL cmd, id val, id spec) {
    if (gOrigSetRaiseToWake) gOrigSetRaiseToWake(self, cmd, val, spec);
    if ([val respondsToSelector:@selector(boolValue)]) {
        BOOL on = [val boolValue];
        fuxiWriteKernelWake("kern.fuxi_rtw", on ? 1 : 0);
        fuxiSavePref(@"RaiseToWake", on);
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

    if (strcmp(prog, "backboardd") == 0) {
        hookInstance("CBABModuleiOS", "addHIDServiceClient:", (IMP)fuxiAddAls, (IMP *)&gOrigAddAls);
    }

    /* Raise to Wake availability in SpringBoard, Preferences, backboardd */
    dlopen("/System/Library/Frameworks/CoreMotion.framework/CoreMotion", RTLD_LAZY);
    hookClass("CMWakeGestureManager", "isWakeGestureAvailable", (IMP)fuxiReturnYes);
    hookClass("CMWakeGestureManager", "isWakeGestureOverrideEnabled", (IMP)fuxiReturnYes);

    /* Tap to Wake & Auto-Brightness capability overrides */
    dlopen("/System/Library/PrivateFrameworks/AccessibilityUtilities.framework/AccessibilityUtilities", RTLD_LAZY);
    dlopen("/System/Library/PrivateFrameworks/CoreBrightness.framework/CoreBrightness", RTLD_LAZY);
    hookInstance("AXSettings", "tapToWakeSupported", (IMP)fuxiReturnYes, NULL);
    hookClass("AXSettings", "tapToWakeSupported", (IMP)fuxiReturnYes);
    hookInstance("BrightnessSystemClient", "isAutoBrightnessSupported", (IMP)fuxiReturnYes, NULL);
    hookInstance("BrightnessSystemClient", "copyPropertyForKey:", (IMP)fuxiCopyProp, (IMP *)&gOrigCopyProp);

    /* Preferences UI hooks: switch interception + viewWillAppear dynamic specifier injection */
    if (strcmp(prog, "Preferences") == 0 || strcmp(prog, "Settings") == 0) {
        dlopen("/System/Library/PrivateFrameworks/Preferences.framework/Preferences", RTLD_LAZY);
        Class psList = objc_getClass("PSListController");
        if (psList) {
            class_addMethod(psList, @selector(fuxiGetRaiseToWake:), (IMP)fuxiGetRaiseToWake, "@@:@");
            class_addMethod(psList, @selector(fuxiSetRaiseToWake:specifier:), (IMP)fuxiSetRaiseToWakeMethod, "v@:@@");
            class_addMethod(psList, @selector(fuxiGetTapToWake:), (IMP)fuxiGetTapToWake, "@@:@");
            class_addMethod(psList, @selector(fuxiSetTapToWake:specifier:), (IMP)fuxiSetTapToWakeMethod, "v@:@@");
            class_addMethod(psList, @selector(fuxiGetAutoBrightness:), (IMP)fuxiGetAutoBrightness, "@@:@");
            class_addMethod(psList, @selector(fuxiSetAutoBrightness:specifier:), (IMP)fuxiSetAutoBrightnessMethod, "v@:@@");
            hookInstance("PSListController", "viewWillAppear:", (IMP)fuxiViewWillAppear, (IMP *)&gOrigViewWillAppear);
            hookInstance("PSListController", "setPreferenceValue:specifier:", (IMP)fuxiSetPrefVal, (IMP *)&gOrigSetPrefVal);
        }
        hookInstance("PSSpecifier", "performSetterWithValue:", (IMP)fuxiPerformSetter, (IMP *)&gOrigPerformSetter);
        hookInstance("DBSDisplayAndBrightnessSettingsController", "setRaiseToWake:specifier:", (IMP)fuxiSetRaiseToWake, (IMP *)&gOrigSetRaiseToWake);
        hookInstance("DBSSettingsController", "setRaiseToWake:specifier:", (IMP)fuxiSetRaiseToWake, (IMP *)&gOrigSetRaiseToWake);
    }
}

__attribute__((constructor))
static void fuxi_display_wake_init(void) {
    const char *prog = getprogname();
    if (prog && strcmp(prog, "SpringBoard") == 0) {
        /* Restore saved Tap to Wake & Raise to Wake preferences to kernel on boot (default ON) */
        fuxiWriteKernelWake("kern.fuxi_ttw", fuxiLoadPref(@"TapToWake", YES) ? 1 : 0);
        fuxiWriteKernelWake("kern.fuxi_rtw", fuxiLoadPref(@"RaiseToWake", YES) ? 1 : 0);
    }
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
