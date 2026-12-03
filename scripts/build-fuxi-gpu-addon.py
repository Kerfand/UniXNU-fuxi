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
            if old_qc in text:
                restores.append((plugin_mm, text))
                plugin_mm.write_text(text.replace(old_qc, new_qc, 1))

    try:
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
