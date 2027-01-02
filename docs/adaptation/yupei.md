# 小米 Pad 8（yupei，SM8735P）适配档案

[返回 README](../../README.md) | [小米设备适配速查](xiaomi.md) | [新设备适配完整指南](new-device-guide.md) | [平台适配与底层补丁](../platform-adaptation.md)

`sm8735/xiaomi-yupei` 只支持从原厂 `OS4.0.12.0.XPZCNXM` 提取驱动。本地构建产出 `nosb_debug`，需显式指定该设备目标并执行干净构建。`--list-targets --include-experimental` 可列出此档案，但 `all_devices`、`all` 与 CI 均不包含它。

## 从原厂固件构建

按[构建指南](../build-and-flashing.md)准备 WSL2、隔离 venv 与 LLVM。在仓库根目录执行以下命令，将 `images` 改为原厂包解压后的目录。常规提取使用 `uefi.elf` 和 `vendor_boot.img`。若已存在旧缓存，首次运行仍应完整提取。

```bash
images=/path/to/OS4.0.12.0.XPZCNXM/images
spec=sm8735/xiaomi-yupei
source "${WORK_DIR:-$HOME/edkii_tb522_work}/venv/bin/activate"
python3 scripts/extract_dxe.py --device "$spec" --firmware "$images"
bash scripts/build.sh --lock-status
bash scripts/build.sh --target "$spec" --clean
python3 scripts/verify_rebuilt_images.py --device-spec "$spec"
```

输出位于 `output/target/product/sm8735/xiaomi-yupei/nosb_debug/images/uefi_yupei_nosb_v4.img`。检查最后一行是否为 `ALL VERIFICATION CHECKS PASSED.`。保留本地 `extracted/sm8735/xiaomi-yupei/` 供再次构建与镜像比对，勿提交缓存或固件。

## 构建策略与设备钩子

设备 JSON 的 `build_policy` 要求独占、干净构建，限 `nosb_debug`。显式目标无需额外开关，不能同时指定其他设备或 `ota_module`。即使设置 `GENERATE_UPDATE_JSON=1` 也禁止生成更新清单。

[hardware.py](../../scripts/devices/xiaomi-yupei/hardware.py) 对同步到 WSL 的设备目录执行预检查。[verify.py](../../scripts/devices/xiaomi-yupei/verify.py) 检查原厂版本、BootShim、镜像布局、中间 DTB、电源标记及固件卷中的驱动 GUID，再逐项核对驱动与资源。

## 电压显示与电池门禁

设备库在 LinuxLoader 连接块设备后采集启动电压和 ChargerEx 快照，初始化电量计。菜单每 5 秒刷新。原厂 ChargerEx 可能返回 3500 mV 占位值，设备库仅允许新鲜的 VBATT 采样替代它，并保留电池在位、原厂许可和最低电压检查。首次写入和后续分区检查使用实时结果。显示回退值不能授权写入。

实时读数缺失时，菜单可回退到本次 XBL 启动样本，用 `STR_BATT_MV_FMT` 附加 ` (XBL)`，例如 `Battery Voltage - 4093 mV (XBL)`。该值在本次启动中保持固定。

| Fastboot 查询 | 含义 |
| --- | --- |
| `fastboot getvar battery-voltage` | 当前显示用电压，单位 mV |
| `fastboot getvar battery-voltage-source` | 电压来源或错误，`vadc` 表示 .12 VBATT 通道 |
| `fastboot getvar battery-voltage-boot` | 本次 XBL 启动电压，无有效记录时为 `unavailable` |
| `fastboot getvar battery-vadc` | 最近转换的设备号、通道、返回码、状态、物理值、微伏数和原始码 |
| `fastboot getvar battery-charger-init` | 启动时的协议、在位、直接电压及许可查询结果 |
| `fastboot getvar battery-soc-ok` | 查询时的刷写许可，实际操作时重新检查 |

## 复核驱动配方

设备[配置文件](../../config/devices/sm8735/xiaomi-yupei.json)中，`firmware_extract.source_dxe_sha256` 和 `patched_dxe_sha256` 分别锁定八个驱动的输入与输出，`verify.dxe_binary_patches` 以内联 `asm` 与 `asm_file`（含 `symbols`、`rva_0x<hex>` 与 `orig` 原指令核对）直接声明全部 25 处补丁。`extract_dxe.py` 在写入前核对原厂驱动摘要与各补丁点原始字节，经 LLVM 按目标 PE `RVA` 批量汇编链接后应用补丁，并检查边界、PE 重定位冲突和输出摘要；`.extract_stamp.json` 同时纳入所引用 `.S` 文件摘要。所有驱动在提取阶段定稿，编译前核对暂存目录，编译后再对照镜像内的 PE、DEPEX 和资源。

