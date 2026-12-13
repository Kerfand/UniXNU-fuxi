# UniXNU Xiaomi 13 (`fuxi`) iOS 27.0.1 完整交接文档

> **更新时间**：2026-12-11（截至 **Round 202**）  
> **最新里程碑**：App Store 第三方应用（QQ、哔哩哔哩等）自动脱壳重签并正常运行 ✅ / `1125×2436` 消除应用上下黑边且系统 UI 正常 ✅ / WCD9385 AMIC1 麦克风 + 24 MHz 虚拟时间基准 + 新版 `ShengAudio.driver` 外放与录音全部正常 ✅ / 已安全清理 69 GB 旧产物 ✅ / 已推送至 `Kerfand/UniXNU-fuxi`（commit `a944297`）  
> **工作目录**：`/Users/kerfand/UniXNU-Fuxi-iOS27`  
> **设备仓库**：`/Users/kerfand/UniXNU-Fuxi-iOS27/UniXNU-fuxi`（`origin`: `https://github.com/Kerfand/UniXNU-fuxi.git`，`mrioosts`: `https://github.com/Mrioosts/UniXNU-fuxi.git`）

---

## 1. 设备与系统信息

- **目标机型**：Xiaomi 13 (`fuxi`, Qualcomm SM8550 / 骁龙 8 Gen 2)
- **目标系统**：iOS 27.0.1 (`24A446`, `V57AP`, `iPhone18,3`, `arm64e`)，XNU 基线 `12377.121.6`
- **Fastboot 序列号**：`92442d3d`
- **USB 调试串口**（开启 `qcom-usb-debug=1` 时）：`/dev/cu.usbmodem*`（通常 `/dev/cu.usbmodem14901`，115200 8N1）
- **关键路径**：
  - 设备仓库：`/Users/kerfand/UniXNU-Fuxi-iOS27/UniXNU-fuxi`
  - 主构建仓库：`/Users/kerfand/UniXNU-Fuxi-iOS27/UniXNU`
  - UEFI 固件仓库：`/Users/kerfand/UniXNU-Fuxi-iOS27/uefi-fuxi`
  - Payload 打包 Stage：`/Users/kerfand/UniXNU-Fuxi-iOS27/UniXNU/out/fuxi/ios-27.0.1-24A446-v57ap/fuxi/payload/stage`
  - 内核输出路径：`/Users/kerfand/UniXNU-Fuxi-iOS27/UniXNU/out/fuxi/ios-27.0.1-24A446-v57ap/fuxi/kernel/kernel.macho`
  - 备份目录：`/Users/kerfand/UniXNU-Fuxi-iOS27/backup/roundN/`（已覆盖至 `round202`）
  - 镜像目录：`/Users/kerfand/UniXNU-Fuxi-iOS27/images/`
  - 临时与工具产物：`/Users/kerfand/UniXNU-Fuxi-iOS27/work/`

---

## 2. 铁律与硬性约束（务必严格遵守）

1. **严禁 `fastboot flash`**：只能使用 `fastboot -s 92442d3d boot images/boot-ios27-roundN.img` 临时启动到 RAM，绝对禁止刷写任何分区。
2. **修改前必须先备份**：每次修改源码、补丁、配置或 payload 文件前，必须先备份到 `backup/roundN/`。
3. **先探针确认根因，再修改**：遇到闪退、卡死或白屏，先通过串口日志 / `fuxi-logdump` / 内核探针拿到确切根因后再修复。
4. **`kernel_args` 长度限制**：`EFI/UniXNU/unixnu.toml`（以及 `board.toml`）中的 `args` 拼接后必须严格 **< 1000 字节**（当前 `round201/202` 为 956 字节）。
5. **TrustCache 模块数与版本限制**：
   - `EFI/UniXNU/Payloads/kernel.macho.trustcache` 必须保持 **≤ 7 个模块**（当前 7 个），每个模块必须是 **TrustCache `ver=2`**（24B 头 + 24B/条，尾部 4B `02 00 00 00`），否则 UEFI `DarwinBoot` 会拒绝引导内核。
   - 新增 CDHash 时，必须合并进第 7 个模块（`mod 6`）并按 20B hash 字典序排序，**不要追加第 8 个模块**。
