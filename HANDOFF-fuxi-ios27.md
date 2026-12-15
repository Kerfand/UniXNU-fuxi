# UniXNU Xiaomi 13 (`fuxi`) iOS 27.0.1 完整交接文档

> **更新时间**：2026-12-15（截至 **Round 415**，当前最好的镜像为 **Round 415**；**Round 413 不要启动**，SpringBoard 会循环崩溃）  
> **最新里程碑**：GPU 驱动换成 NativeMetal ✅ / 抖音视频正常播放 ✅ / 自动旋转、指南针 ✅ / 横屏与亮度 ✅ / UEFI 支持按键 ✅ / 手电筒底层硬件已点亮（UI 入口待接通）/ 相机 4 颗传感器已上电识别  
> **工作目录**：`/Users/kerfand/UniXNU-Fuxi-iOS27`  
> **设备仓库**：`/Users/kerfand/UniXNU-Fuxi-iOS27/UniXNU-fuxi`（推送用远程 `kerfand`: `https://github.com/Kerfand/UniXNU-fuxi.git`；`mrioosts`: `https://github.com/Mrioosts/UniXNU-fuxi.git`，Kerfand 账号无推送权限）  
> **本文档有两份内容相同的副本**：`/Users/kerfand/UniXNU-Fuxi-iOS27/HANDOFF-fuxi-ios27.md` 与 `UniXNU-fuxi/HANDOFF-fuxi-ios27.md`，修改时两份一起改。

---

## 1. 设备与系统信息

- **目标机型**：Xiaomi 13 (`fuxi`, Qualcomm SM8550 / 骁龙 8 Gen 2)，屏幕 1080×2400
- **目标系统**：iOS 27.0.1 (`24A446`, `V57AP`, `iPhone18,3`, `arm64e`)，XNU 基线 `12377.121.6`，DEVELOPMENT 内核
- **Fastboot 序列号**：`92442d3d`
- **USB 调试串口**（`qcom-usb-debug=1`，当前默认开）：`/dev/cu.usbmodem*`，115200 8N1。同一个 USB 通道还承载控制命令（截图、点按、滑动、重启回 fastboot），见 6.6
- **关键路径**：
  - 设备仓库：`/Users/kerfand/UniXNU-Fuxi-iOS27/UniXNU-fuxi`
  - 主构建仓库：`/Users/kerfand/UniXNU-Fuxi-iOS27/UniXNU`（驱动在 `UniXNU/drivers/*`，多为独立 git 子模块）
  - UEFI 固件仓库：`/Users/kerfand/UniXNU-Fuxi-iOS27/uefi-fuxi`
  - Payload Stage：`UniXNU/out/fuxi/ios-27.0.1-24A446-v57ap/fuxi/payload/stage`（下文记作 `$STAGE`）
  - 内核产物：`UniXNU/out/fuxi/ios-27.0.1-24A446-v57ap/fuxi/kernel/kernel.macho`
  - 备份目录：`backup/roundN/`（已到 `round317`）
  - 镜像目录：`images/`
  - 临时产物、日志与测试脚本：`work/`

---

## 2. 铁律与硬性约束（务必严格遵守）

1. **严禁 `fastboot flash`**：只能 `fastboot -s 92442d3d boot images/boot-ios27-roundN.img` 临时启动到 RAM。
2. **修改前必须先备份**：改源码、补丁、配置或 payload 文件前，先复制到 `backup/roundN/`。
3. **先探针确认根因，再修改**：遇到闪退、卡死、黑屏，先用串口日志 / `fuxi-logdump` / 内核探针拿到根因再修。
4. **不要往串口日志里灌大量输出**：每秒大量打印会拖慢系统、触发卡死。新探针要限频（例如只打印前 N 条，之后每 500 条打一条）。
5. **“重新启动”= 用已有镜像再启动一次**，不要重新编译。
6. **不要动基带**（`QcomBaseband` 已试过合并，后按要求去除）；**不要动影响 Apple ID / App Store / FairPlay 的内容**（`lite_jobs` 里已有的 `com.apple.fairplayd.A2` 保持原样）。
7. **启动参数长度**：`$STAGE/EFI/UniXNU/unixnu.toml` 的 `args` 必须 **< 1000 字节**，当前已用 **997 字节**，基本没有余量。**新开关一律改代码默认值，不要加启动参数**。
8. **TrustCache**：`kernel.macho.trustcache` 必须保持 **7 个模块**、每个都是 `ver=2`；新增 CDHash 合并进第 7 个模块（`mod 6`）并按 20 字节 hash 排序，不要追加第 8 个模块，否则 UEFI 拒绝引导。
9. **`NGPUADD2` 格式**：改 `kernel.macho.gpuaddon` 只能用 `UniXNU/scripts/addon-add-dir.py`，保证偏移 16 的 `u64 total_bytes` 等于文件大小（且 ≤ 64 MiB），否则 UEFI 拒绝引导。
10. **Write-Combine 内存**：对 `kIOMapWriteCombineCache` 映射的内存，禁止 `memset` / `bzero`（`DC ZVA` 会卡死）、≥16 字节 `memcpy`、直接 `strcmp`/`strlen`/`IOLog("%s")`；一律用 `volatile` 循环（`zeroWc`/`copyWc`）。
11. **不要运行 `unixnu build payload`**：它会重建整个 stage，覆盖手工合并过的 `gpuaddon` 与 `trustcache`。日常只替换 stage 里的单个文件，再用 `repack-bootimg-v4-payload.py` 封包。
12. **隐私与上传**：严禁把 FairPlay 凭证（`5b7212f1-00000004*.bin`、`mac-enrollment*.snapshot`）、APNs 推送证书与私钥（`apns_identity.p12` / `identity.der` / `activation-private.der`）、苹果二进制、`.img`、固件、编译产物提交到 Git。

---

## 3. 当前可用镜像一览（`images/`）

| 镜像文件 | 状态 | 说明 |
| --- | --- | --- |
| `images/boot-ios27-round115.img` | **打包模板** | `repack-bootimg-v4-payload.py --boot` 固定使用的模板，**严禁删除** |
| `images/boot-ios27-round201.img` | 旧稳定版 | App Store 第三方应用、无黑边、麦克风全部正常，但 GPU 固定 220 MHz、WKWebView 白屏、App 内视频黑屏 |
| `images/boot-ios27-round299.img` | 里程碑 | 哔哩哔哩 App 内视频正常（GL 深度换算修复），去掉了排查用日志 |
| `images/boot-ios27-round315.img` | 帧率版 | 680 MHz + ACD + 关闭关中断 panic，动画帧率约 97 fps，20 轮无 panic |
| `images/boot-ios27-round316.img` | 帧率 + 调频 | 在 315 基础上开 GPU DCVS、禁用 airplayd；gpuaddon 里带临时 `etc/logdump/processes.txt`（抓 coreservicesd / StocksWidget 日志） |
| `images/boot-ios27-round317.img` | 旧稳定版 | 与 316 内核相同，去掉了临时 logdump 进程名单。实测设置↔桌面 106.4 fps、控制中心↔桌面 106.9 fps（`[fuxi-anim]`），无 panic，空闲 GPU 降到 348 MHz |
| `images/boot-ios27-round323.img` | **✅ 当前最新已验证版** | 修复 `coreservicesd` 反复 SIGABRT、天气 App 正常快速加载、股市 App 行情正常加载、APNs 消息推送正常接收（`bluetooth-lib/` 内置 `/usr/lib/apns_identity.p12` 1 年期证书）；当前仍保留临时 `etc/logdump/processes.txt` |

