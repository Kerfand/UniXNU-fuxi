# UniXNU fuxi

Part of [UniXNU](https://github.com/UniXNU/UniXNU). Xiaomi 13 (`fuxi`, SM8550), built on [UniXNU-sm8550-common](https://github.com/UniXNU/UniXNU-sm8550-common) and [uefi-fuxi](https://github.com/UniXNU/uefi-fuxi).

Target: **iOS 27.0.1 (`24A446`, V57AP)** — 16 KiB CPU / 4 KiB GPU hybrid, `NativeMetal`, locked 120 Hz DPU 9.0 UBWC 4.0 scanout, pure-kernel audio/haptics/camera/sensors/baseband, and `AppleAuthStore`.

## Build & Boot

1. Run `.github/workflows/package.yml` (`macos-26`, `ram=12gb`; optional `root_image=true` for first-time `userdata-root-sparse.img` generation). Official HyperOS firmware inputs are extracted automatically.
2. First install (12+256 GB LUN 0 `userdata`):
   ```sh
   fastboot flash userdata userdata-root-sparse.img
   fastboot reboot bootloader
   ```
3. Boot:
   ```sh
   fastboot boot boot.img
   ```

Subsystem status and hardware verification records are maintained in [porting.toml](porting.toml).

## Changelog

### 2026-12-26
- **Upstream sync (`UniXNU/UniXNU-fuxi@a6a2197`)**:
  - Merged all upstream 16 KiB CPU / 4 KiB GPU hybrid, `NativeMetal`, `Adreno740`, `QcomDsiDcsDisplay`, `FuxiCamera`, `QcomSdx70Baseband` (#24), `AppleAuthStore` (#10), `QcomDwc3`, `Ath12kWifi`, `QcaBluetooth`, and `uefi-fuxi` updates.
- **Baseband, SIM & Cellular Network fixes**:
  - `board.toml`: Added V57AP `CommCenter` `text_fixups` (`CommCenter,1792224` & `CommCenter,911e44`) to bypass absent eSIM/eUICC `22CellularPlanController` on physical-SIM-only `fuxi`, preventing SpringBoard `copyMobileEquipmentInfo:` and Settings → Cellular `getDeviceInfo:` hangs (supports both SIM-present 4G/5G cellular data and no-SIM boot).
  - Companion baseband fixes pushed to [Kerfand/QcomSdx70Baseband](https://github.com/Kerfand/QcomSdx70Baseband) (`1fbe43a`: reply `QMI_ERR_NO_EFFECT (0x4a)` on NAS rebind to stop `ATCS_TIMEOUT` reset loops and rate-limit `NAS 0x33` refresh).
