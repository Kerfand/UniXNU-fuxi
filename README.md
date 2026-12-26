**中文** | [English](README_EN.md)

# 小米 13（`fuxi`）

小米 13（`fuxi`，SM8550 / 骁龙 8 Gen 2）的 [UniXNU](https://unixnu.com/zh/) 设备仓库（格式 2）：板级 DTS、外设、组件选择、分区和打包。在手机上运行 iPhone 17（`iPhone18,3` / `V57AP`）的 iOS 27.0.1（`24A446`，arm64e）。

| 相关仓库 | 内容 |
| --- | --- |
| [Kerfand/UniXNU](https://github.com/Kerfand/UniXNU) | 构建工具和共享组件，本地改动见 [upstream-patches/](upstream-patches/) |
| [Kerfand/uefi-fuxi](https://github.com/Kerfand/uefi-fuxi) | UEFI 固件（含 10 GiB 高位 + 低位内存映射扩展） |
| [Kerfand/NativeMetal（`fuxi-ios27` 分支）](https://github.com/Kerfand/NativeMetal/tree/fuxi-ios27) | GPU 驱动的 iOS 27 移植 |
| [UniXNU-sm8550-common](https://github.com/UniXNU/UniXNU-sm8550-common) | SM8550 共享支持，版本固定在 [feeds.toml](feeds.toml) |

## 状态

| 功能 | 状态 | 说明 |
| --- | --- | --- |
| 触摸 | ✅ | 工作正常、点击、拖动、多指触摸 |
| 按键 | ✅ | 工作正常、电源按键、音量上按键、音量下按键 |
| 声音 | ✅ | 工作正常、播放声音、调节音量 |
| 存储 | ✅ | 工作正常、重启保留用户数据、128G；UFS 4.0（HS-G5 2-Lane）零拷贝 DMA + 8 路并发流水线，实测顺序读 `3500.6 MB/s`、顺序写 `2488.9 MB/s`、随机 4K 写 `209.1 MB/s (53.5K IOPS)` |
| 电池 | ✅ | 工作正常、电量显示、充电状态 |
| 充电 | ✅ | 工作正常、快充:PD/PPS、MiPPS |
| 亮度 | ✅ | 工作正常、亮度控制、自动亮度 |
| 震动 | ✅ | 工作正常、官方手感 |
| 蓝牙 | ✅ | 工作正常、扫描、配对小米耳机并正常播放音乐 |
| 内存 | ✅ | 工作正常、12 GB 物理内存稳定可用 9.90 GiB（高位 DRAM；UEFI 已开放 10 GiB 高位 + 低位空闲段） |
| 麦克风 | ✅ | 工作正常、备忘录录音 |
| 手电筒 | ✅ | 工作正常、锁屏界面正常点亮 |
| 传感器 | ✅ | 工作正常、自动旋转、指南针可用、自动亮度 |
| 视频硬解 | ✅ | 工作正常、播放视频 |
| 面容解锁 | ✅ | 工作正常、基于前摄 OV32C 的 2D 人脸识别解锁（`FuxiFaceID.m` + `FuxiFaceUnlockd.m` + Vision Faceprint），支持原生「面容 ID 与密码」彩色实时取景录入与锁屏居中面容锁图标解锁，解锁速度/录入过程待优化 |
| Apple id和App store及APNs消息推送 | ✅ | 工作正常、Apple id登录、App store安装应用、应用脱壳与重签（`fuxi-ldid` 支持 `-I` 标识与 FAT/Universal 框架）、消息推送 |
| Wi-Fi | ✅ | 正常上网、连接 5G Wi-Fi（下载 972.80 Mbps、上传 60.25 Mbps）；支持开机自动扫描已保存网络并连接信号最强热点（`FuxiWifiAutoJoin.m`） |
| USB | ✅ | 工作正常、串口:日志、重启、截图、触摸 AppleUSB:连接爱思助手 |
| CPU | ✅ | 工作正常、SM8550 3 簇动态调频 + AMP Edge 调度 + SpringBoard 主线程 Prime X3 优先调度 + 轻载降频提效（`fuxi_cpu_tune=73`） |
| GPU | ✅ | 工作正常、SM8550 DPU INTF_1 硬件 VSync + `backboardd` GMEM + 已合入上游 NativeMetal `24d1597` + PR #83/#92，修复 OpenGL ES `yInvert` 横屏镜像 / Mipmap 闪退（《我的世界》正常）、Metal `vertexAttributes` 反射（高德地图 3D 渲染正常）与 `MTLPixelFormatRGB8_420_2P` (`540`/`543`) 采样通道顺序（相机取景器与视频播放颜色正常）、最高 120 Hz、开机自动校验着色器缓存 |
| GPS | ✅ | 工作正常、定位正常、卫星待测试 |
| Rootless 根权限（`/var/jb`） | ✅ | 完整 Rootless 根权限支持：Procursus（`dpkg`/`apt`）、Sileo 商店（含 `giveMeRoot` 提权）、ElleKit 插件注入（`libfuxi-tweaks.dylib`）、`su`/`sudo`/`setuid` 与 OpenSSH |
| 相机 | ⚠️ | 四摄 HEIC 拍照正常、后摄补全至 30× 变焦、修复取景器/视频播放偏色与长焦/前摄倒置，1080p/4K 录像仍在完善中，详见[相机进展](#相机进展) |
| 发热功耗 | ⚠️ | 待优化 |
| 双击亮屏 | ❌ |  |
| 抬手亮屏 | ❌ |  |
| 基带 / SIM | ❌ | 当前分支已移除实验性基带支持，具体见 https://github.com/yigezhong011-ops/ios-fuxi  |

✅ 可工作 · ⚠️ 不完全工作 · ❌ 不工作

其他已知问题：部分场景偶发掉帧，功耗/发热异常，相机 1080p/4K 30/60fps 录像仍在完善中。

## 更新日志

### 2026-12-26
- **零增耗 CPU / GPU 性能优化（SM8550 / Adreno 740）**：
  - **GPU（`NativeMetal` V2，已提交上游 PR #134）**：将 Adreno 740/750 FMA 密集 Compute Shader 自动路由至 VALU（`ir3_nosalu`），避免 SALU（`r48..r55`）拆解 `mad.f32`/`mad.f16`，实测 `GPU FP32 Compute` `563.8 → 1,066.2 GFLOPS`（**+89.1%**）、`GPU FP16 Compute` `497.9 → 2,181.7 GFLOPS`（**+338.2% / 4.38×**），总计算耗时与能耗下降 **55.4%**。
  - **CPU（已提交上游 PR #112）**：剥离 XNU DEVELOPMENT 调试/UBSan 开销，开启 `edge-pe-spill=1` 让 6–8 线程任务在 5 颗 P 核满载时利用 3 颗低功耗 A510 小核，放开空闲 Prime X3 给普通用户态线程，并将 `BG` 及未积压的 `UT` 后台小任务全局保留在 A510 小核（`VDD_APC0`）降低功耗（`FP32 8T +25.3%~38.3%`、`FP64 8T +13.7%~27.2%`、`GEMM 1T +10.6% / 8T 峰值 +19.3%`、`L3 延迟 -16.8%`）。
- **物理 SIM 基带 `CommCenter` 卡死修复**：在 [board.toml](board.toml) 新增 V57AP `CommCenter` `text_fixups`，跳过无 eSIM/eUICC 硬件的 `22CellularPlanController` 阻塞路径，修复 `SpringBoard`（`copyMobileEquipmentInfo:`）与「设置 → 蜂窝网络」（`getDeviceInfo:`）卡死。

### 2026-12-25
- **4 层 DPU 9.0 合成与状态栏/DPI 修复**：接入上游 `QcomDsiDcsDisplay`（RD_PTR 硬件 TE VBlank 帧计数，`late=0`）与 `GopFramebuffer` 4 层合成及 V57AP 平面 IOSurface 绑定，修复 [LegacyDisplayProbe.cpp](package/LegacyDisplayProbe.cpp) 虚拟画布校验并恢复 `1125×2436` 画布（`dot-pitch=431 ppi`，DPU 9.0 QSEED4 硬件缩放到 `1080×2400`，固定 120 Hz 关闭 ProMotion），状态栏时间与全局 DPI 恢复正常。
- **双击亮屏、抬手亮屏与自动亮度设置开关**：修复 [FuxiTouchProbe.cpp](package/FuxiTouchProbe.cpp) 与 [fuxi_sensors.c](package/fuxi_sensors.c) 息屏亮屏状态机并移除阴影空桩，在 [BootDiagExport.c](package/BootDiagExport.c) 导出 `kern.fuxi_ttw` / `kern.fuxi_rtw`（`CTLFLAG_ANYBODY`），更新 [FuxiDisplayWake.m](package/jb/FuxiDisplayWake.m) 与 [inject_tweaks.c](package/jb/inject_tweaks.c)（支持内置 `/private/var/ngpu/lib/TweakInject` 注入），在「设置 -> 显示与亮度 -> 抬起唤醒」「设置 -> 辅助功能 -> 触控 -> 轻点唤醒」「设置 -> 辅助功能 -> 显示与文字大小 -> 自动亮度调节」均可见且实时生效。
- **温控误触降频与着色器磁盘缓存修复**：修正 [ThermalLevel.h](package/ThermalLevel.h) 中 `charge-thermal` 限流档位阈值，避免快充限流档位将 CPU/GPU 误锁入 `TRAPPING` 最低频导致开机后卡顿；在 `Kerfand/NativeMetal` (`fuxi-ios27`) 恢复 PR #128 iOS `com.apple.metalfe` / 按 euid 隔离 `/var/tmp` 并启用 `0755` 跨进程系统 AIR 缓存，开机着色器重编译降为 0。
- **稳定性、快充与基带接入进展**：修复 [AdspProbe.cpp](package/AdspProbe.cpp) / [AdspFirmware.c](package/AdspFirmware.c) 16 KiB 页边界读取与 IRQ 竞态、[BootDiagExport.c](package/BootDiagExport.c) `kern.monotonic*` sysctl；保留 67W MiPPS 快充驱动；接入上游 `QcomSdx70Baseband` + [ModemProbe.cpp](package/ModemProbe.cpp) 并优化静态 `__DATA` 占用（保持零 `__NATIVE_DATA` 段），无 SIM 卡时也可正常进入桌面。

### 2026-12-23
- **锁屏密码支持**：参考 `melvincarroz/ios-hyper` 新增 `package/jb/FuxiPasscode.m`（注入 `SpringBoard` 与 `Preferences`），实现软件 PBKDF2-HMAC-SHA512 锁屏密码存储与验证，支持在「设置」中开启、更改、关闭密码及开机 `nopin=1` 应急解锁。
- **2D 人脸解锁支持**：新增 `package/jb/FuxiFaceID.m` 与 `package/jb/FuxiFaceUnlockd.m`，将前置取帧适配至小米 13 `AppleCamera`（前摄 OV32C RAW10），通过 `NSBundle` 重定向加载 Vision CPU 人脸权重，自动写入 `MobileGestalt` `PearlIDCapability`，新增独立线程 BGGR RAW10 彩色实时圆形录入预览与居中锁屏面容锁图标（`SBUIProudLockIconView`）。
- **相机取景器与视频播放偏色修复**：新增 `patches/adreno740/fuxi-nm-v2-ycbcr-540-codes.patch`，修正 `NativeAdrenoMetalV2` 对 `MTLPixelFormatRGB8_420_2P`（`540`/`543`）的原始 `(R=Cr, G=Y, B=Cb, A=1)` 采样打包，彻底解决相机取景器与相册视频播放的粉红/青色偏色。
- **相机后摄 30× 变焦、方向与 ISP 管线改进**：新增 `camera/FuxiIspPipeline.h`（高效 Bayer 去马赛克/缩放管线）与 `package/jb/FuxiCamAppZoom.m`（配合 `jbsetup.c` 每次开机同步 `kern.fuxi_tweak_procs`），实机验证后摄 0.5×–30× 变焦正常；修复长焦（>3.2×）与前摄 OV32C 画面倒置、前摄缓冲池饥饿及 VCM 镜头 CDAF 对焦逻辑，更新 `QcomIris` 编码器与 V57 相机配置净化脚本。

### 相机进展

在运行 iOS 27.0.1 的小米 13 上，后置超广角（0.5×）、主摄、长焦和前摄均已实测保存 HEIC 照片。超广角画面相对自然，其他镜头仍有方向或偏色问题，自动对焦尚未完成。

一次 1080p 录像测试的实测帧率约为 7.7 fps。1080p 和 4K 均未通过 30 或 60 fps 验证。

仓库包含[相机 HAL](camera/FuxiIspCapture.m) 和[传感器驱动](package/FuxiCamSensorProbe.cpp)源码。安装 iPhoneOS SDK 后，可在本设备仓库根目录运行以下命令单独编译 HAL。该命令不会将 HAL 安装到手机上。

```sh
python3 scripts/build-camera-hal.py ../out/fuxi-camera ios27
```

## 构建

完整构建需要 **macOS + Xcode**。通用说明见 [构建环境](https://unixnu.com/zh/guide/requirements)、[构建与启动](https://unixnu.com/zh/building)。

> 下面的命令来自本机日常使用的构建流程；第 2 步的补丁脚本和第 3 步的检查单独跑通过。**还没有在一台全新的 Mac 上从头到尾完整走过一遍**，遇到问题请提 issue。

### 1. 准备工具和输入

```bash
brew install python@3.12 git cmake ninja unifdef llvm lld mtools dtc openssl@3 meson bison blacktop/tap/ipsw
brew install --cask android-platform-tools
brew install rustup && rustup toolchain install 1.98.0 --profile minimal --component rust-src
```

还要准备（都不在本仓库里，也不要提交）：

| 输入 | 来源 |
| --- | --- |
| `iPhone18,3_27.0.1_24A446_Restore.ipsw` | 苹果官方固件，用 `UNIXNU_IPSW` 指定本地文件 |
| `a740_zap.mbn` | 小米 13 官方固件里由 TrustZone 签名的 GPU ZAP，用 `FUXI_A740_ZAP_MBN` 指定；构建时核对 SHA-256 `4d6dc27c…` |
| 平台种子 | 自己选一个固定的十六进制数，用 `UNIXNU_UNIQUE_CHIP_ID` 指定，以后保持不变 |

```bash
export UNIXNU_IPSW=~/Downloads/iPhone18,3_27.0.1_24A446_Restore.ipsw
export FUXI_A740_ZAP_MBN=~/firmware/a740_zap.mbn
export UNIXNU_UNIQUE_CHIP_ID=12345678
export OS=ios-27.0.1-24A446-v57ap
export CMAKE_POLICY_VERSION_MINIMUM=3.5
```

### 2. 下载源码并打补丁

```bash
mkdir -p ~/unixnu && cd ~/unixnu
git clone https://github.com/Kerfand/UniXNU.git
git clone https://github.com/Kerfand/UniXNU-fuxi.git
git clone --recurse-submodules https://github.com/Kerfand/uefi-fuxi.git
UniXNU-fuxi/scripts/apply-upstream-patches.sh
ln -sfn ../../../UniXNU-fuxi/os-profiles/$OS UniXNU/profiles/os/$OS
```

脚本直接固定 DarwinBoot 和 RamBlock 版本，其余补丁按文件头标注的提交应用。NativeMetal 需按[驱动说明](scripts/nativemetal/)单独构建。

### 3. 选择配置并检查

```bash
cd ~/unixnu/UniXNU
./unixnu defconfig fuxi_defconfig -D ../UniXNU-fuxi
./unixnu fetch -D ../UniXNU-fuxi
../UniXNU-fuxi/scripts/package.sh --os $OS --check --no-deps
```

### 4. 准备信任缓存、Data 种子和系统镜像

```bash
cd ~/unixnu/UniXNU-fuxi && mkdir -p ../work
static=$(python3 ../UniXNU/unixnu ipsw fetch --os $OS -D . StaticTrustCache | tail -n 1)
systemos=$(python3 ../UniXNU/unixnu ipsw fetch --os $OS -D . "Cryptex1,SystemTrustCache" | tail -n 1)
python3 ../UniXNU/scripts/bundle-ipsw-trust.py ../work/apple-trust.bundle "$static" "$systemos"

# 119 GiB 的 Data 种子；新种子有新的卷 UUID，会写进 defconfig
python3 scripts/prepare-fuxi-data-seed.py --os $OS --gib 119 --reuse --skip-setup \
  --output ../work/fuxi-data.dbr --update-defconfig configs/fuxi_defconfig

# 系统镜像（约 16 GB）和它的校验表
python3 scripts/prepare-fuxi-root-policies.py --os $OS --build-tables --keep-dmg
R=../UniXNU/out/fuxi/$OS/fuxi/fuxi-root
python3 ../UniXNU/unixnu build userdata -D . --os $OS \
  --object OS.vroot=$R/OS.vroot --object SystemOS.vroot=$R/SystemOS.vroot
```

### 5. 构建 GPU 与用户态组件包，再生成启动镜像

```bash
python3 scripts/build-fuxi-gpu-addon.py --unixnu ../UniXNU --apple-trust ../work/apple-trust.bundle \
  --output-addon ../work/gpuaddon.bin --output-trust ../work/owner-trust.bundle --target ios27 --wifi

scripts/package.sh --os $OS --uefi ../uefi-fuxi --edk2 ../uefi-fuxi/Mu_Basecore \
  --owner-trust-cache ../work/owner-trust.bundle --gpu-addon ../work/gpuaddon.bin \
  --data-ramdisk ../work/fuxi-data.dbr
```

产物在 `UniXNU/out/fuxi/$OS/fuxi/`：

- `userdata/userdata-root.img`：系统镜像，只在首次安装时用
- `boot/boot.img`：启动镜像，每次启动都用

这样得到的是基础镜像，GPU 用 `metal2vulkan` 驱动，需要在 `board.toml` 的 `kernel_args` 里加 `gpu-nm=0`。现在默认的 NativeMetal 驱动、传感器服务和 Apple ID 组件要再单独加进去： [scripts/nativemetal/](scripts/nativemetal/)、[scripts/pack-sensord.sh](scripts/pack-sensord.sh)、[HANDOFF-fuxi-ios27.md](HANDOFF-fuxi-ios27.md) 第 5、6 节。

### 只改了内核时

```bash
cd ~/unixnu/UniXNU && python3 unixnu build kernel -D ../UniXNU-fuxi --os $OS -j 8     # 约 10～15 分钟
O=out/fuxi/$OS/fuxi; cp $O/kernel/kernel.macho $O/payload/stage/EFI/UniXNU/Payloads/
python3 ../UniXNU-fuxi/scripts/repack-bootimg-v4-payload.py --boot 能正常启动的旧镜像.img \
  --stage $O/payload/stage --output new-boot.img
```

## 启动

### 首次安装

> ⚠️ **当前配置把 iOS 系统和数据都放在安卓的 `userdata` 分区，首次安装会清空手机里的全部安卓数据，请先备份。**
> 想保留安卓，要先按 [双系统分区指南](https://unixnu.com/zh/porting/dual-system-partition)（实验性）建独立的 `unixnu` 分区，把镜像写到那个分区，并加启动参数 `vermeer-root-partition=unixnu`。

1. 解锁 bootloader（解锁本身也会清空数据）。
2. 关机后按住 **音量下 + 电源** 进入 fastboot，连接电脑，确认能看到设备：
   ```bash
   fastboot devices
   ```
3. 写入系统镜像。这是唯一需要刷写的一步，只做一次：
   ```bash
   fastboot flash userdata ~/unixnu/UniXNU/out/fuxi/$OS/fuxi/userdata/userdata-root.img
   fastboot reboot bootloader
   ```
4. 按下面的方法启动。

### 每次启动

```bash
fastboot boot ~/unixnu/UniXNU/out/fuxi/$OS/fuxi/boot/boot.img
```

Windows 用 `fastboot.exe boot "C:\路径\boot.img"`。

- 镜像只加载到内存，**不要 `fastboot flash boot`**；重启手机就回到原来的系统或 fastboot。
- 启动菜单 3 秒后自动进入 iOS。带按键驱动的 UEFI 可以用 **音量键** 选择、**电源键** 确认。
- 菜单里的 **Install and boot** 会清空 iOS 的用户数据并重新初始化，平时不要选。
- 内核卡死时，看门狗约 20 秒后会让手机自动回到 fastboot，再执行一次上面的命令即可。

### 看日志和控制手机

```bash
cd ~/unixnu/UniXNU-fuxi/scripts
python3 fuxi-serial.py ~/fuxi.log &                             # 把 USB 串口日志写到文件
python3 fuxi-ctl.py --log ~/fuxi.log status                     # 状态
python3 fuxi-ctl.py --log ~/fuxi.log shot --out screen.png      # 截图
python3 fuxi-ctl.py --log ~/fuxi.log reboot-fastboot            # 回到 fastboot
```

## 文档

- [porting.toml](porting.toml)：按硬件部分整理的移植记录
- [HANDOFF-fuxi-ios27.md](HANDOFF-fuxi-ios27.md)：实现细节、打包、调试与排查
- [AGENTS.md](AGENTS.md)：参与开发前先读
- UniXNU 指南：[设备仓库](https://unixnu.com/zh/porting/device-repository) · [移植步骤](https://unixnu.com/zh/porting/steps) · [启动镜像](https://unixnu.com/zh/guide/boot) · [仓库规范](https://unixnu.com/zh/contributing/repository)

提交信息按规范使用 `feat(<area>)`、`fix(<area>)`、`docs`、`build(<area>)`、`chore` 前缀。不要提交镜像、固件、苹果二进制、证书或手机的校准文件。