| 驱动 | 补丁数 | 实际变化字节 | PE 文件偏移 |
| --- | ---: | ---: | --- |
| `SPMIDxe` | 2 | 16 | `0x0157C`、`0x02DC0` |
| `UFSDxe` | 6 | 187 | `0x0AFA8`、`0x12050`、`0x13DA8`、`0x14040`、`0x1BCCC`、`0x20F10` |
| `UsbConfigDxe` | 2 | 6 | `0x03FE4`、`0x04BF8` |
| `ClockDxe` | 1 | 3 | `0x041F8` |
| `PmicDxe` | 8 | 210 | `0x16B34`、`0x208D0`、`0x2ED6C`、`0x2ED94`、`0x2EEC8`、`0x2F050`、`0x2F074`、`0x35D00` |
| `QcomWDogDxe` | 1 | 8 | `0x02450` |
| `EXFG` | 2 | 21 | `0x01828`、`0x01C94` |
| `ButtonsDxe` | 3 | 11 | `0x03FB8`、`0x04024`、`0x04060` |

共 25 处、462 个变化字节。补丁内可能包含原值相同的字节，变化数按逐字节比对统计。`PmicDxe` 保留原厂 VBATT 读取逻辑，五个调用点转到 `0x35D00` 的 212 字节 [VADC 适配器](../../scripts/devices/xiaomi-yupei/asm/vadc_request.S)。该适配器仅允许指定 ADC 请求与转换完成确认，普通写入路径仍受限制。`UFSDxe` 的两个回调使用 [UFS 地址检查](../../scripts/devices/xiaomi-yupei/asm/ufs_handoff.S)。`EXFG` 的[读取检查](../../scripts/devices/xiaomi-yupei/asm/exfg_read.S)要求返回两字节数据。

配置中的 25 处 ASM 补丁由 `scripts/devices/xiaomi-yupei/hardware.py` 在构建前与镜像校验阶段统一经 `extract_dxe.py` 汇编还原，核对 `PLAN_SHA` 配方摘要、提取缓存摘要以及镜像内的 PE、DEPEX 与 RawFiles。

### 原厂输入与资源

| 文件 | 用途 | SHA-256 |
| --- | --- | --- |
| `uefi.elf` | 原厂 UEFI 提取源 | `e3af3b8c7897c666796d86927da6fe3dd5c15411b7d332ffdb2d67ca68de85f8` |
| `vendor_boot.img` | 提供目标 Android DTB | `40f2db22ac2e6234ee76970e3be9129cf8e923dad90264fc016fe1a4c8f87765` |
| Android DTB（`Qualcomm Technologies, Inc. TunaP SoC`） | 提取后作为 `intermediate_dtb` | `fc0dafa1a2dd7f0c8ef48307e97cbc9fe4e02641fbe8fee6ba460df738852937` |
| `dtbo.img` | 辅助原厂核查（`verify.stock_inputs_sha256`） | `c6599670297a8d02eb2b8164ad855cdc67c54f0ed855563718898a55a0c12417` |
| `xbl_config.elf` | 辅助原厂核查（`verify.stock_inputs_sha256`） | `c51f9b949c8fca7ff434ac722142778f72650c8c0efb1f7a1431e44a42daeafa` |

- `expected_raw_files_count: 73`；`required_raw_files` 要求包含 `Panel_P82_42_02_0a_dualdsi_dsc_vid.xml` 与 `Panel_P82_35_02_0b_dualdsi_dsc_vid.xml`。
- `dxe_guids` 只需声明平台公共表 `config/devices/qcom_dxe_guids.json` 之外的 `EXFG`（`0a6063f5-8fea-4c48-9143-911c2a8e7eb6`）；其余驱动 GUID（`SPMIDxe`、`UFSDxe`、`UsbConfigDxe`、`ClockDxe`、`PmicDxe`、`QcomWDogDxe`、`ButtonsDxe`、`QcomChargerDxeLA` 等）由公共表解析。

### 提取文件清单

统一提取器从 `uefi.elf` 提取 63 个 DXE 驱动（每个包含 `.efi` 与 `.inf`，其中 53 个附带 `.depex`，共 179 个文件；8 个按上表打补丁）、73 个 RawFiles，并从 `vendor_boot.img` 选择 1 个 Android DTB。完整清单如下：

