# 小米 13（`fuxi`）

小米 13（`fuxi`，SM8550 / 骁龙 8 Gen 2）的 UniXNU 格式 2（`schema_version = 2`）设备仓库。共享 SM8550 支持固定在 [feeds.toml](feeds.toml)，配套 UEFI 固件仓库为 `uefi-fuxi`。

- **目标系统输入**：iPhone 17 标准版（`iPhone18,3` / `V57AP`），iOS 27.0.1（`24A446`，`arm64e`），XNU 编译基线 `12377.121.6`。
- **当前状态（真机实测已运行 iOS 27.0.1 Adreno 740 Metal + DPU 直出 + 触摸 + 128 GB 持久化 UFS Data + 全部系统内置 App）**：
  - ✅ **UEFI 与内存窗口**：`SimpleFbDxe`（1080×2400×32）+ `UniXNU` + `DarwinBoot`（PoC 清缓存）+ `FuxiPayloadRamDiskDxe`，在高位连续 9 GiB DRAM（`0x8c0000000..0xb00000000`）划出 **8 GiB** 窗口（`0x8c0004000..0xac0004000`，距首个高位保留区留 926 MiB 余量）。
  - ✅ **内核、CPUFreq 与温控**：8 核 SMP（SM8550 `Affinity1` MPIDR 掩码）、EPSS 三域 CPU/L3/LPDDR5X 动态调频与触摸/GPU 提频、TSENS v2 温度监控与 85 °C 睿频温控、原生 ARM64e PAC、47 位用户态 4 级页表（`T0SZ_USER=17`）、8 GiB Shared Region、4 KiB 内核上的 16 KiB `dyld` chained-fixup 拼页、16-bit ASID、`BOOTSTRAP_TABLE_SIZE=34` 页，以及 V57AP AMFI / Sandbox / APFS / IOGPU / CoreCrypto 符号绑定与 `CASecureIndicatorLayer` text-fixup。
  - ✅ **存储、持久化 Data 与全部内置 App**：`ShengUfs`（`ufshc@1d84000` + `apps-smmu@15000000` stream `0x60` VA64 bypass）从独立 **140 GiB** `unixnu` GPT 分区（`sda33`，与安卓 `userdata` 隔离）完成 RSA-3072 + ARV 校验挂载 `Rave24A446.V57OS` 与 `Rave24A446.V57SystemCryptex`；`NativeRamBlock` 抢占 `disk0` 挂载 **119 GiB（127.78 GB，设置中精确显示 `128 GB`）** 持久化写回 UFS `Data` 卷（`data-persist=2`，开机跨重启自动续接），通过 `owner-staged-apps=1` 将 OS 卷 `/private/var/staged_system_apps` 以 `bindfs` 只读联合挂载到 `/Applications` 并动态重建 LaunchServices 数据库，恢复全部系统内置 App。
  - ✅ **图形显示、DPU 直出、触摸与 USB 调试**：`GopFramebuffer`（`NativeLegacyDisplay` 1080×2400@3x + SM8550 DPU 9.0 `VIG0`/`CTL0` 命令模式 8-bit `BGRA` 硬件直接扫描输出）+ `AppleKeyStoreState` + `Adreno740`（GMU / GX / GPU SMMU / 小米量产签名 `a740_zap.mbn` / IO 一致性 / DCVS）+ `NativeAdrenoMetal`（Turnip Darwin + `metal2vulkan` + `AirNir` + V57AP `fb-bgra=1` 动态修补）+ ST FTM5 触摸屏（`QcomGeniSpi` + `FuxiFtsTouch` + `ShengHidInput`）+ `QcomXnuUsbDebug`（USB CDC-ACM 实时内核日志、远程重启与直出感知截图）。
  - 🚧 **后续阶段**：硬件物理按键与背光调光、无线（Wi-Fi / 蓝牙）、音频（ADSP / HAL）、休眠唤醒与电源管理。完整记录见 [porting.toml](porting.toml)。

---

## 推荐构建方式：GitHub Actions（`macos-26` CI）

由于 iOS 27 (`24A446`) 为全栈 `arm64e`（依赖 Apple Xcode Clang / `ld64` / `iPhoneOS SDK` 以及 macOS 原生 `aea` 与 `hdiutil`），推荐直接使用仓库内置的 [.github/workflows/package.yml](.github/workflows/package.yml) 在 `macos-26` 上构建：

1. 在你的 fork 仓库 Settings → Secrets 中配置：
   - `UNIXNU_UNIQUE_CHIP_ID`（8–16 位十六进制设备种子）
   - `FUXI_A740_ZAP_MBN_B64`（从小米 13 手机 `/vendor/firmware_mnt/image/a740_zap.{mdt,b00,b01,b02}` 拼接得到的 12,088 字节小米量产签名 `a740_zap.mbn` 的 base64，不入库）
2. 打开 Actions → **package** → **Run workflow**：
   - `os`：`ios-27.0.1-24A446-v57ap`
   - 仅需构建启动镜像（`boot.img`、`payload.img`、`kernel.macho`、`fuxi-data.dbr`）：保持 `root_image=false`、`root_image_only=false`。
   - 需要生成刷入独立 `unixnu` 分区的根文件系统稀疏镜像（`userdata-root-sparse.img`）：勾选 `root_image_only=true`（快速通道，仅构建根镜像）或 `root_image=true`。