6. **`NGPUADD2` 格式要求**：更新 `kernel.macho.gpuaddon` 时务必使用 `UniXNU/scripts/addon-add-dir.py`，确保头部第 4 字段 `u64 total_bytes`（偏移 16）等于整个文件实际字节数，否则 UEFI 拒绝引导。
7. **Write-Combine (WC) 内存规则**：在 XNU arm64 内核中，对 `kIOMapWriteCombineCache` 映射的内存**严禁**调用 `memset`（触发 `DC ZVA` 对齐异常）、≥ 16 字节 `memcpy`，或将 WC 指针直接传给 `strcmp`/`strlen`/`IOLog("%s")`，必须用 `volatile` 逐字节循环（`zeroWc`/`copyWc`）先拷贝到普通内存再操作。
8. **编译速度与 LTO 缓存规则**：
   - **仅修改 `UniXNU-fuxi/package/*.cpp` 或 `scripts/build-fuxi-*.py`（未改 `patches/xnu/*`）**：`unixnu kernel` 自动复用 LTO `fileset-reference` 缓存，编译约 **4.5 分钟**。
   - **修改 `patches/xnu/*.patch` 或 `patches/xnu/series`**：必须重编 XNU + `--lto`（约 **12~15 分钟**），**严禁**跳过 `--lto` 混用旧 `fileset-reference`（会直接 panic `original component called an unmapped kernel function`）。
   - **仅修改用户态（`ShengAudio.driver`、`fuxi-ldid`、`redwood_fpdec`、`libFuxiAppleID.dylib`、`etc/logdump/processes.txt`、`unixnu.toml`、`kernel.macho.adt`）**：**无需重编内核**，只需更新对应 payload 文件并 `repack-bootimg-v4-payload.py`，**3~15 秒**即可出包。
9. **隐私安全**：严禁将账号 FairPlay 凭证（`5b7212f1-00000004*.bin`、`mac-enrollment*.snapshot`）、苹果二进制或大体积 `.img` 提交到 Git 仓库。

---

## 3. 当前可用镜像一览（`images/`）

| 镜像文件 | 状态 | 说明 |
| --- | --- | --- |
| `images/boot-ios27-round115.img` | **打包基线模板** | `repack-bootimg-v4-payload.py --boot` 必须使用的原始模板，**严禁删除** |
| `images/boot-ios27-round188.img` | 安全回退镜像 | 传感器改动前的稳定回退版 |
| `images/boot-ios27-round193.img` | 里程碑：App Store 首通 | `CS_SIGNED` 补丁 + `thid_should_crash=0`，首次真机稳定运行 QQ |
| `images/boot-ios27-round197.img` | 里程碑：无黑边显示 | 在 `round193` 基础上将默认逻辑画布改为 `1125×2436`，系统 UI 正常且消除第三方 App 黑边 |
| `images/boot-ios27-round201.img` | **✅ 当前最完整稳定版** | **App Store 第三方应用（QQ/哔哩哔哩）正常运行 + `1125×2436` 无黑边 + WCD9385 AMIC1 麦克风 + 24 MHz 虚拟时间基准 + 新版 `ShengAudio.driver` + `VirtualAudio` 3 条新补丁**（外放、麦克风、Wi-Fi、App Store 全部实测正常） |
| `images/boot-ios27-round202.img` | 探针版（待启动） | 在 `round201` 基础上向 `gpuaddon` 注入 `etc/logdump/processes.txt`，专门抓取 `QQ`/`bili-universal`/`WebKit`/`WebContent`/`Networking`/`GPU`/`runningboardd`/`trustd` 日志，用于排查第三方 App `WKWebView` 白屏 |

---

## 4. 完整修复进度

### 4.1 已修复并真机验证的功能 ✅

