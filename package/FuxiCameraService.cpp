// SPDX-License-Identifier: BSD-2-Clause-Patent
// AppleCamera IOService + FuxiCameraUserClient backed 100% by official UniXNU/FuxiCamera
// (QcomCameraDarwin: SM8550 Titan 780 + IMX800/OV13B10/S5K3K1/OV32C + AK7314 VCM + OIS + EEPROM + AE)
// and UniXNU/QcomPmicFlash (PM8550 MVFLASH torch & strobe).
// Serves both iOS 27 cameracaptured (ISP.mediacapture / FuxiIspCapture.m) and faceunlockd (2D Face Unlock).
#include <IOKit/IOService.h>
#include <IOKit/IOUserClient.h>
#include <IOKit/IOBufferMemoryDescriptor.h>
#include <IOKit/IOPlatformExpert.h>
#include <IOKit/IOLib.h>
#include <kern/thread.h>
#include <mach/kmod.h>
#include "QcomCameraDarwin.h"

extern kmod_info_t g_kernel_kmod_info;

extern "C" {
volatile int32_t native_camera_service[4];
void fuxi_camera_service_static_init(void) __asm__("__GLOBAL__sub_I_FuxiCameraService.cpp");

bool qcom_pmic_flash_available(void) __attribute__((weak_import));
int  qcom_pmic_flash_set_torch(uint32_t level_milli) __attribute__((weak_import));
int  qcom_pmic_flash_strobe_cct(uint32_t total_ma, uint32_t warm_permille, uint32_t duration_ms) __attribute__((weak_import));
int  qcom_pmic_flash_off(void) __attribute__((weak_import));
}

namespace {
constexpr uint32_t kCamBufBytes = 16u * 1024u * 1024u;
IOBufferMemoryDescriptor *gCamBuf = nullptr;
volatile uint32_t gCamStreaming = 0;
volatile uint32_t gCamStopReq = 0;
uint32_t gCamIdx = 0u;
uint32_t gCamW = 0, gCamH = 0, gCamStride = 0;

void camPumpThread(void *, wait_result_t) {
    thread_set_thread_name(current_thread(), "fuxi-cam-pump");
    uint32_t lastHw = 0xFFFFFFFFu;
    while (!__atomic_load_n(&gCamStopReq, __ATOMIC_ACQUIRE)) {
        if (gCamBuf && gCamStride && gCamH) {
            QcomCameraStreamTelemetry tel{};
            if (qcom_camera_get_stream_telemetry(gCamIdx, &tel) == 0 &&
                (tel.hw_frames != lastHw || lastHw == 0xFFFFFFFFu)) {
                uint8_t *dst = static_cast<uint8_t *>(gCamBuf->getBytesNoCopy());
                if (dst && qcom_camera_copy_raw10(gCamIdx, dst, gCamStride, gCamH, kCamBufBytes) == 0) {
                    lastHw = tel.hw_frames;
                }
            }
        }
        IOSleep(6);
    }
    __atomic_store_n(&gCamStreaming, 0u, __ATOMIC_RELEASE);
    thread_terminate(current_thread());
}

int camStreamStart(uint32_t sensorId, uint32_t modeId, uint32_t *outW, uint32_t *outH, uint32_t *outStride) {
    if (__atomic_load_n(&gCamStreaming, __ATOMIC_ACQUIRE)) {
        __atomic_store_n(&gCamStopReq, 1u, __ATOMIC_RELEASE);
        for (unsigned i = 0; i < 30 && __atomic_load_n(&gCamStreaming, __ATOMIC_ACQUIRE); ++i) {
            IOSleep(5);
        }
        qcom_camera_stop(gCamIdx);
    }

    const uint32_t idx = (sensorId == 1u) ? 1u : 0u;
    if (idx == 0u) {
        if (sensorId == 2u) (void)qcom_camera_select_rear(QCOM_CAM_REAR_ULTRA);
        else if (sensorId == 3u) (void)qcom_camera_select_rear(QCOM_CAM_REAR_TELE);
        else (void)qcom_camera_select_rear(QCOM_CAM_REAR_MAIN);
    }

    QcomCamModeId qMode = QCOM_CAM_MODE_STILL_4_3_30;
    if (modeId == 1u) {
        qMode = QCOM_CAM_MODE_VIDEO_16_9_60;
    } else if (modeId == 3u) {
        qMode = QCOM_CAM_MODE_VIDEO_4K_30;
    } else if (modeId == 2u) {
        qMode = QCOM_CAM_MODE_STILL_4_3_30;
    } else {
        qMode = (idx == 1u) ? QCOM_CAM_MODE_STILL_4_3_30 : QCOM_CAM_MODE_STILL_4_3_30;
    }
    (void)qcom_camera_set_mode(idx, qMode);
    if (qcom_camera_start(idx) != 0) return -1;

    QcomCameraStreamTelemetry tel{};
    (void)qcom_camera_get_stream_telemetry(idx, &tel);
    const uint32_t w = tel.raw_width ? tel.raw_width : (idx == 1u ? 3264u : 4096u);
    const uint32_t h = tel.raw_height ? tel.raw_height : (idx == 1u ? 2448u : 3072u);
    const uint32_t stride = (w * 5u) / 4u;
    if ((uint64_t)stride * (uint64_t)h > kCamBufBytes) {
        qcom_camera_stop(idx);
        return -1;
    }

    gCamIdx = idx;
    gCamW = w;
    gCamH = h;
    gCamStride = stride;
    __atomic_store_n(&gCamStopReq, 0u, __ATOMIC_RELEASE);
    if (__atomic_exchange_n(&gCamStreaming, 1u, __ATOMIC_ACQ_REL) == 0u) {
        thread_t th = nullptr;
        if (kernel_thread_start(camPumpThread, nullptr, &th) == KERN_SUCCESS) {
            thread_deallocate(th);
        } else {
            __atomic_store_n(&gCamStreaming, 0u, __ATOMIC_RELEASE);
        }
    }
    if (outW) *outW = w;
    if (outH) *outH = h;
    if (outStride) *outStride = stride;
    IOLog("[fuxi-camera] start s=%u m=%u(q=%u) -> %ux%u stride=%u\n",
          sensorId, modeId, (unsigned)qMode, w, h, stride);
    return 0;
}

void camStreamStop(void) {
    __atomic_store_n(&gCamStopReq, 1u, __ATOMIC_RELEASE);
    for (unsigned i = 0; i < 30 && __atomic_load_n(&gCamStreaming, __ATOMIC_ACQUIRE); ++i) {
        IOSleep(5);
    }
    qcom_camera_stop(gCamIdx);
    if (&qcom_pmic_flash_off) (void)qcom_pmic_flash_off();
}
}  // namespace

