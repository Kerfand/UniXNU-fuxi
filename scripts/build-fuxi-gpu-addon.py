#!/usr/bin/env python3
"""Build NativeAdrenoMetal (Turnip Darwin + metal2vulkan) GPU addon and owner trust bundle for fuxi iOS 27.

Reuses UniXNU/scripts/build-boot-runtime.py's exact plugin build, addon packaging, and codesign
CDHash verification without requiring a decrypted OS DMG mount.
"""
import argparse
import importlib.util
import json
import os
import subprocess
import sys
import tempfile
from pathlib import Path


def adapt_fuxi_plugin(source):
    # Match the service published by GpuPowerProbe, including when other
    # IOAcceleratorES providers are present in the iOS registry.
    service_selection = '        setenv("TU_DARWIN_SERVICE", "AGXAccelerator", 1);'
    if source.count(service_selection) != 1:
        raise SystemExit('Cannot locate the AdrenoMetal Turnip service selection')
    entry = '        if (!nativeIsRenderServer()) return device = clientDevice(port);'
    if source.count(entry) != 1:
        raise SystemExit('Cannot locate the AdrenoMetal render-server initialization')
    source = source.replace(entry, service_selection + '\n' + entry, 1)

    # Capture the error from the actual attempt. A skipped directory or an
    # Objective-C exception does not set the bridge's thread-local error.
    order = '        static const unsigned order[] = {6, 5, 4, 0, 1, 2, 3};'
    attempt = '                device = native_bridge_metal_open(turnip, candidates[i], registryID, nullptr);'
    caught = '            } @catch (NSException *exception) {\n                device = nil;'
    for anchor, addition in (
        (order, '\n        std::string publishError = "no writable cache directory";'),
        (attempt, '\n                if (!device) publishError = nmb_last_error();'),
        (caught, '\n                publishError = exception.name.UTF8String ?: "Objective-C exception";'),
    ):
        if source.count(anchor) != 1:
            raise SystemExit('Cannot locate the AdrenoMetal render-server cache attempt')
        source = source.replace(anchor, anchor + addition, 1)

    old_report = (
        '            char text[64];\n'
        '            snprintf(text, sizeof text, "PUB no device: %.40s", nmb_last_error());\n'
        '            streamText(*gpu, text);'
    )
    # The marker stream fits 63 characters, including the PID and phase.
    new_report = r'''            const char *reason = publishError.c_str();
            const int pid = getpid();
            os_log_error(OS_LOG_DEFAULT, "NativeAdrenoMetal publish pid=%d: %{public}s", pid, reason);
            constexpr char prefix[] = "no bundled Vulkan device meets the runtime contract: ";
            if (!strncmp(reason, prefix, sizeof(prefix) - 1)) reason += sizeof(prefix) - 1;
            constexpr char enumerate[] = "vkEnumeratePhysicalDevices";
            const char *call = strstr(reason, enumerate);
            if (call) {
                reason = call + sizeof(enumerate) - 1;
                reason += strspn(reason, "\" ,:");
            }
            if (!*reason) reason = "no further detail";
            const char *phase = call ? "ENUM " : "";
            char text[64];
            if (snprintf(text, sizeof text, "PUB %d %s%s", pid, phase, reason) >= int(sizeof text))
                snprintf(text, sizeof text, "PUB %d %s%.8s..%.33s", pid, phase, reason, reason + strlen(reason) - 33);
            streamText(*gpu, text);'''
    if source.count(old_report) != 1:
        raise SystemExit('Cannot locate the AdrenoMetal device-open failure report')
    return source.replace(old_report, new_report, 1)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--unixnu', type=Path, required=True, help='Path to the UniXNU checkout')
    parser.add_argument('--apple-trust', type=Path, required=True, help='Original Apple trust cache bundle')
    parser.add_argument('--output-addon', type=Path, required=True, help='Output NGPUADD2 gpuaddon.bin path')
    parser.add_argument('--output-trust', type=Path, required=True, help='Output owner trust bundle path')
    parser.add_argument('--target', choices=('ios27', 'ios', 'macos27'), default='ios27')
    args = parser.parse_args()

    unixnu = args.unixnu.expanduser().resolve()
    apple_trust = args.apple_trust.expanduser().resolve()
    out_addon = args.output_addon.expanduser().resolve()
    out_trust = args.output_trust.expanduser().resolve()
    if not apple_trust.is_file():
        raise SystemExit(f'Apple trust bundle missing: {apple_trust}')

    # Load UniXNU's build-boot-runtime.py so build_plugin() and addon_hashes() stay identical.
    runtime_script = unixnu / 'scripts/build-boot-runtime.py'
    spec = importlib.util.spec_from_file_location('unixnu_build_boot_runtime', runtime_script)
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)

    out_addon.parent.mkdir(parents=True, exist_ok=True)
    out_trust.parent.mkdir(parents=True, exist_ok=True)

    # Upstream AdrenoMetal@85832c3 has two iPadOS/macOS assumptions that need adaptation for fuxi V57AP:
    # 1. NativeBridgeMetalFrontend.mm:2606 uses MTLBarrierScopeRenderTargets (1<<2, API_UNAVAILABLE(ios));
    #    substitute the equivalent typed bitmask when compiling for iOS.
    # 2. NativeAdrenoMetalPlugin.mm:520-561 hardcodes J820AP (iPadOS 27) QuartzCore addresses relative to
    #    CARenderServerStart (0x1846dce88) and writes directly into __DATA_DIRTY; on V57AP (iPhone 17)
    #    those offsets miss and can corrupt/crash backboardd, while the preceding setenv() calls already
    #    configure CA_DISPLAY_EDR_HEADROOM / CA_FP16_MIN_HEADROOM / CA_ALLOW_EDR_MIRRORING safely.
    frontend = unixnu / 'drivers/AdrenoMetal/NativeBridgeMetalFrontend.mm'
    plugin_mm = unixnu / 'drivers/AdrenoMetal/NativeAdrenoMetalPlugin.mm'
    restores = []
    try:
        if args.target in ('ios', 'ios27'):
            if frontend.is_file():
                text = frontend.read_text()
                old = 'if(scope&~(MTLBarrierScopeBuffers|MTLBarrierScopeTextures|MTLBarrierScopeRenderTargets))'
                new = 'if(scope&~(MTLBarrierScopeBuffers|MTLBarrierScopeTextures|(MTLBarrierScope)(1UL<<2)))'
                if old in text:
                    restores.append((frontend, text))
                    frontend.write_text(text.replace(old, new, 1))
            if plugin_mm.is_file():
                text = plugin_mm.read_text()
                old_qc = (
                    '#if !TARGET_OS_OSX\n'
                    '        // The stored option values and the framebuffer branch are addresses of iPadOS 27\'s QuartzCore (24A446).'
                )
                new_qc = (
                    '#if 0 // Disabled J820AP hardcoded QuartzCore addresses on fuxi V57AP\n'
                    '        // The stored option values and the framebuffer branch are addresses of iPadOS 27\'s QuartzCore (24A446).'
                )
                adapted = adapt_fuxi_plugin(text.replace(old_qc, new_qc, 1))
                restores.append((plugin_mm, text))
                plugin_mm.write_text(adapted)

        plugin = mod.build_plugin(args.target)
    finally:
        for path, original in restores:
            path.write_text(original)
    with tempfile.TemporaryDirectory(prefix='fuxi-gpu-addon-', dir=out_addon.parent) as td:
        work = Path(td)
        candidate_addon = work / 'gpuaddon.bin'
        subprocess.run(
            [sys.executable, str(unixnu / 'scripts/make-gpu-addon.py'), '--publish', '--no-daemon', str(candidate_addon)],
            cwd=unixnu,
            env=dict(os.environ, ADRENO_PLUGIN_DIR=str(plugin)),
            check=True,
        )
        hashes = mod.addon_hashes(candidate_addon, work / 'addon')
        if not hashes:
            raise SystemExit('No verified executable CDHashes extracted from GPU addon')
        candidate_trust = work / 'owner-trust.bundle'
        subprocess.run(
            [sys.executable, str(unixnu / 'scripts/trust-append-module.py'), str(apple_trust), str(candidate_trust), *hashes],
            cwd=unixnu,
            check=True,
        )
        candidate_addon.replace(out_addon)
        candidate_trust.replace(out_trust)

    report = {
        'target': args.target,
        'plugin_dir': str(plugin),
        'gpu_addon': str(out_addon),
        'gpu_addon_bytes': out_addon.stat().st_size,
        'owner_trust': str(out_trust),
        'cdhashes': hashes,
    }
    out_addon.with_suffix('.json').write_text(json.dumps(report, indent=2) + '\n')
    print(f'PASS: fuxi GPU addon ({out_addon.stat().st_size} bytes) + owner trust ({len(hashes)} CDHashes)')


if __name__ == '__main__':
    main()
