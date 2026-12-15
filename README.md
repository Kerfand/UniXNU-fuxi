**中文** | [English](README_EN.md)

# 小米 13（`fuxi`）

小米 13（`fuxi`，SM8550 / 骁龙 8 Gen 2）的 UniXNU 格式 2（`schema_version = 2`）设备仓库。共享 SM8550 支持固定在 [feeds.toml](feeds.toml)，配套 UEFI 固件仓库为 `uefi-fuxi`。

- **目标系统输入**：iPhone 17 标准版（`iPhone18,3` / `V57AP`），iOS 27.0.1（`24A446`，`arm64e`），XNU 编译基线 `12377.121.6`。
- **当前状态（真机实测已运行 iOS 27.0.1 120Hz 面板直出 + Adreno 740 Metal + Wi-Fi/蓝牙 + 双扬声器/麦克风 + 线性马达 + 快充 + Apple ID / App Store 登录与第三方 App 运行 + 天气/股市 + APNs 消息推送）**：

| 功能 | 状态 | 说明 |
| --- | --- | --- |
| 触摸 | ✅ | 工作正常、点击、拖动、多指触摸 |
| 按键 | ✅ | 工作正常、电源按键、音量上按键、音量下按键 |
| 声音 | ✅ | 工作正常、播放声音、调节音量 |
| 存储 | ✅ | 工作正常、重启保留用户数据 |
| 电池 | ✅ | 工作正常、电量显示、充电状态 |
| 充电 | ✅ | 工作正常、快充:PD/PPS/MiPPS |
| 基带 | ✅ | 读出IMEI1/2、读卡 |
| 震动 | ✅ | 工作正常、官方手感 |
| 视频硬解 | ✅ | 工作正常、播放视频 |
| 麦克风 | ✅ | 工作正常、备忘录录音 |
| Apple id和App store及APNs消息推送 | ✅ | 工作正常、Apple id登录、App store安装应用、应用脱壳、消息推送 |
| USB | ✅ | 工作正常、串口:重启、截图、触摸;Apple USB:连接爱思助手|
| GPU | ✅ | 工作正常、最高频率、支持调频、最高120hz |
| 传感器 | ⚠️ | 自动旋转、指南针可用；光线传感器有数据，自动亮度开关未确认 |
| 第三方视频 | ⚠️ | 抖音正常；哔哩哔哩此前有概率黑屏，待复测 |
| 天气 App | ⚠️ | 换用 NativeMetal 后会卡死或闪退，修复中 |
| 稳定性 | ⚠️ | 概率整机定住，随后看门狗重启回 fastboot，排查中 |
| Wi-Fi | ⚠️ | 正常上网、速率低、概率无法连接5G、概率连接上无法上网 |
| 蓝牙 | ⚠️ | 扫描正常、但扫描慢、扫描到的设备数量少、配对等功能未测试 |
| 亮度 | ⚠️ | 亮度调节正常、但息屏后亮度调节失效 |
| 相机 | ⚠️ | 上电和初始化完成 |
| 手电筒 | ⚠️ | 硬件侧完成 |
| 移动数据 | ❌ | 无法注册网络 |

