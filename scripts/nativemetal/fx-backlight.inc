// fuxi r401: panel brightness, as our m2v plugin does it (UniXNU-fuxi/scripts/build-fuxi-gpu-addon.py). The ADT has vmm-present, so
// CoreBrightness in backboardd picks VMBLControl, which drops every brightness request: the panel stayed at the boot loader's level.
// initBLControl: takes the physical mode (1 instead of 3). Inactive unless the method has the expected ABI.
#include <objc/runtime.h>
#include <dlfcn.h>
#include <os/log.h>
#include <string.h>
static BOOL (*fuxiOriginalInitBLControl)(id, SEL, long long);
static BOOL fuxiInitBLControl(id self, SEL command, long long mode) {
    return fuxiOriginalInitBLControl(self, command, mode == 3 ? 1 : mode);
}
__attribute__((constructor)) static void fuxi_nm_backlight_mode(void) {
    const char *pn = getprogname();
    if (!pn || strcmp(pn, "backboardd")) return;
    @autoreleasepool {
        dlopen("/System/Library/PrivateFrameworks/CoreBrightness.framework/CoreBrightness", RTLD_NOW);
        Method method = class_getInstanceMethod(objc_getClass("BrightnessSystemInternal"), sel_registerName("initBLControl:"));
        char type[16] = "";
        if (method) method_getArgumentType(method, 2, type, sizeof(type));
        if (!method || method_getNumberOfArguments(method) != 3 || !type[0] || !strchr("qQlL", type[0])) {
            os_log_error(OS_LOG_DEFAULT, "fuxi-web backlight: initBLControl: ABI mismatch; inactive");
            return;
        }
        fuxiOriginalInitBLControl = (BOOL (*)(id, SEL, long long))method_setImplementation(method, (IMP)fuxiInitBLControl);
        os_log_error(OS_LOG_DEFAULT, "fuxi-web backlight: physical brightness control selected");
    }
}