- DXE 驱动（63）：`ASN1X509Dxe`、`ButtonsDxe`、`ChargerExDxe`、`ChipInfoDxe`、`ClockDxe`、`CmdDbDxe`、`DALSYSDxe`、`DDRInfoDxe`、`DiskIoDxe`、`EXFG`、`EmbeddedMonotonicCounter`、`EnvDxe`、`FvUtilsDxe`、`HALIOMMUDxe`、`HSUartDxe`、`HWIODxe`、`I2CDxe`、`ICBDxe`、`IPCCDxe`、`NpaDxe`、`PILDxe`、`PILProxyDxe`、`ParserDxe`、`PartitionDxe`、`PlatformInfoDxe`、`PmicDxe`、`PmicGlinkDxe`、`PwrUtilsDxe`、`QcomChargerDxeLA`、`QcomWDogDxe`、`QupDxe`、`RNGDxe`、`ResetRuntimeDxe`、`RmVmDxe`、`RpmhDxe`、`SPIDxe`、`SPMIDxe`、`SPSSDxe`、`ScmDxeCompat`、`SdccDxe`、`SecRSADxe`、`SerialPortDxe`、`ShmBridgeDxeLA`、`SimpleTextInOutSerialDxe`、`SmemDxe`、`TLMMDxe`、`TsensDxe`、`TzDxeLA`、`UCDxe`、`UFSDxe`、`ULogDxe`、`UsbBusDxe`、`UsbConfigDxe`、`UsbDeviceDxe`、`UsbInitDxe`、`UsbMassStorageDxe`、`UsbMsdDxe`、`UsbPwrCtrlDxe`、`UsbfnDwc3Dxe`、`VcsDxe`、`VerifiedBootDxe`、`XhciDxe`、`XhciPciEmulationDxe`。
- RawFiles（73）：`uefiplat.cfg`、`BDS_Menu.cfg`、`SecParti.cfg`、`logo1.bmp`、`Panel_truly_wqxga_dsc_cmd.xml`、`Panel_truly_wqxga_dsc_vid.xml`、`Panel_truly_wqxga_dual_cmd.xml`、`Panel_truly_wqxga_dual_vid.xml`、`Panel_sharp_4k_dsc_cmd.xml`、`Panel_sharp_4k_dsc_vid.xml`、`Panel_sharp_1080p_cmd.xml`、`Panel_truly_1080p_cmd.xml`、`Panel_truly_1080p_vid.xml`、`Panel_boe_amoled_wqhd_dsc_cmd.xml`、`Panel_boe_amoled_wqhd_dsc_vid.xml`、`Panel_boe_amoled_fhd_dsc_cmd.xml`、`Panel_nt36860_wqhd_dsc_cmd.xml`、`Panel_nt36860_wqhd_dsc_vid.xml`、`Panel_r66451_60hz_fhd_plus_dsc_cmd.xml`、`Panel_r66451_120hz_fhd_plus_dsc_cmd.xml`、`Panel_r66451_120hz_fhd_plus_dsc_cmd_hdk.xml`、`Panel_r66451_120hz_fhd_plus_dsc_vid.xml`、`Panel_secondary_truly_1080p_cmd.xml`、`Panel_secondary_truly_1080p_vid.xml`、`Panel_r66451_144hz_fhd_plus_dsc_cmd_cphy.xml`、`Panel_r66451_144hz_fhd_plus_dsc_vid_cphy.xml`、`Panel_r66451_60hz_fhd_plus_dsc_vid.xml`、`Panel_vtdr6130_144hz_fhd_plus_dsc_cmd.xml`、`Panel_vtdr6130_144hz_fhd_plus_dsc_vid.xml`、`Panel_vtdr6130_60hz_fhd_plus_dsc_cmd.xml`、`Panel_vtdr6130_60hz_fhd_plus_dsc_vid.xml`、`Panel_sharp_120hz_qhd_plus_dsc_cmd.xml`、`Panel_sharp_120hz_qhd_plus_dsc_vid.xml`、`Panel_secondary_vtdr6130_144hz_fhd_plus_dsc_cmd.xml`、`Panel_secondary_vtdr6130_144hz_fhd_plus_dsc_vid.xml`、`Panel_truly_wqxga_cmd_splitlink.xml`、`Panel_r66451_120hz_fhd_plus_dsc_cmd_demura.xml`、`Panel_vtdr6130_144hz_fhd_plus_dsc_cmd_demura.xml`、`Panel_vtdr6130_144hz_fhd_plus_dsc_cmd_rfi.xml`、`Panel_rumi_cwb_vga_dsc_vid.xml`、`Panel_vtdr6130_120hz_fhd_plus_dsc_cmd.xml`、`Panel_vtdr6130_120hz_fhd_plus_dsc_vid.xml`、`Panel_nt37801_120hz_wqhd_plus_dsc_cmd.xml`、`Panel_nt37801_120hz_wqhd_plus_dsc_cmd_cphy.xml`、`Panel_nt37801_120hz_wqhd_plus_dsc_vid.xml`、`Panel_nt37801_120hz_wqhd_plus_dsc_vid_cphy.xml`、`Panel_sec_nt37801_120hz_wqhd_plus_dsc_cmd.xml`、`Panel_nt37801_10bit_wqhd_plus_dsc_vid.xml`、`Panel_nt37801_10bit_wqhd_plus_dsc_cmd.xml`、`Panel_nt37801_120hz_fhd_plus_dsc_cmd.xml`、`Panel_nt37801_120hz_wqhd_plus_dsc_cmd_spr.xml`、`Panel_nt37801_120hz_wqhd_plus_dsc_cmd_demura.xml`、`Panel_nt37801_120hz_wqhd_plus_dsc_vid_spr.xml`、`Panel_nt37801_120hz_wqhd_plus_dsc_vid_demura.xml`、`Panel_nt37801_120hz_wqhd_plus_dsc_cmd_cphy_demura.xml`、`Panel_nt37801_120hz_wqhd_plus_dsc_vid_cphy_demura.xml`、`Panel_sec_nt37801_120hz_wqhd_plus_dsc_vid.xml`、`Panel_nt37801_120hz_wqhd_plus_dsc_cmd_demura_nspr.xml`、`Panel_nt37801_120hz_wqhd_plus_dsc_vid_demura_nspr.xml`、`Panel_sec_nt37801_120hz_wqhd_plus_dsc_vid_nspr.xml`、`Panel_sec_nt37801_120hz_wqhd_plus_dsc_cmd_nspr.xml`、`Panel_secondary_vtdr6130_60hz_fhd_plus_dsc_vid.xml`、`Panel_secondary_vtdr6130_60hz_fhd_plus_dsc_cmd.xml`、`Panel_secondary_vtdr6130_120hz_fhd_plus_dsc_vid.xml`、`Panel_secondary_vtdr6130_120hz_fhd_plus_dsc_cmd.xml`、`PanelSimConfig.csv`、`Panel_O10U_42_02_0a_amoled_dsc_vid.xml`、`Panel_O10U_36_02_0b_amoled_dsc_vid.xml`、`Panel_O9_42_02_0a_amoled_dsc_cmd.xml`、`sprconfig_O9_42_02_0a_amoled_dsc_cmd.xml`、`Panel_P82_42_02_0a_dualdsi_dsc_vid.xml`、`Panel_P82_35_02_0b_dualdsi_dsc_vid.xml`、`uefipil.cfg`。
- Android DTB（1）：`android-yupei.dtb`（来自 `vendor_boot.img`）。

