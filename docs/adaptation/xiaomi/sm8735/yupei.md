# Xiaomi Pad 8（`xiaomi-yupei` / SM8735P）适配记录

[返回小米适配情况](../status.md) | [小米厂商通用参考](../../xiaomi.md) | [新设备适配完整指南](../../new-device-guide.md) | [平台适配与底层补丁](../../../platform-adaptation.md) | [返回 README](../../../../README.md)

`sm8735/xiaomi-yupei` 只支持从原厂 `OS4.0.12.0.XPZCNXM` 提取驱动。本地构建产出 `nosb_debug`，需显式指定该设备目标并执行干净构建。`--list-targets --include-experimental` 可列出此档案，但 `all_devices`、`all` 与 CI 均不包含它。

## 从原厂固件构建

按[构建指南](../../../build-and-flashing.md)准备 WSL2、隔离 venv 与 LLVM。在仓库根目录执行以下命令，将 `images` 改为原厂包解压后的目录。常规提取使用 `uefi.elf` 和 `vendor_boot.img`。若已存在旧缓存，首次运行仍应完整提取。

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

[hardware.py](../../../../scripts/devices/xiaomi-yupei/hardware.py) 对同步到 WSL 的设备目录执行预检查。[verify.py](../../../../scripts/devices/xiaomi-yupei/verify.py) 检查原厂版本、BootShim、镜像布局、中间 DTB、电源标记及固件卷中的驱动 GUID，再逐项核对驱动与资源。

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

设备[配置文件](../../../../config/devices/sm8735/xiaomi-yupei.json)中，`firmware_extract.source_dxe_sha256` 和 `patched_dxe_sha256` 分别锁定八个驱动的输入与输出，`verify.dxe_binary_patches` 以内联 `asm` 与 `asm_file`（含 `symbols`、`rva_0x<hex>` 与 `orig` 原指令核对）直接声明全部 25 处补丁。`extract_dxe.py` 在写入前核对原厂驱动摘要与各补丁点原始字节，经 LLVM 按目标 PE `RVA` 批量汇编链接后应用补丁，并检查边界、PE 重定位冲突和输出摘要；`.extract_stamp.json` 同时纳入所引用 `.S` 文件摘要。所有驱动在提取阶段定稿，编译前核对暂存目录，编译后再对照镜像内的 PE、DEPEX 和资源。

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

共 25 处、462 个变化字节。补丁内可能包含原值相同的字节，变化数按逐字节比对统计。`PmicDxe` 保留原厂 VBATT 读取逻辑，五个调用点转到 `0x35D00` 的 212 字节 [VADC 适配器](../../../../scripts/devices/xiaomi-yupei/asm/vadc_request.S)。该适配器仅允许指定 ADC 请求与转换完成确认，普通写入路径仍受限制。`UFSDxe` 的两个回调使用 [UFS 地址检查](../../../../scripts/devices/xiaomi-yupei/asm/ufs_handoff.S)。`EXFG` 的[读取检查](../../../../scripts/devices/xiaomi-yupei/asm/exfg_read.S)要求返回两字节数据。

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
- `dxe_guids` 只需声明平台公共表 `config/devices/qcom_dxe_guids.json` 之外的 `EXFG`（`0a6063f5-8fea-4c48-9143-911c2a8e7eb6`）；其余驱动 GUID 由公共表解析。

## 设备概览