| 模块 | 状态 | 核心实现与验证结论 |
| --- | --- | --- |
| **UEFI 与 8 GiB 内存窗口** | ✅ 正常 | `SimpleFbDxe` (1080×2400×32) + `UniXNU` + `DarwinBoot` + `FuxiPayloadRamDiskDxe`，高位划出 8 GiB DRAM 窗口 |
| **存储与持久化 Data** | ✅ 正常 | `ShengUfs` 挂载 140 GiB 独立 `unixnu` GPT 分区（`sda33`），`NativeRamBlock` 挂载 119 GiB（设置显示 128 GB）持久化 Data 卷，全部内置 App 完整恢复 |
| **120Hz 显示与无黑边分辨率** | ✅ 正常 | SM8550 DPU 9.0 `VIG0`/`CTL0` 120Hz 硬件直出 + `FuxiBacklight` 亮度调节与 120Hz DCS (`60 00`)；`build-fuxi-legacy-display-27.py` 默认画布改为苹果标准 **`1125×2436`**（375×812 pt），系统 UI / `Split1125` 状态栏与第三方 App 满屏无黑边均正常（`round197` 实测通过） |
| **触控、按键与线性马达** | ✅ 正常 | ST FTM5 10 指触摸（1-based ID 修复多指卡住）+ `FuxiHidButtons` 电源/音量键 + `PM8550B` HV-Haptics (`3600 mV`) |
| **外放音频与麦克风录音** | ✅ 正常 | 合并 `mrioosts/main` 全部麦克风更新：`AudioProbe.cpp`（`CS35L41` 双功放 + `WCD9385 AMIC1` + `bobb1` 偏置电源 + `audiopd`）+ `patches/xnu/fuxi-virtual-timebase-24m.patch`（24 MHz 虚拟时间基准）+ 新版 `hal/ShengAudioPlugIn.c`（`ShengAudio.driver`：`Speaker`/`DigitalMic`/`Actuator`）+ `board.toml` / `kernel.macho.adt` 新增 3 条 `VirtualAudio` text-fixup（`10e468`/`1464e0`/`31caac`）。`round201` 真机实测扬声器与麦克风均正常 |
| **Wi-Fi / 蓝牙 / 电池与快充** | ✅ 正常 | `Ath12kWifi`（已修复 11d 扫描阻塞与扫描失败卡设置页，DNS 5ms，HTTPS 正常通网）+ `QcaBluetooth` + `ShengBattery` / `ShengChargeAuth`（PD/PPS/MiPPS `0x2717`） |
| **Apple ID / App Store 登录与下载** | ✅ 正常 | `fuxi-appleid-compat-inject.patch` + `libFuxiAppleID.dylib` + 机内 Unicorn `x86_64` `sapd` (`:8099`) + 纯 C++20 `redwood_anisetted` (`:6969`) + `libRedwoodStore.dylib`，支持完整登录、购买、下载与安装 |
| **App Store 第三方应用运行（QQ / 哔哩哔哩等）** | ✅ 正常 | 1. 在 M 系列 Mac 用 `unfairplay` 导出账号 `374689212@qq.com` 的已验证 4184B `FPSENR2` 凭证（`5b7212f1:00000004`），打包进 `gpuaddon` 的 `fp-engines/`；<br>2. `redwood_anisetted` 通过 `kqueue` 自动调用 `/usr/libexec/redwood_fpdec` + 自研零依赖 `/usr/libexec/ldid`（`work/r172-fpdec/fuxi-ldid.c`，保留 XML slot 5 + **DER slot 7 `0xFADE7172`**，且仅对 `MH_EXECUTE` 设 `CS_EXECSEG_MAIN_BINARY`）完成全量页脱壳重签（如哔哩哔哩 22 二进制 / 157,196 页约 15 秒）；<br>3. `patches/xnu/fuxi-adhoc-appbundles.patch`：在 `mac_vnode_check_signature` 对 `/private/var/containers/Bundle/Application/` 置 `CS_VALID | CS_SIGNED | CS_PLATFORM_BINARY` 并去 `CS_REQUIRE_LV`（修复 `SecTaskLoadEntitlements error=85` 与 Keychain `-34018`），并在 `CS_OPS_ENTITLEMENTS_BLOB` 补齐 `csblob_get_entitlements` 回退；<br>4. `unixnu.toml` 增加 `thid_should_crash=0`（绕过平台二进制异常端口加固 `kGUARD_EXC_EXCEPTION_BEHAVIOR_ENFORCE=6`）。<br>真机实测 **QQ**（212MB/55 线程，Keychain 正常）与 **哔哩哔哩**（69MB/87 线程）均可稳定打开运行。 |

