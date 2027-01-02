# Xiaomi 15 Ultra（`xiaomi-xuanyuan` / SM8750）适配记录

[返回小米适配情况](../status.md) | [小米厂商通用参考](../../xiaomi.md) | [新设备适配完整指南](../../new-device-guide.md) | [返回 README](../../../../README.md)

## 设备与固件基线

- 设备档案：`config/devices/sm8750/xiaomi-xuanyuan.json`
- 机型 / 代号 / 型号：Xiaomi 15 Ultra / `xuanyuan` / 内部代号 `O1` / 型号 `25010PN30C`、`25019PNF3C`
- SoC / 平台包：SM8750 / `PakalaPkg`
- 锁定原厂固件基线：HyperOS 4 `OS4.0.5.0.XOACNXM`

## 已实现功能

- `1440x3200` LTPO CMD 模式屏幕适配（`Panel_O1_42_02_0a_ltpo_dsc_cmd.xml` 与 `Panel_O1_38_0c_0b_ltpo_dsc_cmd.xml`，启用 `PcdPablTopSafeAreaPx = 120` 顶部安全区）
- 开源 `AndromedaPkg/Driver/FontDxe/FontDxe.inf` 与 36 字节开源 `ACPI/DSDT.aml` 头部桩
- `HWFence Shmem` 内存隔离
- 针对 `OS4.0.5.0.XOACNXM` 独立定位的 8 个 Post-ABL DXE 补丁
- 省略 `GlinkDxe` 与 `QRKSDxe`
- 零空洞 `xbmeta_a` / `qvmfw_a` / `qvmfw_b` 布局与 BootImg v4 输出
- 实机已通过 PABL-FB v3.1 + 尾随 GKI 的 `NO_AVB GREEN / Locked` 启动、清除数据后的 FBE 初始化及正常重启复验（`ro.boot.verifiedbootstate=green`、`ro.boot.vbmeta.device_state=locked`、`ro.crypto.state=encrypted`）

## 运行环境与注意事项

- 启动 `NO_AVB` 需配对 4.0.4.0 官方线刷包中的官方签名 `abl.elf`（SHA-256 `77464fdc...`，仍保留 `LoadImageAndAuthVB1` / `NO_AVB` 路径）。
- `OS4.0.5.0.XOACNXM` 自带的 `images/abl.img`（SHA-256 `9bad5945...`）已移除该路径并强制 AVB2，单独刷入只会进入官方 Fastboot 并可能将活动槽标记为不可启动。
- 当前真机搭配原机 4.0.5.0 XBL 未替换，未触发 ARB 回滚拒绝；其他设备在升级过更高 ARB 的 XBL 上使用前应先核对 abl/xbl 的 ARB 限制。

## Post-ABL DXE 补丁偏移（共 8 个驱动）

- `ClockDxe.efi`（`@0x040E4 -> 13000014`）：同 `haotian`。
- `SPMIDxe.efi`（`@0x0157C -> 00008052c0035fd6`、`@0x02DC0 -> 00008052c0035fd6`）：同 `haotian`。
- `QcomWDogDxe.efi`（`@0x02450 -> 00008052c0035fd6`）：同 `haotian`。
- `UFSDxe.efi`（`@0x0AFA8 -> 210080d2fe050094`、`@0x12050 -> e00313aa0100805254fcff9703000014`、`@0x1BCCC -> 00008052c0035fd6`）：保留 ABL 初始化的 UFS 控制器状态并跳过二次 IOMMU / UFS 初始化。
- `UsbConfigDxe.efi`（`@0x03FE4 -> 6e000014`、`@0x04BF8 -> 09000014`）：同 `haotian`。
- `EXFG.efi`（`@0x01828 -> 0b000014`）：同 `haotian`。
- `PmicDxe.efi`（`@0x15DB8 -> 00008052c0035fd6`、`@0x1F9A4 -> 00008052c0035fd6`、`@0x1735C` 176 字节 AArch64 跳板）：将 `pm_chg_get_vbatt` 重定向到只读 `EXFG` 协议的 `EFI_GetOneVbat`，并跳过二次 PMIC 初始化与 SPMI 长写。
- `QcomChargerDxeLA.efi`（`@0x0DDF8 -> e0031faa`、`@0x0DE00 -> 22038052`）：跳过 `BATT_THERM` ADC 查询并固定返回 `25` °C。
- 全部 8 个驱动补丁区间已核实无 `.reloc` 重定位冲突。

## 构建与校验

```powershell
python scripts\extract_dxe.py --device sm8750/xiaomi-xuanyuan --firmware <path_to_xuanyuan_images_OS4.0.5.0.XOACNXM> --skip-if-cached
```

```bash
bash scripts/build.sh --target sm8750/xiaomi-xuanyuan
```

```powershell
python scripts\verify_rebuilt_images.py --device-spec sm8750/xiaomi-xuanyuan
```