3. 下载产物并按需刷入/启动（纯内存启动 `boot.img` 不修改安卓 `boot`/`vendor_boot`/`super` 分区）：
   ```powershell
   # 仅首次需要：将根镜像刷入独立 140 GiB unixnu 分区（不影响 Android userdata）
   fastboot flash unixnu userdata-root-sparse.img

   # 每次测试：纯内存启动（重启即退出）
   fastboot boot boot.img
   ```

---

## 本机从零构建步骤

### 1. 准备主机工具

- **macOS（推荐，支持完整 arm64e 内核 + APFS Data seed 构建）**：
  ```bash
  brew install dtc llvm lld cmake mtools openssl@3 blacktop/tap/ipsw
  ```
- **Ubuntu 24.04 / WSL2（支持配置校验、UEFI 固件构建、Payload 与 `boot.img` 打包）**：
  ```bash
  sudo apt update
  sudo apt install -y git python3 make build-essential uuid-dev \
    clang-18 lld-18 llvm-18 device-tree-compiler mtools
  ```

### 2. 克隆三个仓库到同一目录

```bash
mkdir -p ~/unixnu && cd ~/unixnu
git clone --recurse-submodules https://github.com/Mrioosts/UniXNU.git
git clone --recurse-submodules https://github.com/Mrioosts/UniXNU-fuxi.git
git clone --recurse-submodules https://github.com/Mrioosts/uefi-fuxi.git
```

如果 `UniXNU/profiles/os/ios-27.0.1-24A446-v57ap` 尚未存在，建立一次软链接：

```bash
cd ~/unixnu/UniXNU
ln -s ../../../UniXNU-fuxi/os-profiles/ios-27.0.1-24A446-v57ap profiles/os/ios-27.0.1-24A446-v57ap
```

### 3. 解析配置与检查补丁序列

```bash
cd ~/unixnu/UniXNU
./unixnu defconfig fuxi_defconfig -D ../UniXNU-fuxi
./unixnu fetch -D ../UniXNU-fuxi
../UniXNU-fuxi/scripts/package.sh --os ios-27.0.1-24A446-v57ap --check --no-deps
```

该检查会校验 `fuxi_defconfig` 与全部 94 个内核补丁的应用顺序（不触发编译）。

### 4. 生成 Data Seed 与构建完整包（macOS）

```bash
cd ~/unixnu/UniXNU-fuxi

# 1. 拉取并打包 Apple StaticTrustCache + SystemTrustCache
static=$(python3 ../UniXNU/unixnu ipsw fetch --os ios-27.0.1-24A446-v57ap -D . StaticTrustCache | tail -n 1)
systemos=$(python3 ../UniXNU/unixnu ipsw fetch --os ios-27.0.1-24A446-v57ap -D . "Cryptex1,SystemTrustCache" | tail -n 1)
python3 ../UniXNU/scripts/bundle-ipsw-trust.py /tmp/apple-trust.bundle "$static" "$systemos"

# 2. 生成 119 GiB（127.78 GB，设置显示 128 GB）持久化稀疏 APFS Data seed 并绑定其卷 UUID 到 configs/fuxi_defconfig
python3 scripts/prepare-fuxi-data-seed.py \
  --os ios-27.0.1-24A446-v57ap \
  --output /tmp/fuxi-data.dbr \
  --gib 119 \
  --reuse \
  --skip-setup \
  --update-defconfig configs/fuxi_defconfig

# 3. 完整编译内核、预链接 kext、构建 UEFI、打包 payload.img 与 boot.img
UNIXNU_UNIQUE_CHIP_ID=12345678 scripts/package.sh \
  --os ios-27.0.1-24A446-v57ap \
  --uefi ../uefi-fuxi \
  --edk2 ../uefi-fuxi/Mu_Basecore \
  --trust-cache /tmp/apple-trust.bundle \
  --data-ramdisk /tmp/fuxi-data.dbr
```

最终产物位于 `../UniXNU/out/fuxi/ios-27.0.1-24A446-v57ap/fuxi/`：
- `kernel/kernel.macho`
- `payload/payload.img`
- `boot/boot.img`（及校验清单 `package.manifest.json`）

### 5. 临时上机启动（仅加载到 RAM）

手机解锁 Bootloader 并进入 Fastboot 模式后执行（不刷写内核分区）：

```bash
fastboot boot out/fuxi/ios-27.0.1-24A446-v57ap/fuxi/boot/boot.img
```

若在 WSL2 / Windows 侧执行 Fastboot，可在 Windows PowerShell 中直接启动：

```powershell
fastboot.exe boot "C:\path\to\ios-27.0.1-24A446-v57ap\fuxi\boot\boot.img"
```

---

## 参考文档

- [UniXNU 官方设备仓库指南](https://unixnu.com/zh/porting/device-repository)
- [UniXNU 构建与启动](https://unixnu.com/zh/building)
- [UniXNU 移植步骤](https://unixnu.com/zh/porting/steps)
- [UniXNU 移植记录规范](https://unixnu.com/zh/porting/records)
- [OS 字段参考来源](https://github.com/akshaynexus/OneiOS/blob/143d4cdc7690b295a8edca07ea570e0071c0cbe1/kernel/unixnu/profiles/os/ios-27.0.1-24A446/profile.toml)
