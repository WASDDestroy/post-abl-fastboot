# Xiaomi 13 Pro（`xiaomi-nuwa` / SM8550）适配记录

[返回小米适配情况](../status.md) | [小米厂商通用参考](../../xiaomi.md) | [新设备适配完整指南](../../new-device-guide.md) | [返回 README](../../../../README.md)

## 设备与固件基线

- 设备档案：`config/devices/sm8550/xiaomi-nuwa.json`
- 机型 / 代号 / 型号：Xiaomi 13 Pro / `nuwa` / 内部代号 `M2` / 型号 `2210132C`、`2210132G`
- SoC / 平台包：SM8550 / `KailuaPkg`
- 锁定原厂固件基线：HyperOS `OS3.0.3.0.WMBCNXM`（Android 16 / bootimage SDK 33）
- 输入 SHA-256（锁定在设备 JSON）：`uefi.elf`（`dfb74e8e...`）、`vendor_boot.img`（`f624763c...`）、Android DTB（`Qualcomm Technologies, Inc. Kalama v2 SoC`，`2a1b58d9...`）
- 种子包：`sm8550-xiaomi-nuwa.tar.xz`（SHA-256 `9983f04b1c9cb0ac7f903a1864c44186d9013529b1aa0bee41409df03938c755`）

## 已实现功能

- 复用 `KailuaPkg` SM8550 公共平台包、`KailuaSecFinder`（已实机验证正常解析 `SchedIntf` 与 `SecDtb`）及经 `nuwa` 原厂 `xbl_config.elf` 与 `vendor_boot.img` 核对一致的内存映射与平台配置覆盖层
- `1440x3200` LTPO CMD 模式屏幕适配（原厂 `Panel_M2_38_0c_0a_dsc_cmd.xml` 与 `Panel_M2A_42_02_0b_ltpo_dsc_cmd.xml`，启用 `PcdPablTopSafeAreaPx = 120` 顶部居中挖孔安全区与 `PcdPablEarlyVerboseScreenLog = FALSE`）
- 36 字节开源 `ACPI/DSDT.aml` 头部桩与 72 字节空 Linux FDT 占位桩
- 省略 `QRKSDxe`、`SPSSDxe` 与 `GlinkDxe`（共 64 个原厂 DXE；本机无 StrongBox/SPU，原厂 `SPSSDxe` 在 `ProcessPilImageExt` 失败返回 `EFI_LOAD_ERROR` 后未反注册 `gEfiSPSSProtocolGuid` 会导致 UAF 异常，且其 `SPSSDxe_ShareKeyMintInfo` 本身为空桩）
- 7 个 Post-ABL DXE 补丁：
  - `ClockDxe`、`QcomWDogDxe`、`UFSDxe`、`UsbConfigDxe` 沿用与 `vermeer` 一致的原厂偏移
  - `SPMIDxe`（`@0x1554` 拦截 `ReadModifyWriteLongByte`、`@0x2EAC` 跳过二次初始化）
  - `PmicDxe`（独立构建批次，偏移前移 `0x24`：`@0x14720` 跳过 `pm_post_pmic_initialization`、`@0x19294 -> a7000014` 将依赖 ADC/SPMI 写的 `pm_chg_get_vbatt` 重定向至纯只读 SPMI QBG 的 `pm_chg_get_ocv` `@0x19530`、`@0x1CAD0` 写保护 SPMI 长写包装，全部无 `.reloc` 重定位碰撞）
  - `QcomChargerDxeLA`（`@0x7EB8` 固定 `ProjectType = 1` / `M2`、`@0xD968` 固定 `BATT_ID_2 = 100000` Ω、`@0xDD4C` / `@0xDD54` 跳过 `BATT_THERM` ADC 并固定 `25` °C、`@0xDDE4` 强制 `UsePmicGlink = 0` 以直走 `PmicFgProtocol` 只读 SPMI QBG 采样）
