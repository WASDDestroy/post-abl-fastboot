# Redmi K90 Ultra（`xiaomi-warsaw` / SM8750）适配记录

[返回小米适配情况](../status.md) | [小米厂商通用参考](../../xiaomi.md) | [新设备适配完整指南](../../new-device-guide.md) | [返回 README](../../../../README.md)

## 设备与固件基线

- 设备档案：`config/devices/sm8750/xiaomi-warsaw.json`
- 机型 / 代号 / 型号：Redmi K90 Ultra / `warsaw` / 型号 `M332BF`
- SoC / 平台包：SM8750 / `PakalaPkg`
- 锁定原厂固件基线：HyperOS `OS4.0.8.0.XHPCNXM`（Android 17）

## 已实现功能

- 按 `haotian` 的 NO_AVB 适配流程完成（`supports_no_avb: true`、`has_xiaomi_miproduct_noavb_patch: true`、不加载 `GlinkDxe` 与 `QRKSDxe`、不跳过 `TzDxeLA`/TA 加载）
- 配合 NO_AVB 零空洞更名分区表使用（`xbmeta_a` / `qvmfw_a` / `qvmfw_b`）
- `1280x2772` LTPO CMD 模式屏幕适配（原厂 `Panel_P12X_42_02_0a_dsc_cmd.xml`，启用 `PcdPablTopSafeAreaPx = 120` 顶部安全区）
- 开源 `AndromedaPkg/Driver/FontDxe/FontDxe.inf` 与 36 字节开源 `ACPI/DSDT.aml` 头部桩
- 8 个 warsaw Post-ABL DXE 补丁
- `OemPlatformLibXiaomi` 厂商扩展与零配置 `android_ota` 更名分区映射
- BootImg v4 输出

## 运行环境与注意事项

- 运行环境必须使用 3.0.302.0 版本的 ABL 和 XBL。
- `dtbo` 中 `qcom,dsi-default-panel` 指向通用 `nt37801_wqhd_plus_vid`，而 `xiaomi,panel-id='P12X B'`、`Panel_P12X` XML 与触摸 `1280x2772` 均指向 P12X，当前按 P12X 适配；`dtbo` 默认面板指针与最终点亮面板建议结合日志复核。

## Post-ABL DXE 补丁偏移（共 8 个驱动）

- `ClockDxe.efi`（`@0x040E4 -> 13000014`）：跳过 `Clock_DriverInit` 末尾的二次时钟重初始化循环。
- `SPMIDxe.efi`（`@0x0157C -> 00008052c0035fd6`、`@0x02DC0 -> 00008052c0035fd6`）：拦截 SPMI 写路径并跳过 Post-ABL 二次初始化。
- `QcomWDogDxe.efi`（`@0x02450 -> 00008052c0035fd6`）：跳过二次看门狗初始化。
- `UsbConfigDxe.efi`（`@0x03FE4 -> 6e000014`、`@0x04BF8 -> 09000014`）：跳过二次 USB IOMMU 绑定并在 `ExitBootServices` 时保留 USB0 控制器状态。
- `EXFG.efi`（`@0x01828 -> 0b000014`）：跳过电荷泵 I2C 写初始化，保留只读 I2C 遥测。
- `UFSDxe.efi`（`@0x0AFA8 -> 210080d2fe050094`、`@0x12050 -> e00313aa0100805254fcff9703000014`、`@0x1BCCC -> 00008052c0035fd6`）：保留 ABL 初始化的 UFS 控制器状态并跳过二次 IOMMU / UFS 初始化。
- `PmicDxe.efi`（`@0x15DB8 -> 00008052c0035fd6`、`@0x1F9A4 -> 00008052c0035fd6`、`@0x1735C` 176 字节 AArch64 跳板）：跳板将 `pm_chg_get_vbatt` 重定向到只读 `EXFG` 协议的 `EFI_GetOneVbat`，绑定 `gBS`（`0x3CCA8`）、`gEfiExFgProtocolGuid`（`0x35268`）与 `.data` 缓存槽位（`0x40FE8`）。
- `QcomChargerDxeLA.efi`（`@0x0E218 -> e0031faa`、`@0x0E220 -> 22038052`）：跳过 `BATT_THERM` ADC 查询并固定返回 `25` °C。

## 验证状态

- 已通过声明式提取、干净构建与静态校验，并已在实机确认 PABL-FB 菜单与 Android OTA Bridge 均能正常运行。
- 待细测：NO_AVB 零空洞更名分区表的 OTA 迁移、`HWFence Shmem` 以及 `dtbo` 默认面板指针与实际点亮面板对照。

## 构建与校验

```powershell
python scripts\extract_dxe.py --device sm8750/xiaomi-warsaw --firmware <path_to_warsaw_images_OS4.0.8.0.XHPCNXM.tgz> --skip-if-cached
```

```bash
bash scripts/build.sh --target sm8750/xiaomi-warsaw
```

```powershell
python scripts\verify_rebuilt_images.py --device-spec sm8750/xiaomi-warsaw
```