其余 `round2xx/3xx` 镜像是中间实验版本，可按需删除（保留 115、299、317 即可）。

---

## 4. 完整修复进度

### 4.1 已修复并真机验证的功能 ✅

| 模块 | 核心实现与验证结论 |
| --- | --- |
| **UEFI 与 8 GiB 内存窗口** | `SimpleFbDxe` (1080×2400×32) + `UniXNU` + `DarwinBoot` + `FuxiPayloadRamDiskDxe`，高位划出 8 GiB DRAM 窗口 |
| **存储与持久化 Data** | `ShengUfs` 从安卓 `userdata` 分区挂载系统（加启动参数 `vermeer-root-partition=unixnu` 才会改用独立分区），`NativeRamBlock` 挂载 119 GiB（设置显示 128 GB）持久化 Data 卷，全部内置 App 恢复 |
| **120Hz 显示与无黑边** | DPU 9.0 `VIG0`/`CTL0` 120Hz 硬件缩放直出；默认画布 `1125×2436`；`FuxiBacklight` 亮度调节与 120Hz DCS `60 00`（亮度失效问题已修） |
| **触控、按键与线性马达** | ST FTM5 10 指触摸 + `FuxiHidButtons` 电源/音量键 + `PM8550B` HV-Haptics (`3600 mV`) |
| **外放与麦克风** | `CS35L41` 双功放 + `WCD9385 AMIC1` + 24 MHz 虚拟时间基准 + `ShengAudio.driver`（`Speaker`/`DigitalMic`/`Actuator`）+ 3 条 `VirtualAudio` text-fixup |
| **Wi-Fi / 蓝牙 / 电池与快充** | `Ath12kWifi` 正常联网 + `QcaBluetooth` + `ShengBattery` / `ShengChargeAuth`（PD/PPS/MiPPS `0x2717`） |
| **Apple ID / App Store** | `fuxi-appleid-compat-inject.patch` + `libFuxiAppleID.dylib` + 机内 `sapd` + `redwood_anisetted` + `libRedwoodStore.dylib`，可登录、购买、下载、安装 |
| **App Store 第三方应用运行** | `redwood_anisetted` 自动调用 `redwood_fpdec` + 自研 `ldid` 脱壳重签；`fuxi-adhoc-appbundles.patch` 放行 AMFI 并补齐 entitlements；启动参数 `thid_should_crash=0`。QQ、哔哩哔哩、抖音可打开运行 |
| **Iris VPU 硬件视频解码** | `QcomIris` + `VtParavirt` / `VtHost`；`VideoProbe.cpp` 用 8 字节 volatile 写把固件拷进 WC carveout（`0x9bb00000`）。H.264 硬解 600 帧 0 错误，Safari 视频正常 |
| **第三方 App 内 WKWebView** | 根因：bindfs 卷不报告卷 UUID，LaunchServices 找不到 `com.apple.WebKit.WebContent` 扩展记录，报 `-10814`，第三方 App 内网页白屏（Safari 不受影响）。修复：`patches/xnu/fuxi-bindfs-vol-uuid.patch` 让 bindfs 卷报告下层卷 UUID，`/private/preboot/Cryptexes/` 下的绑定挂载统一报告 `/private/preboot` 的 UUID。QQ、哔哩哔哩内嵌网页已正常加载 |
| **哔哩哔哩 App 内视频（OpenGL ES）** | 第三方播放器走 OpenGL ES（`AppleMetalGLRenderer`），以前在本驱动上画不出来。逐层修复（`UniXNU/drivers/AdrenoMetal`，补丁见 `upstream-patches/AdrenoMetal.patch`）：<br>1. `maxFramebufferStorageBits=1024`（否则 FBO 不完整）；<br>2. 支持 `newFunctionWithGLESIR:` / `GLCoreIR:`，在进程内用 `libGLVMPlugin.dylib` 的 `oglCodeGenServiceGenerateIR` 转成 LLVM，再写成 AIR 交给 `metal2vulkan`；<br>3. 翻译器补丁 `0098-gl-language-version.patch`：接受 “OpenGL ES GLSL”、跳过未知 `air.compile.*`、`air.mad`→fma；<br>4. 三角扇（primitive 6）在驱动里转三角形列表；<br>5. 管线反射 `usageFlags` 置 0（否则崩溃）；<br>6. **最终黑屏的根因**：GL 裁剪空间 z∈[-w,w]，Metal 是 [0,w]，驱动用 LLVM C API 改写顶点函数的 `air.position`，令 z=(z+w)/2（`nbGLRemapDepth`）。<br>真机确认哔哩哔哩 App 视频正常播放 |
| **GPU 调频、帧率与卡死** | 1. 根因一：GPU 一直停在开机投票的 220 MHz（`gpuOn()` 里 `perf=1`、DCVS 关）。现改为 `perf=8`（680 MHz），`gpu-dcvs` 默认 1；<br>2. 根因二：475 MHz 以上会死机，因为 `gVoteInputs.enable_acd` 为 0，现置 1；<br>3. 根因三：多次“卡死”其实是 DEVELOPMENT 内核的“关中断超过 500 µs 即 panic”检查（`board.toml` 里的 `interrupt-masked-debug-mode=0` 没进到实际启动参数），新增 `patches/xnu/fuxi-interrupt-masked-off.patch` 把默认值改为关闭；<br>4. `CpuFreqProbe.cpp` 有画面时 CPU 频率下限 60%→100%。<br>结果：开 DCVS 后不再卡死；空闲 GPU 降到 348 MHz，动画时 680 MHz；无人值守测试动画帧率约 97～107 fps |
| **异常进程处理** | `com.apple.airplayd` 每次开机 SIGSEGV 反复重启十余次，已加入 `BootWatchdogPolicy.c` 的 `lite_jobs` 禁用（与 Apple ID / App Store / FairPlay 无关） |
| **`coreservicesd` 零崩溃** | 根因：`fuxi-bindfs-vol-uuid.patch` 让所有 `/private/preboot/Cryptexes/*` 返回 `/private/preboot` 的 `fsid`，`coreservicesd` 用 `getfsstat()` 建 `FileIDTree` 时因重复 `fsid` 触发 `SIGABRT`。修复：在 `native_reported_fsid()` 中对 `proc_selfname() == "coreservicesd"` 返回真实唯一 `fsid`，其余进程保持统一 `fsid`（不影响 LaunchServices / WKWebView / App Store）。实测开机 0 崩溃 |
| **天气 App 正常快速加载** | 合入 `mrioosts/main` `153a530`（`-[NBFunctionConstant required]`）与 `1816d43`（`XR10 -> MTLPixelFormatRGBA16Float`）到 `scripts/build-fuxi-gpu-addon.py`；将 `Weather` 加入 `fuxi-appleid-compat-inject.patch` 与 `FuxiAppleID.mm` 的 `kRoleMescal`，消除 `AMSMescal` 硬件签名超时。实测天气数据正常且快速加载 <br>**仅适用于 m2v 驱动；换 NativeMetal 后又有问题，见 4.2 的 1b** |
| **股市 App 行情正常加载** | 根因：`Stocks` 报 `HTTP 401`（缺少 `AMSMescal` 签名）。将 `Stocks` / `StocksWidget` 加入 `fuxi-appleid-compat-inject.patch` 与 `FuxiAppleID.mm` 的 `kRoleMescal`。实测股市行情已可正常加载 |
| **APNs 消息推送（`apsd`）** | 参考 `GIT-LINCC/nx789j-hakios-ios26` Stage 3 方案：通过 `mint_macos_apns_identity.sh` 在 Mac 签发 1 年期可导出 Apple iPhone Device CA 客户端证书 `apns_identity.p12`（有效至 2027-12-13），放入 `gpuaddon` 的 `bluetooth-lib/`（挂载在 `/usr/lib/apns_identity.p12`，沙盒内可读）；`fuxi-appleid-compat-inject.patch` 注入 `apsd`，`FuxiAppleID.mm` 新增 `kRoleApsd` hook `APSIdentityUtilities` 与 `APSKeychainClientIdentityProvider`。实测可正常接收推送消息 |
| **无人值守测试** | 内核 USB 控制通道支持截图、点按、滑动、状态、重启回 fastboot；`work/fuxi-boot.sh`、`work/fuxi-ctl.py`、`work/fuxi-fpsrun.sh`、`work/fuxi-fpsbench.py` 可自动启动、解锁、跑帧率测试（见 6.6） |
| **硬件看门狗** | `FuxiHwdt.inc.c`：Gunyah 看门狗默认 20 s，内核卡死后自动重启回 fastboot（`fuxi-hwdt=0` 可关） |

