# UniXNU Xiaomi 13 (`fuxi`) iOS 27.0.1 交接文档

> 更新时间：2026-12-08（截至 Round 142 — Apple ID / iCloud 真机登录已打通 ✅）  
> 工作目录：`/Users/kerfand/UniXNU-Fuxi-iOS27`

---

## 1. 设备与系统信息

- **目标机型**：Xiaomi 13 (`fuxi`, Qualcomm SM8550)
- **目标系统**：iOS 27.0.1 (`24A446`, `V57AP`, `iPhone18,3`, `arm64e`)
- **Fastboot 序列号**：`92442d3d`
- **USB 调试串口**（开启 `qcom-usb-debug=1` 时）：`/dev/cu.usbmodem*`（常见 `/dev/cu.usbmodem14901`）
- **关键目录**：
  - 设备仓库：`/Users/kerfand/UniXNU-Fuxi-iOS27/UniXNU-fuxi`
  - 主仓库：`/Users/kerfand/UniXNU-Fuxi-iOS27/UniXNU`
  - 备份目录：`/Users/kerfand/UniXNU-Fuxi-iOS27/backup/roundN/`（已涵盖至 `round136`）
  - 镜像目录：`/Users/kerfand/UniXNU-Fuxi-iOS27/images/`
  - 临时与构建产物：`/Users/kerfand/UniXNU-Fuxi-iOS27/work/`
  - Apple FairPlay / CoreADI ELF 引擎库：`/Users/kerfand/UniXNU-Fuxi-iOS27/work/fp-engines/`（从 `/Users/kerfand/Downloads/Apple Music_7.0.3.apks` 的 `split_config.arm64_v8a.apk` 提取：`libCoreADI.so`、`libstoreapi.so`、`libCoreFP.so`）

---

## 2. 铁律与约束（务必遵守）

1. **严禁刷写任何分区**：只能使用 `fastboot boot images/boot-ios27-roundN.img` 临时引导，绝对禁止 `fastboot flash`。
2. **`kernel_args` 长度限制**：`UniXNU-fuxi/board.toml` 中的 `kernel_args` 拼接后必须严格 **< 1000 字节**。
3. **TrustCache 模块数与版本限制**：
   - `kernel.macho.trustcache`（`owner-trust-*.bundle`）必须保持 **≤ 7 个模块**。
   - 每个模块必须为 **TrustCache `ver=2`**（24 字节头 + 24 字节/条目，尾部 4 字节 `02 00 00 00`），否则 UEFI `DarwinBoot` 会拒绝引导内核。
   - 新增 CDHash 时，必须合并进第 7 个模块（`mod 6`）并按字典序排序，**不要追加第 8 个模块**。
4. **修改前必须备份**：每次修改源码前先备份到 `backup/roundN/`。
5. **Write-Combine 内存访问**：在 XNU arm64 内核中，对 `kIOMapWriteCombineCache` 映射的内存禁止直接调用 `memset`（触发 `DC ZVA` 对齐异常）和 ≥ 16 字节 `memcpy`，必须用 `volatile` 循环逐字节/逐字读写。
6. **无需重复重编内核**：Round 127 已将 `fuxi-appleid-compat-inject.patch` 编入当前内核（`sha256 cf62fe7cc2f2776aa33c23b876e37432301b9b34c4f5e928c13c3a1a4ffd6d0a`），后续迭代 `libFuxiAppleID.dylib`、`fuxi-fpengine`、`fuxi-logdump` 均只需重编用户态 + 重打包 `gpuaddon` / `trustcache` / `boot.img`（约 10 秒一轮）。
7. **`NGPUADD2` 头字段校验**：手动重打包 `gpuaddon` (`NGPUADD2`) 时，第 4 个字段 `u64 total_bytes`（偏移 `16`）必须等于**整个 `.bin` 文件的实际字节长度**（不是未压缩字节和），否则 UEFI `DarwinBoot` 会拒绝引导内核。

---

## 3. 当前可用镜像一览