| 项目 | 内容 |
| --- | --- |
| 机型 / 代号 / 型号 | Xiaomi Pad 8 / `yupei` / 25097RP43C（国行） |
| SoC / 平台包 | SM8735P（设备档案 `soc: sm8735`、`silicon: Sm8750`）/ `PakalaPkg` |
| 显示与控制台 | 3200×2136 面板；UEFI 控制台 400×112；SMBIOS 为 `Xiaomi` / `Xiaomi Pad 8` / `yupei` |
| 锁定原厂基线（构建 / 提取） | `OS4.0.12.0.XPZCNXM`（唯一）；BootImg v4，`os_version: 17.0.0`，`os_patch_level: 2026-09-01` |
| 实机当前系统（2027-01-01 全量 OTA 后） | `OS4.0.14.0.XPZCNXM`，活动槽 B；仅作 OTA 后运行状态记录，不改变构建 / 提取基线 |
| 启动窗口 / 输出镜像 | `0xFF300000`（`0x00400000`）；`uefi_yupei_nosb_v4.img` |
| OEM 配置 | `OemPlatformLibXiaomi.inf`；`supports_no_avb: true`，`has_xiaomi_miproduct_noavb_patch: true`，`wifi_only_no_imei: true`，`fastboot_hotkey: vol_up_down`，`boot_hw_wdog_guard: true`，`has_dataext: false` |
| 重构与同步后验证状态（2027-01-02） | 实机已安装运行重构版 `v3.1.0 (#330, 9c575eb)`（活动槽 B）；同步上游 `main` `2e5a073` 后的 `#339` / `#341` 已完成离线干净构建与镜像校验，尚未再次上机 |

## 适配内容

### 设备覆盖层与开源占位

- `src_overlay/Platforms/PakalaPkg/Device/xiaomi-yupei/` 提供设备覆盖层：`DXE.dsc.inc`、`DXE.inc`、`APRIORI.inc`、`Defines.dsc.inc`、`PcdsFixedAtBuild.dsc.inc`、`PlatformMemoryMapLib`、`PlatformConfigurationMapLib`，以及 36 字节合成 ACPI `DSDT.aml` 桩和 72 字节空 FDT `DeviceTreeBlob/Linux/linux-yupei.dtb` 桩。
- `FontDxe` 引用仓库内置开源实现 `AndromedaPkg/Driver/FontDxe/FontDxe.inf`；不提交 `Binaries/`、闭源 `.efi`、面板 XML 或原厂 `android-*.dtb`。
- 最终镜像包含 63 个设备 DXE 驱动：55 个原厂未修改驱动与 8 个修改驱动。原厂 `QRKSDxe` 与 `GlinkDxe` 按 `verify.omitted_dxe_guids` 不加载。

### 内存映射与平台配置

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

### NO_AVB（路径 A / nosb）

首次安装且 `misc + 0x3000` 尚无 `PVH2` 记录时，使用由锁定基线 `OS4.0.12.0.XPZCNXM` 原厂链计算的静态 VBH 兜底：

- `vbmeta_chain_size`: `18432`（`vbmeta` 10224 + `boot` 2368 + `recovery` 2240 + `vbmeta_system` 3600）
- `os_version`: `245760`，`security_patch`: `2473`（2026-09 安全补丁）
- `digest_sha256`: `9fbc1b6e1f3f0a18b306b7a4ff2df16600e05e595f1c3f85a8843cea3723a41c`

路径 A 安装组合：

- 原厂 ABL：使用 `OS3.0.12.0` 原厂 `abl.img`（335,872 字节，SHA-256 `2c94a04c96b314563880114d1abaf21383022b4254d7068cbd9a7eb0b491bf98`）。
- LUN4 GPT：以 `OS4.0.12.0.XPZCNXM` 原厂 `gpt_main4.bin` 生成零空洞更名 LUN4 GPT（`xbmeta_a` / `qvmfw_a` / `qvmfw_b`）。
- Android 内核：写入 `boot` 尾随区（偏移 `0x800000`）。

## 已知限制与安全提示

- 历史留档的更名 GPT 未通过主备一致性检查，报错 `Primary and backup GPT entries differ`。尚未修复或复核，不能作为已验收的刷入件。
- **不要用 `fastboot --set-active` 直接切槽，也不要擦除整个 LUN4，可能导致设备变砖。**
- 输出镜像只含 PABL 前段。原厂 Fastboot 整分区写入会覆盖尾随内核。操作前确认设备、活动槽与完整备份，参见[构建与刷入指南](../../../build-and-flashing.md)。
- 临时 `fastboot boot` 未携带原厂 ABL bootconfig 且设备 `off-mode-charge: 1` 时，从菜单启动 Android 可能进入关机充电界面；安装到活动槽后的正常启动路径不受影响。