### 4.2 未修复 / 进行中的功能 🚧

| 编号 | 模块 | 现状与根因 | 下一步建议 |
| --- | --- | --- | --- |
| **1** | **整机概率定住** | 运行约 4～12 分钟后画面定住、串口立即停止且没有 panic，随后 Gunyah 看门狗重启回 fastboot。根因未知；各次最后一行日志没有共同点，温度、内存与正常运行时相同 | 在 ramoops 区（`0xa7000000`）留一份重启后仍在的记录：每核最后一次中断、被打断的 PC、看门狗 bark 时的栈，下次启动时打印 |
| **1b** | **天气 App 卡死 / 闪退** | 换成 NativeMetal 后，`custom_mesh_vert`（可能还有 `particle_quad_vert`）翻译失败：`Cmp missing SSA operand`（指针比较未处理） | 给 `host/nmt` 加函数常量输入，在 Mac 上复现后修 `air_to_nir.cpp` |
| **2** | **帧率还差一点稳定 100+** | 约 25% 的帧晚一个 vsync（16.7 ms），与 GPU/CPU 频率无关（615 与 680 MHz 结果相同），也不是缓冲区槽位抖动（`evict 0`）。怀疑是显示缓冲区归还时机（shown + pending + staged 三级流水） | 在 `NativeLegacyDisplay.cpp` 给缓冲区归还加时间戳探针，确认后再改；r311 加的 2 ms vsync 提前量无效果，可撤掉 |
| **3** | **自动亮度** | 自动旋转、指南针已可用；光线数据已到系统，但没有证据表明 CoreBrightness 在使用 | 看 `fx-als.inc` 是否生效、设置里是否出现开关 |
| **4** | **手电筒（轻量路线）** | **底层硬件已实机点亮 ✅**：`FuxiHaptics.cpp` 已集成 PM8550 4CH 闪光灯驱动（SID `0x01`, `0xee00`, `apid=591`, `type=0x18`, `subtype=0x7`），`round329` 实机闪灯确认（`[fuxi-torch] on level=30 ma=76 itarg=14 ok=1`）；`ShengAudioService.cpp` 已新增 selector `9` 供用户态调用。<br>**未完成**：iOS 27 `SpringBoard` 锁屏/控制中心手电筒 UI 按钮未触发我们 hook 的 `AVFlashlight` / `SBUIFlashlightController` 方法（`FuxiAppleID.mm` 中 `kRoleTorch`） | 用 `nm`/`otool` 或日志确认 iOS 27 锁屏与控制中心手电筒实际调用的类/进程与方法，转发到 `ShengAudioService` selector `9`（`fuxi_torch_set(0..100)`） |
| **5** | **相机（前后 4 颗传感器上电与初始化）** | **已确认真实小米 13 (`fuxi`) 硬件拓扑（来自 `work/dtbo/e4.dts`，注意 `e51.dts` 是 `socrates` 不是 `fuxi`！）**：<br>- 无外置 WL2866D，全部走 PMIC RPMh VRM（`bobb1/2`, `ldoc1/2`, `ldob11/14/16`, `ldom1..5/7`）+ 4 路固定 GPIO LDO（主摄 AVDD1=GPIO 69、AVDD2=GPIO 66；长焦 AVDD=GPIO 57；超广角 AVDD=GPIO 91）。<br>- 4 颗传感器映射：后置主摄 `cam-sensor0` (IMX800, `CCI0 M1` GPIO 112/113, `MCLK2` GPIO 102, RST 118)；前置 `cam-sensor1` (OV32C, `CCI1 M1` GPIO 0/1, `MCLK4` GPIO 104, RST 120)；后置超广角 `cam-sensor2` (OV13B10, `CCI0 M0` GPIO 110/111, `MCLK1` GPIO 101, RST 117)；后置长焦 `cam-sensor3` (S5K3K1, `CCI1 M0` GPIO 114/115, `MCLK3` GPIO 103, RST 119)。<br>- **已跑通**：SM8550 Titan Top GDSC + 全部 3 路 CCI（`cci0/1/2`, `v=0x10070000`）已上电复位成功（`FuxiCamSensorProbe.cpp`）；已临时从 `build-fuxi-touch-hid-27.py` 排除未启用的 `FuxiSensorProbe.cpp` 腾出 `__TEXT` 空间。<br>- **当前卡点**：`AudioProbe.cpp` 的 `fuxi_cam_vrm_enable()` 一次投票 12 路 VRM 时触发 18s 看门狗/PMIC 重启，已改为每路独立 `AppsSmmuLock` + 逐路日志（未编完即按用户要求停止）。<br>- **参考仓库**：`MiCode/Xiaomi_Kernel_OpenSource` (`fuxi-t-oss`)、`Mrioosts/UniXNU-fuxi`（Phase 1 虚拟相机 HAL）、`scyx2611/fuxi-ios` | 先逐路定位 `fuxi_cam_vrm_enable()` 中哪一路 VRM 触发重启，打通 4 颗传感器供电并在 `FuxiCamSensorProbe.cpp` 读出 4 颗 Chip ID 完成初始化 |
| **5** | **基带** | 曾合并 `yigezhong011-ops` 的基带代码尝试，后按要求去除，`UniXNU/drivers/QcomBaseband` 未启用。**不要动** | 等用户指示 |
| **6** | **m2v 换成 NativeMetal** | **已完成（r350 起默认）**：基于 FoXLinne 的移植，补丁 `upstream-patches/NativeMetal.patch`，构建脚本 `scripts/nativemetal/` | — |
| **7** | **Wi-Fi “隐私警告”** | 未实现随机 MAC，设置页提示，不影响上网 | 在 `Ath12kWifi` 实现 MAC 变更 |
| **8** | **文件 App 闪退** | `TNode::GetNodeFromPath` 返回 NULL | 按需排查 |