### 4.2 未修复 / 进行中的功能 🚧

| 编号 | 模块 | 现状与根因 | 下一步建议 |
| --- | --- | --- | --- |
| **1** | **第三方 App 内嵌 `WKWebView` 白屏**（如 QQ 登录验证页、哔哩哔哩内嵌网页） | 系统自带 **Safari** 正常加载网页（`com.apple.WebKit` 正常运行），系统日期准确，但**所有第三方 App 里的网页均白屏**。 | 启动已打好的 **`images/boot-ios27-round202.img`**（含 `etc/logdump/processes.txt` 探针），打开 QQ 任意网页抓取 `WebKit`/`WebContent`/`Networking`/`GPU`/`runningboardd` 实时日志定位根因。 |
| **2** | **传感器（自动旋转 / 自动亮度 / 指南针）** | `FuxiSensorProbe.cpp` 共享 `AudioProbe.cpp` 的 `fastrpcglink-apps-dsp` 通道后，**5 步 FastRPC 握手已全部成功**（`ATTACH_SENSORS_PD`/`LISTENER_INIT2`/`OPEN(adsp_default_listener)`/`DEFAULT_LISTENER_REGISTER` 全 `ret=0`，且 `sensorspd` 已发回 `rx #6 ctx=0x52` 首条反向 RPC 请求）。但 `rx #4`/`rx #6` 后发生卡死（已修复 `reqBuf`/`dlerrBuf` WC 内存读取与 `gNext2RxCount` 竞争，目前在 `HidInputProbe.cpp` 第 186 行暂时注释掉 `fuxi_sensor_probe()`）。44 个纯 UTF-8 JSON 配置已打包在 `gpuaddon` 的 `sensors/`。 | 取消 `HidInputProbe.cpp` 注释，根据探针日志定位反向 RPC 循环冻结行 → 喂完 `sensors/` 配置让 QRTR `0x190` (`SNS_CLIENT_SVC`) 上线 → 参照 `FuxiHidButtons.cpp` 编写 `FuxiHidSensors` (`IOHIDEventService`)。 |
| **3** | **Wi-Fi「隐私警告」** | Wi-Fi 已正常联网，但驱动尚未实现随机 MAC 地址（“专用无线局域网地址”），设置页会提示“隐私警告”（纯提示，不影响上网）。 | 如需消除提示，可在 `Ath12kWifi` / `WifiNet.cpp` 实现 MAC 变更支持，或在设置中关闭该网络的专用地址开关。 |
| **4** | **文件 App (`com.apple.DocumentsApp`) 闪退** | `-apfs_shared_datavolume` 下 `TNode::GetNodeFromPath` 返回 `NULL` 触发 `SIGSEGV`。 | 参考 `mrioosts/main` commit `1816d43`（Files root union fsid 修复）按需合入。 |
| **5** | **天气 App (`Weather` / `weatherd`)** | 无法拉取数据，参考 `mrioosts/main` commit `153a530` / `1816d43`（`NBFunctionConstant required` / `XR10` 像素格式）。 | 按需从 `mrioosts/main` 合入对应 `build-fuxi-gpu-addon.py` 修复。 |
| **6** | **摄像头 (`ISP.mediacapture`)** | `mrioosts/main` 已有 Phase 1 HAL，当前本地分支尚未合入。 | 按需从 `mrioosts/main` 合并 `camera/` 及相关补丁。 |

