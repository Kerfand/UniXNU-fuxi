// SPDX-License-Identifier: MIT
// FuxiCamAppZoom.m: Camera.app focal-length & 30x zoom tweak for Xiaomi 13 (fuxi, iOS 27 V57AP).
// Modeled after melvincarroz/ios-hyper components/camera/src/inject_camera_app.c:
//   - Raises rear camera maximum zoom from V57's dual-wide 10x (20.0 internal) to 30x (60.0 internal).
//   - Adds the 3.2x optical telephoto (S5K3K1) quick-select point alongside 0.5x / 1x / 2x.
//   - Leaves the front camera completely untouched.
#import <Foundation/Foundation.h>
#include <dlfcn.h>
#include <math.h>
#include <objc/message.h>
#include <objc/runtime.h>

static bool gFrontOpen = false;
static double (*gOrigMaxZoom)(id, SEL, long, long, long, long, bool);
static id (*gOrigGetZooms)(id, SEL);
static id (*gOrigGetLabels)(id, SEL);
static id (*gOrigInputInit)(id, SEL, id, id *);

static long fxPositionOf(id dev) {
    if (!dev) return 0;
    SEL s = sel_registerName("position");
    if (![dev respondsToSelector:s]) return 0;
    return ((long (*)(id, SEL))objc_msgSend)(dev, s);
}

static bool fxIsBackDevice(long device) {
    static long (*posFor)(long);
    static bool looked = false;
    if (!looked) {
        looked = true;
        posFor = (long (*)(long))dlsym(RTLD_DEFAULT, "CAMCaptureDevicePositionForDevice");
    }
    if (posFor) return posFor(device) == 0;
    return !(device == 1 || (device >= 8 && device <= 13));
}

static double fxMaxZoom(id self, SEL sel, long mode, long device, long video, long stab, bool resolve) {
    double r = gOrigMaxZoom(self, sel, mode, device, video, stab, resolve);
    // V57AP BuiltInDualWideCamera uses 0.5x multiplier: 60.0 internal = 30.0x display (3.2x optical + ~9.4x digital)
    if (!gFrontOpen && fxIsBackDevice(device) && r > 1.0 && r < 60.0) {
        return 60.0;
    }
    return r;
}

static bool fxIsRearZoomList(id zooms, double *maxOut) {
    if (gFrontOpen || ![zooms isKindOfClass:NSArray.class]) return false;
    NSArray *arr = (NSArray *)zooms;
    NSUInteger n = arr.count;
    if (n < 2 || n > 4) return false;
    double first = [arr.firstObject doubleValue];
    double last = [arr.lastObject doubleValue];
    *maxOut = last;
    if (fabs(first - 1.0) > 1e-4 || last <= 10.0) return false;
    // Match [1, M], [1, 2, M], or [1, 2, 4, M] (V57 DualWide)
    if (n == 2) return true;
    if (n == 3 && fabs([arr[1] doubleValue] - 2.0) < 1e-4) return true;
    if (n == 4 && fabs([arr[1] doubleValue] - 2.0) < 1e-4 && fabs([arr[2] doubleValue] - 4.0) < 1e-4) return true;
    return false;
}

static id fxGetZoomFactors(id self, SEL sel) {
    id zooms = gOrigGetZooms(self, sel);
    double most = 0.0;
    if (fxIsRearZoomList(zooms, &most)) {
        // Internal factors (x 0.5 multiplier): 0.5x=1.0, 1x=2.0, 2x=4.0, 3.2x=6.4, max=most (60.0 -> 30x)
        return @[ @1.0, @2.0, @4.0, @6.4, @(most) ];
    }
    return zooms;
}

static id fxGetDisplayZoomFactors(id self, SEL sel) {
    id zooms = gOrigGetZooms(self, sel_registerName("_zoomFactors"));
    double most = 0.0;
    if (fxIsRearZoomList(zooms, &most)) {
        return @[ @0.5, @1.0, @2.0, @3.2, @(most / 2.0) ];
    }
    return gOrigGetLabels(self, sel);
}

static id fxInputInit(id self, SEL sel, id device, id *error) {
    long pos = fxPositionOf(device);
    if (pos == 1 || pos == 2) gFrontOpen = (pos == 2);
    return gOrigInputInit(self, sel, device, error);
}

static IMP fxHook(const char *clsName, const char *selName, IMP repl) {
    Class c = objc_getClass(clsName);
    if (!c) return NULL;
    Method m = class_getInstanceMethod(c, sel_registerName(selName));
    if (!m) return NULL;
    return method_setImplementation(m, repl);
}

static void fxInstallHooks(void) {
    static bool hooked = false;
    if (hooked) return;
    if (!objc_getClass("CAMCaptureCapabilities")) return;
    hooked = true;
    gOrigMaxZoom = (double (*)(id, SEL, long, long, long, long, bool))fxHook(
        "CAMCaptureCapabilities",
        "maximumZoomFactorForMode:device:videoConfiguration:videoStabilizationStrength:shouldResolveDevice:",
        (IMP)fxMaxZoom);
    gOrigGetZooms = (id (*)(id, SEL))fxHook("CAMZoomControl", "_zoomFactors", (IMP)fxGetZoomFactors);
    gOrigGetLabels = (id (*)(id, SEL))fxHook("CAMZoomControl", "_displayZoomFactors", (IMP)fxGetDisplayZoomFactors);
    gOrigInputInit = (id (*)(id, SEL, id, id *))fxHook("AVCaptureDeviceInput", "initWithDevice:error:", (IMP)fxInputInit);
}

__attribute__((constructor))
static void fuxi_cam_app_zoom_init(void) {
    const char *prog = getprogname();
    if (!prog || strcmp(prog, "Camera") != 0) return;
    fxInstallHooks();
    dispatch_async(dispatch_get_main_queue(), ^{
        fxInstallHooks();
    });
}