---

## 5. 所有编译方式与指令

### 5.1 初始化环境（每个新终端必做）

```bash
cd /Users/kerfand/UniXNU-Fuxi-iOS27 && . ./env.sh
```

### 5.2 编译并预链接 iOS 27 内核（约 10～15 分钟）

内核包含 XNU 补丁（`patches/xnu/*`）以及编进内核的探针：`GpuPowerProbe.cpp`、`CpuFreqProbe.cpp`、`LegacyDisplayProbe.cpp`、`BootWatchdogPolicy.c`、`UniXNU/drivers/GopFramebuffer/NativeLegacyDisplay.cpp` 等（经 `scripts/build-fuxi-legacy-display-27.py` / `build-fuxi-touch-hid-27.py` 编入）。

```bash
cd /Users/kerfand/UniXNU-Fuxi-iOS27 && . ./env.sh
cd UniXNU
python3 unixnu build kernel -D ../UniXNU-fuxi --os ios-27.0.1-24A446-v57ap -j 8 > ../work/rN-kernel.log 2>&1; echo exit $?
# 产物：UniXNU/out/fuxi/ios-27.0.1-24A446-v57ap/fuxi/kernel/kernel.macho
```

- 只改 `package/*` 时会复用 LTO 缓存，较快；改了 `patches/xnu/*` 或 `series` 要重编 XNU，约 13～15 分钟。
- **编译中途被打断**后再编译，可能报 `No rule to make target .../fileset-reference/lto-<hash>/source/makedefs/MakeInc.cmd`：把这个不完整的 `lto-<hash>` 目录移走，再重新编译即可。

### 5.3 编译 GPU 驱动 `NativeAdrenoMetal`（gpuaddon，约 3～5 分钟）

GPU 用户态驱动源码在 `UniXNU/drivers/AdrenoMetal`（`NativeBridgeMetalFrontend.mm`、`NativeAdrenoMetalPlugin.mm`、`bridge/patches/*` 等）。`build-fuxi-gpu-addon.py` 会生成一个完整的 gpuaddon，但**不要整个替换 stage 里的 gpuaddon**（会丢掉手工加的文件），只取出其中的 `addons/NativeAdrenoMetal.bundle` 合并进去：

```bash
cd /Users/kerfand/UniXNU-Fuxi-iOS27 && . ./env.sh
mkdir -p work/rN-gpu && cd UniXNU-fuxi
python3 scripts/build-fuxi-gpu-addon.py --unixnu ../UniXNU --apple-trust ../work/apple-trust.bundle \
  --output-addon ../work/rN-gpu/gpuaddon.bin --output-trust ../work/rN-gpu/owner-trust.bundle --target ios27 \
  > ../work/rN-gpu/build.log 2>&1; echo exit $?
cd ..
# 取出 NativeAdrenoMetal.bundle
X=work/rN-gpu/x; mkdir -p $X; python3 - work/rN-gpu/gpuaddon.bin $X <<'PY'
import sys,os,importlib.util
spec=importlib.util.spec_from_file_location("a","UniXNU/scripts/addon-add-dir.py"); a=importlib.util.module_from_spec(spec); spec.loader.exec_module(a)
for name,mode,body in a.read(sys.argv[1]):
    name=name if isinstance(name,str) else name.decode()
    p=os.path.join(sys.argv[2],name); os.makedirs(os.path.dirname(p),exist_ok=True); open(p,'wb').write(body); os.chmod(p,mode)
PY
B=$X/addons/NativeAdrenoMetal.bundle; codesign -dvvv $B 2>&1 | sed -n s/^CDHash=//p   # 记下 CDHash
# 然后按 6.3：addon-add-dir.py 写入前缀 addons/NativeAdrenoMetal.bundle，并把 CDHash 合并进 TrustCache mod 6
```

### 5.4 编译调试注入库 `libFuxiGLProbe.dylib`

```bash
cd /Users/kerfand/UniXNU-Fuxi-iOS27 && . ./env.sh
O=work/r258-probe
xcrun -sdk iphoneos clang -arch arm64e -miphoneos-version-min=17.0 -fobjc-arc -O2 \
  -Wl,-not_for_dyld_shared_cache -Wl,-no_warn_inits -dynamiclib -install_name /usr/lib/libFuxiGLProbe.dylib \
  -framework Foundation -framework OpenGLES -framework CoreVideo -framework QuartzCore -framework IOSurface \
  -framework Metal -framework CoreMedia -framework VideoToolbox \
  UniXNU-fuxi/package/FuxiGLProbe.m UniXNU-fuxi/package/FuxiWebProbe.m -o $O/libFuxiGLProbe.dylib
codesign -f -s - -i org.unixnu.fuxi.libfuxiglprobe $O/libFuxiGLProbe.dylib
codesign -dvvv $O/libFuxiGLProbe.dylib 2>&1 | sed -n s/^CDHash=//p
# 放入 gpuaddon 前缀 bluetooth-lib/（装到 /usr/lib/），并合并 CDHash（6.3）
```

### 5.5 编译新版音频 HAL 插件 (`ShengAudio.driver`)

```bash
cd /Users/kerfand/UniXNU-Fuxi-iOS27 && . ./env.sh
python3 UniXNU-fuxi/scripts/build-audio-hal.py work/r199-audio-hal ios27
# 产物：work/r199-audio-hal/ShengAudio.driver（自动 4K ad-hoc 签名并输出 CDHash）
```

### 5.6 编译自研零依赖 `ldid`（`work/r172-fpdec/fuxi-ldid.c`）

```bash
cd /Users/kerfand/UniXNU-Fuxi-iOS27 && . ./env.sh
SDK="$(xcrun --sdk iphoneos --show-sdk-path)"
xcrun clang -target arm64e-apple-ios17.0 -isysroot "$SDK" -O2 -g0 \
  work/r172-fpdec/fuxi-ldid.c -o work/r172-fpdec/ldid
chmod 755 work/r172-fpdec/ldid
codesign --force --sign - --pagesize 4096 \
  --identifier org.unixnu.fuxi.ldid \
  --entitlements work/fpdec-ent.plist \
  work/r172-fpdec/ldid
```