class FuxiCameraUserClient : public IOUserClient {
    OSDeclareDefaultStructors(FuxiCameraUserClient)
public:
    bool initWithTask(task_t task, void *security, UInt32 type, OSDictionary *properties) override {
        return IOUserClient::initWithTask(task, security, type, properties);
    }
    bool start(IOService *provider) override {
        return IOUserClient::start(provider);
    }
    IOReturn externalMethod(uint32_t selector, IOExternalMethodArguments *args,
                            IOExternalMethodDispatch *, OSObject *, void *) override {
        if (selector == 0) {
            uint32_t sensorId = (args && args->scalarInputCount >= 1) ? (uint32_t)args->scalarInput[0] : 0u;
            uint32_t modeId = (args && args->scalarInputCount >= 2) ? (uint32_t)args->scalarInput[1] : 0u;
            uint32_t w = 0, h = 0, stride = 0;
            if (camStreamStart(sensorId, modeId, &w, &h, &stride) != 0) return kIOReturnError;
            if (args && args->scalarOutput && args->scalarOutputCount >= 3) {
                args->scalarOutput[0] = w;
                args->scalarOutput[1] = h;
                args->scalarOutput[2] = stride;
                args->scalarOutputCount = 3;
            }
            return kIOReturnSuccess;
        }
        if (selector == 1) {
            camStreamStop();
            return kIOReturnSuccess;
        }
        if (selector == 2) {
            uint32_t pos = (args && args->scalarInputCount >= 1) ? (uint32_t)args->scalarInput[0] : 512u;
            return (qcom_camera_set_focus_dac(0u, (uint16_t)pos) == 0) ? kIOReturnSuccess : kIOReturnUnsupported;
        }
        if (selector == 3) {
            uint16_t dac = qcom_camera_get_focus_dac(0u);
            if (args && args->scalarOutput && args->scalarOutputCount >= 4) {
                args->scalarOutput[0] = dac;
                args->scalarOutput[1] = dac;
                args->scalarOutput[2] = dac;
                args->scalarOutput[3] = 1u;
                args->scalarOutputCount = 4;
            }
            return kIOReturnSuccess;
        }
        if (selector == 4) {
            /* PM8550 MVFLASH torch: level_milli in [0..1000] */
            uint32_t lvl = (args && args->scalarInputCount >= 1) ? (uint32_t)args->scalarInput[0] : 0u;
            if (!&qcom_pmic_flash_available || !qcom_pmic_flash_available()) return kIOReturnUnsupported;
            int rc = (lvl == 0u)
                ? (&qcom_pmic_flash_off ? qcom_pmic_flash_off() : -1)
                : (&qcom_pmic_flash_set_torch ? qcom_pmic_flash_set_torch(lvl) : -1);
            IOLog("[fuxi-flash] torch lvl=%u -> rc=%d\n", lvl, rc);
            return (rc == 0) ? kIOReturnSuccess : kIOReturnError;
        }
        if (selector == 5) {
            /* PM8550 MVFLASH snapshot strobe: (total_ma, warm_permille, duration_ms) */
            uint32_t ma = (args && args->scalarInputCount >= 1) ? (uint32_t)args->scalarInput[0] : 800u;
            uint32_t warm = (args && args->scalarInputCount >= 2) ? (uint32_t)args->scalarInput[1] : 500u;
            uint32_t ms = (args && args->scalarInputCount >= 3) ? (uint32_t)args->scalarInput[2] : 200u;
            if (!&qcom_pmic_flash_available || !qcom_pmic_flash_available() || !&qcom_pmic_flash_strobe_cct) {
                return kIOReturnUnsupported;
            }
            int rc = qcom_pmic_flash_strobe_cct(ma, warm, ms);
            IOLog("[fuxi-flash] strobe ma=%u warm=%u ms=%u -> rc=%d\n", ma, warm, ms, rc);
            return (rc == 0) ? kIOReturnSuccess : kIOReturnError;
        }
        if (selector == 6) {
            /* Manual exposure bias: ev_milli signed (-3000..+3000) */
            int32_t evMilli = (args && args->scalarInputCount >= 1) ? (int32_t)(int64_t)args->scalarInput[0] : 0;
            int32_t bright = evMilli / 25; /* -120..+120 */
            int rc = qcom_camera_set_brightness(gCamIdx, bright);
            IOLog("[fuxi-camera] ae-bias ev_milli=%d bright=%d -> rc=%d\n", evMilli, bright, rc);
            return (rc == 0) ? kIOReturnSuccess : kIOReturnError;
        }
        return kIOReturnBadArgument;
    }
    IOReturn clientMemoryForType(UInt32 type, IOOptionBits *options, IOMemoryDescriptor **memory) override {
        if (type != 0 || !memory) return kIOReturnBadArgument;
        if (!gCamBuf) {
            gCamBuf = IOBufferMemoryDescriptor::inTaskWithOptions(
                kernel_task, kIODirectionInOut | kIOMemoryKernelUserShared, kCamBufBytes, page_size);
        }
        if (!gCamBuf) return kIOReturnNoMemory;
        gCamBuf->retain();
        *memory = gCamBuf;
        if (options) *options = 0;
        return kIOReturnSuccess;
    }
    IOReturn clientClose(void) override {
        camStreamStop();
        terminate();
        return kIOReturnSuccess;
    }
};
OSDefineMetaClassAndStructors(FuxiCameraUserClient, IOUserClient)

