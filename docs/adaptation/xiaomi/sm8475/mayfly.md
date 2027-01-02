# Xiaomi 12S（`xiaomi-mayfly` / SM8475）适配记录

[返回小米适配情况](../status.md) | [小米厂商通用参考](../../xiaomi.md) | [新设备适配完整指南](../../new-device-guide.md) | [返回 README](../../../../README.md)

`sm8475/xiaomi-mayfly` 基于 Qualcomm SM8475（Cape，复用 `WaipioPkg` / `Sm8450` 基座）与工厂固件 `FACTORY-MAYFLY-22.06.22_12.0` 适配，是项目首台非 NO_AVB 机型的参考实现。

## 硬件与分区差异

| 项目 | Xiaomi 12S（`mayfly` / `L3S`） |
| --- | --- |
| 机型 / 零售型号 | `mayfly` / `2206123SC`（CN） |
| SoC / 平台包 | Qualcomm SM8475（Cape）/ `WaipioPkg`（`Sm8450` 基座，`silicon_seed_from: "git_checkout"`） |
| 显示面板与控制台 | `1080x2400` AMOLED DSC CMD（`Panel_L3s_42_02_0a_amoled_dsc_cmd.xml`，已启用 `PcdPablTopSafeAreaPx = 120` 顶部安全区），`135` 列 x `126` 行 |
| 引导与系统分区 | LUN4 `boot_a/b`（192 MiB）、`vendor_boot_a/b`（96 MiB）、`recovery_a/b`（100 MiB）、`dtbo_a/b`（24 MiB）、`vbmeta_a/b`；LUN0 `misc`（4 MiB）、`logfs`（8 MiB）、`devinfo`（16 MiB）、`vbmeta_system_a/b` |
| 缺失分区 | 无 `dataext`、无 `init_boot_a/b`、无 `pvmfw_a/b`（Android 12 GKI 2.0 BootImg v4，ramdisk 位于 `boot.img` 内）；`super` 动态分区内无 `system_dlkm`（通过 `PcdPablSuperRequiredPartitions` 覆写为 `odm,product,system,system_ext,vendor,vendor_dlkm`） |
| 固件包结构 | `uefi.elf` 双内层 FV 采用 GZIP 压缩（GUID `1d301fe9-be79-4353-91c2-d23bc959ae0c`）；编译时统一使用开源 `AndromedaPkg/Driver/FontDxe/FontDxe.inf` 与 36 字节开源 `ACPI/DSDT.aml` 桩 |
| 电量计与看门狗 | 无 `EXFG` 驱动，`PmicDxe` 原生通过只读 SPMI 读取电池电压；`QcomWDogDxe` 使用 SCM/SMC ID（非 Gunyah），故 `PcdBootHwWdogGuard = FALSE` |
| BootImg 与输出 | BootImg v4（`pagesize=4096`，`os_version=12.0.0`，`os_patch_level=2022-05-01`），`uefi_mayfly_nosb_v4.img` |

## 关键内存映射与栈地址覆写

上游 `Silicon/QC/Sm8450/QcomPkg/QcomPkg.dsc.inc` 默认将 `PcdPrePiStackBase` 设为 `0x80C00000`，该地址与 `mayfly` Cape SoC 设备树中的 `no-map` 区域 `cdsp_secure_heap_region@80c00000..0x85200000` 直接冲突。`WaipioPkg/Device/xiaomi-mayfly/PcdsFixedAtBuild.dsc.inc` 在引入 `QcomPkg.dsc.inc` 之后将栈覆写回原厂 `uefiplat.cfg` 布局：

- `PcdPrePiStackBase = 0xA760D000`，`PcdPrePiStackSize = 0x00040000`
- `UEFI Stack`：内存表标签必须严格命名为 `"UEFI Stack"`（`PrePi.c` 在初始化串口与帧缓冲日志前就会断言查找该标签）。
- `CDSP Secure Heap`：`0x80C00000`（`0x04600000`，`MEM_RES` / `Reserv`）
- `FD Reserved I`：`0xA7000000`（`0x00400000`，`XBLCore.te` 由 `WaipioSecFinder` 解析 `SchedIntf`=`0xA703B920`、`SecDtb`=`0xA703B0C8`）
- `Display Reserved`：`0xB8000000`（`0x02B00000`）
- `TZApps Reserved`：`0xEA000000`（`0x0A600000`，覆写原厂 `uefiplat.cfg` 静态下限 `0x07400000` 以覆盖实机 XBL `RAM Partitions` 排除的完整 `0xEA000000..0xF4600000` 166 MiB TZApps/XPU 空洞）
- `Kernel Log`：`0xF7E00000`（`0x00200000`，位于实机 XBL 开放的 `0xF4600000..0x100000000` 可用 DDR 内）
- `DXE Heap`：`0xF8000000`（`0x07C00000`）
- `UEFI FD`：`0xFFC00000`（`0x00400000`）

同时在 `src_overlay/Silicon/QC/Sm8450/` 覆盖了上游两处不兼容 Post-ABL 的早期初始化代码：

- `PlatformPrePiLib`（`PlatformUtils.c` / `PlatformPrePiLib.inf`）：移除 `PlatformInitialize()` 中在 `PrePiMain()` 之前调用的 `MmuDetach()`。
- `PlatformPeiLib.c`：将 `InstallPlatformHob()` 中硬编码的 `Data3 = 0xE3414000` 改为 `(UINTN)PcdGet64(PcdFvBaseAddress)`（`0xFFC00000`）。

## 非 NO_AVB 机型参考实现

`sm8475/xiaomi-mayfly` 是本仓库首个不支持 NO_AVB（无法移除 `vbmeta_a`、原厂 ABL 移交前已完成 TZ 封锁）机型的标准参考实现：