---

## 5. 所有编译方式与指令

### 5.1 初始化环境（每次新终端必做）

```bash
cd /Users/kerfand/UniXNU-Fuxi-iOS27 && . ./env.sh
```

### 5.2 编译并预链接 iOS 27 内核

```bash
cd /Users/kerfand/UniXNU-Fuxi-iOS27 && . ./env.sh
python3 UniXNU/unixnu kernel --config UniXNU/unixnu.local.toml -D UniXNU-fuxi -j 8
# 产物：UniXNU/out/fuxi/ios-27.0.1-24A446-v57ap/fuxi/kernel/kernel.macho
# 耗时：未改 patches/xnu/* 时约 4.5 分钟（复用 LTO 缓存）；改了 patches/xnu/* 时约 13~15 分钟
```

### 5.3 编译新版音频 HAL 插件 (`ShengAudio.driver`)

```bash
cd /Users/kerfand/UniXNU-Fuxi-iOS27 && . ./env.sh
python3 UniXNU-fuxi/scripts/build-audio-hal.py work/r199-audio-hal ios27
# 产物：work/r199-audio-hal/ShengAudio.driver（自动 4K ad-hoc 签名并输出 CDHash）
```

### 5.4 编译自研零依赖 `ldid`（`work/r172-fpdec/fuxi-ldid.c`）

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

### 5.5 编译离线脱壳器 `redwood_fpdec` 与自动脱壳守护 `redwood_anisetted`

- `redwood_fpdec` 源码：`work/hakios-ref/userland/redwood_fpdec.c` + `redwood_fp_f2.c`（签名需附 `work/fpdec-ent.plist`，包含 `no-container`、`no-sandbox`、`platform-application`、`storage.AppBundles`）。
- `redwood_anisetted` 源码：`work/redwood-anisetted-src/redwood_anisetted.mm`（集成 `FairPlayAutoDecrypt` `kqueue` 监听，调用 `/usr/libexec/redwood_fpdec` + `/usr/libexec/ldid` + `/private/var/ngpu/fp-engines`）。

### 5.6 编译 Apple ID 兼容注入库 (`libFuxiAppleID.dylib`)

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

### 6.2 仅更新内核并打包 `boot-ios27-roundN.img`（~3 秒）

```bash
cd /Users/kerfand/UniXNU-Fuxi-iOS27 && . ./env.sh
STAGE="UniXNU/out/fuxi/ios-27.0.1-24A446-v57ap/fuxi/payload/stage"
cp UniXNU/out/fuxi/ios-27.0.1-24A446-v57ap/fuxi/kernel/kernel.macho \
  "$STAGE/EFI/UniXNU/Payloads/kernel.macho"
python3 repack-bootimg-v4-payload.py \
  --boot images/boot-ios27-round115.img \
  --stage "$STAGE" \
  --output images/boot-ios27-roundN.img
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

### 6.4 修改启动参数（`unixnu.toml`）或 `VirtualAudio` text-fixups（`kernel.macho.adt`）

- 修改启动参数：直接编辑 `$STAGE/EFI/UniXNU/unixnu.toml` 中的两条 `args = "..."`（必须 `< 1000` 字节），执行 `repack-bootimg-v4-payload.py` 即可（3 秒）。
- 修改 `/chosen/text-fixups`：同步更新 `UniXNU-fuxi/board.toml`，并通过解析/重写 Apple ADT 节点树更新 `$STAGE/EFI/UniXNU/Payloads/kernel.macho.adt`（参见 `round201` 做法，3 秒）。

### 6.5 Fastboot 临时引导与串口实时抓日志

```bash
cd /Users/kerfand/UniXNU-Fuxi-iOS27 && . ./env.sh
fastboot devices
fastboot -s 92442d3d boot images/boot-ios27-round202.img   # 严禁 fastboot flash
```

后台持续抓串口日志（自动等待 `/dev/cu.usbmodem*` 出现）：

```bash
python3 -u -c '
import glob, os, sys, termios, time
port = None
for _ in range(120):
    ports = sorted(glob.glob("/dev/cu.usbmodem*") + glob.glob("/dev/cu.usbserial*"))
    if ports: port = ports[0]; break
    time.sleep(0.5)