| 镜像文件 | 模式 | 状态 | 说明 |
| --- | --- | --- | --- |
| `images/boot-ios27-round115.img` | 串口调试 (`qcom-usb-debug=1`) | **稳定基线** | 纯净基线（84 文件 `gpuaddon`，无 `fuxi-logdump`，用作 `repack-bootimg-v4-payload.py --boot` 模板） |
| `images/boot-ios27-round112.img` | Apple USB (`usb=1`) | **稳定日常** | 适合连接电脑 USB / 日常使用 |
| `images/boot-ios27-round118.img` | 串口调试 (`qcom-usb-debug=1`) | **稳定可开机** | 加入 `DigitalMic` HAL 设备，待实测麦克风 |
| `images/boot-ios27-round134.img` | 串口调试 (`qcom-usb-debug=1`) | **里程碑验证** | 首次在 iOS 27 真机上跑通机内 Unicorn `CoreADI`（严格 W^X `mprotect` + `arm64` 无 PAC），`ADIProvisioningStart/End -> 0`，监听 `127.0.0.1:6969/anisette`（内存仅 6 MB） |
| `images/boot-ios27-round142.img` | 串口调试 (`qcom-usb-debug=1`) | **✅ Apple ID / iCloud 登录成功** | 接入 Mac 局域网 Absinthe 签名中继 (`fuxi-absinthe-relay.m`, `192.168.1.25:16969`)，原生 `/setup/signin/v2/login` 返回 **`HTTP 200` (33,511 bytes)**，已在小米 13 iOS 27.0.1 真机「设置」中成功登录 Apple ID / iCloud 并写入 Keychain！ |
| `images/boot-ios27-round142-appleusb.img` | Apple USB (`usb=1`) | **✅ 最新日常版（支持爱思助手）** | 在 `round142` 基础上切为 `usb=1`（支持连接爱思助手 / Finder / iTunes，`args` 986 字节），移除高占用 `fuxi-logdump` 并重签 `launchd.plist` 与 7 模块 `ver=2` TrustCache，保留 Apple ID 兼容层、ADT 序列号与 `fuxi-fpengine`（`sha256 0bb784f5...`） |

---

## 4. 所有编译方式与指令

### 4.1 初始化构建环境（每次新终端必做）

```bash
cd /Users/kerfand/UniXNU-Fuxi-iOS27
. ./env.sh
```

### 4.2 编译并预链接 iOS 27 内核（仅修改内核/驱动/XNU 补丁时需要）

- 内核 Apple ID 兼容注入补丁：`UniXNU-fuxi/patches/xnu/fuxi-appleid-compat-inject.patch`（已追加至 `UniXNU-fuxi/patches/xnu/series`）
  - 使用空闲 `p_lflag` 位 `FUXI_P_LCOMPAT = 0x02000000`
  - 在 `exec` 阶段向 `mobileactivationd`、`akd`、`accountsd`、`appleaccountd`、`appstored`、`itunesstored`、`amsaccountsd`、`Preferences`、`AppStore` 自动注入 `DYLD_INSERT_LIBRARIES=/usr/lib/libFuxiAppleID.dylib`（可通过 boot-arg `fuxi-no-appleid-fix=1` 临时关闭）
  - 在 `__mac_syscall` 中对 `FUXI_P_LCOMPAT` 进程放行 AMFI dyld policy call 90（`flags |= (1<<0)|(1<<1)|(1<<6)`）

```bash
cd /Users/kerfand/UniXNU-Fuxi-iOS27 && . ./env.sh
python3 UniXNU/unixnu kernel --config UniXNU/unixnu.local.toml -D UniXNU-fuxi -j 8
# 产物：UniXNU/out/fuxi/ios-27.0.1-24A446-v57ap/fuxi/kernel/kernel.macho
```

### 4.3 交叉编译 Unicorn Engine v2.1.1（iOS `arm64` 非 PAC + 严格 W^X `mprotect`）

