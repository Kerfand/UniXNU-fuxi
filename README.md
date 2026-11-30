# 小米 13（fuxi）

设备模板来自官方 UniXNU 的 `examples/device`，提交 `fdf81eaa832ce5c850d3c53c698407aa722a4653`。共享 SM8550 的版本固定在 `feeds.toml`。
系统输入为 iPhone 17 标准版（iPhone18,3 / V57AP），iOS 27.0.1（24A446）。编译基线为 XNU 12377.121.6，原厂缓存记录的是 XNU 13432.2.10~2。

在同级的 UniXNU 主仓库内运行以下命令。首次克隆主仓库时建立一次相对链接。

```sh
P=ios-27.0.1-24A446-v57ap
ln -s ../../../UniXNU-fuxi/os-profiles/$P profiles/os/$P
./unixnu defconfig fuxi_defconfig -D ../UniXNU-fuxi
./unixnu status --json -D ../UniXNU-fuxi
./unixnu ipsw info -D ../UniXNU-fuxi
```

设备的 DTS 与固件路径由本仓库管理。保持 `example = true`，直至补全板级内存、保留区与 UEFI。OS 配置中的 30 个候选 kext 已按原厂 fileset 名称筛选。内核接口、prelink、根卷和驱动仍需验证。补丁以主仓库 arm64e 和 24A446 OS 系列为起点。SM8550 及板级的 XNU 修改需要逐项适配这个公开源码版本。

[官方设备仓库指南](https://unixnu.com/porting/device-repository) · [OS 字段参考来源](https://github.com/akshaynexus/OneiOS/blob/143d4cdc7690b295a8edca07ea570e0071c0cbe1/kernel/unixnu/profiles/os/ios-27.0.1-24A446/profile.toml)