fd = os.open(port, os.O_RDONLY | os.O_NOCTTY)
attrs = termios.tcgetattr(fd)
attrs[0] = attrs[1] = attrs[3] = 0
attrs[2] = termios.CS8 | termios.CREAD | termios.CLOCAL
attrs[4] = attrs[5] = termios.B115200
termios.tcsetattr(fd, termios.TCSANOW, attrs)
with open("/Users/kerfand/UniXNU-Fuxi-iOS27/work/round202-live.log", "ab", buffering=0) as out:
    while True:
        data = os.read(fd, 4096)
        if data: out.write(data)
'
```

---

## 7. 项目内所有目录与文件作用一览

### 7.1 根工作区 (`/Users/kerfand/UniXNU-Fuxi-iOS27/`)

| 路径 | 作用 |
| --- | --- |
| `env.sh` | 配置 Python 3.12、LLVM/Clang、Xcode SDK、`fastboot`、`mtools` 等构建环境变量（每次必 `source`） |
| `repack-bootimg-v4-payload.py` | 以 `boot-ios27-round115.img` 为模板无损替换 FAT payload 卷（保持 UEFI header/shim/FD 不变）并输出校验 |
| `UniXNU/` | UniXNU 主构建框架与驱动子模块；`UniXNU/out/fuxi/ios-27.0.1-24A446-v57ap/fuxi/` 存放编译产物、LTO 缓存与 `payload/stage` |
| `UniXNU-fuxi/` | 小米 13 设备仓库（Git 仓库，推送至 `Kerfand/UniXNU-fuxi`） |
| `uefi-fuxi/` | 小米 13 配套 EDK2 / Mu UEFI 固件仓库 |
| `images/` | 可引导的 `boot-ios27-roundN.img` 镜像集合 |
| `backup/roundN/` | 每一轮修改前的原文件完整备份 |
| `work/` | 临时构建目录、实时串口日志（`roundN-live.log`）、自研 `fuxi-ldid.c`（`r172-fpdec/`）、`redwood-anisetted-src/`、`sensors-stage/`、`r199-audio-hal/`、`r202-logdump/`、`fp-engines/` 等（均不入库） |
| `firmware/` / `tools/` / `ext/` | 本地提取的基带/ADSP/Wi-Fi 固件资产与辅助工具 |

### 7.2 设备仓库根目录 (`UniXNU-fuxi/`)

| 文件 / 目录 | 作用 |
| --- | --- |
| `README.md` | 项目对外说明与最新进展总结 |
| `HANDOFF-fuxi-ios27.md` | 本文档：完整交接、编译/打包指令与进度记录 |
| `board.toml` | 小米 13 板级配置、内核启动参数、`VirtualAudio`/`CASecureIndicatorLayer` text-fixups 定义 |
| `porting.toml` | 详细移植日志与硬件验证证据索引 |
| `feeds.toml` / `unixnu.lock` | 固定 SM8550 共享组件与上游仓库提交锁 |
| `configs/` | `fuxi_defconfig` 等内核与组件配置 |
| `os-profiles/` | `ios-27.0.1-24A446-v57ap` 目标系统配置 |
| `dts/` | 小米 13 Linux/SM8550 设备树源码（`fuxi.dts` 等） |
| `hal/` | CoreAudio AudioServerPlugIn 源码：`ShengAudioPlugIn.c`、`ShengAudioHalMath.h`、`Info.plist` 及宿主机单测 `tests/sheng_hal_math_host.c` |
| `drivers/` | 本地驱动实验目录（如 `QcomDwc3/`，独立 `.git`，不纳入主仓库提交） |

### 7.3 设备驱动与用户态源码 (`UniXNU-fuxi/package/`)

| 子系统 | 文件 | 作用 |
| --- | --- | --- |
| **音频 & 麦克风 & 震动** | `AudioProbe.cpp`, `ShengAudioService.cpp`, `ShengAudioAbi.h`, `FuxiAudioRt.c`, `FuxiCs35l41.{c,h}`, `ShengAudioReach.{c,h}`, `ShengGpr.{c,h}`, `FuxiHaptics.cpp` | `CS35L41` 双功放、`WCD9385 AMIC1` 麦克风、`bobb1` 偏置电源、ADSP `audiopd` 共享 FastRPC 通道（导出 `fuxi_fastrpc_channel`/`fuxi_fastrpc_set_rx`）、`PM8550B` 线性马达与 CoreAudio HAL 内核共享内存服务 |
| **ADSP / IPC / 传感器** | `AdspProbe.cpp`, `AdspFirmware.c`, `ShengAdsp.h`, `QcomGlink.{c,h}`, `QcomQrtr.{c,h}`, `ShengQrtr.c`, `QcomMdt.{c,h}`, `QcomQmp.{c,h}`, `QcomRpmh.{c,h}`, `QcomSmem.{c,h}`, `QcomSmp2p.{c,h}`, `QcomScm.h`, `FuxiSensorProbe.cpp` | SM8550 ADSP 启动与 GLINK/QRTR/RPMh/SMEM/SMP2P 通信栈；`FuxiSensorProbe.cpp` 为 `sensorspd` FastRPC 反向文件桥与 `0x190` 探针（当前在 `HidInputProbe.cpp` 中暂停） |
| **显示 & 背光 & GPU** | `LegacyDisplayProbe.cpp`, `FuxiBacklight.cpp`, `FuxiBacklightProbe.cpp`, `GpuPowerProbe.cpp`, `GpuPowerBoard.h`, `ShengGmuVotes.c`, `AppsSmmuLock.h`, `SmmuBypass.h` | DPU 9.0 直出探针、DCS 背光与 120Hz 切换、Adreno 740 GMU/DCVS 调频与 SMMU 锁 |
| **触摸 & 按键 & HID** | `HidInputProbe.cpp`, `FuxiTouchProbe.cpp`, `FuxiTouchBoard.h`, `TouchBoard.h`, `FuxiButtonProbe.cpp`, `FuxiHidButtons.cpp` | ST FTM5 SPI 触控驱动、电源/音量实体键 `IOHIDEventService` 与探针启动总入口 |
| **无线（Wi-Fi & 蓝牙）** | `WifiProbe.cpp`, `WifiNet.cpp`, `WifiFirmware.{c,h}`, `WifiPcieTables.h`, `WifiProtocol.h`, `WifiScan*.h`, `WifiStateMachine.h`, `FuxiWifiGlue.c`, `MhiBoot.{c,h}`, `WcnPower.h`, `BluetoothProbe.cpp`, `BluetoothFirmware.{c,h}`, `BluetoothHciTrace.h` | WCN7850 PCIe/MHI Wi-Fi 驱动与状态机、蓝牙固件加载与 HCI 桥接 |
| **电源 & 电池 & 温控 & CPUFreq** | `BatteryProbe.cpp`, `ShengBattery.cpp`, `ShengBattmgr.{c,h}`, `ShengChargeAuth.{c,h}`, `CpuFreqProbe.cpp`, `CpuFreqSnapshot.h`, `ThermalProbe.{cpp,h}`, `ThermalPolicy.h` | ADSP `battmgr` 电量、PD/PPS/MiPPS 快充认证、EPSS CPU/L3/DDR 调频与 TSENS/LMh 温控 |
| **存储 & 启动 & 诊断** | `SourceStorage.cpp`, `SourceRootBinding.cpp`, `SourceRootPolicies.cpp`, `FatVolume.{c,h}`, `KeyStoreProbe.cpp`, `SoftwareAesProbe.cpp`, `UsbProbe.cpp`, `FuxiUcsiStubs.c`, `VideoProbe.cpp`, `VideoToolboxProbe.cpp`, `Boot*.{c,h}`, `GeniI2c.{c,h}`, `fuxi-logdump.m` | UFS 根卷校验挂载、AKS/AES/USB 调试胶水、进程/UI/内存诊断探针与实时 `os_log` 串口转发守护进程 `fuxi-logdump` |
| **Apple ID / App Store** | `FuxiAppleID.mm`, `fuxi-fpengine.mm`, `fuxi-absinthe-relay.m` | 注入库 `libFuxiAppleID.dylib`（激活/Keychain/Anisette/Mescal/Keybag/APS/RedwoodStore 桥接）、机内 Unicorn 引擎源码与 Mac Absinthe 签名中继 |

### 7.4 XNU 内核补丁 (`UniXNU-fuxi/patches/xnu/`，按 `series` 应用)

| 补丁文件 | 作用 |
| --- | --- |
| `fuxi-adhoc-appbundles.patch` | **App Store 第三方 App 核心补丁**：绕过 `/private/var/containers/Bundle/Application/` AMFI 拒签，补齐 `CS_VALID \| CS_SIGNED \| CS_PLATFORM_BINARY`、去 `CS_REQUIRE_LV`，并在 `CS_OPS_ENTITLEMENTS_BLOB` 补 `csblob_get_entitlements` 回退 |
| `fuxi-virtual-timebase-24m.patch` | **24 MHz 虚拟时间基准补丁**：将 SM8550 19.2 MHz 硬件计数映射为苹果原生 24 MHz，新版 `ShengAudio.driver` 与 `audiomxd` 必需 |
| `fuxi-appleid-compat-inject.patch` | 内核 `exec` 阶段向 9 个系统/商店进程注入 `/usr/lib/libFuxiAppleID.dylib` 并放行 AMFI dyld policy call 90 |
| `fuxi-audio-hal-mount.patch` | 将 `gpuaddon` 中 `audio/ShengAudio.driver` 叠加挂载到 `/System/Library/Audio/Plug-Ins/HAL/` |
| `fuxi-wifi-launchd-cache.patch`, `fuxi-wifi-association-event.patch`, `fuxi-bluetooth-runtime.patch` | 合并 `launchd.plist` 缓存、Wi-Fi 关联事件与蓝牙运行时支持 |
| `fuxi-adreno-sandbox.patch`, `fuxi-vmm-present-proc-filter.patch`, `fuxi-vt-kobj-grant.patch` | Adreno GPU 沙盒授权、VMM 显示进程过滤与 VideoToolbox 权限 |
| `fuxi-edge-prime-cpu.patch`, `fuxi-edge-matrix.patch`, `fuxi-amp-edge.patch`, `fuxi-cpu-idle.patch`, `armcpu-platform-sleep-hook.patch` | SM8550 3+4+1 大小核/Prime X3 调度、CPU idle 与休眠钩子 |
| `fuxi-source-storage.patch`, `fuxi-staged-apps-union.patch`, `fuxi-dataprotect-create.patch`, `fuxi-dyld-pager-source-release.patch` | UFS 根卷、内置 App union 挂载、无硬件 SEP 数据保护兼容与 `dyld` pager |
| `fuxi-8gib-bootstrap-tables.patch`, `fuxi-shared-region-size.patch`, `fuxi-jetsam-floor.patch`, `fuxi-jetsam-thread-wake-guard.patch`, `fuxi-ios27-bringup.patch`, `fuxi-qcom-usb-debug.patch`, `fuxi-watchdog-policy.patch`, `prelinked-corecrypto-start.patch` | 8 GiB 页表/Shared Region、Jetsam 保底、iOS 27 启动适配、USB 串口调试、Watchdog 策略与 CoreCrypto 启动 |

### 7.5 构建与固件脚本 (`UniXNU-fuxi/scripts/`)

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