- 源码目录：`work/unicorn-src`
- 关键适配（已打入源码，原文件备份在 `backup/round131/`）：
  1. `work/unicorn-src/qemu/include/qemu/osdep.h`：iOS 上 `MAP_JIT` 会返回 `EINVAL (22)`，不启用 `USE_MAP_JIT` 也不启用 `HAVE_SPRR`（高通 SM8550 无 Apple SPRR）。
  2. `work/unicorn-src/qemu/accel/tcg/translate-all.c`：
     - `DEFAULT_CODE_GEN_BUFFER_SIZE_1` 限制为 `32 * MiB`
     - `alloc_code_gen_buffer` 用 `mmap(PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS)` 分配
     - `tb_exec_change` 用 `mprotect(RW ↔ RX)` 实现严格 W^X（配合 `dynamic-codesigning` entitlement）
     - `tb_gen_code` 中无条件调用 `tb_exec_unlock(cpu->uc)`（修复原版仅在 `HAVE_PTHREAD_JIT_PROTECT` 下解锁导致的 `SIGBUS`）
  3. `work/unicorn-src/qemu/accel/tcg/cpu-exec.c`：`tb_find` 调用 `tb_add_jump` 前调用 `tb_exec_unlock(cpu->uc)`。
  4. `work/unicorn-ios-build/config-host.h`：`HOST_AARCH64 1`。
  5. **必须编译为标准 `arm64`（不能是 `arm64e`）**，避免 Clang 对 Unicorn JIT 函数指针生成 `BLRAAZ` PAC 校验指令导致 `SIGBUS`。
- 编译器包装脚本：`work/ios-arm64-clang`（剔除 `-m64`/`-mcx16`/`-arch`，强制 `-target arm64-apple-ios17.0`）

```bash
cd /Users/kerfand/UniXNU-Fuxi-iOS27 && . ./env.sh
export IOS_SDK="$(xcrun --sdk iphoneos --show-sdk-path)"

# 增量或全量重编（全量重编先加 ninja -C work/unicorn-ios-build -t clean）
ninja -C work/unicorn-ios-build -j8

# 合并为单个静态库 libunicorn_all.a（验证 lipo -info 为 arm64）
libtool -static -o work/unicorn-ios-build/libunicorn_all.a \
  work/unicorn-ios-build/libunicorn-static.a \
  work/unicorn-ios-build/libunicorn-common.a \
  work/unicorn-ios-build/libaarch64-softmmu.a \
  work/unicorn-ios-build/libx86_64-softmmu.a
lipo -info work/unicorn-ios-build/libunicorn_all.a
```

### 4.4 编译机内 Unicorn CoreADI/CoreFP 守护进程 (`fuxi-fpengine`)

源码：`UniXNU-fuxi/package/fuxi-fpengine.mm`（运行 `libCoreADI.so` + `libstoreapi.so`，并预留 `libCoreFP.so`，提供 `http://127.0.0.1:6969/anisette`）

```bash
cd /Users/kerfand/UniXNU-Fuxi-iOS27 && . ./env.sh
SDK="$(xcrun --sdk iphoneos --show-sdk-path)"

# 1. 编译标准 arm64（无 PAC）可执行文件
xcrun clang++ -target arm64-apple-ios17.0 -isysroot "$SDK" \
  -std=c++17 -O2 -g0 -fobjc-arc \
  -I work/unicorn-src/include \
  UniXNU-fuxi/package/fuxi-fpengine.mm \
  work/unicorn-ios-build/libunicorn_all.a \
  -framework Foundation -lpthread \
  -o work/fuxi-fpengine
chmod 755 work/fuxi-fpengine

# 2. 签名并附加 dynamic-codesigning 等权限（严格 W^X mprotect 必需）
cat > work/fpengine-ent.plist <<'EOF'
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0"><dict>
  <key>com.apple.private.security.no-container</key><true/>
  <key>dynamic-codesigning</key><true/>
  <key>com.apple.security.cs.allow-jit</key><true/>
  <key>com.apple.security.cs.allow-unsigned-executable-memory</key><true/>
</dict></plist>
EOF
codesign --force --sign - --pagesize 4096 \
  --identifier org.unixnu.fuxi.fpengine \
  --entitlements work/fpengine-ent.plist \
  work/fuxi-fpengine
```

**macOS 宿主机快速联调（无需重启手机，直接实测 GSA Provisioning 与 `X-Apple-I-MD` 生成）：**

```bash
cd /Users/kerfand/UniXNU-Fuxi-iOS27 && . ./env.sh
clang++ -std=c++17 -O2 -fobjc-arc \
  -I work/unicorn-src/include \
  UniXNU-fuxi/package/fuxi-fpengine.mm \
  work/unicorn-host-build/libunicorn_host.a \
  -framework Foundation -lpthread \
  -o work/fuxi-fpengine-host
./work/fuxi-fpengine-host --lib-dir work/fp-engines --adi-dir /tmp/fuxi-adi-test --test
```

