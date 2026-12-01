# 小米 13（`fuxi`）

小米 13（`fuxi`，SM8550）的 UniXNU 格式 2（`schema_version = 2`）设备仓库。共享 SM8550 支持固定在 [feeds.toml](feeds.toml)，配套 UEFI 固件仓库为 `uefi-fuxi`。

- **目标系统输入**：iPhone 17 标准版（`iPhone18,3` / `V57AP`），iOS 27.0.1（`24A446`，`arm64e`），XNU 编译基线 `12377.121.6`。
- **当前状态**：早期 bring-up 阶段。已完成 UEFI 集成（`SimpleFbDxe` 1080×2400×32 + `UniXNU` + `DarwinBoot` + `FuxiPayloadRamDiskDxe`）与标准镜像打包流程，XNU 早期启动至 `IOFindBSDRoot`；PMGR / AMFI 匹配及存储、显示、触控、GPU、无线与音频等外设仍在适配中。完整记录见 [porting.toml](porting.toml)。

---

## 从零开始的完整步骤

### 1. 准备主机工具

- **Ubuntu 24.04 / WSL2**：
  ```bash
  sudo apt update
  sudo apt install -y git python3 make build-essential uuid-dev \
    clang-18 lld-18 llvm-18 device-tree-compiler mtools
  ```
- **macOS**：
  ```bash
  brew install dtc llvm lld cmake mtools blacktop/tap/ipsw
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

### 3. 解析配置与拉取依赖

```bash
cd ~/unixnu/UniXNU
./unixnu defconfig fuxi_defconfig -D ../UniXNU-fuxi
./unixnu fetch -D ../UniXNU-fuxi
./unixnu status --json -D ../UniXNU-fuxi
```

也可通过设备仓自带脚本只检查配置与 75 个内核补丁顺序（不触发构建）：

```bash
../UniXNU-fuxi/scripts/package.sh --check --no-deps
```

### 4. 获取或构建内核（`kernel.macho`）

`kernel.macho` 是 XNU 开源内核与 iPhone 17 (`24A446`) IPSW 原厂 kext 预链接后的产物，可通过以下任一方式获得：

- **方式 A：直接本机构建**（macOS 需 Xcode 26.6；Linux 需先执行 `sudo scripts/linux/setup-toolchain.py` 安装交叉工具链）：
  ```bash
  cd ~/unixnu/UniXNU
  ./unixnu ipsw fetch -D ../UniXNU-fuxi
  ./unixnu build kernel -D ../UniXNU-fuxi
  ```
  构建成功后会自动生成在 `out/fuxi/ios-27.0.1-24A446-v57ap/fuxi/kernel/kernel.macho`。
- **方式 B：复用已构建好的 `kernel.macho`**（例如来自 GitHub Actions 工作流产物），在第 6 步通过 `--kernel /path/to/kernel.macho` 传入即可。

### 5. 构建 UEFI 固件卷（`SILICIUM_UEFI.fd`）

`uefi-fuxi/Mu_Basecore` 保持干净，所需补丁由 `board.toml` 的 `[firmware] patches` 自动应用并在构建后还原：

```bash
cd ~/unixnu/UniXNU
# Linux 下指定 LLVM 18 工具链目录（macOS 可省略 CLANG_BIN）
CLANG_BIN=/usr/lib/llvm-18/bin ./unixnu build firmware \
  -D ../UniXNU-fuxi \
  --uefi ../uefi-fuxi \
  --edk2 ../uefi-fuxi/Mu_Basecore \
  --local-module refer:edk2=../uefi-fuxi/Mu_Basecore \
  --target DEBUG
```

产物位于 `../uefi-fuxi/Build/fuxiPkg/DEBUG_CLANGPDB/FV/SILICIUM_UEFI.fd`。

### 6. 构建 Payload 与打包启动镜像（`boot.img`）

`--unique-chip-id` 是用于生成 `IOPlatformUUID` 的 8–16 位十六进制设备种子（不保存在仓库中）。早期 bring-up 阶段可任选一个非零十六进制值（例如 `12345678`）；进入持久化 Data 阶段后请为同一台设备固定保存该值。

```bash
cd ~/unixnu/UniXNU

# 如果第 4 步已在本机产出 kernel.macho，可省略 --kernel 参数
./unixnu build payload \
  -D ../UniXNU-fuxi \
  --kernel /path/to/kernel.macho \
  --unique-chip-id 12345678

# 原生打包并往返校验 Android v4 boot.img
./unixnu bootimg \
  -D ../UniXNU-fuxi \
  --uefi ../uefi-fuxi \
  --target DEBUG
```

最终产物：
- `out/fuxi/ios-27.0.1-24A446-v57ap/fuxi/payload/payload.img`
- `out/fuxi/ios-27.0.1-24A446-v57ap/fuxi/boot/boot.img`（及校验清单 `boot.json`）

### 7. 临时上机启动（仅加载到 RAM）

手机解锁 Bootloader 并进入 Fastboot 模式后执行（不刷写任何分区，重启即回到原厂 Android）：

```bash
fastboot boot out/fuxi/ios-27.0.1-24A446-v57ap/fuxi/boot/boot.img
```

若在 WSL2 构建、Windows 侧执行 Fastboot，可在 Windows PowerShell 中直接启动 WSL 路径下的镜像：

```powershell
fastboot.exe boot \\wsl$\Ubuntu-24.04\home\<用户名>\unixnu\UniXNU\out\fuxi\ios-27.0.1-24A446-v57ap\fuxi\boot\boot.img
```

---

## 参考文档

- [UniXNU 官方设备仓库指南](https://unixnu.com/zh/porting/device-repository)
- [UniXNU 构建与启动](https://unixnu.com/zh/building)
- [UniXNU 移植步骤](https://unixnu.com/zh/porting/steps)
- [UniXNU 移植记录规范](https://unixnu.com/zh/porting/records)
- [OS 字段参考来源](https://github.com/akshaynexus/OneiOS/blob/143d4cdc7690b295a8edca07ea570e0071c0cbe1/kernel/unixnu/profiles/os/ios-27.0.1-24A446/profile.toml)