### 5.7 编译离线脱壳器 `redwood_fpdec` 与自动脱壳守护 `redwood_anisetted`

- `redwood_fpdec` 源码：`work/hakios-ref/userland/redwood_fpdec.c` + `redwood_fp_f2.c`（签名需附 `work/fpdec-ent.plist`，包含 `no-container`、`no-sandbox`、`platform-application`、`storage.AppBundles`）。
- `redwood_anisetted` 源码：`work/redwood-anisetted-src/redwood_anisetted.mm`（集成 `FairPlayAutoDecrypt` `kqueue` 监听，调用 `/usr/libexec/redwood_fpdec` + `/usr/libexec/ldid` + `/private/var/ngpu/fp-engines`）。

### 5.8 编译 Apple ID 兼容注入库 (`libFuxiAppleID.dylib`)

```bash
cd /Users/kerfand/UniXNU-Fuxi-iOS27 && . ./env.sh
SDK="$(xcrun --sdk iphoneos --show-sdk-path)"
xcrun clang++ -target arm64e-apple-ios17.0 -isysroot "$SDK" \
  -dynamiclib -O2 -g0 -Wall -Wextra -fobjc-arc \
  -Wl,-not_for_dyld_shared_cache \
  -install_name /usr/lib/libFuxiAppleID.dylib \
  UniXNU-fuxi/package/FuxiAppleID.mm \
  work/libMobileGestalt.tbd \
  -framework Foundation -framework Security \
  -o work/libFuxiAppleID.dylib
chmod 755 work/libFuxiAppleID.dylib
codesign --force --sign - --pagesize 4096 \
  --identifier org.unixnu.fuxi.appleid \
  work/libFuxiAppleID.dylib
```

---

## 6. 所有打包方式与指令

### 6.1 `gpuaddon` (`NGPUADD2`) 目录映射表

| `gpuaddon` 内前缀 | 设备端挂载路径 | 用途 |
| --- | --- | --- |
| `wifi-bin/` | `/usr/libexec/` | `fuxi-fpengine` (`redwood_anisetted`)、`sapd`、`redwood_fpdec`、`ldid`、`fuxi-logdump`、`wpa_supplicant` |
| `bluetooth-lib/` | `/usr/lib/` | `libFuxiAppleID.dylib`、`libRedwoodStore.dylib` |
| `fp-engines/` | `/private/var/ngpu/fp-engines/` | FairPlay 凭证（`5b7212f1-00000004.bin`）、`libCoreADI.so` 等 |
| `audio/ShengAudio.driver/` | `/System/Library/Audio/Plug-Ins/HAL/ShengAudio.driver/` | CoreAudio HAL 插件（Speaker / DigitalMic / Actuator） |
| `sensors/` | `/private/var/ngpu/sensors/` | 44 个纯 UTF-8 传感器 JSON 配置 + `index.txt` |
| `etc/logdump/` | `/private/var/ngpu/etc/logdump/` | 可选 `processes.txt` 动态覆盖 `fuxi-logdump` 监听进程列表 |
| `daemons/` | `/private/var/ngpu/daemons/` | LaunchDaemon `.plist` 源定义 |
| `xpc/` | `/System/Library/xpc/` | 合并签名后的 `launchd.plist` + `launchd.plist.sig` |
| `addons/` | GPU 用户态驱动 | `NativeAdrenoMetal.bundle`（5.3） |

### 6.2 仅更新内核并打包 `boot-ios27-roundN.img`（约 3 秒）

```bash
cd /Users/kerfand/UniXNU-Fuxi-iOS27 && . ./env.sh
STAGE="UniXNU/out/fuxi/ios-27.0.1-24A446-v57ap/fuxi/payload/stage"
cp UniXNU/out/fuxi/ios-27.0.1-24A446-v57ap/fuxi/kernel/kernel.macho "$STAGE/EFI/UniXNU/Payloads/kernel.macho"
python3 repack-bootimg-v4-payload.py --boot images/boot-ios27-round115.img --stage "$STAGE" --output images/boot-ios27-roundN.img
# 输出最后一行应为：verified: header, shim, UEFI FD and tail unchanged; payload volume holds exactly the stage files
```

### 6.3 增量向 `gpuaddon` 添加文件 + 合并 TrustCache `mod 6`（~10 秒，无需重编内核）

```bash
set -e
cd /Users/kerfand/UniXNU-Fuxi-iOS27 && . ./env.sh
STAGE="UniXNU/out/fuxi/ios-27.0.1-24A446-v57ap/fuxi/payload/stage"
mkdir -p backup/roundN
cp "$STAGE/EFI/UniXNU/Payloads/kernel.macho.gpuaddon" backup/roundN/
cp "$STAGE/EFI/UniXNU/Payloads/kernel.macho.trustcache" backup/roundN/

# 1. 增量写入 gpuaddon（参数顺序：IN OUT PREFIX DIR）
python3 UniXNU/scripts/addon-add-dir.py \
  backup/roundN/kernel.macho.gpuaddon \
  "$STAGE/EFI/UniXNU/Payloads/kernel.macho.gpuaddon" \
  audio/ShengAudio.driver \
  work/r199-audio-hal/ShengAudio.driver

# 2. 若新增/替换了 Mach-O 二进制，把 20 字节 CDHash 合并进 TrustCache mod 6（严格保持 7 模块 ver=2 排序）
python3 - << 'PY'
import struct
tc_path = "UniXNU/out/fuxi/ios-27.0.1-24A446-v57ap/fuxi/payload/stage/EFI/UniXNU/Payloads/kernel.macho.trustcache"
tc = open("backup/roundN/kernel.macho.trustcache", "rb").read()
n = struct.unpack_from("<I", tc, 0)[0]
assert n == 7
offs = [struct.unpack_from("<I", tc, 4 + i*4)[0] for i in range(n)]
o6 = offs[6]
ver = struct.unpack_from("<I", tc, o6)[0]
assert ver == 2
uuid = tc[o6+4:o6+20]
cnt = struct.unpack_from("<I", tc, o6+20)[0]
raw = tc[o6+24 : o6+24 + cnt*24]
hashes = {raw[i:i+20]: raw[i:i+24] for i in range(0, len(raw), 24)}
for hex_hash in ["<替换成40位十六进制CDHash>"]:
    hb = bytes.fromhex(hex_hash)
    hashes[hb] = hb + bytes([0x02, 0x00, 0x00, 0x00])
sorted_items = b"".join(hashes[h] for h in sorted(hashes.keys()))
open(tc_path, "wb").write(tc[:o6] + struct.pack("<I", 2) + uuid + struct.pack("<I", len(hashes)) + sorted_items)
PY

# 3. 封装校验 boot.img
python3 repack-bootimg-v4-payload.py \
  --boot images/boot-ios27-round115.img \
  --stage "$STAGE" \
  --output images/boot-ios27-roundN.img
```

### 6.4 修改启动参数（`unixnu.toml`）或 text-fixups（`kernel.macho.adt`）

