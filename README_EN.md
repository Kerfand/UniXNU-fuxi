**English** | [中文](README.md)

# Xiaomi 13 (`fuxi`)

UniXNU format-2 (`schema_version = 2`) device repository for Xiaomi 13 (`fuxi`, Qualcomm SM8550 / Snapdragon 8 Gen 2). Shared SM8550 support is pinned in [feeds.toml](feeds.toml), and the companion UEFI firmware repository is `uefi-fuxi`.

- **Target OS Input**: iPhone 17 (`iPhone18,3` / `V57AP`), iOS 27.0.1 (`24A446`, `arm64e`), XNU build baseline `12377.121.6`.
- **Current Status (Verified on Real Hardware: iOS 27.0.1 120Hz Direct Display + Adreno 740 Metal + Wi-Fi/Bluetooth + Dual Speakers/Mic + Linear Haptics + Fast Charging + Apple ID / App Store & Third-Party Apps + Weather/Stocks + APNs Push Notifications)**:
  - ✅ **UEFI & 8 GiB Memory Window**: `SimpleFbDxe` (1080×2400×32) + `UniXNU` + `DarwinBoot` (PoC cache flush) + `FuxiPayloadRamDiskDxe`, carving an **8 GiB** window (`0x8c0004000..0xac0004000`) from the contiguous 9 GiB high DRAM (`0x8c0000000..0xb00000000`, leaving 926 MiB headroom before the first high reserved region).
  - ✅ **Kernel, CPUFreq, Scheduling & Thermal**: SM8550 3+4+1 Prime X3 8-core scheduling, GPU render thread pinned to CPU 7, 2-stage Gold WFI parking, EPSS 3-domain CPU/L3/LPDDR5X DVFS, TSENS v2 + LMh thermal control, native ARM64e PAC, 47-bit user 4-level page tables (`T0SZ_USER=17`), 8 GiB Shared Region, 16 KiB `dyld` chained-fixup page assembly on a 4 KiB kernel, 16-bit ASID, `BOOTSTRAP_TABLE_SIZE=34` pages, V57AP AMFI / Sandbox / APFS / IOGPU / CoreCrypto symbol bindings, and `CASecureIndicatorLayer` text-fixup.
  - ✅ **Storage, Persistent Data & All Built-in Apps**: `ShengUfs` (`ufshc@1d84000` + `apps-smmu@15000000` stream `0x60` VA64 bypass) mounts `Rave24A46.V57OS` and `Rave24A46.V57SystemCryptex` with RSA-3072 + ARV verification from a dedicated **140 GiB** `unixnu` GPT partition (`sda33`, isolated from Android `userdata`); `NativeRamBlock` claims `disk0` to mount a **119 GiB (displayed as `128 GB` in Settings)** persistent write-back UFS `Data` volume (`data-persist=2`), with all built-in system apps restored via `owner-staged-apps=1`.
  - ✅ **120Hz Display, Backlight, Touch & Hardware Buttons**: `GopFramebuffer` (default `1125×2436` standard 375pt logical canvas + SM8550 DPU 9.0 `VIG0`/`CTL0` 120Hz hardware-scaled direct output to `1080×2400`, eliminating third-party app letterboxing while preserving native UI & `Split1125` status bar, `vsync=120`, `ca-triple-buffer=1`) + `FuxiBacklight` (brightness control + panel 120Hz DCS `60 00` on boot/wake, verified true 120Hz) + `Adreno740` + `NativeAdrenoMetal` (`stage5a` `m2v`) + ST FTM5 touchscreen + `FuxiHidButtons` (`IOHIDEventService` power/volume keys).
  - ✅ **Hardware Video Decoding (Iris VPU)**: `QcomIris` + VideoToolbox paravirtualized host (`VtParavirt` / `VtHost`). `VideoProbe.cpp` uses 8-byte volatile writes (`copyWc` / `zeroWc`) to load VPU firmware into the 7 MiB write-combine (WC) carveout (`0x9bb00000`), avoiding `memcpy` / `bzero` (`DC ZVA` and unaligned paired stores hang on WC memory). Verified on hardware: 20-segment firmware load, PAS auth, CP config, and init all succeed; H.264 hardware decode runs 600 frames with 0 errors; Safari video (including Bilibili web) plays normally without needing `sheng-video=0`.
  - ✅ **OpenGL ES Video in Third-Party Apps (Bilibili)**: Translates GLES/GLCore shaders (`newFunctionWithGLESIR:` SPI from `AppleMetalGLRenderer`) to AIR in-process via `libGLVMPlugin` and feeds `metal2vulkan`; adds GL language version & `air.mad` support (`0098-gl-language-version.patch` in [upstream-patches/AdrenoMetal.patch](upstream-patches/AdrenoMetal.patch)), triangle-fan to triangle-list conversion, `usageFlags` fix, and GL clip-space depth remapping `z∈[-w,w]` -> Metal `[0,w]` (`nbGLRemapDepth`). Verified on hardware: Bilibili app video playback works normally.
  - ✅ **WKWebView in Third-Party Apps**: Reports underlying volume UUIDs on bindfs mounts ([patches/xnu/fuxi-bindfs-vol-uuid.patch](patches/xnu/fuxi-bindfs-vol-uuid.patch)), fixing `-10814` (missing `com.apple.WebKit.WebContent` extension record) that caused blank webviews in third-party apps.
  - ✅ **GPU DVFS, Frame Rate & Stability**: Enables ACD (`gVoteInputs.enable_acd=1`) and GPU DCVS (enabled by default; idles at 348 MHz, boosts to 680 MHz during animations), raises CPU frequency floor to 100% when active, and disables the DEVELOPMENT kernel's 500 µs interrupt-masked panic check ([patches/xnu/fuxi-interrupt-masked-off.patch](patches/xnu/fuxi-interrupt-masked-off.patch)). Unattended benchmarks (Settings <-> Home, Control Center <-> Home, 10 rounds each) measure ~97–107 fps with zero panics; `airplayd` (repeated `SIGSEGV`) is disabled via `lite` jobs.
  - ✅ **Audio, Microphone & Linear Haptics**: `AudioProbe` (`CS35L41` dual amps + `WCD9385 AMIC1` mic + `bobb1` bias + ADSP `audiopd`) + 24 MHz virtual timebase ([patches/xnu/fuxi-virtual-timebase-24m.patch](patches/xnu/fuxi-virtual-timebase-24m.patch)) + `ShengAudio.driver` ([hal/ShengAudioPlugIn.c](hal/ShengAudioPlugIn.c): `Speaker` / `DigitalMic` / `Actuator`) + `VirtualAudio` text-fixup + `PM8550B` SPMI HV-Haptics (`3600 mV`). Both speakers and microphone are verified working on hardware.
  - ✅ **Wireless, Battery/Fast Charging & USB Debug**: `Ath12kWifi` (Wi-Fi) + `QcaBluetooth` / `BluetoothProbe` (Bluetooth) + `ShengBattery` / `ShengChargeAuth` (battery gauge & PD/PPS/MiPPS `0x2717` fast charging) + `QcomXnuUsbDebug` (USB CDC-ACM live serial console & control channel) and Apple USB mode.
  - ✅ **Apple ID / App Store & Third-Party Apps**: Kernel-level multi-process compatibility injection (`fuxi-appleid-compat-inject.patch`) + `libFuxiAppleID.dylib` ([package/FuxiAppleID.mm](package/FuxiAppleID.mm)) + on-device `sapd` / `redwood_anisetted` for Apple ID / App Store login and downloads; paired with on-device `redwood_fpdec` + `fuxi-ldid` (preserving XML + DER entitlement slot 7) for automatic decryption/resigning, XNU AMFI bypass & `CS_SIGNED` / entitlements fallback ([patches/xnu/fuxi-adhoc-appbundles.patch](patches/xnu/fuxi-adhoc-appbundles.patch)), and `thid_should_crash=0`. **Verified on hardware: App Store third-party apps such as QQ and Bilibili run normally** (Keychain and networking working).
  - ✅ **Zero `coreservicesd` Crashes**: `native_reported_fsid()` in [patches/xnu/fuxi-bindfs-vol-uuid.patch](patches/xnu/fuxi-bindfs-vol-uuid.patch) returns each bindfs mount's real unique `fsid` for `coreservicesd`, eliminating repeated `SIGABRT` (`FileIDTree: volume for device id ... already exists`) after boot while preserving unified `fsid` for other processes (LaunchServices / WKWebView / App Store unaffected).
  - ✅ **Weather & Stocks Apps Working**: Merged Weather Metal rendering fixes from `mrioosts/main` (`-[NBFunctionConstant required]` and `XR10 -> MTLPixelFormatRGBA16Float` in [scripts/build-fuxi-gpu-addon.py](scripts/build-fuxi-gpu-addon.py)), and added `Weather`, `Stocks`, and `StocksWidget` to `fuxi-appleid-compat-inject.patch` and `kRoleMescal` in `FuxiAppleID.mm`, resolving `AMSMescal` signing timeouts and `HTTP 401`. Verified on hardware: Weather loads quickly and Stocks quotes load normally.
  - ✅ **APNs Push Notifications (`apsd`)**: Following the `GIT-LINCC/nx789j-hakios-ios26` Stage 3 approach, `fuxi-appleid-compat-inject.patch` injects `apsd` and `FuxiAppleID.mm` adds `kRoleApsd` hooks on `APSIdentityUtilities` and `APSKeychainClientIdentityProvider` to load an Apple-signed 1-year client identity from `/usr/lib/apns_identity.p12` (minted locally on macOS and placed in `gpuaddon`'s `bluetooth-lib/`; never committed to Git). Verified on hardware: push notifications are received normally.
  - ✅ **NativeMetal GPU driver (default since r350)**: replaces `NativeAdrenoMetal` + `metal2vulkan` (`gpu-nm=0` switches back). Port scripts: [scripts/nativemetal/](scripts/nativemetal/); changes to upstream: [upstream-patches/NativeMetal.patch](upstream-patches/NativeMetal.patch); shader disk cache access: [patches/xnu/fuxi-metal-cache-access.patch](patches/xnu/fuxi-metal-cache-access.patch).
  - ✅ **Douyin (TikTok CN) video**: it showed a flat colour because its shaders carry the sampler as an inline constant (`inttoptr`) that the translator did not recognise; now decoded, confirmed on hardware.
  - ✅ **Sensors (auto-rotate / compass)**: `Sensors*.c` read them through the ADSP and `fuxi-sensord` publishes compass and light from user space. Pack your own phone's calibration files with [scripts/make-sensor-pack.py](scripts/make-sensor-pack.py); they are not in this repository.
  - 🚧 **In Progress / Known Issues**:
    - The whole phone sometimes freezes after some minutes and the watchdog then resets it to fastboot; cause not known yet;
    - Weather: hangs or crashes since the switch to NativeMetal (`custom_mesh_vert` and others fail to translate);
    - Auto-brightness: light sensor data reaches iOS, but auto-brightness itself is not confirmed;
    - Wi-Fi randomized MAC ("Private Wi-Fi Address"): not yet implemented; Settings shows a "Privacy Warning" (does not affect connectivity);
    - Files app (`com.apple.DocumentsApp`): crashes in `TNode::GetNodeFromPath` under `-apfs_shared_datavolume`.
  - 📖 **Full build, packaging, TrustCache, serial debugging, and handoff guide**: [HANDOFF-fuxi-ios27.md](HANDOFF-fuxi-ios27.md) and [porting.toml](porting.toml).

---

## Building from Scratch

### 1. Host Prerequisites

- **macOS (recommended; supports full arm64e kernel + APFS Data seed builds)**:
  ```bash
  brew install dtc llvm lld cmake mtools openssl@3 blacktop/tap/ipsw
  ```
- **Ubuntu 24.04 / WSL2 (supports config validation, UEFI firmware builds, Payload & `boot.img` packaging)**:
  ```bash
  sudo apt update
  sudo apt install -y git python3 make build-essential uuid-dev \
    clang-18 lld-18 llvm-18 device-tree-compiler mtools
  ```

### 2. Clone All Three Repositories into the Same Directory

```bash
mkdir -p ~/unixnu && cd ~/unixnu
git clone --recurse-submodules https://github.com/Mrioosts/UniXNU.git
git clone --recurse-submodules https://github.com/Kerfand/UniXNU-fuxi.git
git clone --recurse-submodules https://github.com/Mrioosts/uefi-fuxi.git
```

[upstream-patches/](upstream-patches/) contains local patches for `UniXNU` and its driver submodules (`AdrenoMetal`, `GopFramebuffer`, `ArmCpu`, `SoftwareAES`, `XnuPrelink`) as well as `drivers/QcomDwc3`. The first line of each patch notes the upstream commit it is based on; check out that commit in the corresponding repo and apply:

```bash
cd ~/unixnu/UniXNU
git checkout <commit from line 1 of UniXNU.patch> && git apply ../UniXNU-fuxi/upstream-patches/UniXNU.patch
(cd drivers/AdrenoMetal && git checkout <commit> && git apply ../../../UniXNU-fuxi/upstream-patches/AdrenoMetal.patch)
# Same for GopFramebuffer, ArmCpu, SoftwareAES, kits/XnuPrelink
```

If `UniXNU/profiles/os/ios-27.0.1-24A446-v57ap` does not exist yet, create the symlink once:

```bash
cd ~/unixnu/UniXNU
ln -s ../../../UniXNU-fuxi/os-profiles/ios-27.0.1-24A446-v57ap profiles/os/ios-27.0.1-24A446-v57ap
```

### 3. Resolve Config & Validate Patch Series

```bash
cd ~/unixnu/UniXNU
./unixnu defconfig fuxi_defconfig -D ../UniXNU-fuxi
./unixnu fetch -D ../UniXNU-fuxi
../UniXNU-fuxi/scripts/package.sh --os ios-27.0.1-24A446-v57ap --check --no-deps
```

This validates `fuxi_defconfig` and the full XNU patch series without compiling.

### 4. Generate Data Seed & Build Full Package (macOS)

```bash
cd ~/unixnu/UniXNU-fuxi

# 1. Fetch and bundle Apple StaticTrustCache + SystemTrustCache
static=$(python3 ../UniXNU/unixnu ipsw fetch --os ios-27.0.1-24A446-v57ap -D . StaticTrustCache | tail -n 1)
systemos=$(python3 ../UniXNU/unixnu ipsw fetch --os ios-27.0.1-24A446-v57ap -D . "Cryptex1,SystemTrustCache" | tail -n 1)
python3 ../UniXNU/scripts/bundle-ipsw-trust.py /tmp/apple-trust.bundle "$static" "$systemos"

# 2. Generate a 119 GiB (127.78 GB, shown as 128 GB in Settings) persistent sparse APFS Data seed and bind its UUID
python3 scripts/prepare-fuxi-data-seed.py \
  --os ios-27.0.1-24A446-v57ap \
  --output /tmp/fuxi-data.dbr \
  --gib 119 \
  --reuse \
  --skip-setup \
  --update-defconfig configs/fuxi_defconfig

# 3. Build kernel, prelink kexts, build UEFI, and pack payload.img & boot.img
UNIXNU_UNIQUE_CHIP_ID=12345678 scripts/package.sh \
  --os ios-27.0.1-24A446-v57ap \
  --uefi ../uefi-fuxi \
  --edk2 ../uefi-fuxi/Mu_Basecore \
  --trust-cache /tmp/apple-trust.bundle \
  --data-ramdisk /tmp/fuxi-data.dbr
```

Outputs are placed in `../UniXNU/out/fuxi/ios-27.0.1-24A446-v57ap/fuxi/`:
- `kernel/kernel.macho`
- `payload/payload.img`
- `boot/boot.img` (and `package.manifest.json`)

### 5. Boot Temporarily into RAM (Never Flash)

With the bootloader unlocked and the device in Fastboot mode, boot into RAM without flashing:

```bash
fastboot boot /path/to/boot.img
```

On Windows PowerShell (WSL2 / Windows host):

```powershell
fastboot.exe boot "C:\path\to\boot.img"
```

---

## References

- [Full Build, Packaging & Handoff Guide (`HANDOFF-fuxi-ios27.md`)](HANDOFF-fuxi-ios27.md)
- [UniXNU Device Repository Guide](https://unixnu.com/zh/porting/device-repository)
- [UniXNU Building & Booting](https://unixnu.com/zh/building)
- [UniXNU Porting Steps](https://unixnu.com/zh/porting/steps)
- [UniXNU Porting Records Spec](https://unixnu.com/zh/porting/records)
- [OS Profile Reference](https://github.com/akshaynexus/OneiOS/blob/143d4cdc7690b295a8edca07ea570e0071c0cbe1/kernel/unixnu/profiles/os/ios-27.0.1-24A446/profile.toml)
