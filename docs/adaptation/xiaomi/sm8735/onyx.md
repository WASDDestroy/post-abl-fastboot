# Redmi Turbo 4 Pro（`xiaomi-onyx` / SM8735）适配记录

[返回小米适配情况](../status.md) | [小米厂商通用参考](../../xiaomi.md) | [新设备适配完整指南](../../new-device-guide.md) | [返回 README](../../../../README.md)

`sm8735/xiaomi-onyx` 基于 Qualcomm SM8735（`PakalaPkg`，`silicon: Sm8750`）与 HyperOS 4 `OS4.0.4.0.XOLCNXM` 适配，复用 `haotian` / `dada` 的 NO_AVB 流程（`supports_no_avb: true`、`has_xiaomi_miproduct_noavb_patch: true`），不加载 `GlinkDxe`，`TzDxeLA.efi` 保持原厂未修改，配合 `noavb-rename` 零空洞更名分区表（`xbmeta_a` / `qvmfw_a` / `qvmfw_b`）与尾随内核使用。NO_AVB 所需的旧版 `abl` 取自 HyperOS 3 `OS3.0.11.0.WOLCNXM`（Android 16，bootloader `3.0.306.0`），仅需刷入 `abl`，无需 `xbl`。

## 硬件与固件基线

| 项目 | 参数 |
| --- | --- |
| 机型 / 代号 / 型号 | Redmi Turbo 4 Pro / `onyx` / `25053RT47C` |
| SoC / 平台包 | SM8735 / `PakalaPkg`（`silicon: Sm8750`） |
| 固件基线 | `OS4.0.4.0.XOLCNXM`（Android 17；`uefi.elf`、`vendor_boot.img`、Tuna SoC DTB） |
| 显示 | `1280x2772` AMOLED DSC VID 模式（原厂 `Panel_O10U_42_02_0a_amoled_dsc_vid.xml` / `Panel_O10U_36_02_0b_amoled_dsc_vid.xml`，已启用 `PcdPablTopSafeAreaPx = 120` 顶部安全区），控制台 `160` 列 x `145` 行，SMBIOS `Xiaomi` / `Redmi Turbo 4 Pro` / `onyx` |
| UEFI 加载窗口 / 输出镜像 | `0xFF300000`（`0x00400000`）；`uefi_onyx_nosb_v4.img`（BootImg v4，pagesize 4096，os_version 15.0.0，2026-10-01） |
| OEM 配置 | `OemPlatformLibXiaomi.inf`，`has_xiaomi_miproduct_noavb_patch: true`，`fastboot_hotkey: vol_up_down`（`SCAN_ESC`），`supports_no_avb: true` |
| 字体与未加载驱动 | 开源 `AndromedaPkg/Driver/FontDxe/FontDxe.inf` 与 36 字节开源 `ACPI/DSDT.aml` 桩；不加载 `GlinkDxe`（GUID `7942a7eb-b7d5-4e2e-b908-831e4de55b58`） |

原厂固件基线哈希：

| 文件 | SHA-256 |
| --- | --- |
| `uefi.elf` | `9421d88d633a50353e88537cc4f5404d5b96b01ba1867b90a8c5e44f4bb07498` |
| `vendor_boot.img` | `f95107c4b01912bd3921ec4224ee4fca90c7fd3d042bc7b31e046917557d154a` |
| Android DTB（`Qualcomm Technologies, Inc. Tuna SoC`） | `1fa1615fe6cfa40c99473cad9ff562a5a6eea7b30836e48a4cb75a1494e0bd35` |

## Post-ABL DXE 补丁偏移（共 8 个驱动）

- `ClockDxe.efi`（`@0x04200 -> 13000014`）：跳过 `Clock_DriverInit` 末尾的二次时钟重初始化循环。
- `SPMIDxe.efi`（`@0x0157C -> 00008052c0035fd6`、`@0x02DC0 -> 00008052c0035fd6`）：拦截 SPMI 写路径并跳过 Post-ABL 二次初始化。
- `QcomWDogDxe.efi`（`@0x02450 -> 00008052c0035fd6`）：跳过二次看门狗初始化。
- `UFSDxe.efi`（`@0x0AFA8 -> 210080d2fe050094`、`@0x12050 -> e00313aa0100805254fcff9703000014`、`@0x1BCCC -> 00008052c0035fd6`）：保留原厂 ABL 初始化好的 UFS 控制器状态并跳过二次 IOMMU / UFS 初始化。
- `UsbConfigDxe.efi`（`@0x03FE4 -> 6e000014`、`@0x04BF8 -> 09000014`）：跳过二次 USB IOMMU 绑定并在 `ExitBootServices` 时保留 USB0 控制器状态。
- `EXFG.efi`（`@0x01828 -> 0b000014`）：在 `ExFg_Init` 中跳过电荷泵 I2C 写初始化序列，只保留只读 I2C 遥测查询。
- `PmicDxe.efi`（`@0x16B34 -> 00008052c0035fd6`、`@0x207DC -> 00008052c0035fd6`、`@0x18110` 176 字节 AArch64 跳板）：跳过二次 PMIC 初始化并对 SPMI 长写包装函数实施写保护；跳板将 `pm_chg_get_vbatt` 重定向到只读 `EXFG` 协议的 `EFI_GetOneVbat`，绑定 `gBS`（`0x3C740`）、`gEfiExFgProtocolGuid`（`0x36268`）与 `.data` 缓存槽位（`0x40FF8`）。
- `QcomChargerDxeLA.efi`（`@0x0DD00 -> e0031faa`、`@0x0DD08 -> 22038052`）：跳过 `BATT_THERM` ADC 查询并固定返回 `25` °C。
- 全部 8 个驱动补丁区间已核实无 `.reloc` 重定位冲突。