### 4.5 编译 Apple ID 兼容注入库 (`libFuxiAppleID.dylib`)

源码：`UniXNU-fuxi/package/FuxiAppleID.mm`  
（注意必须加 `-Wl,-not_for_dyld_shared_cache`，否则 `DYLD_INTERPOSE` 会链接报错）

```bash
cd /Users/kerfand/UniXNU-Fuxi-iOS27 && . ./env.sh
SDK="$(xcrun --sdk iphoneos --show-sdk-path)"

cat > work/libMobileGestalt.tbd <<'EOF'
--- !tapi-tbd
tbd-version:     4
targets:         [ arm64-ios, arm64e-ios ]
install-name:    '/usr/lib/libMobileGestalt.dylib'
exports:
  - targets:         [ arm64-ios, arm64e-ios ]
    symbols:         [ _MGCopyAnswer ]
...
EOF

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

### 4.6 编译音频 HAL 插件 (`ShengAudio.driver`)

源码：`work/ref/sheng-main/hal/ShengAudioPlugIn.c`

```bash
cd /Users/kerfand/UniXNU-Fuxi-iOS27 && . ./env.sh
python3 work/ref/sheng-main/scripts/build-sheng-audio-hal.py work/audio-hal arm64e-apple-ios27.0
cat work/audio-hal/trust.json
```

---

## 5. 所有打包方式与指令

### 5.1 打包路径映射（`gpuaddon` 内目录 → 设备端挂载路径）

| `gpuaddon` 内目录 | 设备端路径 | 用途 |
| --- | --- | --- |
| `wifi-bin/` | `/usr/libexec/` | 放置 `fuxi-fpengine`、`fuxi-logdump`、`wpa_supplicant` 等守护进程 |
| `bluetooth-lib/` | `/usr/lib/` | 放置 `libFuxiAppleID.dylib` |
| `fp-engines/` | `/private/var/ngpu/fp-engines/` | 放置 `libCoreADI.so`、`libstoreapi.so`、`libCoreFP.so` |
| `daemons/` | `/private/var/ngpu/daemons/` | LaunchDaemon `.plist` 源定义 |
| `xpc/` | `/System/Library/xpc/` | 合并并签名后的 `launchd.plist` + `launchd.plist.sig` |
| `audio/` | `/private/var/ngpu/audio/` | `ShengAudio.driver` |

### 5.2 一键更新 `libFuxiAppleID.dylib` / `fuxi-fpengine` 并重打包 `boot-ios27-roundN.img`

以下是 Round 135/136 验证通过的标准一键脚本（假设已编好并签名 `stage/bluetooth-lib/libFuxiAppleID.dylib` 或 `stage/wifi-bin/fuxi-fpengine`）：

```bash
cd /Users/kerfand/UniXNU-Fuxi-iOS27 && . ./env.sh
python3 - <<'PY'
import importlib.util, struct, subprocess, sys, uuid
from pathlib import Path

base = Path('/Users/kerfand/UniXNU-Fuxi-iOS27')
scripts = base / 'UniXNU/scripts'
sys.path.insert(0, str(scripts))
spec = importlib.util.spec_from_file_location('runtime', scripts / 'build-boot-runtime.py')
runtime = importlib.util.module_from_spec(spec)
spec.loader.exec_module(runtime)

# 1. 计算新二进制的 CDHash（示例：只改了 libFuxiAppleID.dylib）
stage = base / 'work/r137-stage'   # 自行准备好 stage/bluetooth-lib/libFuxiAppleID.dylib 等目录
new_hashes = [
    runtime.verified_cdhash(stage / 'bluetooth-lib/libFuxiAppleID.dylib'),
    # 如更新了 fuxi-fpengine，同时加入：
    # runtime.verified_cdhash(stage / 'wifi-bin/fuxi-fpengine'),
]

# 2. 增量写入 gpuaddon（NGPUADD2 格式）
subprocess.run([
    sys.executable, str(scripts / 'addon-add-dir.py'),
    str(base / 'work/gpuaddon-r136.bin'),
    str(base / 'work/gpuaddon-r137.bin'),
    'bluetooth-lib', str(stage / 'bluetooth-lib'),
    # 如更新了 fuxi-fpengine，追加：'wifi-bin', str(stage / 'wifi-bin'),
], check=True)