`extract_dxe.py` 会将上述文件写入本地未追踪的 `extracted/sm8735/xiaomi-yupei/`，`.extract_stamp.json` 记录每个文件的 SHA-256；该缓存不进入版本库。

## 设备概览

| 项目 | 内容 |
| --- | --- |
| 机型 / 代号 / 型号 | Xiaomi Pad 8 / `yupei` / 25097RP43C（国行） |
| SoC / 平台包 | SM8735P（设备档案 `soc: sm8735`、`silicon: Sm8750`）/ `PakalaPkg` |
| 显示与控制台 | 3200×2136 面板；UEFI 控制台 400×112；SMBIOS 为 `Xiaomi` / `Xiaomi Pad 8` / `yupei` |
| 锁定原厂基线（构建 / 提取） | `OS4.0.12.0.XPZCNXM`（唯一）；BootImg v4，`os_version: 17.0.0`，`os_patch_level: 2026-09-01` |
| 实机当前系统（2027-01-01 全量 OTA 后） | `OS4.0.14.0.XPZCNXM`（`Xiaomi/yupei/yupei:17/CP2A.260605.016/OS4.0.14.0.XPZCNXM:user/release-keys`），活动槽 B；仅作 OTA 后运行状态记录，不改变上述构建 / 提取基线 |
| 启动窗口 / 输出镜像 | `0xFF300000`（`0x00400000`）；`uefi_yupei_nosb_v4.img` |
| OEM 配置 | `OemPlatformLibXiaomi.inf`；`supports_no_avb: true`，`has_xiaomi_miproduct_noavb_patch: true`，`wifi_only_no_imei: true`，`fastboot_hotkey: vol_up_down`，`boot_hw_wdog_guard: true`，`has_dataext: false` |
| 重构前适配状态 | 实验性本地支持：构建 / 提取基线为 `OS4.0.12.0.XPZCNXM`；历史镜像的初始实机刷写仅在 A 槽完成，随后一次系统全量 OTA 更新至 `OS4.0.14.0.XPZCNXM` 并重启成功（当前活动槽 B）；PABL-FB 菜单、实时电量、完整启动 Android 与 OTA Bridge 全量更新已由实机确认。实机验证镜像 `#330` 于 2027-01-01 通过原厂 Fastboot 临时引导完成菜单显示、按键、Fastboot/VADC 电量与 Android 交接四项实机测试，随后以 `fastboot flash pabl_fb_b` 将前段安装到活动槽 B 并重启运行 `#330`，尾随内核与 `PABT` 元数据回读未变；真实充电、低电量保护、增量 OTA、回滚与跨槽未实机 |
| 重构与同步后验证状态（2027-01-02） | 适配分支完成构建隔离、设备目录归档与通用电源 hook 重构，并同步到上游 `main` `2e5a073`。已安装到活动槽 B 并验证启动的实机镜像是重构分支加独立 misc I/O 修复的旧基线构建 `v3.1.0 (#330, 9c575eb)`（基于 `ef19302`）；安装后菜单与 `fastboot oem boot-android` 两条路径均正常启动 Android，回读确认尾随区未改。纯适配分支在同步后干净构建 `#339`（`ed199b1`）；与独立 misc 修复合并的 `#341`（`4c0552d`）也完成干净构建与镜像校验；两者均未再次上机 |