class AppleCamera : public IOService {
    OSDeclareDefaultStructors(AppleCamera)
public:
    bool startCamService() {
        setProperty("NativeSandboxGrantProcess", "*");
        setProperty("IOUserClientClass", "FuxiCameraUserClient");
        registerService();
        return true;
    }
};
OSDefineMetaClassAndStructors(AppleCamera, IOService)

extern "C" void fuxi_camera_service_start(void) {
    static bool started = false;
    if (started) return;
    void *handle = OSMetaClass::preModLoad(g_kernel_kmod_info.name);
    if (!handle) { native_camera_service[0] = -10; IOLog("[fuxi-camera] preModLoad failed\n"); return; }
    fuxi_camera_service_static_init();
    if (OSMetaClass::postModLoad(handle) != kOSReturnSuccess) {
        native_camera_service[0] = -11;
        IOLog("[fuxi-camera] postModLoad failed\n");
        return;
    }
    AppleCamera *cam = OSTypeAlloc(AppleCamera);
    IOService *platform = IOService::getPlatform();
    if (!cam || !platform || !cam->init() || !cam->attach(platform)) {
        if (cam) cam->release();
        native_camera_service[0] = -1;
        IOLog("[fuxi-camera] AppleCamera attach failed\n");
        return;
    }
    if (!cam->start(platform) || !cam->startCamService()) {
        native_camera_service[0] = -2;
        cam->detach(platform);
        cam->release();
        IOLog("[fuxi-camera] AppleCamera start failed\n");
        return;
    }
    cam->release();
    native_camera_service[0] = 1;
    started = true;
    IOLog("[fuxi-camera] AppleCamera service published (QcomCameraDarwin + QcomPmicFlash)\n");
}