# 3. 合并新 CDHash 到 TrustCache mod 6（严格保持 7 模块 ver=2）
data = (base / 'work/owner-trust-r136.bundle').read_bytes()
cnt = struct.unpack_from('<I', data)[0]
starts = list(struct.unpack_from(f'<{cnt}I', data, 4)) + [len(data)]
modules = [data[starts[i]:starts[i + 1]] for i in range(cnt)]
assert cnt == 7
last = modules[6]
ver, ident, n = struct.unpack_from('<I16sI', last, 0)
assert ver == 2
entries = {last[24 + i*24 : 24 + i*24 + 20]: last[24 + i*24 + 20 : 24 + (i+1)*24] for i in range(n)}
for h in new_hashes:
    hb = bytes.fromhex(h)
    assert len(hb) == 20
    entries[hb] = bytes([2, 0, 0, 0])
sorted_keys = sorted(entries.keys())
new_ident = uuid.uuid5(uuid.NAMESPACE_URL, 'org.unixnu.owner:' + ''.join(k.hex() for k in sorted_keys)).bytes
modules[6] = struct.pack('<I16sI', 2, new_ident, len(sorted_keys)) + b''.join(k + entries[k] for k in sorted_keys)
cursor, offsets = 4 + 4 * len(modules), []
for m in modules:
    offsets.append(cursor)
    cursor += len(m)
out_tc = base / 'work/owner-trust-r137.bundle'
out_tc.write_bytes(struct.pack(f'<{len(modules) + 1}I', len(modules), *offsets) + b''.join(modules))
print(f'Wrote {out_tc}: {len(modules)} modules, mod6={len(sorted_keys)} entries (ver=2)')
PY

# 4. 拷贝进 payload stage 并用 repack-bootimg-v4-payload.py 封装校验
STAGE="UniXNU/out/fuxi/ios-27.0.1-24A446-v57ap/fuxi/payload/stage"
cp work/gpuaddon-r137.bin "$STAGE/EFI/UniXNU/Payloads/kernel.macho.gpuaddon"
cp work/owner-trust-r137.bundle "$STAGE/EFI/UniXNU/Payloads/kernel.macho.trustcache"
# 如更新了内核或 ADT：
# cp UniXNU/out/fuxi/ios-27.0.1-24A446-v57ap/fuxi/kernel/kernel.macho "$STAGE/EFI/UniXNU/Payloads/kernel.macho"
# cp work/kernel.macho.adt.r127 "$STAGE/EFI/UniXNU/Payloads/kernel.macho.adt"

python3 repack-bootimg-v4-payload.py \
  --boot images/boot-ios27-round115.img \
  --stage "$STAGE" \
  --output images/boot-ios27-round137.img
```

### 5.3 新增/修改 LaunchDaemon 时合并 `xpc/launchd.plist` 的注意事项

`runtime.merge_launchd_cache()` 若检测到 `launchd.plist` 里已存在 `org.unixnu.*` 会报 `OS launchd cache already owns ...` 错，必须先剔除旧的 `org.unixnu.*` 条目再重新合并与签名，并把 `report['cdhash']` 一并合并进 TrustCache `mod 6`：

```python
lp = plistlib.loads(old_launchd_bytes)
for section in lp.values():
    if isinstance(section, dict):
        for k in list(section.keys()):
            if 'org.unixnu.' in k:
                del section[k]
clean_launchd.write_bytes(plistlib.dumps(lp, fmt=plistlib.FMT_BINARY))
report = runtime.merge_launchd_cache(clean_launchd, stage / 'daemons', stage / 'xpc/launchd.plist')
report.update(runtime.sign_launchd_cache(stage / 'xpc/launchd.plist'))
launchd_hash = report['cdhash']
```

### 5.4 切换串口调试版 (`qcom-usb-debug=1`) 与 Apple USB 爱思助手版 (`usb=1`)

只需将 `EFI/UniXNU/unixnu.toml` 中两条 `args = "..."` 里的 `qcom-usb-debug=1` 替换为 `usb=1`（替换后长度 986 字节 `< 1000`），再执行 `repack-bootimg-v4-payload.py` 即可生成可连接爱思助手 / Finder / iTunes 的镜像；日常版建议同时从 `gpuaddon` 移除 `wifi-bin/fuxi-logdump` 与 `daemons/org.unixnu.fuxi.logdump.plist` 并重新签名 `xpc/launchd.plist`（合并新 `cdhash` 到 TrustCache `mod 6`）。

### 5.5 Fastboot 临时引导与串口抓日志

```bash
cd /Users/kerfand/UniXNU-Fuxi-iOS27 && . ./env.sh
fastboot devices
fastboot boot images/boot-ios27-round136.img   # 严禁 fastboot flash
```

串口实时抓日志（后台持续写入文件，自动等待 `/dev/cu.usbmodem*` 出现）：

```bash
python3 -u -c '
import glob, os, sys, time
out = open("/Users/kerfand/UniXNU-Fuxi-iOS27/work/round136-boot.log", "wb")
dev = None
for _ in range(120):
    cands = sorted(glob.glob("/dev/cu.usbmodem*"))
    if cands: dev = cands[0]; break
    time.sleep(0.5)