## 适配内容

### 设备覆盖层与开源占位

- `src_overlay/Platforms/PakalaPkg/Device/xiaomi-yupei/` 提供设备覆盖层：`DXE.dsc.inc`、`DXE.inc`、`APRIORI.inc`、`Defines.dsc.inc`、`PcdsFixedAtBuild.dsc.inc`、`PlatformMemoryMapLib`、`PlatformConfigurationMapLib`，以及 36 字节合成 ACPI `DSDT.aml` 桩和 72 字节空 FDT `DeviceTreeBlob/Linux/linux-yupei.dtb` 桩。
- `FontDxe` 引用仓库内置开源实现 `AndromedaPkg/Driver/FontDxe/FontDxe.inf`；不提交 `Binaries/`、闭源 `.efi`、面板 XML 或原厂 `android-*.dtb`。
- 最终镜像包含 63 个设备 DXE 驱动：55 个原厂未修改驱动（含 `QcomChargerDxeLA`）与 8 个修改驱动。原厂 `QRKSDxe`（`3cf7f36e-5a97-496a-bb4b-d4f9937fa311`）与 `GlinkDxe`（`7942a7eb-b7d5-4e2e-b908-831e4de55b58`）按 `verify.omitted_dxe_guids` 不加载。
- `Defines.dsc.inc` 选择 `OemPlatformLibXiaomi.inf`。`BOARD_POWER_LIB_INF` 选择设备私有的 `Library/PablBoardPowerLib/PablBoardPowerLib.inf`，`OMIT_SECURE_BOOT_PROVISIONING` 让 Pakala FDF 排除 `SecureBootProvisioningDxe`。UFSDxe 负责控制器映射，平台内存表不重复映射该窗口。
- `PcdsFixedAtBuild.dsc.inc` 设置 SMBIOS 字符串、3200×2136 面板、400×112 控制台、`PcdABLProduct = yupei`、`PcdBootHwWdogGuard = TRUE`、`PcdPablNoAvbSupported = TRUE`、`PcdWifiOnlyNoImei = TRUE`。

### 内存映射与平台配置

`PlatformMemoryMapLib` 按原厂 SM8735P/TunaP 布局声明内存窗口，`verify.memory_map_checks` 校验以下 9 个区域：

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

`PlatformConfigurationMapLib` 配置 `DloadCookieAddr = 0x01FD9000`（`DloadCookieValue = 0x10`）；GIC 使用 `0x17100000` / `0x17180000` / ITS `0x17140000`；`EarlyInitCoreCnt = 2`、`MaxCoreCnt = 8`、`NumCpus = 8`；`EnableMultiThreading`、`EnableDisplayThread`、`EnableLogFsSyncInRetail` 与 `EnableDisplayImageFv` 均为 0。完整配置键见 `Library/PlatformConfigurationMapLib/`。

### NO_AVB（路径 A / nosb）

本机型按 NO_AVB 路径 A（`nosb`）适配，输出完整 PABL 前段镜像 `uefi_yupei_nosb_v4.img`。`oem_profile` 打开 `supports_no_avb` 与 `has_xiaomi_miproduct_noavb_patch`，设置 `wifi_only_no_imei: true`、`has_dataext: false`，不加载 `GlinkDxe`。

首次安装且 `misc + 0x3000` 尚无 `PVH2` 记录时，使用由锁定基线 `OS4.0.12.0.XPZCNXM` 原厂链计算的静态 VBH 兜底：

- `vbmeta_chain_size`: `18432`（`vbmeta` 10224 + `boot` 2368 + `recovery` 2240 + `vbmeta_system` 3600）
- `os_version`: `245760`，`security_patch`: `2473`（2026-09 安全补丁）
- `digest_sha256`: `9fbc1b6e1f3f0a18b306b7a4ff2df16600e05e595f1c3f85a8843cea3723a41c`

该静态兜底只用于首次安装；OTA 迁移会把目标原厂链写入 `pabl_noavb_vbh`（`misc + 0x3000`）。手动更换固件版本后，须使用新的未修改原厂镜像执行 `pabld capture-vbh`。

路径 A 的安装组合如下。运行时 ABL 版本与构建/提取基线不同，不要混用：