- 启动参数：编辑 `$STAGE/EFI/UniXNU/unixnu.toml` 中两条 `args = "..."`，**必须 < 1000 字节（当前 997）**，然后执行 `repack-bootimg-v4-payload.py`。新开关优先改代码默认值。
- `/chosen/text-fixups`：同步改 `UniXNU-fuxi/board.toml`，并重写 `$STAGE/EFI/UniXNU/Payloads/kernel.macho.adt`（参见 round201 做法）。
- 禁用 launchd 任务：改 `package/BootWatchdogPolicy.c` 的 `lite_jobs`（需要重编内核），**不要加 FairPlay / Apple ID / App Store 相关任务**。

### 6.5 Fastboot 临时引导与串口抓日志（推荐用脚本）

```bash
cd /Users/kerfand/UniXNU-Fuxi-iOS27/work
./fuxi-boot.sh N        # 启动 images/boot-ios27-roundN.img，串口日志写入 work/roundN-live.log
```

`fuxi-boot.sh` 会：手机在 iOS 时先通过 USB 控制通道发 `REBOOT-FASTBOOT` 回到 fastboot → `fastboot boot`（不刷写）→ 等待 `/dev/cu.usbmodem*` 出现后持续追加串口日志。手动方式：`fastboot -s 92442d3d boot images/boot-ios27-roundN.img`。

常看的日志行：

| 前缀 | 含义 |
| --- | --- |
| `[fuxi-stat]` | 每 5 秒：内存、GPU 忙碌度与频率、fps（翻页数/5 秒，空闲约 10）。CPU% 把 idle 线程也算进去了，偏高，只看趋势 |
| `[fuxi-anim]` | 仅动画期间：相邻两帧间隔 < 50 ms 的帧的平均 fps，以及 late（12.5～25 ms）和 long（≥25 ms）帧数 |
| `[fuxi-disp]` | 显示流水线计数，含 `evict` / `map` |
| `[fuxi-pcpu]` | 每进程 CPU 占用，用来找异常进程 |
| `[fuxi-thermal]` | 各区温度 |
| `fuxi-exit:` | 进程退出（信号、状态），用来找反复崩溃的进程 |
| `FXLOG` | `fuxi-logdump` 转发的用户态 `os_log`；转发哪些进程由 gpuaddon 的 `etc/logdump/processes.txt` 控制 |

### 6.6 无人值守控制与帧率测试

```bash
cd /Users/kerfand/UniXNU-Fuxi-iOS27/work
python3 fuxi-ctl.py --log roundN-live.log status                       # 状态
python3 fuxi-ctl.py --log roundN-live.log shot --out /path/x.png       # 截图（约 12 秒，180x400 缩略）
python3 fuxi-ctl.py --log roundN-live.log tap 660 1680                  # 点按（坐标为 1080x2400）
python3 fuxi-ctl.py --log roundN-live.log swipe 540 2395 540 1200 200   # 滑动，最后一个参数是毫秒；从底部上滑 = 回桌面/解锁
python3 fuxi-ctl.py --log roundN-live.log reboot-fastboot               # 重启回 fastboot
./fuxi-fpsrun.sh N 10 > rN-bench.out 2>&1                               # 一条龙：启动 roundN → 等锁屏 → 解锁 → 跑 10 轮帧率测试
```

- `fuxi-fpsbench.py`：设置↔桌面 N 轮、控制中心（右上角下拉 980,8→980,1400）↔桌面 N 轮，最后打印 `settings ... anim [...] -> X fps` 与 `cc ... -> X fps`。
- 注意：手机会自动锁屏、熄屏，目前没有唤醒命令，所以每次测试都是重新启动一遍。
- 截图 `shot` 必须带 `--log`，并且要有一个正在写入的串口日志（回复从日志里读）。

### 6.7 上传 GitHub

```bash
cd /Users/kerfand/UniXNU-Fuxi-iOS27/UniXNU-fuxi
git status --short          # 确认没有 .img、固件、苹果二进制、FairPlay 凭证
git add -A -- . ':!drivers/QcomDwc3'   # QcomDwc3 是独立 git 仓库，不要加
git commit -m "..." && git push kerfand HEAD:main
```

`UniXNU` 主仓库与 `UniXNU/drivers/*` 子模块推不上去（无权限），改动以补丁形式导出到 `UniXNU-fuxi/upstream-patches/`（每个补丁第一行写着基于的上游提交），每次上传前重新导出一次。

---

## 7. 项目内所有目录与文件作用一览

### 7.1 根工作区 (`/Users/kerfand/UniXNU-Fuxi-iOS27/`)

| 路径 | 作用 |
| --- | --- |
| `env.sh` | 构建环境变量（Python、LLVM/Clang、Xcode SDK、`fastboot`、`mtools`），每个终端先 `source` |
| `repack-bootimg-v4-payload.py` | 以 `round115.img` 为模板替换 FAT payload 卷并校验，输出 `boot-ios27-roundN.img` |
| `HANDOFF-fuxi-ios27.md` | 本交接文档（与 `UniXNU-fuxi/` 中的副本内容相同） |
| `UniXNU/` | 主构建框架（`unixnu` 命令）、驱动子模块（`drivers/`）、脚本（`scripts/addon-add-dir.py` 等）与产物（`out/`） |
| `UniXNU-fuxi/` | 小米 13 设备仓库（git，推送到 `Kerfand/UniXNU-fuxi`） |
| `uefi-fuxi/` | 配套 EDK2 / Mu UEFI 固件仓库 |
| `images/` | `boot-ios27-roundN.img` 镜像 |
| `backup/roundN/` | 每轮改动前的原文件备份 |
| `work/` | 不入库：串口日志 `roundN-live.log`、测试脚本（`fuxi-boot.sh`、`fuxi-ctl.py`、`fuxi-fpsrun.sh`、`fuxi-fpsbench.py`、`fuxi-bench.py`、`fuxi-appbench.py`）、各轮临时产物（`rN-gpu/`、`r258-probe/`、`r199-audio-hal/`、`r172-fpdec/`、`redwood-anisetted-src/`、`fp-engines/`）、`apple-trust.bundle`、`NativeMetal/`（NativeMetal 移植尝试）、旧 `rebuild-round*.sh` |
| `firmware/` / `tools/` / `ext/` / `export/` | 本地提取的固件、辅助工具、外部参考代码与导出文件 |
| `UniXNU-fuxi.zip`, `UniXNU-fuxi 2.zip` | 旧的仓库打包备份 |

### 7.2 `UniXNU/` 中与 fuxi 相关的部分

