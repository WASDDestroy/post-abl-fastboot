# Xiaomi 15 Pro（`xiaomi-haotian` / SM8750）适配记录

[返回小米适配情况](../status.md) | [小米厂商通用参考](../../xiaomi.md) | [新设备适配完整指南](../../new-device-guide.md) | [返回 README](../../../../README.md)

## 设备与固件基线

- 设备档案：`config/devices/sm8750/xiaomi-haotian.json`
- 机型 / 代号 / 型号：Xiaomi 15 Pro / `haotian` / 内部代号 `O2` / 型号 `24101PNB7C`、`2410DPN6CC`
- SoC / 平台包：SM8750 / `PakalaPkg`
- 锁定原厂固件基线：HyperOS `OS3.0.3.0.WOBCNXM`（Android 16），已在 HyperOS 4（`OS4.0.5.0.XOBCN`）真机完成实测验证
- 显示面板：`1440x3200` LTPO Single-DSI CMD OLED（`Panel_O2_42_02_0a_ltpo_dsc_cmd.xml`、`sprconfig_o2_42_02_0a_dsc_cmd.xml`，启用 `PcdPablTopSafeAreaPx = 120` 顶部安全区），控制台 `180` 列 x `168` 行

## 已实现功能

- 通过 PABL-FB 启动与 NO_AVB 内核引导（集成 `OemPlatformLibXiaomi` 厂商扩展）
- FBE 用户数据解密与有/无 PABL 无损自由切换
- 开源 `AndromedaPkg/Driver/FontDxe/FontDxe.inf` 与 36 字节开源 `ACPI/DSDT.aml` 头部桩
- `HWFence Shmem` 内存隔离（见 [小米厂商通用参考](../../xiaomi.md)）
- 8 个 Post-ABL DXE 二进制补丁（含 `EXFG` 只读 I2C 外置电量计支持）
- BootImg v4 输出（`uefi_haotian_nosb_v4.img`）

## Post-ABL DXE 补丁偏移（共 8 个驱动）

- `ClockDxe.efi`（`@0x040E4 -> 13000014`）：跳过 `Clock_DriverInit` 末尾的 SM8750 CESTA 重初始化循环，保留原厂 ABL 建立的显示时钟与 DSI Auto-Refresh 状态。
- `SPMIDxe.efi`（`@0x0157C -> 00008052c0035fd6`、`@0x02DC0 -> 00008052c0035fd6`）：拦截 SPMI 写路径并跳过 Post-ABL 二次初始化。
- `QcomWDogDxe.efi`（`@0x02450 -> 00008052c0035fd6`）：跳过二次看门狗初始化。
- `UFSDxe.efi`（`@0x0AFA8 -> 210080d2fe050094`、`@0x1201C -> e00313aa0100805254fcff9703000014`、`@0x1BC94 -> 00008052c0035fd6`）：保留原厂 ABL 初始化好的 UFS 控制器状态并跳过二次 IOMMU 配置。
- `UsbConfigDxe.efi`（`@0x03FE4 -> 6e000014`、`@0x04BF8 -> 09000014`）：跳过二次 USB IOMMU 绑定并在 `ExitBootServices` 时保留 USB0 控制器状态。
- `EXFG.efi`（`@0x01828 -> 0b000014`）：在 `ExFg_Init` 中强制跳过 `cp_i2c_init` 电荷泵 I2C 写初始化序列，使小米外置电量计驱动仅执行只读 I2C 遥测查询。
- `PmicDxe.efi`（`@0x15DAC -> 00008052c0035fd6`、`@0x1F894 -> 00008052c0035fd6`、`@0x17350` 176 字节 AArch64 跳板）：跳过 `pm_post_pmic_initialization` 并对 SPMI 长写包装函数实施写保护；同时将 `pm_chg_get_vbatt` 重定向至只读 `EXFG` 协议 `EFI_GetOneVbat`。
- `QcomChargerDxeLA.efi`（`@0x0DDB8 -> e0031faa`、`@0x0DDC0 -> 22038052`）：跳过依赖 SPMI 写的 `BATT_THERM` ADC 温度查询并固定返回 `25` °C。

## 实机验证状态

- PABL-FB 菜单引导与画面输出、NO_AVB 内核引导、FBE 用户数据解密、有/无 PABL 无损自由切换均已在 HyperOS `OS4.0.5.0.XOBCN` 真机验证通过。

## 构建与校验

```powershell
python scripts\extract_dxe.py --device sm8750/xiaomi-haotian --firmware <path_to_haotian_images_OS3.0.3.0.WOBCNXM.tgz> --skip-if-cached
```

```bash
bash scripts/build.sh --target sm8750/xiaomi-haotian
```

```powershell
python scripts\verify_rebuilt_images.py --device-spec sm8750/xiaomi-haotian
```