- 原厂 ABL：使用 `OS3.0.12.0` 的原厂 `abl.img`（335,872 字节，SHA-256 `2c94a04c96b314563880114d1abaf21383022b4254d7068cbd9a7eb0b491bf98`）。实机组合使用该旧版 ABL；`OS4.0.12.0.XPZCNXM` 仅用于固件提取与构建，不是运行时 ABL 版本，其他旧版 ABL 未验证。
- LUN4 GPT：以 `OS4.0.12.0.XPZCNXM` 原厂 `gpt_main4.bin`（24,576 字节，SHA-256 `38da079f333a22408e3cc9622aff2bfd73c0e42f60ba363779dea14d078cb1a3`）为输入，运行 `python3 scripts/gpt_tool.py patch <images>/gpt_main4.bin --mode noavb-rename --both --fastboot-both --out-dir <out>`，生成零空洞更名 LUN4 GPT（`xbmeta_a` / `qvmfw_a` / `qvmfw_b`，`vbmeta_a` 转为非活动），以及供原厂 Fastboot 写入 `partition:4` 的 45,056 字节 `Fastboot_GPT_both4_A.bin`（SHA-256 `3e2134bcf9583301f01dbba5ca38ad8aa9936dfe3120ff4a9073539b0af3a4c`）与 `Fastboot_GPT_both4_B.bin`（SHA-256 `60c6fc3f9e9682fb75726311f26955a52bb65fac225e1b88de270676c62ed88e`）。`NoAvb_GPT_main4_*.bin` 是未展开 `last_parti` 的中间产物，不能单独作为整分区刷入件。
- Android 内核：写入 `boot` 尾随区（偏移 `0x800000`，本机为 36,825,472 字节），来源为原厂 `boot.img`；刷写前后须保持尾随内核与 `PABT` 元数据不变。

GPT 与旧版 ABL 的一般准备方法参见 [新设备适配完整指南](new-device-guide.md) 第 7 节；本机型的完整说明保留在本档案，通用小米文档只链接到这里。onyx 示例的旧版 ABL 为 `OS3.0.11.0.WOLCNXM`，不适用于本机型，本机型使用上列 `OS3.0.12.0` 原厂 ABL。本档案初始按 A 槽记录该组合；后续一次系统全量 OTA 后活动槽为 B，具体槽位与分区状态以设备实际 `fastboot getvar` 或 OTA Bridge 运行状态为准。

历史刷入清单记录的本机组合为 A 槽、`OS3.0.12.0` ABL 与上述零空洞更名 LUN4 GPT。本地留档的 `Fastboot_GPT_both4_A.bin`（45,056 字节，SHA-256 `3e2134bcf9583301f01dbba5ca38ad8aa9936dfe3120ff4a9073539b0af3a4c`）与 `Fastboot_GPT_both4_B.bin`（SHA-256 `60c6fc3f9e9682fb75726311f26955a52bb65fac225e1b88de270676c62ed88e`）已由工作区留档的 `OS4.0.12.0.XPZCNXM` 原厂 `gpt_main4.bin` 按上述命令复现，主表分区与更名结果匹配；但设备端历史主备表一致性校验仍报错，详见“已知问题与限制”，不能作为未复核的刷入件。

## 实机与离线验证范围

2027-01-02 先对重构版完成了离线构建和实机安装验证，随后把两条分支同步到上游 `main` `2e5a073` 并重新完成离线构建与校验，未再次上机。提交计数可能与历史镜像相同，请用提交哈希和镜像 SHA-256 区分。以下“历史实机记录”保留 2027-01-01 原始 #330 与更早 #305 的记录。

### 重构版安装与启动验证（2027-01-02）

实测镜像是重构分支 `9c575eb`（基于 `ef19302`，包含独立提交的 misc I/O 修复）的干净构建：`v3.1.0 (#330, 9c575eb)`，2,707,456 字节，SHA-256 `9678cd128cf9ae652175f82225139c6715b077d727ab42275c8e1413b0ed2f47`。独立适配分支本身不含该 misc 修复，另行完成了干净构建、镜像校验与主机测试；下表结果对应上述实测镜像。

| 项目 | 重构版结果 |
| --- | --- |
| 临时引导 | 原厂 Fastboot `fastboot boot` 进入 PABL-FB；`pabl-fb-device:sm8735/xiaomi-yupei`、`v3.1.0`、`version-code:330`，`battery-voltage:4147`、`battery-voltage-source:vadc` |
| 安装与回读 | 先完整备份 `boot_b`，再执行 `fastboot flash pabl_fb_b`：写入 2,707,456 字节，尾随内核 36,825,472 字节保留；回读前段摘要等于镜像，后续 97,955,840 字节与备份逐字节一致 |
| 安装后启动 | 重启进入已安装的 PABL-FB；`fastboot oem boot-android` 后约 9 秒进入 Android；用户从 PABL 菜单选择启动 Android 同样正常 |