fd = os.open(dev, os.O_RDONLY)
while True:
    chunk = os.read(fd, 4096)
    if chunk: out.write(chunk); out.flush()
    else: time.sleep(0.05)
'
```

---

## 6. 已修复并验证的功能

### 6.1 硬件与底层系统

| 功能模块 | 状态 | 关键实现 / 备注 |
| --- | --- | --- |
| **显示与 120Hz 高刷** | ✅ 正常 | DPU direct scanout (`dpu-direct active`, flush-only, 零 CPU 拷贝, `vsync=120`, `vsync-fixed=1`, `ca-triple-buffer=1`) |
| **屏幕亮度调节** | ✅ 正常 | `FuxiBacklight.cpp` + `stage5a` `NativeAdrenoMetal.bundle` / `libvulkan_freedreno.dylib` |
| **触控与实体按键** | ✅ 正常 | `FuxiTouchProbe.cpp` + `FuxiHidButtons.cpp` (`IOHIDEventService` 电源/音量键) |
| **线性马达震动 (Haptics)** | ✅ 正常 | `PM8550B` SPMI HV-Haptics (`3600 mV`) + `ShengAudio.driver` `Actuator` 设备 |
| **扬声器音频播放** | ✅ 正常 | `AudioProbe.cpp` (`CS35L41` 双功放 + ADSP `audiopd`) + `board.toml` `VirtualAudio` 4 处 `text-fixup` |
| **Wi-Fi & 蓝牙** | ✅ 正常 | `Ath12kWifi` (`wifi=5`) + `BluetoothProbe.cpp` (`bluetooth=1`) |
| **电池与快充认证** | ✅ 正常 | `ShengBattery.cpp` + `ShengChargeAuth.c` (PD/PPS/MiPPS SVID `0x2717`) |
| **CPU 调度 / 温控 / GPU 优化** | ✅ 正常 | SM8550 3+4+1 Prime X3 调度、GPU 渲染线程绑核 CPU 7、2-stage Gold WFI parking、LMh 温控 |

### 6.2 Apple ID / FairPlay / 机内 Unicorn 引擎（Round 126–136 已验证部分）

| 子模块 | 状态 | 验证证据 |
| --- | --- | --- |
| **内核级多进程 dylib 注入** | ✅ 正常 | `fuxi-appleid-compat-inject.patch` 稳定注入 9 个目标守护进程/App，AMFI 零拦截 |
| **ADT 序列号 / MLB 注入** | ✅ 正常 | `work/kernel.macho.adt.r127` 注入 `SerialNumber=C02FX24A4460`、`MLBSerialNumber=C02244600QXFUXI17`，`FXLOG mg` 实机验证生效 |
| **激活兼容 (`mobileactivationd`)** | ✅ 正常 | `MGCopyAnswer` interpose + `-[DeviceType should_hactivate] -> YES` |
| **软件 Keychain 降级** | ✅ 正常 | `SecItemAdd`/`SecItemUpdate` + `ACDKeychain`/`ACDKeychainManager` 去除硬件 SEP `kSecAttrAccessControl`、`akpu -> cku`；GSA + 2FA + `PersistGrandslamTokens Error=0` 已通过 |
| **AMS Bag / FairPlay UA 对齐** | ✅ 正常 | `ISAMSBagShim` 冻结 `absinthe-requests`（消除 `AMSErrorDomain 204`），`AMSUserAgent _iOSComponentFairPlayDeviceType -> nil` |
| **Absinthe 阻断绕过** | ✅ 正常 | `AAAbsintheSigner signatureForData:completion:` 绕过，消除 `AAAbsintheError=-42052`（“无法联系服务器”） |
| **机内 Unicorn ARM64 引擎 (`fuxi-fpengine`)** | ✅ 正常 | 严格 W^X `mprotect(RW↔RX)` + `arm64`（无 PAC）在 iOS 27 真机稳定运行，仅占 **6 MB 内存**，零崩溃 |
| **机内 `CoreADI` 真机实时 Provisioning** | ✅ 正常 | `libCoreADI.so` + `libstoreapi.so` 在手机上向苹果 GSA 完成 `ADIProvisioningStart -> 0`、`ADIProvisioningEnd -> 0`，状态持久化在 `/private/var/db/fuxi-adi`，实时签发真实 `X-Apple-I-MD` / `X-Apple-I-MD-M` / `X-Apple-I-MD-RINFO` |
| **Apple ID / iCloud 真机登录 (`setup.icloud.com`)** | ✅ **已登录成功** | Round 142 通过 `fuxi-absinthe-relay.m`（Mac `x86_64` 软件 `AAAbsintheSigner` 中继）补齐真实 `X-Apple-ActionSignature`（1221 字节）+ 剥离 `x-apple-baa-*`，原生 `/setup/signin/v2/login` 返回 **`HTTP 200` (33,511 bytes)**，账号与 Push Token 持久化进 `accountsd` + Keychain，真机「设置」已显示登录成功 |

---

## 7. 未修复 / 进行中的功能

### 7.1 Apple ID / iCloud 离线机内化与 CDP 优化（已完成首次登录，后续体验优化）
- **当前进展（Round 142 已成功登录 ✅）**：
  - 首次登录时配合局域网 Mac 运行 `package/fuxi-absinthe-relay.m`（监听 `16969` 端口），真机已成功登录 Apple ID / iCloud 并持久化到 Keychain。
  - 登录后的 iCloud 端到端加密（CDP / Octagon 恢复，“输入 Mac 密码”转圈）因无硬件 SEP 密钥对生成会卡住，直接取消/重开「设置」即可正常使用已登录的 Apple ID。
- **后续优化**：
  1. 将 Mac `x86_64` 纯软件 Absinthe 签名（`CoreFP_x86_64` / `absd`）移植进机内 Unicorn `fuxi-fpengine`，实现完全脱离 Mac 中继的纯机内首次登录。
  2. 为日常镜像移除 `fuxi-logdump`（降低后台 CPU 占用），保留 `fuxi-fpengine` + `libFuxiAppleID.dylib`。

### 7.2 麦克风（硬件已通，应用层待实测）
- `AudioProbe.cpp` 已切至小米 13 的 WCD9385 `AMIC1 / ADC1 / Micbias 1`（`stage 9`, `ready=1`），`round118` 已加入 `"DigitalMic"` HAL 设备，待实测语音备忘录 / Safari 麦克风并验证 `AMIC1` vs `AMIC3` 人声振幅。

### 7.3 传感器（自动旋转 / 自动亮度 / 指南针）
- 源码改动保存在 `backup/round125/`（已修复 WC 内存 `zeroWc`/`copyWc` 崩溃）。
- 待办：解压 `work/sensors-stage/` 中 12 个 EROFS LZ4 压缩的 `odm/config/*.json` → 验证 `sensorspd` 发布 QRTR `0x190` (`SNS_CLIENT_SVC`) → 订阅 QMI 数据流并编写 `FuxiHidSensors` (`IOHIDEventService`)。

### 7.4 文件 App (`com.apple.DocumentsApp`) 闪退
- 原因：`DesktopServicesPriv` 的 `TNode::GetNodeFromPath` 在 `-apfs_shared_datavolume` 启动参数下找不到统一 APFS Volume Group 根路径，返回 `NULL` 导致 `SIGSEGV`。

### 7.5 NativeMetal (`NativeAdrenoMetalV2`)
- 实验归档于 `work/native-metal-ios27/`；上游 `air-to-nir` 暂不支持 iOS 27 `QuartzCore` 的 Apple TBDR `imageblock` 着色器，当前继续使用 `stage5a` `m2v`。
