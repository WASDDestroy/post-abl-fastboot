# Redmi K90（`xiaomi-annibale` / SM8750）适配记录

[返回小米适配情况](../status.md) | [小米厂商通用参考](../../xiaomi.md) | [新设备适配完整指南](../../new-device-guide.md) | [返回 README](../../../../README.md)

## 设备与固件基线

- 设备档案：`config/devices/sm8750/xiaomi-annibale.json`
- 机型 / 代号 / 型号：Redmi K90 / `annibale` / 内部代号 `P11` / 型号 `2510DRK44C`
- SoC / 平台包：SM8750 / `PakalaPkg`
- 锁定原厂固件基线：HyperOS `OS4.0.7.0.XPKCNXM`（Android 17，设备所有者 A 槽只读提取）

## 已实现功能

- PABL-FB 菜单正常启动
- 配合零空洞更名分区表（`xbmeta_a` / `qvmfw_a` / `qvmfw_b`）与尾随内核成功引导 Android 并正常使用
- `1156x2510` CMD 模式屏幕适配（原厂 `Panel_P11_42_0d_0a_dsc_cmd.xml`，启用 `PcdPablTopSafeAreaPx = 120` 顶部安全区）
- 开源 `AndromedaPkg/Driver/FontDxe/FontDxe.inf`
- 36 字节开源 `ACPI/DSDT.aml` 头部桩
- `HWFence Shmem` 内存隔离（`xbl_config` 内存映射与 `warsaw`/`dada` 一致）
- 8 个 Post-ABL DXE 补丁（含 `EXFG` 只读 I2C 外置电量计支持）
- `OemPlatformLibXiaomi` 厂商扩展
- 零配置 `android_ota` 更名分区映射
- BootImg v4 输出

## Post-ABL DXE 补丁偏移（共 8 个驱动）

- `ClockDxe.efi`（`@0x040E4 -> 13000014`）、`SPMIDxe.efi`（`@0x0157C`、`@0x02DC0 -> 00008052c0035fd6`）、`QcomWDogDxe.efi`（`@0x02450 -> 00008052c0035fd6`）、`UFSDxe.efi`（`@0x0AFA8`、`@0x12050`、`@0x1BCCC`）、`UsbConfigDxe.efi`（`@0x03FE4`、`@0x04BF8`）：与 `warsaw` 原厂未打补丁字节完全一致，偏移沿用。
- `EXFG.efi`（`@0x01828 -> 0b000014`）：经 `ExFg_Init` 中 `cp_i2c_init` 调用分支独立定位确认偏移相同，跳过电荷泵 I2C 写初始化，保留只读 I2C 遥测。
- `PmicDxe.efi`（`@0x15DB8 -> 00008052c0035fd6`、`@0x1F9A4 -> 00008052c0035fd6`、`@0x1735C` 176 字节 AArch64 跳板）：跳板绑定当前版本 `gBS`（`0x3CC18`）、`gEfiExFgProtocolGuid`（`0x35268`）与 `.data` 缓存槽位（`0x40FE8`）。
- `QcomChargerDxeLA.efi`（`@0x0DE98 -> e0031faa`、`@0x0DEA0 -> 22038052`）：跳过 `BATT_THERM` ADC 查询并固定返回 `25` °C。
- 全部 8 个驱动补丁区间已核实无 `.reloc` 重定位冲突。

## 构建与校验

```powershell
python scripts\extract_dxe.py --device sm8750/xiaomi-annibale --firmware <path_to_annibale_images_OS4.0.7.0.XPKCNXM> --skip-if-cached
```

```bash
bash scripts/build.sh --target sm8750/xiaomi-annibale
```

```powershell
python scripts\verify_rebuilt_images.py --device-spec sm8750/xiaomi-annibale
```