1. 补丁或省略 Post-ABL 下受 TZ 封锁限制的 TA 加载调用：移除 `FeatureEnablerDxe`（GUID `1c04f529-0612-4319-9315-b2e75c16810a`），并对 `TzDxeLA.efi`（`@0x03004 -> 11000014`）打补丁跳过 `cmnlib` / `uefisecapp` / `Keymaster` TA 自动加载分支，同时保留 `gQcomQseecomProtocolGuid` 注册与 `gQseeComInitialized = 1`。
2. 彻底关闭全部 RPMB 相关读写操作与界面信息展示：在设备档案中设置 `oem_profile.supports_no_avb: false`，并在 `PcdsFixedAtBuild.dsc.inc` 设置 `PcdPablNoAvbSupported|FALSE`。
3. 强制锁定 AVB2 透传并按机型裁剪 `super` 健康检查：`LoadImageAndAuth()` 返回 `EFI_SECURITY_VIOLATION`，`ShouldStripFirstStageAvb()` 恒为 `FALSE`，`fastboot getvar noavb-supported` 返回 `no`；通过 `PcdPablSuperRequiredPartitions|"odm,product,system,system_ext,vendor,vendor_dlkm"` 声明必检分区清单。

## Post-ABL DXE 补丁偏移（共 8 个驱动）

不加载 `GlinkDxe`、`DisplayDxe` 与 `FeatureEnablerDxe`；所有 17 处补丁已通过 `.reloc` 冲突校验：

- `ClockDxe.efi`（`@0x0BF08 -> 4b000014`）：跳过 `Clock_InitTarget` 中重复的 DCD 依赖开关序列，防止关断 `disp_cc_mdss_rscc_ahb_clk`（`0x0AF0C00C`）。
- `SPMIDxe.efi`（`@0x01554 -> 00008052c0035fd6`、`@0x02E80 -> 00008052c0035fd6`）：拦截 `ReadModifyWriteLongByte` 写路径并跳过 SPMI 通道二次初始化循环。
- `QcomWDogDxe.efi`（`@0x02340 -> 00008052c0035fd6`）：跳过 Post-ABL 二次看门狗初始化。
- `UFSDxe.efi`（`@0x09970 -> 210080d20e050094`、`@0x0F8FC -> e00313aa01008052dbfcff9703000014`、`@0x0F914 -> e00313aad6f9ff97`、`@0x168EC -> 00008052c0035fd6`）：保留原厂 ABL UFS 控制器状态，并在退出 Hibern8 试探后调用 `ufs_utp_clear_uic_err`（`0xe070`）清除残留错误位，同时跳过 `ExitBootServices` 去初始化。
- `TzDxeLA.efi`（`@0x03004 -> 11000014`）：保留 `gQcomQseecomProtocolGuid` 注册与 `gQseeComInitialized = 1`，跳过 TA 自动加载。
- `UsbConfigDxe.efi`（`@0x03FDC -> 96000014`、`@0x05328 -> 0e000014`）：跳过二次 HAL IOMMU 配置及 `ExitBootServices` 时的 USB0 停止/分离。
- `PmicDxe.efi`（`@0x0E2D4 -> 00008052c0035fd6`、`@0x1AF34 -> 00008052c0035fd6`）：跳过 `pm_post_pmic_initialization` 并拦截 SPMI 长写包装函数（保留 PM8350B QBG `ACC0` 原生只读 SPMI 电压采样）。
- `QcomChargerDxeLA.efi`（`@0x0803C -> 88018052080000b9e0031faac0035fd6`、`@0x0D148 -> 096a9852090000b9f3031faa3d000014`、`@0x0D5B8 -> e0031faa`、`@0x0D5BC -> 22038052`）：直接返回 `EFI_PROJECTINFO_TYPE_L3S`（`12`），`BATT_ID_OHMS` 返回默认阻值 `50000` Ω，跳过 `BATT_THERM` ADC 读取并固定返回 `25` °C。

> [!CAUTION]
> **由于 `QcomChargerDxeLA.efi` 的 `BATT_THERM` 温度采样已被补丁替换为恒定返回 `25` °C，Post-ABL UEFI / Fastboot 运行期间软件层无法感知真实电池温度，UEFI 阶段的软件过温与低温充电保护处于失效状态。严禁在高温、低温、散热不良或无人值守状态下长时间停留在 Post-ABL UEFI / Fastboot 界面连接电源或充电，否则可能因电池异常发热引发鼓包、热失控起火、永久损坏硬件甚至造成人身伤害事故。**

## 构建与验证状态

```powershell
python scripts\extract_dxe.py --device sm8475/xiaomi-mayfly --firmware <path_to_FACTORY-MAYFLY-22.06.22_12.0> --skip-if-cached
```

```bash
bash scripts/build.sh --target sm8475/xiaomi-mayfly --clean
```

```powershell
fastboot boot output/target/product/sm8475/xiaomi-mayfly/nosb_debug/images/uefi_mayfly_nosb_v4.img
```

已实机验证（HyperOS `OS3.0.3.0.VLTCNXM`）：

- 真机 `fastboot boot` 引导进入 PABL-FB 菜单，画面显示与按键交互正常。
- `PcdPablSuperRequiredPartitions`（无 `system_dlkm`）下 `super` 健康检查与 `fastboot oem super-partition-state` 正常通过。
- 非 NO_AVB 模式下 `RPMB Operations >`、`Secure Boot`、`Device State` 已隐藏，全部 RPMB 读写与查询命令已禁用。
- PM8350B QBG 实时电池电压显示与 `fastboot getvar battery-voltage` 正常工作。
- USB Fastboot 通信、`logfs` 日志留存与 AVB2 透传尾随引导进入 Android 均确认正常工作。