| 路径 | 作用 |
| --- | --- |
| `unixnu` | 构建命令入口（`build kernel` / `build payload` / `ipsw fetch` 等） |
| `drivers/AdrenoMetal/` | GPU 用户态驱动 `NativeAdrenoMetal`：Metal 前端（`NativeBridgeMetalFrontend.mm`，含 GL ES 着色器转换与深度换算）、`metal2vulkan` 翻译器补丁 `bridge/patches/` |
| `drivers/GopFramebuffer/` | 显示驱动，`NativeLegacyDisplay.cpp`（直出槽位、120 Hz vsync 合成、`native_legacy_anim` 帧间隔统计） |
| `drivers/Adreno740/` | Adreno 740 内核侧驱动 |
| `drivers/ArmCpu/` | CPU 调度/调频 |
| `drivers/Ath12kWifi/` | Wi-Fi 驱动（未跟踪目录，204 MB，含 `.o`，未上传） |
| `drivers/QcomBaseband/` | 基带（未启用，不要动） |
| `drivers/SoftwareAES/`, `kits/XnuPrelink/` | 软件 AES、内核预链接工具 |
| `scripts/addon-add-dir.py` | 读写 `NGPUADD2` gpuaddon（参数：IN OUT PREFIX DIR） |
| `out/fuxi/ios-27.0.1-24A446-v57ap/fuxi/` | `kernel/`、`payload/stage/`（实际打包内容）、LTO 缓存 |

### 7.3 设备仓库根目录 (`UniXNU-fuxi/`)

| 文件 / 目录 | 作用 |
| --- | --- |
| `README.md` | 对外说明与进展 |
| `HANDOFF-fuxi-ios27.md` | 本文档 |
| `AGENTS.md` | 给代码助手的仓库说明 |
| `board.toml` | 板级配置、启动参数、text-fixups |
| `porting.toml` | 移植日志与硬件验证证据索引 |
| `feeds.toml` / `unixnu.lock` | SM8550 共享组件与上游提交锁 |
| `local.toml.example` | 本地配置示例 |
| `proprietary-files.txt` | 需要从官方固件提取的文件清单（不入库） |
| `configs/` | `fuxi_defconfig` 等 |
| `os-profiles/` | `ios-27.0.1-24A446-v57ap` 系统配置 |
| `dts/` | 设备树源码 |
| `evidence/` | 硬件验证证据 |
| `hal/` | CoreAudio 插件 `ShengAudioPlugIn.c` 等 |
| `package/` | 驱动、探针与用户态源码（7.4） |
| `patches/xnu/` | XNU 补丁（7.5） |
| `scripts/` | 构建与固件脚本（7.6） |
| `upstream-patches/` | 对 `UniXNU` 主仓库及 `AdrenoMetal`、`GopFramebuffer`、`ArmCpu`、`SoftwareAES`、`XnuPrelink`、`QcomDwc3` 的本地改动补丁 |
| `drivers/QcomDwc3/` | 独立 git 仓库，不纳入主仓库提交（改动见 `upstream-patches/QcomDwc3.patch`） |

### 7.4 设备驱动与用户态源码 (`UniXNU-fuxi/package/`)

| 子系统 | 文件 | 作用 |
| --- | --- | --- |
| **音频 & 麦克风 & 震动** | `AudioProbe.cpp`, `ShengAudioService.cpp`, `ShengAudioAbi.h`, `FuxiAudioRt.c`, `FuxiCs35l41.{c,h}`, `ShengAudioReach.{c,h}`, `ShengGpr.{c,h}`, `FuxiHaptics.cpp` | `CS35L41` 双功放、`WCD9385 AMIC1` 麦克风、`bobb1` 偏置电源、ADSP `audiopd` 共享 FastRPC 通道（导出 `fuxi_fastrpc_channel`/`fuxi_fastrpc_set_rx`）、`PM8550B` 线性马达与 CoreAudio HAL 内核共享内存服务 |
| **ADSP / IPC / 传感器** | `AdspProbe.cpp`, `AdspFirmware.c`, `ShengAdsp.h`, `QcomGlink.{c,h}`, `QcomQrtr.{c,h}`, `ShengQrtr.c`, `QcomMdt.{c,h}`, `QcomQmp.{c,h}`, `QcomRpmh.{c,h}`, `QcomSmem.{c,h}`, `QcomSmp2p.{c,h}`, `QcomScm.h`, `FuxiSensorProbe.cpp` | SM8550 ADSP 启动与 GLINK/QRTR/RPMh/SMEM/SMP2P 通信栈；`FuxiSensorProbe.cpp` 为 `sensorspd` FastRPC 反向文件桥与 `0x190` 探针（当前在 `HidInputProbe.cpp` 中暂停） |
| **显示 & 背光 & GPU** | `LegacyDisplayProbe.cpp`, `FuxiBacklight.cpp`, `FuxiBacklightProbe.cpp`, `GpuPowerProbe.cpp`, `GpuPowerBoard.h`, `ShengGmuVotes.c`, `AppsSmmuLock.h`, `SmmuBypass.h` | DPU 9.0 直出探针、DCS 背光与 120Hz 切换；`GpuPowerProbe.cpp` 负责 Adreno 740 GMU 上电、开机频率投票（`perf=8` 即 680 MHz）、ACD、GPU DCVS（默认开）以及每 5 秒的 `[fuxi-stat]`/`[fuxi-disp]`/`[fuxi-anim]` 统计行 |
| **触摸 & 按键 & HID** | `HidInputProbe.cpp`, `FuxiTouchProbe.cpp`, `FuxiTouchBoard.h`, `TouchBoard.h`, `FuxiButtonProbe.cpp`, `FuxiHidButtons.cpp` | ST FTM5 SPI 触控驱动、电源/音量实体键 `IOHIDEventService` 与探针启动总入口 |
| **无线（Wi-Fi & 蓝牙）** | `WifiProbe.cpp`, `WifiNet.cpp`, `WifiFirmware.{c,h}`, `WifiPcieTables.h`, `WifiProtocol.h`, `WifiScan*.h`, `WifiStateMachine.h`, `FuxiWifiGlue.c`, `MhiBoot.{c,h}`, `WcnPower.h`, `BluetoothProbe.cpp`, `BluetoothFirmware.{c,h}`, `BluetoothHciTrace.h` | WCN7850 PCIe/MHI Wi-Fi 驱动与状态机、蓝牙固件加载与 HCI 桥接 |
| **电源 & 电池 & 温控 & CPUFreq** | `BatteryProbe.cpp`, `ShengBattery.cpp`, `ShengBattmgr.{c,h}`, `ShengChargeAuth.{c,h}`, `CpuFreqProbe.cpp`, `CpuFreqSnapshot.h`, `ThermalProbe.{cpp,h}`, `ThermalPolicy.h` | ADSP `battmgr` 电量、PD/PPS/MiPPS 快充认证、EPSS CPU/L3/DDR 调频与 TSENS/LMh 温控 |
| **存储 & 启动 & 诊断** | `SourceStorage.cpp`, `SourceRootBinding.cpp`, `SourceRootPolicies.cpp`, `FatVolume.{c,h}`, `KeyStoreProbe.cpp`, `SoftwareAesProbe.cpp`, `UsbProbe.cpp`, `FuxiUcsiStubs.c`, `VideoProbe.cpp`, `VideoToolboxProbe.cpp`, `Boot*.{c,h}`, `GeniI2c.{c,h}`, `fuxi-logdump.m` | UFS 根卷校验挂载、AKS/AES/USB 调试胶水、进程/UI/内存诊断探针与实时 `os_log` 串口转发守护进程 `fuxi-logdump`；`BootWatchdogPolicy.c` 内含 `lite_jobs`（`lite=1` 时禁用的 launchd 任务，含 `com.apple.airplayd`），并 `#include "FuxiHwdt.inc.c"`（Gunyah 硬件看门狗，默认 20 s，卡死后自动回 fastboot，`fuxi-hwdt=0` 关闭） |
| **Apple ID / App Store** | `FuxiAppleID.mm`, `fuxi-fpengine.mm`, `fuxi-absinthe-relay.m` | 注入库 `libFuxiAppleID.dylib`（激活/Keychain/Anisette/Mescal/Keybag/APS/RedwoodStore 桥接）、机内 Unicorn 引擎源码与 Mac Absinthe 签名中继 |
| **调试 / 探针（用户态注入库）** | `FuxiGLProbe.m`, `FuxiWebProbe.m` | 编译成 `libFuxiGLProbe.dylib`（放在 gpuaddon `bluetooth-lib/`），由内核注入 `bili-universal`；记录 OpenGL ES / CoreVideo / WKWebView 扩展查找情况，日志前缀 `fuxi-gl` / `fuxi-web`，供 `fuxi-logdump` 转发。当前只保留少量日志 |