- `OemPlatformLibXiaomi` 厂商扩展（`Vol Up + Vol Down` 快捷键、`supports_no_avb: true`）与 BootImg v4 输出（`uefi_nuwa_nosb_v4.img`）
- `SimpleFbDxe` CMD 自动刷新提速：通过 `HWIODxe::MapRegion("MDSS")` 动态定位 `INTF_1_TEAR_AUTOREFRESH_CONFIG`（`PcdMipiAutoRefreshRegOffset = 0x362B4`），将原厂 `Panel_M2_38_0c_0a_dsc_cmd.xml` 的 `DSIAutoRefreshFrameNumDiv=60`（60Hz / 60 = 1 FPS）复位并降至 `1`（60 FPS），避免在 `PlatformMemoryMapLib.c` 中预映射 `MDSS` 与原厂 `HWIODxe` 2 MiB 区间产生 GCD 重叠冲突

## 运行环境与注意事项

- `OS3.0.3.0.WMBCNXM` 自带 `abl.elf`（SHA-256 `a3e7407c...`，233,272 字节，经 `scripts/check_abl_noavb.py` 确认原生保留 `LoadImageNoAuth` / `L"vbmeta_a"`）即可直接用于 `NO_AVB` 引导；同版本官方线刷包或卡刷包均可作为基线提取来源。
- 若系统升级至更高版本（如 `OS3.0.309.0.WMBCNXM`），其自带 `abl.elf` 已移除 `NO_AVB` 路径并硬编码走 AVB2，需继续配对 `OS3.0.3.0` 官方签名 `abl`，配合零空洞更名 LUN4 GPT4（`vbmeta_a -> xbmeta_a`，本机无 `pvmfw`）。
- 若刷入新槽位后 UFS Boot LUN 与目标活动槽位不一致（原厂 `UefiLog` 报 `Boot lun: 1 and BootableSlot: _b do not match`），需先执行一次 `fastboot set_active <slot>` 同步 UFS Boot LUN。

## 验证状态

- 已通过 `scripts/extract_dxe.py` 严格基线提取（64 个原厂 DXE、7 个补丁严格校验、54 个 RawFiles 与 `vendor_boot` Kalama v2 SoC DTB 校验通过）、`bash scripts/build.sh --target sm8550/xiaomi-nuwa --clean` 干净构建，以及 `scripts/verify_rebuilt_images.py --device-spec sm8550/xiaomi-nuwa` 全部静态校验（`ALL VERIFICATION CHECKS PASSED.`）。
- 实机已在 `OS3.0.309.0.WMBCNXM` + `OS3.0.3.0` `abl` 环境下刷入 `OS3.0.3.0.WMBCNXM` 基线 `uefi_nuwa_nosb_v4.img` 完成验证：PABL-FB 正常进入、`battery-voltage: 4295 mV`、`battery-soc-ok: yes`、`logfs` 确认 `SimpleFbDxe: MDSS AutoRefresh @0xAE362B4: 0x8000003C (div=60) -> 0x80000001 (rb=0x80000001)`（60 FPS）；跨版本冷启动完整进入 HyperOS `OS3.0.309.0.WMBCNXM`（`sys.boot_completed=1`、`ro.boot.verifiedbootstate=orange`、`ro.boot.vbmeta.device_state=unlocked`、`ro.boot.vbmeta.size=11136`、FBE `/data` 正常解密）。
- 待实机验证：Recovery / FastbootD 引导、NO_AVB 回锁态（`GREEN / Locked`）冷启，以及 `pabl_ota_bridge` 在线 OTA 流程。

## 构建与校验

```powershell
python scripts\extract_dxe.py --device sm8550/xiaomi-nuwa --firmware <path_to_nuwa_images_OS3.0.3.0.WMBCNXM.tgz> --skip-if-cached
```

```bash
bash scripts/build.sh --target sm8550/xiaomi-nuwa
```

```powershell
python scripts\verify_rebuilt_images.py --device-spec sm8550/xiaomi-nuwa
```
