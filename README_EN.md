**English** | [中文](README.md)

# Xiaomi 13 (`fuxi`)

[UniXNU](https://unixnu.com/) device repository (format 2) for the Xiaomi 13 (`fuxi`, SM8550 / Snapdragon 8 Gen 2): board DTS, peripherals, component selection, partitions and packaging. The phone runs iOS 27.0.1 (`24A446`, arm64e) of the iPhone 17 (`iPhone18,3` / `V57AP`).

| Related repository | Content |
| --- | --- |
| [Kerfand/UniXNU](https://github.com/Kerfand/UniXNU) | Build tool and shared components; local changes are in [upstream-patches/](upstream-patches/) |
| [Kerfand/uefi-fuxi](https://github.com/Kerfand/uefi-fuxi) | UEFI firmware (with 10 GiB high + low DRAM memory map expansion) |
| [Kerfand/NativeMetal (branch `fuxi-ios27`)](https://github.com/Kerfand/NativeMetal/tree/fuxi-ios27) | iOS 27 port of the GPU driver |
| [UniXNU-sm8550-common](https://github.com/UniXNU/UniXNU-sm8550-common) | Shared SM8550 support, pinned in [feeds.toml](feeds.toml) |

## Status

| Feature | State | Notes |
| --- | --- | --- |
| Touch | ✅ | Tap, drag, multi-touch |
| Buttons | ✅ | Power, volume up, volume down |
| Sound | ✅ | Playback and volume |
| Storage | ✅ | User data survives a restart (128G); UFS 4.0 (HS-G5 2-Lane) zero-copy DMA + 8-way pipeline, benchmarked at `3500.6 MB/s` seq read, `2488.9 MB/s` seq write, `209.1 MB/s (53.5K IOPS)` 4K random write. |
| Battery | ✅ | Level and charging state |
| Charging | ✅ | Fast charging: PD/PPS, MiPPS |
| Brightness | ✅ | Working normally, brightness control, automatic brightness |
| Haptics | ✅ | Vibration feels like the stock Xiaomi firmware. |
| Bluetooth | ✅ | Scanning works; paired with Xiaomi earbuds and plays music normally. |
| Memory | ✅ | Operating correctly; 12 GB of physical RAM with 9.90 GiB available and stable (high-memory DRAM; UEFI has enabled 10 GiB of high-memory plus available low-memory segments). |
| Microphone | ✅ | Voice Memos records audio. |
| Flashlight | ✅ | Works; turns on normally from the Lock Screen. |
| Sensors | ✅ | Auto-rotation, compass, and auto-brightness work. |
| Hardware video decoding | ✅ | Hardware-accelerated video playback works. |
| Face Unlock | ✅ | Works via 2D front OV32C camera (`FuxiFaceID.m` + `FuxiFaceUnlockd.m` + Vision faceprints), with native "Face ID & Passcode" live color circular enrollment preview and centered Lock Screen padlock icon; unlock speed and enrollment flow still being optimized. |
| Apple ID, App Store and APNs | ✅ | Apple ID sign-in, App Store downloads, app unpacking/re-signing (`fuxi-ldid` supports `-I` identifier & FAT/Universal frameworks) and push notifications work. |
| Wi-Fi | ✅ | Normal internet usage, connected to 5G Wi-Fi (972.80 Mbps down, 60.25 Mbps up); auto-scans saved networks and joins the strongest AP on boot (`FuxiWifiAutoJoin.m`). |
| USB | ✅ | Serial mode supports logging, rebooting, screenshots and simulated touch input. Apple USB mode connects to 3uTools. |
| CPU | ✅ | SM8550 3-cluster EPSS dynamic governor, AMP Edge scheduling, SpringBoard main-thread Prime X3 priority, and light-load efficiency tuning (`fuxi_cpu_tune=73`). |
| GPU | ✅ | SM8550 DPU INTF_1 hardware VSync + `backboardd` GMEM + upstream NativeMetal `24d1597` + PR #83/#92; fixed OpenGL ES `yInvert` landscape mirroring / mipmap crash (Minecraft verified), Metal `vertexAttributes` reflection (Amap 3D rendering verified), and `MTLPixelFormatRGB8_420_2P` (`540`/`543`) YCbCr channel packing (Camera viewfinder & video playback colors verified), up to 120 Hz, and automatic boot shader-cache integrity check. |
| GPS | ✅ | Working properly, positioning functional; satellite connectivity pending testing |
| Rootless Root / JB (`/var/jb`) | ✅ | Full Rootless root environment: Procursus (`dpkg`/`apt`), Sileo (with `giveMeRoot`), ElleKit tweak injection (`libfuxi-tweaks.dylib`), `su`/`sudo`/`setuid`, and OpenSSH. |
| Camera | ⚠️ | All four cameras save HEIC photos; rear zoom extended to 30×; fixed viewfinder/video pink-cyan tint and telephoto/front orientation; 1080p/4K video recording still WIP. See [camera status](#camera-status). |
| Thermals & Power | ⚠️ | Pending optimization |
| Double-tap to Wake | ❌ |  |
| Lift to Wake | ❌ |  |
| Baseband / SIM | ❌ | Experimental modem support has been removed from this branch. See [yigezhong011-ops/ios-fuxi](https://github.com/yigezhong011-ops/ios-fuxi) for details. |

✅ works · ⚠️ works in part · ❌ does not work

Other known issues: Occasional frame drops in some scenarios; high power draw / thermals; 1080p/4K 30/60fps video recording is still WIP.

## Changelog

### 2026-12-26
- **Zero-power-increase CPU & GPU optimizations (SM8550 / Adreno 740)**:
  - **GPU (`NativeMetal` V2, upstream PR #134)**: Routed FMA-heavy Adreno 740/750 compute shaders to VALU (`ir3_nosalu`) to avoid SALU (`r48..r55`) thrashing on `mad.f32`/`mad.f16`, improving `GPU FP32 Compute` `563.8 → 1,066.2 GFLOPS` (**+89.1%**) and `GPU FP16 Compute` `497.9 → 2,181.7 GFLOPS` (**+338.2% / 4.38×**) while cutting total compute time/energy by **55.4%**.
  - **CPU (upstream PR #112)**: Stripped XNU `DEVELOPMENT` sanitizer/debug overhead, enabled `edge-pe-spill=1` so 6–8 thread workloads utilize the 3 low-power A510 E-cores when P-cores are saturated, allowed `BASEPRI_DEFAULT` user threads onto idle Prime X3 (CPU 7), and kept `BG` and non-backed-up `UT` background tasks globally on A510 (`VDD_APC0`) to reduce power (`FP32 8T +25.3%~38.3%`, `FP64 8T +13.7%~27.2%`, `GEMM 1T +10.6% / 8T peak +19.3%`, `L3 latency -16.8%`).
- **Physical-SIM baseband `CommCenter` hang fix**: Added V57AP `CommCenter` `text_fixups` in [board.toml](board.toml) to bypass the absent eSIM/eUICC `22CellularPlanController` path that hung `SpringBoard` (`copyMobileEquipmentInfo:`) and Settings → Cellular (`getDeviceInfo:`).

### 2026-12-25
- **4-layer DPU 9.0 compositing & Status Bar / DPI fix**: Integrated upstream `QcomDsiDcsDisplay` (RD_PTR hardware TE VBlank frame counter, `late=0`) and 4-layer `GopFramebuffer` with real V57AP planar IOSurface bindings; fixed [LegacyDisplayProbe.cpp](package/LegacyDisplayProbe.cpp) virtual-canvas validation to restore the `1125×2436` canvas (`dot-pitch=431 ppi`, DPU 9.0 QSEED4 hardware scaling to `1080×2400`, locked 120 Hz with ProMotion off), restoring status bar clock and system DPI.
- **Tap to Wake, Raise to Wake & Auto-Brightness Settings toggles**: Implemented display-off wake state machines in [FuxiTouchProbe.cpp](package/FuxiTouchProbe.cpp) and [fuxi_sensors.c](package/fuxi_sensors.c) (removing shadowing stubs), exported sandbox-accessible `kern.fuxi_ttw` / `kern.fuxi_rtw` sysctls in [BootDiagExport.c](package/BootDiagExport.c), and updated [FuxiDisplayWake.m](package/jb/FuxiDisplayWake.m) + [inject_tweaks.c](package/jb/inject_tweaks.c) (built-in `/private/var/ngpu/lib/TweakInject` support) so Raise to Wake, Tap to Wake, and Auto-Brightness toggles all appear in Settings and take effect immediately.
- **Thermal false-throttle & shader disk cache fixes**: Raised `thermal_level_chg_trips` in [ThermalLevel.h](package/ThermalLevel.h) so Xiaomi's `charge-thermal` current taper index no longer falsely triggers `TRAPPING` CPU/GPU clamping after boot; restored PR #128 (`com.apple.metalfe`, per-euid `/var/tmp`, `0755` cross-process system AIR cache) in `Kerfand/NativeMetal` (`fuxi-ios27`), reducing boot-time shader recompiles to 0.
- **Boot stability, 67W MiPPS fast charging & SDX70 baseband integration**: Fixed [AdspProbe.cpp](package/AdspProbe.cpp) / [AdspFirmware.c](package/AdspFirmware.c) 16 KiB page-boundary reads and IRQ races, synced `kern.monotonic*` sysctls in [BootDiagExport.c](package/BootDiagExport.c), preserved 67W MiPPS fast charging, and integrated upstream `QcomSdx70Baseband` + [ModemProbe.cpp](package/ModemProbe.cpp) with heap-allocated BSS (maintaining zero `__NATIVE_DATA` segment and clean boot with or without a SIM inserted).

### 2026-12-23
- **Lock Screen Passcode support**: Ported `package/jb/FuxiPasscode.m` (inspired by `melvincarroz/ios-hyper`) into `SpringBoard` and `Preferences`, providing software PBKDF2-HMAC-SHA512 passcode storage, Settings setup/change/removal, Lock Screen verification, and `nopin=1` boot-arg recovery.
- **2D Face Unlock support**: Added `package/jb/FuxiFaceID.m` and `package/jb/FuxiFaceUnlockd.m`, adapting front-camera capture to Xiaomi 13 `AppleCamera` (OV32C RAW10), redirecting Vision CPU faceprint weights via `NSBundle`, persisting `MobileGestalt` `PearlIDCapability`, adding an independent BGGR RAW10 live color circular enrollment preview, and centering the Lock Screen padlock icon (`SBUIProudLockIconView`).
- **Camera viewfinder & video playback color fix**: Exported `patches/adreno740/fuxi-nm-v2-ycbcr-540-codes.patch` to pack `MTLPixelFormatRGB8_420_2P` (`540`/`543`) as raw `(R=Cr, G=Y, B=Cb, A=1)` codes in `NativeAdrenoMetalV2`, eliminating the pink/cyan tint in Camera viewfinder and Photos video playback.
- **Rear 30× zoom, orientation & ISP pipeline**: Added `camera/FuxiIspPipeline.h` and `package/jb/FuxiCamAppZoom.m` (with `jbsetup.c` always syncing `kern.fuxi_tweak_procs` on boot) to enable verified 0.5×–30× rear zoom; fixed telephoto (>3.2×) and front OV32C vertical flip, front buffer pool starvation, and VCM CDAF focus; updated `QcomIris` encoder and V57 camera plist sanitization.

### Camera status

On a Xiaomi 13 running iOS 27.0.1, the rear ultrawide (0.5×), main, telephoto and front cameras each saved HEIC photos. The ultrawide produced the most natural-looking images. Orientation and color still vary by camera, and autofocus is unfinished.

In one 1080p recording test, the camera delivered about 7.7 fps. Neither 1080p nor 4K has been verified at 30 or 60 fps.

The [camera HAL](camera/FuxiIspCapture.m) and [sensor driver](package/FuxiCamSensorProbe.cpp) are available as source. To build the HAL separately, run the following from the device repository with the iPhoneOS SDK installed. This command does not install the HAL on the phone.

```sh
python3 scripts/build-camera-hal.py ../out/fuxi-camera ios27
```

## Build

A full build needs **macOS + Xcode**. General guides: [requirements](https://unixnu.com/guide/requirements), [building and booting](https://unixnu.com/building).

> These commands come from the build this port uses every day; the patch script of step 2 and the check of step 3 were run on their own. **The whole sequence has not been run end to end on a clean Mac yet**; please open an issue if a step fails.

### 1. Tools and inputs

```bash
brew install python@3.12 git cmake ninja unifdef llvm lld mtools dtc openssl@3 meson bison blacktop/tap/ipsw
brew install --cask android-platform-tools
brew install rustup && rustup toolchain install 1.98.0 --profile minimal --component rust-src
```

You also need the following (none of it is in this repository; do not commit it):

| Input | Source |
| --- | --- |
| `iPhone18,3_27.0.1_24A446_Restore.ipsw` | Apple restore image; point `UNIXNU_IPSW` at the local file |
| `a740_zap.mbn` | The TrustZone-signed GPU ZAP of the Xiaomi 13 stock firmware, given by `FUXI_A740_ZAP_MBN`; the build checks SHA-256 `4d6dc27c…` |
| Platform seed | Any hexadecimal number of your own, given by `UNIXNU_UNIQUE_CHIP_ID`; keep it the same from then on |

```bash
export UNIXNU_IPSW=~/Downloads/iPhone18,3_27.0.1_24A446_Restore.ipsw
export FUXI_A740_ZAP_MBN=~/firmware/a740_zap.mbn
export UNIXNU_UNIQUE_CHIP_ID=12345678
export OS=ios-27.0.1-24A446-v57ap
export CMAKE_POLICY_VERSION_MINIMUM=3.5
```

### 2. Get the sources and apply the patches

```bash
mkdir -p ~/unixnu && cd ~/unixnu
git clone https://github.com/Kerfand/UniXNU.git
git clone https://github.com/Kerfand/UniXNU-fuxi.git
git clone --recurse-submodules https://github.com/Kerfand/uefi-fuxi.git
UniXNU-fuxi/scripts/apply-upstream-patches.sh
ln -sfn ../../../UniXNU-fuxi/os-profiles/$OS UniXNU/profiles/os/$OS
```

The script pins DarwinBoot and RamBlock directly. Other patched components use the revision in each patch header. Build NativeMetal separately using the [driver instructions](scripts/nativemetal/).

### 3. Select the configuration and check it

```bash
cd ~/unixnu/UniXNU
./unixnu defconfig fuxi_defconfig -D ../UniXNU-fuxi
./unixnu fetch -D ../UniXNU-fuxi
../UniXNU-fuxi/scripts/package.sh --os $OS --check --no-deps
```

### 4. Trust cache, Data seed and system image

```bash
cd ~/unixnu/UniXNU-fuxi && mkdir -p ../work
static=$(python3 ../UniXNU/unixnu ipsw fetch --os $OS -D . StaticTrustCache | tail -n 1)
systemos=$(python3 ../UniXNU/unixnu ipsw fetch --os $OS -D . "Cryptex1,SystemTrustCache" | tail -n 1)
python3 ../UniXNU/scripts/bundle-ipsw-trust.py ../work/apple-trust.bundle "$static" "$systemos"

# The 119 GiB Data seed; a new seed has a new volume UUID, which goes into the defconfig
python3 scripts/prepare-fuxi-data-seed.py --os $OS --gib 119 --reuse --skip-setup \
  --output ../work/fuxi-data.dbr --update-defconfig configs/fuxi_defconfig

# The system image (about 16 GB) and its hash tables
python3 scripts/prepare-fuxi-root-policies.py --os $OS --build-tables --keep-dmg
R=../UniXNU/out/fuxi/$OS/fuxi/fuxi-root
python3 ../UniXNU/unixnu build userdata -D . --os $OS \
  --object OS.vroot=$R/OS.vroot --object SystemOS.vroot=$R/SystemOS.vroot
```

### 5. Build the GPU and user-space add-on, then the boot image

```bash
python3 scripts/build-fuxi-gpu-addon.py --unixnu ../UniXNU --apple-trust ../work/apple-trust.bundle \
  --output-addon ../work/gpuaddon.bin --output-trust ../work/owner-trust.bundle --target ios27 --wifi

scripts/package.sh --os $OS --uefi ../uefi-fuxi --edk2 ../uefi-fuxi/Mu_Basecore \
  --owner-trust-cache ../work/owner-trust.bundle --gpu-addon ../work/gpuaddon.bin \
  --data-ramdisk ../work/fuxi-data.dbr
```

The output is in `UniXNU/out/fuxi/$OS/fuxi/`:

- `userdata/userdata-root.img`: the system image, used for the first installation only
- `boot/boot.img`: the boot image, used for every start

This is the base image with the `metal2vulkan` GPU driver, which needs `gpu-nm=0` in `kernel_args` of `board.toml`. The NativeMetal driver (the current default), the sensor service and the Apple ID parts are added separately: [scripts/nativemetal/](scripts/nativemetal/), [scripts/pack-sensord.sh](scripts/pack-sensord.sh), [HANDOFF-fuxi-ios27.md](HANDOFF-fuxi-ios27.md) sections 5 and 6 (Chinese).

### When only the kernel changed

```bash
cd ~/unixnu/UniXNU && python3 unixnu build kernel -D ../UniXNU-fuxi --os $OS -j 8     # about 10-15 minutes
O=out/fuxi/$OS/fuxi; cp $O/kernel/kernel.macho $O/payload/stage/EFI/UniXNU/Payloads/
python3 ../UniXNU-fuxi/scripts/repack-bootimg-v4-payload.py --boot OLD_WORKING_BOOT.img \
  --stage $O/payload/stage --output new-boot.img
```

## Boot

### First installation

> ⚠️ **The current configuration keeps the iOS system and its data in the Android `userdata` partition. The first installation erases all Android data on the phone: back it up first.**
> To keep Android, first create a separate `unixnu` partition with the experimental [dual-system partition guide](https://unixnu.com/porting/dual-system-partition), write the image there and add the boot argument `vermeer-root-partition=unixnu`.

1. Unlock the bootloader (this erases the data as well).
2. Power off, hold **volume down + power** to enter fastboot, connect the phone and check that it is listed:
   ```bash
   fastboot devices
   ```
3. Write the system image. This is the only step that flashes anything, and it is done once:
   ```bash
   fastboot flash userdata ~/unixnu/UniXNU/out/fuxi/$OS/fuxi/userdata/userdata-root.img
   fastboot reboot bootloader
   ```
4. Start the phone as described below.

### Every start

```bash
fastboot boot ~/unixnu/UniXNU/out/fuxi/$OS/fuxi/boot/boot.img
```

On Windows: `fastboot.exe boot "C:\path\boot.img"`.

- The image is only loaded into memory. **Do not `fastboot flash boot`**; a restart returns to the stock boot image or to fastboot.
- The boot menu starts iOS after 3 seconds. With the UEFI that has the key driver, **volume** moves and **power** selects.
- **Install and boot** in the menu erases the iOS user data and starts over; do not pick it for a normal start.
- If the kernel hangs, the watchdog returns the phone to fastboot after about 20 seconds; run the command again.

### Logs and control

```bash
cd ~/unixnu/UniXNU-fuxi/scripts
python3 fuxi-serial.py ~/fuxi.log &                             # append the USB serial log to a file
python3 fuxi-ctl.py --log ~/fuxi.log status                     # status
python3 fuxi-ctl.py --log ~/fuxi.log shot --out screen.png      # screenshot
python3 fuxi-ctl.py --log ~/fuxi.log reboot-fastboot            # back to fastboot
```

## Documentation

- [porting.toml](porting.toml): porting record, one area per hardware block
- [HANDOFF-fuxi-ios27.md](HANDOFF-fuxi-ios27.md): implementation details, packaging, debugging (Chinese)
- [AGENTS.md](AGENTS.md): read before working on the port
- UniXNU guides: [device repository](https://unixnu.com/porting/device-repository) · [porting steps](https://unixnu.com/porting/steps) · [boot image](https://unixnu.com/guide/boot) · [repository rules](https://unixnu.com/contributing/repository)

Commit subjects use the prefixes `feat(<area>)`, `fix(<area>)`, `docs`, `build(<area>)` and `chore`. Do not commit images, firmware, Apple binaries, certificates or a phone's calibration files.
