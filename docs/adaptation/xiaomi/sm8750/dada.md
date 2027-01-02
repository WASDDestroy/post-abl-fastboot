# Xiaomi 15（`xiaomi-dada` / SM8750）适配记录

[返回小米适配情况](../status.md) | [小米厂商通用参考](../../xiaomi.md) | [新设备适配完整指南](../../new-device-guide.md) | [返回 README](../../../../README.md)

## 设备与固件基线

- 设备档案：`config/devices/sm8750/xiaomi-dada.json`
- 机型 / 代号 / 型号：Xiaomi 15 / `dada` / 内部代号 `O3` / 型号 `24129PN74C`、`24129PN74G`、`24129PN74I`
- SoC / 平台包：SM8750 / `PakalaPkg`
- 锁定原厂固件基线：HyperOS 4 `OS4.0.5.0.XOCCNXM`（Android 17）
- 显示面板：`1200x2670` LTPO Single-DSI CMD OLED（`Panel_O3_36_02_0b_ltpo_dsc_cmd.xml`、`Panel_O3_42_0d_0a_ltpo_dsc_cmd.xml`、`sprconfig_o3_*`，启用 `PcdPablTopSafeAreaPx = 120` 顶部安全区），控制台 `150` 列 x `140` 行

## 已实现功能

- 通过 `fastboot boot` 与冷启动进入 PABL-FB 菜单
- USB Fastboot 与 `EXFG` 电量读取
- `noavb-orange` 保数据切换
- 回锁 `RPMB locked` + `noavb-green` 冷启动（`fastboot oem verify-oem-rot` 返回 `PASS`、`/proc/bootconfig` 整链 VBH 与原厂完全一致）
- `pabl_ota_bridge` 零空洞更名布局基线导入
- 开源 `AndromedaPkg/Driver/FontDxe/FontDxe.inf` 与 36 字节开源 `ACPI/DSDT.aml` 头部桩
- `HWFence Shmem` 内存隔离（见 [小米厂商通用参考](../../xiaomi.md)）
- 针对 `OS4.0.5.0.XOCCNXM` 驱动重新定位的 8 个 Post-ABL DXE 补丁
- `OemPlatformLibXiaomi` 厂商扩展与零配置 `android_ota` 更名分区映射
- BootImg v4 输出（`uefi_dada_nosb_v4.img`）

## 运行环境与注意事项

- 运行 `NO_AVB` 需将 `OS4.0.5.0.XOCCNXM` 自带 `abl_a`（`2026-11-01` 补丁，已硬编码返回 `AVB2`）更换为官方签名 `2026-01-30` 版 `abl.img`（`2026-01-01` 补丁，`ARB=0`；`xbl_a` 非签名区 0 差异无需刷写）。

## Post-ABL DXE 补丁偏移（共 8 个驱动）

- `ClockDxe.efi`（`@0x040E4 -> 13000014`）：同 `haotian`。
- `SPMIDxe.efi`（`@0x0157C -> 00008052c0035fd6`、`@0x02DC0 -> 00008052c0035fd6`）：同 `haotian`。
- `QcomWDogDxe.efi`（`@0x02450 -> 00008052c0035fd6`）：同 `haotian`。
- `UsbConfigDxe.efi`（`@0x03FE4 -> 6e000014`、`@0x04BF8 -> 09000014`）：同 `haotian`。
- `EXFG.efi`（`@0x01828 -> 0b000014`）：同 `haotian`。
- `UFSDxe.efi`（`@0x0AFA8 -> 210080d2fe050094`、`@0x12050 -> e00313aa0100805254fcff9703000014`、`@0x1BCCC -> 00008052c0035fd6`）：适配 `OS4.0.5.0.XOCCNXM` 偏移（`bl` 相对目标 `0x111a8` 保持一致）。
- `PmicDxe.efi`（`@0x15DC8 -> 00008052c0035fd6`、`@0x1F9B4 -> 00008052c0035fd6`、`@0x1736C` 176 字节 AArch64 跳板）：绑定当前版本 `gBS`（`0x3CC18`）、`gEfiExFgProtocolGuid`（`0x35268`）与 `.data` 未引用缓存槽位（`0x3FE50`）。
- `QcomChargerDxeLA.efi`（`@0x0DDF8 -> e0031faa`、`@0x0DE00 -> 22038052`）：跳过 `BATT_THERM` ADC 查询并固定返回 `25` °C。

## 实机验证状态

- 已在 `OS4.0.5.0.XOCCNXM`（`24129PN74C`）真机完成 `fastboot boot`、冷启动、`EXFG` 电量读取、`noavb-orange` 免清数据启动、回锁 `RPMB locked` + `noavb-green` 整链对齐及 `pabl_ota_bridge` 部署验证。
- 待细测：零空洞更名布局下跨版本增量/全量系统 OTA 在线迁移的长期稳定性。

## 构建与校验

```powershell
python scripts\extract_dxe.py --device sm8750/xiaomi-dada --firmware <path_to_dada_images_OS4.0.5.0.XOCCNXM.tgz> --skip-if-cached
```

```bash
bash scripts/build.sh --target sm8750/xiaomi-dada
```

```powershell
python scripts\verify_rebuilt_images.py --device-spec sm8750/xiaomi-dada
```