临时引导阶段从菜单启动 Android 曾进入关机充电界面。该路径在重构前后未改：缺少原厂 ABL bootconfig 时，`off-mode-charge: 1` 会触发 `IsOffModeCharging()` 判定。安装到活动槽后由原厂 ABL 正常加载，菜单与 `fastboot oem boot-android` 均未复现。证据留存于工作区测试记录，不随仓库分发。

### 同步上游后的离线复验（2027-01-02）

为跟随上游 `main` `2e5a073` 对 ABL、GPT 与启动路径的保护改动，适配分支与独立 misc I/O 修复分支已 rebase 到该基线。以下为同步后的离线结果，均未再次上机：

| 项目 | 纯适配分支 | 适配 + misc 修复 |
| --- | --- | --- |
| 代码提交 | `ed199b1`（`#339`，基线 `2e5a073`） | `4c0552d`（`#341`，在 `ed199b1` 上合入 `1007a88`） |
| 干净构建 | 148 秒 | 139 秒 |
| 镜像大小 / SHA-256 | 2,711,552 字节 / `7d9946af69ec29141f14de73826e798c34f778ebf2cf70c1bc608bffd1fa6e1823` | 2,711,552 字节 / `7bd49bef0f9f788855cbbe93e95c34876aedbf7ed43cb87c45b44a7a8b79eb85` |
| 离线校验 | `ALL VERIFICATION CHECKS PASSED.` | `ALL VERIFICATION CHECKS PASSED.` |

纯适配分支 23 项主机测试通过（34.194 秒），EDK2 4 项（`PlatformMemoryMapLib`、`PlatformConfigurationMapLib`、`ChargerCheck`、`PablBoardPowerLibNull`）全部通过。对应验证日志保存在交付工作区的 `checks/refactor-20270102-sync/`，不随仓库分发。实机结论仍仅适用于上一节 `9c575eb`（`#330`）镜像；同步后构建未写入设备，也未验证上游 `2e5a073` 新增的保护路径。

### 历史实机记录

实机验证镜像 `v3.1.0 (#330)`（大小 2,707,456 字节，SHA-256 `0d54b198eb2937da5425e8200d1645d592bde92d7dd9edcf3b565a5192ca662c`）由 `9085a23` 构建，于 2027-01-01 在原厂 Fastboot（槽位 B、已解锁）下执行 `fastboot boot` 临时引导测试，未写入任何分区。实机初始安装组合为 `OS3.0.12.0` 原厂 ABL、由 `OS4.0.12.0.XPZCNXM` 原厂 `gpt_main4.bin` 生成的零空洞更名 LUN4 GPT，以及 `OS4.0.12.0.XPZCNXM` 原厂 `boot` 尾随内核；构建/提取基线仍为 `OS4.0.12.0.XPZCNXM`。下表仅适用于该历史镜像。

| 项目 | #330 实机结果 |
| --- | --- |
| 启动与显示 | PABL-FB 菜单清晰正常显示，无灰屏、花屏或异常复位 |
| 按键 | 音量键可移动高亮；进入只读的 `04 设备信息` 页面并返回主菜单 |
| Fastboot 与电量 | 枚举正常；`pabl-fb-device:sm8735/xiaomi-yupei`、`v3.1.0 (#330)`；`battery-voltage-source:vadc`，`battery-voltage` 4066/4067/4066 mV，`battery-voltage-boot:4081`，`battery-charger-init` 正常，`battery-soc-ok:yes` |
| Android 交接 | 从菜单 `01 启动系统 (START)`（`primary-boot-os:android`、`current-slot:b`）启动并解锁进入 Android 桌面 |

2027-01-01 18:38–18:41，设备处于 PABL-FB `#305`（槽位 B）时，先以 `fastboot fetch raw_boot_b` 备份完整 `boot_b`（100,663,296 字节，SHA-256 `29524fb7a136a9ee91896cc171e1f15608eeac719b3d4f2b88098dfeb12c13e0`），随后执行 `fastboot flash pabl_fb_b` 将本镜像写入活动槽 B 前段（2,707,456 字节，尾随内核保留 36,825,472 字节）。写后回读 `raw_boot_b` 比对：前 2,707,456 字节与镜像 SHA-256 一致，`0x295000`–`0x7FEFFF` 与 `0x7FF000` 至末尾（`PABT` 元数据与尾随内核）的摘要均与升级前完全相同。执行 `fastboot oem reboot-post-abl` 后设备以 `pabl-fb-version-code:330`、`current-slot:b` 运行。完整备份与升级日志仅保存在工作区测试记录，不随仓库分发。

