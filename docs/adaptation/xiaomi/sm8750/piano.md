# Xiaomi Pad 8 Pro（`xiaomi-piano` / SM8750）适配记录

[返回小米适配情况](../status.md) | [小米厂商通用参考](../../xiaomi.md) | [新设备适配完整指南](../../new-device-guide.md) | [返回 README](../../../../README.md)

## 设备与固件基线

- 设备档案：`config/devices/sm8750/xiaomi-piano.json`
- 机型 / 代号 / 型号：Xiaomi Pad 8 Pro / `piano` / 内部代号 `P81` / 型号 `25091RP04C`、`25091RP04G`
- SoC / 平台包：SM8750 / `PakalaPkg`
- 锁定原厂固件基线：HyperOS 4 `OS4.0.5.0.XPYCNXM`（Android 17）
- 安全区：平板设备保持默认 `PcdPablTopSafeAreaPx = 0`

## 已实现功能

- `3200x2136` dual-DSI DSC 视频模式屏幕适配（原厂 `Panel_P81_35_02_0b_dualdsi_dsc_vid.xml`、`Panel_P81_42_02_0a_dualdsi_dsc_vid.xml`）
- 开源 `AndromedaPkg/Driver/FontDxe/FontDxe.inf` 与 36 字节开源 `ACPI/DSDT.aml` 头部桩
- `HWFence Shmem` 内存隔离
- 8 个 Post-ABL DXE 二进制补丁（含 `EXFG` 只读 I2C 外置电量计支持）
- `OemPlatformLibXiaomi` 厂商扩展与 `PcdOemReportWifiOnlyNoImei=TRUE`（Wi-Fi 平板、无基带）
- BootImg v4 输出

## Post-ABL DXE 补丁偏移（共 8 个驱动）

- `ClockDxe.efi`（`@0x040E4 -> 13000014`）：跳过 `Clock_DriverInit` 末尾的 SM8750 CESTA 重初始化循环。
- `SPMIDxe.efi`（`@0x0157C -> 00008052c0035fd6`、`@0x02DC0 -> 00008052c0035fd6`）：拦截 SPMI 写路径并跳过 Post-ABL 二次初始化。
- `QcomWDogDxe.efi`（`@0x02450 -> 00008052c0035fd6`）：跳过二次看门狗初始化。
- `UFSDxe.efi`（`@0x0AFA8 -> 210080d2fe050094`、`@0x12050 -> e00313aa0100805254fcff9703000014`、`@0x1BCCC -> 00008052c0035fd6`）：与 `dada` `OS4.0.5.0.XOCCNXM` 一致。`QRKSDxe` 按仓库统一方案省略，不再需要早期适配在 `UFSDxe` `GPTListenerInit`（`0x13884`）上的临时补丁。
- `UsbConfigDxe.efi`（`@0x03FE4 -> 6e000014`、`@0x04BF8 -> 09000014`）：跳过二次 USB IOMMU 绑定并在 `ExitBootServices` 时保留 USB0 控制器状态。
- `EXFG.efi`（`@0x01830 -> 0b000014`）：跳过电荷泵 I2C 写初始化，保留只读 I2C 遥测。
- `PmicDxe.efi`（`@0x15DB8 -> 00008052c0035fd6`、`@0x1F9A4 -> 00008052c0035fd6`、`@0x1735C` 176 字节 AArch64 跳板）：将 `pm_chg_get_vbatt` 重定向至只读 `EXFG` 协议的 `EFI_GetOneVbat`。
- `QcomChargerDxeLA.efi`（`@0x0DDF8 -> e0031faa`、`@0x0DE00 -> 22038052`）：跳过 `BATT_THERM` ADC 查询并固定返回 `25` °C。
- 全部 8 个驱动补丁区间已核实无 `.reloc` 重定位冲突。

## 验证状态

- 设备所有者已在早期 v2.x 构建（配合 NO_AVB 分区表与尾随内核）实机启动 Android 并取得 KernelSU root，USB Fastboot 与 `battery-voltage` 正常。
- 本基线的编译与 `verify_rebuilt_images.py` 静态校验已通过，最终镜像待实机复核。

## 构建与校验

```powershell
python scripts\extract_dxe.py --device sm8750/xiaomi-piano --firmware <path_to_piano_images_OS4.0.5.0.XPYCNXM> --skip-if-cached
```

```bash
bash scripts/build.sh --target sm8750/xiaomi-piano
```

```powershell
python scripts\verify_rebuilt_images.py --device-spec sm8750/xiaomi-piano
```
