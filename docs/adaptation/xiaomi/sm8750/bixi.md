# Xiaomi MIX Flip 2（`xiaomi-bixi` / SM8750）适配记录

[返回小米适配情况](../status.md) | [小米厂商通用参考](../../xiaomi.md) | [新设备适配完整指南](../../new-device-guide.md) | [返回 README](../../../../README.md)

## 设备与固件基线

- 设备档案：`config/devices/sm8750/xiaomi-bixi.json`
- 机型 / 代号 / 型号：Xiaomi MIX Flip 2 / `bixi` / 内部代号 `O8` / 型号 `2505APX7BC`、`2505APX7BG`
- SoC / 平台包：SM8750 / `PakalaPkg`
- 锁定原厂固件基线：HyperOS 4 `OS4.0.4.0.XOHCNXM`（Android 17）
- 基线哈希：`uefi.elf`（`83649998...`）、`vendor_boot.img`（`42fd4205...`）、Android DTB（`a479b122...`）

## 已实现功能

- 展开内屏 `1224x2912` LTPO CMD 模式屏幕适配（原厂 `Panel_O8_42_02_0a_prim_ltpo_dsc_cmd.xml` 与外屏 `Panel_O8_42_02_0a_sec_dsc_cmd.xml`，顶部居中挖孔安全区 `PcdPablTopSafeAreaPx = 120`）
- 开源 `AndromedaPkg/Driver/FontDxe/FontDxe.inf`
- 36 字节开源 `ACPI/DSDT.aml` 头部桩与 72 字节空 Linux FDT 占位桩
- `HWFence Shmem` 内存隔离（与同平台 `haotian` / `dada` 一致）
- 针对 `OS4.0.4.0.XOHCNXM` 独立定位的 8 个 Post-ABL DXE 补丁（含 `EXFG` 只读 I2C 外置电量计与 `PmicDxe` 跳板）
- `OemPlatformLibXiaomi` 厂商扩展（HyperOS 4 `InjectMiProductMountEntries` 热补丁与 `Vol Up + Vol Down` 快捷键）
- 省略 `GlinkDxe` 与 `QRKSDxe`
- 零空洞 `xbmeta_a` / `qvmfw_a` / `qvmfw_b` 布局与 `pabl_ota_bridge` 零配置自动识别
- 静态 `no_avb_vbh` 兜底（4 分区原厂链 `18496` 字节，`digest_sha256` 为 `7a772d96fee3ab51ee8278fb94a00ddc98c310bc28c7a360b2e7efd2ab8c5b4a`）
- BootImg v4 输出（`uefi_bixi_nosb_v4.img`）

## 运行环境与注意事项

- `OS4.0.4.0.XOHCNXM` 自带 `abl.img` 已移除 `LoadImageNoAuth` 路径；启动 `NO_AVB` 需配对官方签名 `OS3.0.6.0.WOHCNXM` `abl.img`（SHA-256 `711de955b0444b5a8d4b220f0eb1b4b25712f4c9ea81f39a66949d0ee91e99ec`，保留 `LoadImageNoAuthWrapper`，MBN v7 元数据与 ARB 版本与 `OS4.0.4.0` 一致，无需替换 `xbl`）。
- 引导进入 PABL-FB 菜单时需展开内屏显示 `1224x2912` 画面；国行设备（`hwc=CN`）在 `Locked + NO_AVB` 冷启动时旧版 `abl` 会触发约 1 秒的 `CheckSwRom` 双跳并由 PABL-FB 的 `ClearXiaomiVersionMismatchBcb()` 自动清理，锁态下须保持原厂 `kernel_size=0` Recovery，冷启按住 `Vol Up + Vol Down` 进入菜单时需持续按住跨过首次重跳。

## Post-ABL DXE 补丁偏移（共 8 个驱动）

- `ClockDxe.efi`（`@0x040E4 -> 13000014`）：跳过 `Clock_DriverInit` 末尾的 SM8750 CESTA 重初始化循环。
- `SPMIDxe.efi`（`@0x0157C -> 00008052c0035fd6`、`@0x02DC0 -> 00008052c0035fd6`）：拦截 SPMI 写路径并跳过 Post-ABL 二次初始化。
- `QcomWDogDxe.efi`（`@0x02450 -> 00008052c0035fd6`）：跳过二次看门狗初始化。
- `UFSDxe.efi`（`@0x0AFA8 -> 210080d2fe050094`、`@0x12050 -> e00313aa0100805254fcff9703000014`、`@0x1BCCC -> 00008052c0035fd6`）：保留 ABL 初始化的 UFS 控制器状态并跳过二次 IOMMU / UFS 初始化。
- `UsbConfigDxe.efi`（`@0x03FE4 -> 6e000014`、`@0x04BF8 -> 09000014`）：跳过二次 USB IOMMU 绑定并在 `ExitBootServices` 时保留 USB0 控制器状态。
- `EXFG.efi`（`@0x0182C -> 0b000014`）：跳过电荷泵 I2C 写初始化，仅保留只读 I2C 遥测。
- `PmicDxe.efi`（`@0x15DB8 -> 00008052c0035fd6`、`@0x1F9E0 -> 00008052c0035fd6`、`@0x17398` 176 字节 AArch64 跳板）：跳板将 `pm_chg_get_vbatt` 重定向至只读 `EXFG` 协议的 `EFI_GetOneVbat`，绑定 `gBS`（`0x3CC18`）、`gEfiExFgProtocolGuid`（`0x35268`）与 `.data` 缓存槽位（`0x40FE8`）。
- `QcomChargerDxeLA.efi`（`@0x0DEB8 -> e0031faa`、`@0x0DEC0 -> 22038052`）：跳过 `BATT_THERM` ADC 查询并固定返回 `25` °C。
- 全部 8 个驱动补丁区间已核实无 `.reloc` 重定位冲突。

## 实机验证状态

- `abl` 替换、`NO_AVB` 路径、展开内屏显示、`EXFG` 实时电压读取、`logfs` 与 `Super Partition` 健康检查均已实机验证通过。
- `noavb-orange` 免清数据切换、尾随内核模式下的 TWRP 与原厂 Recovery 引导、`pabl_ota_bridge` 部署与 VBH 锁定均已验证通过。
- 真实回锁（`RPMB locked` + `noavb-green`）已实机验证通过。
- 待细测：跨版本官方系统 OTA 在线升级长期稳定性，以及合盖外屏态下的引导交互细节。

## 构建与校验

```powershell
python scripts\extract_dxe.py --device sm8750/xiaomi-bixi --firmware <path_to_bixi_images_OS4.0.4.0.XOHCNXM.tgz> --skip-if-cached
```

```bash
bash scripts/build.sh --target sm8750/xiaomi-bixi
```

```powershell
python scripts\verify_rebuilt_images.py --device-spec sm8750/xiaomi-bixi
```