安装后复测（2027-01-01 18:43–18:53）：设备运行 `#330`，槽位 B，`unlocked:yes`，`primary-boot-os:android`；`battery-voltage-source:vadc`，主机连续采样 `battery-voltage` 4079 / 4078 / 4080 / 4081 mV，`battery-vadc` 为 `p4080` / `p4079` / `p4080` / `p4079`，`battery-voltage-boot:4093`，`battery-charger-init:l0-p0.1-v0.3500-f0.3500.3200.1`，`battery-soc-ok:yes`。用户实机确认 `04 设备信息` 显示正确、电池电压有变化，并从菜单启动 Android 正常。主机随后执行 `fastboot oem boot-android` 返回 `OKAY`，约 8 秒内设备离开 Fastboot 并被 Windows 枚举为 `Xiaomi Pad 8`（MTP/WPD）。设备未开启 ADB，本轮未采集 Android `logcat` / `dmesg`，也未保存安装后的菜单照片。

`#330` 的四项实机交互测试最初经 `fastboot boot` 临时引导完成，随后才执行上述 B 槽前段安装，安装后完成了上述复测；真实充电、低电量保护、增量 OTA、回滚、跨槽与长期稳定性未测试，历史 GPT 主备一致性告警本轮未复核。以下历史实机镜像为 `v3.1.0 (#305)`，大小 2,707,456 字节，SHA-256 为 `101aa23ee2f43d258db43a56bf802e41a2d727e3d81c57de5fb7f429ce14e2f9`，其记录仅适用于该历史版本。

| 项目 | 已确认 | 限制 |
| --- | --- | --- |
| 菜单 | 初次在 A 槽进入图形菜单，实时电压正常刷新 | 新构建已完成临时引导四项测试与 B 槽前段安装；历史镜像未验证长期运行 |
| Android | 用户确认完整启动进入系统 | 未系统验证重复启动和长期稳定性 |
| Fastboot | 较早的 #303 记录可查询设备、槽位和电压 | #305 未单独复核 Fastboot 交互及解锁显示 |
| 电量与充电 | #305 的 `vadc` 采样为 4249、4246、4245 mV，XBL 采样 4255 mV，ChargerEx 阈值 3200 mV | 充电、低压保护未实机验证。启动采样只用于显示 |
| OTA | 安装 OTA Bridge 后完成一次全量更新至 `OS4.0.14.0.XPZCNXM` 并重启，活动槽 B | 未验证增量、回滚、再次跨槽或 B 槽整分区手工刷写；B 槽 PABL 前段更新已由 2027-01-01 的 `#330` 安装验证。构建基线仍为 .12 |

离线验收核对 63 个设备驱动（55 个原样保留，8 个按配方修改）、85 条 APRIORI、53 个 DEPEX、73 项 RawFiles、9 个内存区和中间 DTB。驱动可逐字节复现；项目通用代码、版本信息和界面资源随提交而变，整包摘要可能不同。离线报告保留 `hardware_validated: false`；`#330` 的四项实机交互结论来自上述临时引导测试，版本安装结论来自随后的 B 槽前段写入与回读，不由离线报告自动置位。

### 启动日志说明

PABL-FB 启动时可能输出 `Failed to get boot device type, Not Found`。该消息来自上游 `QcomModulePkg` 的 `LinuxLoader.c` 中 `GetBootDeviceType()`：函数通过 `GetVariable` 读取 UEFI 变量 `SharedImemBootCfgVal` 以判断启动介质类型，变量不存在时返回 `EFI_NOT_FOUND`，在 DEBUG 构建中打印该消息并保留哨兵返回值。调用方 `Board.c` 的 `CheckRootDeviceType()` 仅在该值等于 `EFI_EMMC_NETWORK_FLASH_TYPE`（14）时跳过 UEFI 设备查询；读取失败后的返回值不等于 14，因此继续通过 `gEfiMemCardInfoProtocolGuid` 的 `GetCardInfo` 判断 UFS/EMMC。设备随后仍正常完成分区枚举、VADC 读取与 Android 启动，说明回退路径生效。该输出是 PABL 的诊断日志，不是 Android 内核错误，本 PR 未修改该路径；上游 `mu_aloha_platforms` 中同名源文件具有相同逻辑。原厂 ABL 是否输出同一消息本轮未独立对照。

## 已知限制与安全提示

- 历史留档的更名 GPT 未通过主备一致性检查，报错 `Primary and backup GPT entries differ`。尚未修复或复核，不能作为已验收的刷入件。
- **不要用 `fastboot --set-active` 直接切槽，也不要擦除整个 LUN4，可能导致设备变砖。**
- 输出镜像只含 PABL 前段。原厂 Fastboot 整分区写入会覆盖尾随内核。操作前确认设备、活动槽与完整备份，参见[构建与刷入指南](../build-and-flashing.md)。
- 首次启动前核对原厂 Fastboot 的解锁状态与既有数据分区的启动上下文。请勿公开设备标识、读回备份或本地固件。
- 临时 `fastboot boot` 未携带原厂 ABL bootconfig 且设备 `off-mode-charge: 1` 时，从菜单启动 Android 可能进入关机充电界面；安装到活动槽后的正常启动路径不受影响，但临时引导阶段应以 Fastboot 枚举和安装后菜单启动分别验证。