### 7.5 XNU 内核补丁 (`UniXNU-fuxi/patches/xnu/`，按 `series` 顺序应用)

| 补丁文件 | 作用 |
| --- | --- |
| `fuxi-bindfs-vol-uuid.patch` | **WKWebView 修复**：bindfs 卷报告卷 UUID，`/private/preboot/Cryptexes/` 下统一用 `/private/preboot` 的 UUID，修复 LaunchServices `-10814` |
| `fuxi-interrupt-masked-off.patch` | **卡死修复**：`interrupt_masked_debug_mode` 默认值从 PANIC 改为 OFF（`osfmk/arm/arm_init.c`、`osfmk/arm64/sptm/arm_init_sptm.c`） |
| `fuxi-webprobe-r258.patch` | `security/mac_vfs.c` 中排查 WKWebView 的探针（round 258） |
| `fuxi-adhoc-appbundles.patch` | **App Store 第三方 App 核心补丁**：绕过 `/private/var/containers/Bundle/Application/` AMFI 拒签，补齐 `CS_VALID \| CS_SIGNED \| CS_PLATFORM_BINARY`、去 `CS_REQUIRE_LV`，并在 `CS_OPS_ENTITLEMENTS_BLOB` 补 `csblob_get_entitlements` 回退 |
| `fuxi-virtual-timebase-24m.patch` | **24 MHz 虚拟时间基准补丁**：将 SM8550 19.2 MHz 硬件计数映射为苹果原生 24 MHz，新版 `ShengAudio.driver` 与 `audiomxd` 必需 |
| `fuxi-appleid-compat-inject.patch` | 内核 `exec` 阶段向 9 个系统/商店进程注入 `/usr/lib/libFuxiAppleID.dylib` 并放行 AMFI dyld policy call 90 |
| `fuxi-audio-hal-mount.patch` | 将 `gpuaddon` 中 `audio/ShengAudio.driver` 叠加挂载到 `/System/Library/Audio/Plug-Ins/HAL/` |
| `fuxi-wifi-launchd-cache.patch`, `fuxi-wifi-association-event.patch`, `fuxi-bluetooth-runtime.patch` | 合并 `launchd.plist` 缓存、Wi-Fi 关联事件与蓝牙运行时支持 |
| `fuxi-adreno-sandbox.patch`, `fuxi-vmm-present-proc-filter.patch`, `fuxi-vt-kobj-grant.patch` | Adreno GPU 沙盒授权、VMM 显示进程过滤与 VideoToolbox 权限 |
| `fuxi-edge-prime-cpu.patch`, `fuxi-edge-matrix.patch`, `fuxi-amp-edge.patch`, `fuxi-cpu-idle.patch`, `armcpu-platform-sleep-hook.patch` | SM8550 3+4+1 大小核/Prime X3 调度、CPU idle 与休眠钩子 |
| `fuxi-source-storage.patch`, `fuxi-staged-apps-union.patch`, `fuxi-dataprotect-create.patch`, `fuxi-dyld-pager-source-release.patch` | UFS 根卷、内置 App union 挂载、无硬件 SEP 数据保护兼容与 `dyld` pager |
| `fuxi-8gib-bootstrap-tables.patch`, `fuxi-shared-region-size.patch`, `fuxi-jetsam-floor.patch`, `fuxi-jetsam-thread-wake-guard.patch`, `fuxi-ios27-bringup.patch`, `fuxi-qcom-usb-debug.patch`, `fuxi-watchdog-policy.patch`, `prelinked-corecrypto-start.patch` | 8 GiB 页表/Shared Region、Jetsam 保底、iOS 27 启动适配、USB 串口调试、Watchdog 策略与 CoreCrypto 启动 |

### 7.6 构建与固件脚本 (`UniXNU-fuxi/scripts/`)

| 脚本 / 文件 | 作用 |
| --- | --- |
| `build-fuxi-legacy-display-27.py` | 编译 `NativeLegacyDisplay`（含 DPU 9.0 直出与 **`1125×2436`** 默认画布配置，支持 `fuxi-canvas=` 参数） |
| `build-fuxi-touch-hid-27.py` | 编译 `libFuxiTouchHid.a`（汇总触摸、按键、音频、ADSP、传感器、电池、温控、CPUFreq 等内核探针） |
| `build-audio-hal.py` | 编译并 4K 签名新版 CoreAudio `ShengAudio.driver`（含 Speaker / DigitalMic / Actuator） |
| `build-fuxi-gpu-addon.py` | 构建 `NGPUADD2` 格式 `gpuaddon.bin`（含 `AdrenoMetal`、状态栏 `Split1125` hook、Wi-Fi/蓝牙/音频运行时） |
| `build-fuxi-adreno740-kits.py`, `build-fuxi-adreno740-accelerator.py`, `prepare-fuxi-gmu*.py`, `prepare-fuxi-gpu-smmu.py` | Adreno 740 GPU 驱动、GMU 固件/投票与 SMMU 表构建 |
| `build-ath12k-wifi.py`, `build-qca-bluetooth.py`, `build-qcom-iris.py`, `build-fuxi-usb-debug.py` | Wi-Fi、蓝牙、Iris 视频、USB 调试驱动编译脚本 |
| `prepare-fuxi-data-seed.py`, `prepare-fuxi-root-policies.py`, `make-sparse-root-image.py`, `fetch-sheng-dts.py`, `package.sh` | 119 GiB APFS Data seed 生成、根卷策略、DTS 拉取与全量打包脚本 |
| `*-24A446*.json` | V57AP iOS 27.0.1 (`24A446`) 内核 kext arm64e ABI/vtable/PAC 符号绑定夹具 |

---

## 附录：各功能实现细节（原 README 内容）

**2026-12-15 更正**：当前启动参数没有 `vermeer-root-partition`，驱动默认用安卓的 `userdata` 分区，不是独立的 `unixnu` 分区。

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