✅ 可工作 · ⚠️ 不完全工作 · ❌ 不工作
  - ✅ **UEFI 与内存窗口**：`SimpleFbDxe`（1080×2400×32）+ `UniXNU` + `DarwinBoot`（PoC 清缓存）+ `FuxiPayloadRamDiskDxe`，在高位连续 9 GiB DRAM（`0x8c0000000..0xb00000000`）划出 **8 GiB** 窗口（`0x8c0004000..0xac0004000`，距首个高位保留区留 926 MiB 余量）。
  - ✅ **内核、CPUFreq、调度与温控**：SM8550 3+4+1 Prime X3 8 核调度、GPU 渲染线程绑核 CPU 7、2-stage Gold WFI parking、EPSS 三域 CPU/L3/LPDDR5X 动态调频、TSENS v2 + LMh 温控、原生 ARM64e PAC、47 位用户态 4 级页表（`T0SZ_USER=17`）、8 GiB Shared Region、4 KiB 内核上的 16 KiB `dyld` chained-fixup 拼页、16-bit ASID、`BOOTSTRAP_TABLE_SIZE=34` 页，以及 V57AP AMFI / Sandbox / APFS / IOGPU / CoreCrypto 符号绑定与 `CASecureIndicatorLayer` text-fixup。
  - ✅ **存储、持久化 Data 与全部内置 App**：`ShengUfs`（`ufshc@1d84000` + `apps-smmu@15000000` stream `0x60` VA64 bypass）从独立 **140 GiB** `unixnu` GPT 分区（`sda33`，与安卓 `userdata` 隔离）完成 RSA-3072 + ARV 校验挂载 `Rave24A46.V57OS` 与 `Rave24A46.V57SystemCryptex`；`NativeRamBlock` 抢占 `disk0` 挂载 **119 GiB（设置中精确显示 `128 GB`）** 持久化写回 UFS `Data` 卷（`data-persist=2`），通过 `owner-staged-apps=1` 恢复全部系统内置 App。
  - ✅ **120Hz 显示、背光、触摸与实体按键**：`GopFramebuffer`（默认 `1125×2436` 标准 375pt 逻辑画布 + SM8550 DPU 9.0 `VIG0`/`CTL0` 120Hz 硬件缩放直出至 `1080×2400`，消除第三方 App 上下黑边并保持原生系统 UI 与 `Split1125` 状态栏、`vsync=120`、`ca-triple-buffer=1`）+ `FuxiBacklight`（屏幕亮度调节 + 开机/亮屏发送面板 120Hz 切换 DCS `60 00`，实测真 120Hz）+ `Adreno740` + `NativeAdrenoMetal`（`stage5a` `m2v`）+ ST FTM5 触摸屏 + `FuxiHidButtons`（`IOHIDEventService` 电源/音量键）。
  - ✅ **硬件视频解码（Iris VPU）**：`QcomIris` + VideoToolbox 半虚拟化主机（`VtParavirt` / `VtHost`）。`VideoProbe.cpp` 向写合并（WC）映射的 7 MiB 固件 carveout（`0x9bb00000`）装载 VPU 固件时改用 8 字节 volatile 写（`copyWc` / `zeroWc`），不再用 `memcpy` / `bzero`（其 `DC ZVA` 与非对齐成对写在 WC 内存上会卡死整机），并逐步打印 `[fuxi-vstep]` 上电步骤。已真机实测：20 段固件装载、PAS 认证、CP 配置与初始化全部成功，H.264 硬解 600 帧 0 错误，Safari（含哔哩哔哩网页版）视频正常播放；不再需要 `sheng-video=0`。
  - ✅ **第三方 App 内 OpenGL ES 视频（哔哩哔哩）**：`AppleMetalGLRenderer` 送来的 GLES/GLCore 着色器（`newFunctionWithGLESIR:` 等 SPI）在驱动内经 `libGLVMPlugin` 转成 AIR 再交给 `metal2vulkan`；补齐 GL 语言版本与 `air.mad`（[upstream-patches/AdrenoMetal.patch](upstream-patches/AdrenoMetal.patch) 内 `0098-gl-language-version.patch`）、三角扇转三角形列表、`usageFlags`，并把 GL 裁剪空间深度 `z∈[-w,w]` 换算成 Metal 的 `[0,w]`（`nbGLRemapDepth`）。已真机实测哔哩哔哩 App 视频正常播放。
  - ✅ **第三方 App 内 WKWebView**：bindfs 卷向 LaunchServices 报告卷 UUID（[patches/xnu/fuxi-bindfs-vol-uuid.patch](patches/xnu/fuxi-bindfs-vol-uuid.patch)），修复 `-10814`（找不到 `com.apple.WebKit.WebContent` 扩展记录）导致的第三方 App 网页白屏。
  - ✅ **GPU 调频、帧率与稳定性**：GPU 原先固定在开机投票的最低档 220 MHz。现开启 ACD（`gVoteInputs.enable_acd=1`）与 GPU DCVS（默认开，空闲降至 348 MHz、动画时 680 MHz），出现画面时 CPU 频率下限提至 100%；关闭开发版内核的“关中断超过 500 µs 即 panic”调试检查（[patches/xnu/fuxi-interrupt-masked-off.patch](patches/xnu/fuxi-interrupt-masked-off.patch)，`board.toml` 中的 `interrupt-masked-debug-mode=0` 未进入实际启动参数）。无人值守实测（打开设置↔返回桌面、下拉控制中心↔返回各 10 轮）动画帧率约 97～107 fps，无 panic；`airplayd`（SIGSEGV 反复重启）加入 `lite` 禁用列表。
  - ✅ **音频、麦克风与线性马达震动**：`AudioProbe`（`CS35L41` 双功放 + `WCD9385 AMIC1` 麦克风 + `bobb1` 偏置电源 + ADSP `audiopd`）+ 24 MHz 虚拟时间基准（[patches/xnu/fuxi-virtual-timebase-24m.patch](patches/xnu/fuxi-virtual-timebase-24m.patch)）+ 新版 `ShengAudio.driver`（[hal/ShengAudioPlugIn.c](hal/ShengAudioPlugIn.c)：`Speaker` / `DigitalMic` / `Actuator`）+ `VirtualAudio` text-fixup + `PM8550B` SPMI HV-Haptics（`3600 mV`）。外放与麦克风均已真机实测正常（官方系统同款调教）。
  - ✅ **无线、电池与快充、USB 调试**：`Ath12kWifi`（Wi-Fi，正常联网）+ `QcaBluetooth` / `BluetoothProbe`（蓝牙）+ `ShengBattery` / `ShengChargeAuth`（电池电量与 PD/PPS/MiPPS `0x2717` 快充认证）+ `QcomXnuUsbDebug`（USB CDC-ACM 实时串口日志）与 Apple USB 模式。
  - ✅ **Apple ID / App Store 登录与第三方 App 运行**：内核级多进程兼容注入补丁（`fuxi-appleid-compat-inject.patch`）+ `libFuxiAppleID.dylib`（[package/FuxiAppleID.mm](package/FuxiAppleID.mm)）+ 机内 `sapd` / `redwood_anisetted` 完成 Apple ID / App Store 登录与下载；配合机内 `redwood_fpdec` + `fuxi-ldid`（保留 XML + DER entitlement slot 7）自动脱壳重签、XNU AMFI 绕过与 `CS_SIGNED` / entitlements 回退补丁（[patches/xnu/fuxi-adhoc-appbundles.patch](patches/xnu/fuxi-adhoc-appbundles.patch)）及启动参数 `thid_should_crash=0`，**已真机实测正常运行 QQ、哔哩哔哩等 App Store 第三方应用**（Keychain 与网络均正常）。
  - ✅ **`coreservicesd` 零崩溃**：[patches/xnu/fuxi-bindfs-vol-uuid.patch](patches/xnu/fuxi-bindfs-vol-uuid.patch) 中 `native_reported_fsid()` 针对 `coreservicesd` 返回各 bindfs 挂载点的真实唯一 `fsid`，彻底消除开机后 `FileIDTree: volume for device id ... already exists` 导致的 `SIGABRT` 反复崩溃，同时保留其余进程的统一 `fsid`（不影响 LaunchServices / WKWebView / App Store）。
  - ✅ **天气与股市 App 正常加载**：合入 `mrioosts/main` 天气渲染修复（`-[NBFunctionConstant required]` 与 `XR10 -> MTLPixelFormatRGBA16Float`，[scripts/build-fuxi-gpu-addon.py](scripts/build-fuxi-gpu-addon.py)），并将 `Weather`、`Stocks`、`StocksWidget` 加入 `fuxi-appleid-compat-inject.patch` 与 `FuxiAppleID.mm` 的 `kRoleMescal`，消除 `AMSMescal` 签名超时与 `HTTP 401`。已真机实测天气快速加载、股市行情正常刷新。
  - ✅ **APNs 消息推送（`apsd`）**：参考 `GIT-LINCC/nx789j-hakios-ios26` Stage 3 方案，`fuxi-appleid-compat-inject.patch` 注入 `apsd`，`FuxiAppleID.mm` 新增 `kRoleApsd` hook `APSIdentityUtilities` 与 `APSKeychainClientIdentityProvider`，从 `/usr/lib/apns_identity.p12`（需用户自行在 Mac 签发 1 年期证书放入 `gpuaddon` 的 `bluetooth-lib/`，不入库）加载苹果签名客户端身份。已真机实测正常接收推送消息。
  - ✅ **GPU 驱动换成 NativeMetal（r350 起默认）**：取代 `NativeAdrenoMetal` + `metal2vulkan`（`gpu-nm=0` 可切回）。移植脚本与说明见 [scripts/nativemetal/](scripts/nativemetal/)，对上游的改动见 [upstream-patches/NativeMetal.patch](upstream-patches/NativeMetal.patch)；着色器磁盘缓存由 [patches/xnu/fuxi-metal-cache-access.patch](patches/xnu/fuxi-metal-cache-access.patch) 放行。
  - ✅ **抖音 App 视频**：画面只有纯色的根因是着色器把采样器写成内联常量（`inttoptr`），翻译器没有识别；现已正确解码，真机确认播放正常。
  - ✅ **传感器（自动旋转 / 指南针）**：内核侧 `Sensors*.c` 通过 ADSP 取数，`fuxi-sensord` 在用户态发布指南针与光线传感器。校准文件需从自己的手机提取后用 [scripts/make-sensor-pack.py](scripts/make-sensor-pack.py) 打包，不入库。
  - 🚧 **进行中 / 未修复**：
    - 整机概率定住（运行数分钟后），看门狗随后重启回 fastboot，根因未查明；
    - 天气 App：GPU 驱动换成 NativeMetal 后，`custom_mesh_vert` 等着色器翻译失败，App 会卡死或闪退；
    - 自动亮度：光线传感器数据已送到系统，自动亮度是否生效未确认；
    - Wi-Fi 随机 MAC（“专用无线局域网地址”）：当前未实现随机 MAC，设置页会显示“隐私警告”（不影响正常联网，概率出现该 bug）；
    - 文件 App (`com.apple.DocumentsApp`) 在 `-apfs_shared_datavolume` 下的 `TNode::GetNodeFromPath` 闪退。
  - 📖 **完整编译、打包、TrustCache、串口调试与交接指南见**：[HANDOFF-fuxi-ios27.md](HANDOFF-fuxi-ios27.md) 与 [porting.toml](porting.toml)。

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
git clone --recurse-submodules https://github.com/Kerfand/UniXNU-fuxi.git
git clone --recurse-submodules https://github.com/Mrioosts/uefi-fuxi.git
```

本仓库的 [upstream-patches/](upstream-patches/) 保存了对 `UniXNU` 主仓库及其驱动子模块（`AdrenoMetal`、`GopFramebuffer`、`ArmCpu`、`SoftwareAES`、`XnuPrelink`）和 `drivers/QcomDwc3` 的本地改动。每个补丁第一行注明了它基于的上游提交，在对应仓库检出该提交后应用：

```bash
cd ~/unixnu/UniXNU
git checkout <UniXNU.patch 第一行的提交> && git apply ../UniXNU-fuxi/upstream-patches/UniXNU.patch
(cd drivers/AdrenoMetal && git checkout <提交> && git apply ../../../UniXNU-fuxi/upstream-patches/AdrenoMetal.patch)
# GopFramebuffer、ArmCpu、SoftwareAES、kits/XnuPrelink 同理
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
fastboot boot 镜像位置，如C:\0721\7921\6767\114514\CCB\boot.img
```

若在 WSL2 / Windows 侧执行 Fastboot，可在 Windows PowerShell 中直接启动：

```powershell
fastboot.exe boot "镜像位置，如C:\0721\7921\6767\114514\CCB\boot.img"
```

---

## 参考文档

- [完整构建、打包与状态交接文档 (`HANDOFF-fuxi-ios27.md`)](HANDOFF-fuxi-ios27.md)
- [UniXNU 官方设备仓库指南](https://unixnu.com/zh/porting/device-repository)
- [UniXNU 构建与启动](https://unixnu.com/zh/building)
- [UniXNU 移植步骤](https://unixnu.com/zh/porting/steps)
- [UniXNU 移植记录规范](https://unixnu.com/zh/porting/records)
- [OS 字段参考来源](https://github.com/akshaynexus/OneiOS/blob/143d4cdc7690b295a8edca07ea570e0071c0cbe1/kernel/unixnu/profiles/os/ios-27.0.1-24A446/profile.toml)