## 内存映射校验（`PlatformMemoryMapLib`）

| 区域 | 起始地址 / 大小 |
| --- | --- |
| Global SYNC | `0x82600000` / `0x00100000` |
| Qcom Ramoops | `0xA3500000` / `0x00400000` |
| FD Reserved I | `0xA7000000` / `0x00400000` |
| UEFI Stack | `0xA760D000` / `0x00040000` |
| Display Demura | `0xB81C0000` / `0x02C80000` |
| DXE Heap | `0xBAE40000` / `0x1D1C0000` |
| Kernel Log | `0xF3000000` / `0x00200000` |
| Display Reserved | `0xFC800000` / `0x02B00000` |
| UEFI FD | `0xFF300000` / `0x00400000` |

`PlatformConfigurationMapLib` 配置 `DloadCookieAddr = 0x01FD9000`。

## NO_AVB 静态 VBH 兜底（`no_avb_vbh`）

首次安装且 `misc + 0x3000` 尚无 `PVH2` 记录时，使用由 `OS4.0.4.0.XOLCNXM` 原厂链计算的静态基线：

- `vbmeta_chain_size`: `18432`（`vbmeta` 10176 + `boot` 2368 + `recovery` 2240 + `vbmeta_system` 3648）
- `os_version`: `245760`（15.0.0），`security_patch`: `2474`（2026-10）
- `digest_sha256`: `c20cd664c5ac8c7724b476ffe692c5afc8393fc15cfc77f85c4ebc630bc420db`

## GPT 与旧版引导组件

旧版 `abl`（取自 `OS3.0.11.0.WOLCNXM`，仅需刷入 `abl`，无需刷 `xbl`）：

| 文件 | SHA-256 |
| --- | --- |
| `abl.elf` | `f73791ec0d8c1c1207e7cb4284ed3f8cb20744b4f95d066efd6c72b4d652a18d` |

槽位 `a` 的零空洞更名 GPT（由 `OS4.0.4.0.XOLCNXM` 的 `gpt_main4.bin` 生成）：

```bash
python3 scripts/gpt_tool.py patch <OS4.0.4.0.XOLCNXM>/images/gpt_main4.bin \
  --mode noavb-rename --slot a --fastboot-both --out-dir out/gpt_onyx
```

- `out/gpt_onyx/Fastboot_GPT_both4_A.bin`：45056 字节，`sha256 = 5cfcf5842d300d6efdb2010da22c3da59aab1f641d600d6de0f598329796ecc0`。
- 更名内容：`vbmeta_a -> xbmeta_a`（设回非活动 TypeGUID）、`pvmfw_a -> qvmfw_a`、`pvmfw_b -> qvmfw_b`；`vbmeta_b` 保持原名与分区表项不变。

## 刷入与启动流程要点

1. 确认当前活动槽位为槽位 A；若为 `b`，不要在原厂 Fastboot 下直接 `fastboot --set-active=a` 切槽，请通过系统 OTA 或完整线刷官方固件把设备刷成 A 槽。
2. 刷入旧版 `abl`（`OS3.0.11.0.WOLCNXM` 的 `abl.elf`）与修补后的分区表 `Fastboot_GPT_both4_A.bin`，无需刷 `xbl`。
3. 将 `uefi_onyx_nosb_v4.img` 写入 `boot_a`。
4. 重启进入 PABL-FB 菜单并接受首次许可协议，在 PABL-FB 的 fastboot 下执行 `fastboot flash boot <boot.img>` 写入尾随内核。
5. 切换默认启动目标：`fastboot oem set-primary-boot <android|esp|pabl>`。
6. 若原 `/data` 是在解锁态（ORANGE）下初始化的，可开启 `fastboot oem noavb-orange 1` 免清数据进系统，或 `fastboot -w` 清数据后按默认 GREEN 模式启动。

## 验证记录

- 离线提取与校验：64 个原厂 DXE（8 个按配置打补丁）+ 73 RawFiles + DTB，`verify_rebuilt_images.py --device-spec sm8735/xiaomi-onyx` 输出 `ALL VERIFICATION CHECKS PASSED.`。
- 真机：首次安装、`noavb-orange` 免清数据解密、默认 GREEN 清数据首次启动、`OS4.0.4.0` 官方系统与 `OS4.0.100.2` 移植包启动、全量 OTA（A→B）与尾随内核刷写均已实测通过。
- 待补测：增量 OTA、B→A 反向 OTA 等其余 OTA 变体。

## 构建与校验

```powershell
python scripts\extract_dxe.py --device sm8735/xiaomi-onyx --firmware <path_to_onyx_images_OS4.0.4.0.XOLCNXM> --skip-if-cached
```

```bash
bash scripts/build.sh --target sm8735/xiaomi-onyx
```

```powershell
python scripts\verify_rebuilt_images.py --device-spec sm8735/xiaomi-onyx
```
