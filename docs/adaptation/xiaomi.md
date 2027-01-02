# 小米（Xiaomi）设备适配速查

[返回 README](../../README.md) | [平台适配与底层补丁](../platform-adaptation.md) | [新设备适配完整指南](new-device-guide.md)

本文档汇总高通平台小米设备的 PABL-FB 适配要点，以及已建档机型：

- Xiaomi 15（`sm8750/xiaomi-dada`）
- Xiaomi 15 Pro（`sm8750/xiaomi-haotian`）
- Xiaomi 15 Ultra（`sm8750/xiaomi-xuanyuan`）
- Redmi K90 Ultra（`sm8750/xiaomi-warsaw`）
- Redmi K90（`sm8750/xiaomi-annibale`）
- Redmi Turbo 4 Pro（`sm8735/xiaomi-onyx`）
- [Xiaomi Pad 8（yupei）设备档案](yupei.md)
- Xiaomi Pad 8 Pro（`sm8750/xiaomi-piano`）
- Xiaomi MIX Flip 2（`sm8750/xiaomi-bixi`）
- Xiaomi 12S（`sm8475/xiaomi-mayfly`）
- Redmi K70（`sm8550/xiaomi-vermeer`）
- Xiaomi 13（`sm8550/xiaomi-fuxi`）
- Xiaomi 13 Pro（`sm8550/xiaomi-nuwa`）

的硬件规格、内存窗口、Post-ABL DXE 兼容性补丁细节、OTA 映射与验证清单。

## 已建档机型

除平板设备 Xiaomi Pad 8 Pro（`sm8750/xiaomi-piano`，保持默认 `0`）外，以下全部小米手机机型均已启用 `PcdPablTopSafeAreaPx = 120` 顶部安全区（`verify.top_safe_area_px: 120`）以规避居中挖孔摄像头。

- `sm8550/xiaomi-fuxi`（Xiaomi 13 / `fuxi` / 型号 `2211133C`，SM8550 / `KailuaPkg`）。详细说明见 [Xiaomi 13 适配说明](xiaomi-fuxi.md)。
- `sm8550/xiaomi-nuwa`（Xiaomi 13 Pro / `nuwa` / 内部代号 `M2` / 型号 `2210132C`、`2210132G`，SM8550 / `KailuaPkg`）：
  - 锁定 HyperOS `OS3.0.3.0.WMBCNXM`（Android 16 / bootimage SDK 33）单一原厂固件基线；`uefi.elf`（`dfb74e8e...`）、`vendor_boot.img`（`f624763c...`）与 Android DTB（`Qualcomm Technologies, Inc. Kalama v2 SoC`，`2a1b58d9...`）的 SHA-256 均锁定在 `config/devices/sm8550/xiaomi-nuwa.json`。
  - 已实现：
    - 复用 `KailuaPkg` SM8550 公共平台包、`KailuaSecFinder`（已实机验证正常解析 `SchedIntf` 与 `SecDtb`）及经 `nuwa` 原厂 `xbl_config.elf` 与 `vendor_boot.img` 核对一致的内存映射与平台配置覆盖层
    - `1440x3200` LTPO CMD 模式屏幕适配（原厂 `Panel_M2_38_0c_0a_dsc_cmd.xml` 与 `Panel_M2A_42_02_0b_ltpo_dsc_cmd.xml`，启用 `PcdPablTopSafeAreaPx = 120` 顶部居中挖孔安全区与 `PcdPablEarlyVerboseScreenLog = FALSE`）
    - 36 字节开源 `ACPI/DSDT.aml` 头部桩与 72 字节空 Linux FDT 占位桩
    - 省略 `QRKSDxe`、`SPSSDxe` 与 `GlinkDxe`（共 64 个原厂 DXE；本机无 StrongBox/SPU，原厂 `SPSSDxe` 在 `ProcessPilImageExt` 失败返回 `EFI_LOAD_ERROR` 后未反注册 `gEfiSPSSProtocolGuid` 会导致 UAF 异常，且其 `SPSSDxe_ShareKeyMintInfo` 本身为空桩），7 个 Post-ABL DXE 补丁：
      - `ClockDxe`、`QcomWDogDxe`、`UFSDxe`、`UsbConfigDxe` 沿用与 `vermeer` 一致的原厂偏移
      - `SPMIDxe`（`@0x1554` 拦截 `ReadModifyWriteLongByte`、`@0x2EAC` 跳过二次初始化）
      - `PmicDxe`（独立构建批次，偏移前移 `0x24`：`@0x14720` 跳过 `pm_post_pmic_initialization`、`@0x19294 -> a7000014` 将依赖 ADC/SPMI 写的 `pm_chg_get_vbatt` 重定向至纯只读 SPMI QBG 的 `pm_chg_get_ocv` `@0x19530`、`@0x1CAD0` 写保护 SPMI 长写包装，全部无 `.reloc` 重定位碰撞）
      - `QcomChargerDxeLA`（`@0x7EB8` 固定 `ProjectType = 1` / `M2`、`@0xD968` 固定 `BATT_ID_2 = 100000` Ω、`@0xDD4C` / `@0xDD54` 跳过 `BATT_THERM` ADC 并固定 `25` °C、`@0xDDE4` 强制 `UsePmicGlink = 0` 以直走 `PmicFgProtocol` 只读 SPMI QBG 采样）
    - `OemPlatformLibXiaomi` 厂商扩展（`Vol Up + Vol Down` 快捷键、`supports_no_avb: true`）与 BootImg v4 输出（`uefi_nuwa_nosb_v4.img`）。
    - `SimpleFbDxe` CMD 自动刷新提速：通过 `HWIODxe::MapRegion("MDSS")` 动态定位 `INTF_1_TEAR_AUTOREFRESH_CONFIG`（`PcdMipiAutoRefreshRegOffset = 0x362B4`），将原厂 `Panel_M2_38_0c_0a_dsc_cmd.xml` 的 `DSIAutoRefreshFrameNumDiv=60`（60Hz / 60 = 1 FPS）复位并降至 `1`（60 FPS），避免在 `PlatformMemoryMapLib.c` 中预映射 `MDSS` 与原厂 `HWIODxe` 2 MiB 区间（含 `DISP_CC` `0x0AF00000`）产生 GCD 重叠冲突。
  - 运行环境与注意事项：
    - `OS3.0.3.0.WMBCNXM` 自带 `abl.elf`（SHA-256 `a3e7407c...`，233,272 字节，经 `scripts/check_abl_noavb.py` 确认原生保留 `LoadImageNoAuth` / `L"vbmeta_a"`）即可直接用于 `NO_AVB` 引导；同版本官方线刷包或卡刷包（`https://cdnorg.d.miui.com/OS3.0.3.0.WMBCNXM/nuwa-ota_full-OS3.0.3.0.WMBCNXM-user-16.0-625b531b0d.zip`）均可作为基线提取来源。若系统升级至更高版本（如 `OS3.0.309.0.WMBCNXM`），其自带 `abl.elf` 已移除 `NO_AVB` 路径并硬编码走 AVB2，需继续配对 `OS3.0.3.0` 官方签名 `abl`（如 `abl.elf` 或对应的 `abl.img`），配合零空洞更名 LUN4 GPT4（`vbmeta_a -> xbmeta_a`，本机无 `pvmfw`）。若刷入新槽位后 UFS Boot LUN 与目标活动槽位不一致（原厂 `UefiLog` 报 `Boot lun: 1 and BootableSlot: _b do not match`），需先执行一次 `fastboot set_active <slot>` 同步 UFS Boot LUN。
  - 验证状态：
    - 已通过 `scripts/extract_dxe.py` 严格基线提取（64 个原厂 DXE、7 个补丁严格校验、54 个 RawFiles 与 `vendor_boot` Kalama v2 SoC DTB 校验通过）、`bash scripts/build.sh --target sm8550/xiaomi-nuwa --clean` 干净构建，以及 `scripts/verify_rebuilt_images.py --device-spec sm8550/xiaomi-nuwa` 全部静态校验（`ALL VERIFICATION CHECKS PASSED.`）。
    - 实机已在 `OS3.0.309.0.WMBCNXM` + `OS3.0.3.0` `abl` 环境下刷入 `OS3.0.3.0.WMBCNXM` 基线 `uefi_nuwa_nosb_v4.img` 完成验证：PABL-FB 正常进入、`battery-voltage: 4295 mV`、`battery-soc-ok: yes`、`logfs` 确认 `SimpleFbDxe: MDSS AutoRefresh @0xAE362B4: 0x8000003C (div=60) -> 0x80000001 (rb=0x80000001)`（60 FPS）；跨版本冷启动完整进入 HyperOS `OS3.0.309.0.WMBCNXM`（`sys.boot_completed=1`、`ro.boot.verifiedbootstate=orange`、`ro.boot.vbmeta.device_state=unlocked`、`ro.boot.vbmeta.size=11136`、FBE `/data` 正常解密）。此前在 `OS3.0.309.0.WMBCNXM` 基线上完成的 `PrePi` 早期栈/HOB 缓存一致性修复（连续 12 次冷/热重启 `6.46–6.59s` 稳定进入 PABL-FB）、`devinfo-source: rpmb`、`oem-rot-vbh-source: avb2-live-chain` 及宿主机 `fastboot` 96 MiB `boot.img` 零填充兼容亦已沿用；最小种子包 `sm8550-xiaomi-nuwa.tar.xz`（SHA-256 `9983f04b1c9cb0ac7f903a1864c44186d9013529b1aa0bee41409df03938c755`）已上传至 `WASDDestroy/post-abl-fastboot-seeds@seeds-v1`。
    - 待实机验证：Recovery / FastbootD 引导、NO_AVB 回锁态（`GREEN / Locked`）冷启，以及 `pabl_ota_bridge` 在线 OTA 流程。
- `sm8550/xiaomi-vermeer`（Redmi K70 / `vermeer` / 型号 `23113RKC6C`，SM8550 / `KailuaPkg`）：
  - 详细构建记录见 [Redmi K70 适配说明](xiaomi-vermeer.md)。
  - 锁定 HyperOS `OS3.0.308.0.WNKCNXM`（Android 16）单一原厂固件基线；`uefi.elf`、`vendor_boot.img` 与 Android DTB 的 SHA-256 均锁定在 `config/devices/sm8550/xiaomi-vermeer.json`。
  - 已实现（本地早期构建在设备所有者的 K70 上完成过伪回锁安装、`NO_AVB GREEN / Locked` 冷启动、尾随内核与 L1 补丁刷写测试）：
    - PABL-FB 菜单与 USB Fastboot
    - Post-ABL 尾随内核引导与 NO_AVB 伪回锁流程
    - `1440x3200` 显示适配（`PcdPablEarlyVerboseScreenLog = FALSE`，避免早期串口日志叠加到 Redmi logo）
    - 36 字节开源 `ACPI/DSDT.aml` 头部桩与 72 字节空 Linux FDT 占位桩
    - `KailuaPkg` SM8550 内存映射 / 平台配置覆盖层
    - 7 个 Post-ABL DXE 补丁（`ClockDxe`、`PmicDxe`、`SPMIDxe`、`UFSDxe`、`UsbConfigDxe`、`QcomChargerDxeLA`、`QcomWDogDxe`）
    - BootImg v4 输出（`uefi_vermeer_nosb_v4.img`）。
  - 验证状态：
    - 在最新上游 main 上使用 `OS3.0.308.0.WNKCNXM` 解压目录执行统一 `extract_dxe.py`：66 个原厂 DXE（7 个按配置修改并校验）、54 个 RawFiles 与 vendor_boot DTB 均通过基线校验。
    - `bash scripts/build.sh --target sm8550/xiaomi-vermeer --clean` 构建成功；`verify_rebuilt_images.py --device-spec sm8550/xiaomi-vermeer` 输出 `ALL VERIFICATION CHECKS PASSED.`。
    - OS3.0.308 的 Android DTB 根型号为 `Qualcomm Technologies, Inc. Kalama v2 SoC`（`vendor_boot.img` 内 8 个 FDT 中的目标项），锁定 SHA-256 为 `9a069ce411e3ceb51a386a43411719d40048af0f3361bb7b42bb51bd400fb707`。
    - 本仓库基于最新 main 的最终镜像待设备所有者真机复核；本地早期构建的伪回锁、NO_AVB、尾随内核与 USB Fastboot 实测记录见 PR 描述。
- `sm8750/xiaomi-haotian`（Xiaomi 15 Pro / `haotian` / 内部代号 `O2`，SM8750 / `PakalaPkg`）：
  - 锁定 HyperOS `OS3.0.3.0.WOBCNXM`（Android 16）单一原厂固件基线提取构建并在 HyperOS 4（`OS4.0.5.0.XOBCN`）真机上完成实测验证。
  - 已实现：
    - 通过 PABL-FB 启动
    - NO_AVB 内核引导（集成 `OemPlatformLibXiaomi` 厂商扩展）
    - FBE 用户数据解密
    - 在保留用户数据的前提下自由切换有 PABL 与无 PABL 状态。
    - `1440x3200` LTPO CMD 模式屏幕适配
    - 开源 `AndromedaPkg/Driver/FontDxe/FontDxe.inf`
    - 36 字节开源 `ACPI/DSDT.aml` 头部桩
    - `HWFence Shmem` 内存隔离
    - 8 个 Post-ABL DXE 二进制补丁（含 `EXFG` 只读 I2C 外置电量计支持）
    - BootImg v4 输出。
- `sm8750/xiaomi-xuanyuan`（Xiaomi 15 Ultra / `xuanyuan` / 内部代号 `O1`，型号 `25010PN30C` / `25019PNF3C`，SM8750 / `PakalaPkg`）：
  - 锁定 HyperOS 4 `OS4.0.5.0.XOACNXM` 单一原厂固件基线提取构建，已在同版本真机上完成实测验证。
  - 已实现：
    - `1440x3200` LTPO CMD 模式屏幕适配（`Panel_O1_42_02_0a_ltpo_dsc_cmd.xml` 与 `Panel_O1_38_0c_0b_ltpo_dsc_cmd.xml`）
    - 开源 `AndromedaPkg/Driver/FontDxe/FontDxe.inf`
    - 36 字节开源 `ACPI/DSDT.aml` 头部桩
    - `HWFence Shmem` 内存隔离
    - 针对 `OS4.0.5.0.XOACNXM` 独立定位的 8 个 Post-ABL DXE 补丁
    - 省略 `GlinkDxe` 与 `QRKSDxe`
    - 零空洞 `xbmeta_a` / `qvmfw_a` / `qvmfw_b` 布局
    - BootImg v4 输出
    - 实机已通过 PABL-FB v3.1 + 尾随 GKI 的 `NO_AVB GREEN / Locked` 启动、清除数据后的 FBE 初始化及正常重启复验（`ro.boot.verifiedbootstate=green`、`ro.boot.vbmeta.device_state=locked`、`ro.crypto.state=encrypted`）。
  - 运行环境与注意事项：
    - 启动 `NO_AVB` 需配对 4.0.4.0 官方线刷包中的官方签名 `abl.elf`（SHA-256 `77464fdc...`，仍保留 `LoadImageAndAuthVB1` / `NO_AVB` 路径）
    - `OS4.0.5.0.XOACNXM` 自带的 `images/abl.img`（SHA-256 `9bad5945...`）已移除该路径并强制 AVB2，单独刷入只会进入官方 Fastboot 并可能将活动槽标记为不可启动
    - 当前真机搭配原机 4.0.5.0 XBL 未替换，未触发 ARB 回滚拒绝；其他设备在升级过更高 ARB 的 XBL 上使用前应先核对 abl/xbl 的 ARB 限制。
- `sm8750/xiaomi-dada`（Xiaomi 15 / `dada` / 内部代号 `O3`，SM8750 / `PakalaPkg`）：
  - 锁定 HyperOS 4 `OS4.0.5.0.XOCCNXM`（Android 17）单一原厂固件基线提取构建，已在 `OS4.0.5.0.XOCCNXM`（`24129PN74C`）真机上完成全流程实测验证。
  - 已实现：
    - 通过 `fastboot boot` 与冷启动进入 PABL-FB 菜单
    - USB Fastboot
    - `EXFG` 电量读取
    - `noavb-orange` 保数据切换
    - 回锁 `RPMB locked` + `noavb-green` 冷启动（`fastboot oem verify-oem-rot` 返回 `PASS`、`/proc/bootconfig` 整链 VBH 与原厂完全一致）
    - `pabl_ota_bridge` 零空洞更名布局基线导入
    - `1200x2670` LTPO CMD 模式屏幕适配（`Panel_O3_*` 与 `sprconfig_o3_*`）
    - 开源 `AndromedaPkg/Driver/FontDxe/FontDxe.inf`
    - 36 字节开源 `ACPI/DSDT.aml` 头部桩
    - `HWFence Shmem` 内存隔离
    - 针对 `OS4.0.5.0.XOCCNXM` 驱动重新定位的 8 个 Post-ABL DXE 补丁
    - `OemPlatformLibXiaomi` 厂商扩展
    - 零配置 `android_ota` 更名分区映射
    - BootImg v4 输出。
  - 运行环境与注意事项：
    - 运行 `NO_AVB` 需将 `OS4.0.5.0.XOCCNXM` 自带 `abl_a`（`2026-11-01` 补丁，已硬编码返回 `AVB2`）更换为官方签名 `2026-01-30` 版 `abl.img`（`2026-01-01` 补丁，`ARB=0`；`xbl_a` 非签名区 0 差异无需刷写）。
- `sm8750/xiaomi-warsaw`（Redmi K90 Ultra / `warsaw` / 型号 `M332BF`，SM8750 / `PakalaPkg`）：
  - 锁定 HyperOS `OS4.0.8.0.XHPCNXM`（Android 17）单一原厂固件基线提取构建与静态校验，并附设备所有者提供的 PABL-FB 与 Android OTA Bridge 实机运行照片（照片对应构建版本见下文）。
  - 已实现：
    - 按 `haotian` 的 NO_AVB 适配流程完成（`supports_no_avb` 保持启用、`has_xiaomi_miproduct_noavb_patch=true`、不加载 `GlinkDxe` 与 `QRKSDxe`、不跳过 `TzDxeLA`/TA 加载）
    - 配合 NO_AVB 零空洞更名分区表使用（`xbmeta_a` / `qvmfw_a` / `qvmfw_b`）
    - `1280x2772` LTPO CMD 模式屏幕适配（原厂 `Panel_P12X_42_02_0a_dsc_cmd.xml`，原厂 `uefi.elf` 同时保留 `Panel_P11_*` 与 `Panel_P12X_*`）
    - 开源 `AndromedaPkg/Driver/FontDxe/FontDxe.inf`
    - 36 字节开源 `ACPI/DSDT.aml` 头部桩
    - 8 个 warsaw Post-ABL DXE 补丁
    - `OemPlatformLibXiaomi` 厂商扩展
    - 零配置 `android_ota` 更名分区映射
    - BootImg v4 输出。
  - 运行环境与注意事项：
    - 运行环境必须使用 3.0.302.0 版本的 ABL 和 XBL。
    - `dtbo` 中 `qcom,dsi-default-panel` 指向通用 `nt37801_wqhd_plus_vid`，而 `xiaomi,panel-id='P12X B'`、`Panel_P12X` XML 与触摸 `1280x2772` 均指向 P12X，当前按 P12X 适配；实机运行照片已确认该适配下菜单显示正常，`dtbo` 默认面板指针与最终点亮面板仍建议结合日志复核。
- `sm8750/xiaomi-annibale`（Redmi K90 / `annibale` / 内部代号 `P11` / 型号 `2510DRK44C`，SM8750 / `PakalaPkg`）：
  - 锁定 HyperOS `OS4.0.7.0.XPKCNXM`（Android 17）单一原厂固件基线（设备所有者 A 槽只读提取）构建，已由设备所有者刷入实机验证。
  - 已实现：
    - PABL-FB 菜单正常启动
    - 配合零空洞更名分区表（`xbmeta_a` / `qvmfw_a` / `qvmfw_b`）与尾随内核成功引导 Android 并正常使用
    - `1156x2510` CMD 模式屏幕适配（原厂 `Panel_P11_42_0d_0a_dsc_cmd.xml`）
    - 开源 `AndromedaPkg/Driver/FontDxe/FontDxe.inf`
    - 36 字节开源 `ACPI/DSDT.aml` 头部桩
    - `HWFence Shmem` 内存隔离（`xbl_config` 内存映射与 `warsaw`/`dada` 一致）
    - 8 个 Post-ABL DXE 补丁（含 `EXFG` 只读 I2C 外置电量计支持）
    - `OemPlatformLibXiaomi` 厂商扩展
    - 零配置 `android_ota` 更名分区映射
    - BootImg v4 输出。
- `sm8750/xiaomi-piano`（Xiaomi Pad 8 Pro / `piano` / 内部代号 `P81` / 型号 `25091RP04C`、`25091RP04G`，SM8750 / `PakalaPkg`）：
  - 锁定 HyperOS 4 `OS4.0.5.0.XPYCNXM`（Android 17）单一原厂固件基线提取构建并通过编译与静态校验。
  - 已实现：
    - `3200x2136` dual-DSI DSC 视频模式屏幕适配（原厂 `Panel_P81_35_02_0b_dualdsi_dsc_vid.xml`、`Panel_P81_42_02_0a_dualdsi_dsc_vid.xml`）
    - 开源 `AndromedaPkg/Driver/FontDxe/FontDxe.inf`
    - 36 字节开源 `ACPI/DSDT.aml` 头部桩
    - `HWFence Shmem` 内存隔离
    - 8 个 Post-ABL DXE 二进制补丁（含 `EXFG` 只读 I2C 外置电量计支持）
    - `OemPlatformLibXiaomi` 厂商扩展
    - `PcdOemReportWifiOnlyNoImei=TRUE`（Wi-Fi 平板、无基带）
    - BootImg v4 输出。
  - 验证状态：
    - 设备所有者已在早期 v2.x 构建（配合 NO_AVB 分区表与尾随内核）实机启动 Android 并取得 KernelSU root；本基线配置已完成编译与静态校验，最终镜像待实机复核。
- `sm8750/xiaomi-bixi`（Xiaomi MIX Flip 2 / `bixi` / 内部代号 `O8` / 型号 `2505APX7BC`、`2505APX7BG`，SM8750 / `PakalaPkg`）：
  - 锁定 HyperOS 4 `OS4.0.4.0.XOHCNXM`（Android 17）单一原厂固件基线提取构建，已在同版本真机上完成全流程实测验证。
  - 已实现：
    - 展开内屏 `1224x2912` LTPO CMD 模式屏幕适配（原厂 `Panel_O8_42_02_0a_prim_ltpo_dsc_cmd.xml` 与外屏 `Panel_O8_42_02_0a_sec_dsc_cmd.xml`，顶部居中挖孔安全区 `PcdPablTopSafeAreaPx = 120`）
    - 开源 `AndromedaPkg/Driver/FontDxe/FontDxe.inf`
    - 36 字节开源 `ACPI/DSDT.aml` 头部桩与 72 字节空 Linux FDT 占位桩
    - `HWFence Shmem` 内存隔离（与同平台 `haotian` / `dada` 一致）
    - 针对 `OS4.0.4.0.XOHCNXM` 独立定位的 8 个 Post-ABL DXE 补丁（含 `EXFG` 只读 I2C 外置电量计与 `PmicDxe` 跳板）
    - `OemPlatformLibXiaomi` 厂商扩展（HyperOS 4 `InjectMiProductMountEntries` 热补丁与 `Vol Up + Vol Down` 快捷键）
    - 省略 `GlinkDxe` 与 `QRKSDxe`
    - 零空洞 `xbmeta_a` / `qvmfw_a` / `qvmfw_b` 布局与 `pabl_ota_bridge` 零配置自动识别
    - 静态 `no_avb_vbh` 兜底（4 分区原厂链 `18496` 字节，`digest_sha256` 为 `7a772d96fee3ab51ee8278fb94a00ddc98c310bc28c7a360b2e7efd2ab8c5b4a`）
    - BootImg v4 输出（`uefi_bixi_nosb_v4.img`）。
  - 运行环境与注意事项：
    - `OS4.0.4.0.XOHCNXM` 自带 `abl.img` 已移除 `LoadImageNoAuth` 路径；启动 `NO_AVB` 需配对官方签名 `OS3.0.6.0.WOHCNXM` `abl.img`（SHA-256 `711de955b0444b5a8d4b220f0eb1b4b25712f4c9ea81f39a66949d0ee91e99ec`，保留 `LoadImageNoAuthWrapper`，MBN v7 元数据与 ARB 版本与 `OS4.0.4.0` 一致，无需替换 `xbl`）。
    - 引导进入 PABL-FB 菜单时需展开内屏显示 `1224x2912` 画面；国行设备（`hwc=CN`）在 `Locked + NO_AVB` 冷启动时旧版 `abl` 会触发约 1 秒的 `CheckSwRom` 双跳并由 PABL-FB 的 `ClearXiaomiVersionMismatchBcb()` 自动清理，锁态下须保持原厂 `kernel_size=0` Recovery，冷启按住 `Vol Up + Vol Down` 进入菜单时需持续按住跨过首次重跳。
- `sm8735/xiaomi-onyx`（Redmi Turbo 4 Pro / `onyx` / 型号 `25053RT47C`，SM8735 / `PakalaPkg`（`silicon: Sm8750`））：
  - 锁定 HyperOS `OS4.0.4.0.XOLCNXM`（Android 17）单一原厂固件基线提取构建，并已在真机完成实测验证（详见下文专项说明）。
  - 已实现：
    - 配合零空洞更名分区表（`xbmeta_a` / `qvmfw_a` / `qvmfw_b`）启动 PABL-FB
    - `OS4.0.4.0` 官方系统与基于其底层的 `OS4.0.100.2` 移植包均可引导进入 Android（清数据后默认 GREEN 模式与 `noavb-orange` 模式均正常）
    - 全量 OTA（A→B）与尾随内核刷写实测通过
    - `1280x2772` AMOLED DSC VID 模式屏幕适配（原厂 `Panel_O10U_42_02_0a` / `Panel_O10U_42_02_0b`）
    - 开源 `AndromedaPkg/Driver/FontDxe/FontDxe.inf`
    - 36 字节开源 `ACPI/DSDT.aml` 头部桩
    - 8 个针对 `OS4.0.4.0.XOLCNXM` 驱动重新定位的 Post-ABL DXE 补丁（含只读 `EXFG` 电量计与 `PmicDxe` 跳板）
    - `OemPlatformLibXiaomi` 厂商扩展
    - Tuna SoC DTB 校验
    - BootImg v4 输出。
  - 运行环境与注意事项：
    - 启动 `NO_AVB` 需配对取自 `OS3.0.11.0.WOLCNXM`（bootloader `3.0.306.0`）的旧版 `abl`（仅需 `abl`，无需 `xbl`）。
- `sm8475/xiaomi-mayfly`（Xiaomi 12S / `mayfly` / 内部代号 `L3S`，SM8475 / Cape / `WaipioPkg`）：
  - 锁定 `FACTORY-MAYFLY-22.06.22_12.0` 单一工厂固件基线提取构建并在 HyperOS `OS3.0.3.0.VLTCNXM` 真机上完成全功能实测验证。
  - 已实现：
    - PABL-FB 菜单引导
    - Super 健康检查（可配置 `PcdPablSuperRequiredPartitions`）
    - PM8350B QBG 实时电池电压显示（无 `EXFG` / 免 `ProjectInfoDxe` 的原生只读 SPMI QBG 电量采样）
    - 非 NO_AVB RPMB 隐藏与拦截（`PcdPablNoAvbSupported = FALSE`，通过补丁跳过 Post-ABL 下的 TZ/TA 加载并彻底关掉 RPMB 读写与信息展示）
    - AVB2 透传尾随引导进入 Android（用于引导无 AVB 签名的宽容内核及 DSU 测试）
    - `1080x2400` AMOLED CMD 模式屏幕适配
    - 开源 `AndromedaPkg/Driver/FontDxe/FontDxe.inf`
    - 36 字节开源 `ACPI/DSDT.aml` 头部桩
    - 8 个 Post-ABL DXE 二进制补丁
    - BootImg v4 输出。
  - 平台差异：
    - 项目首台非 NO_AVB 机型的参考实现；无 `DATAEXT`、`init_boot`、`pvmfw`、`system_dlkm` 分区。

## 硬件与固件基线对比

| 项目 | Xiaomi 15 Pro（`haotian` / `O2`） | Xiaomi 15（`dada` / `O3`） |
| --- | --- | --- |
| 机型 / 代号 / 型号 | `haotian` / `24101PNB7C` / `2410DPN6CC` | `dada` / `24129PN74C` / `24129PN74G` / `24129PN74I` |
| SoC / 平台 | Qualcomm SM8750（`Pakala`） | Qualcomm SM8750（`Pakala`） |
| 显示面板 | `1440x3200` LTPO Single-DSI CMD OLED（`Panel_O2_42_02_0a_ltpo_dsc_cmd.xml`、`sprconfig_o2_42_02_0a_dsc_cmd.xml`，已启用 `PcdPablTopSafeAreaPx = 120` 顶部安全区规避居中挖孔） | `1200x2670` LTPO Single-DSI CMD OLED（`Panel_O3_36_02_0b_ltpo_dsc_cmd.xml`、`Panel_O3_42_0d_0a_ltpo_dsc_cmd.xml`、`sprconfig_o3_*`，已启用 `PcdPablTopSafeAreaPx = 120` 顶部安全区规避居中挖孔） |
| 控制台列 / 行 | `180` 列 x `168` 行 | `150` 列 x `140` 行 |
| 引导与系统分区 | LUN4 `boot_a/b`（96 MiB）、`init_boot_a/b`（8 MiB）、`vendor_boot_a/b`（96 MiB）、`dtbo_a/b`（24 MiB）；LUN0 `logfs`（8 MiB）、`misc`（4 MiB） | 同左（LUN4 `boot_a/b` 96 MiB、`init_boot_a/b` 8 MiB、`vendor_boot_a/b` 96 MiB、`dtbo_a/b` 24 MiB、`recovery_a/b` 100 MiB；LUN0 `logfs` 8 MiB、`misc` 4 MiB） |
| BootImg 与厂商库 | BootImg v4（`pagesize=4096`，`uefi_haotian_nosb_v4.img`），绑定 `OemPlatformLibXiaomi.inf` | BootImg v4（`pagesize=4096`，`uefi_dada_nosb_v4.img`），绑定 `OemPlatformLibXiaomi.inf` |
| 字体驱动回退 | 原厂 `uefi.elf` 无 `FontDxe`，使用开源 `AndromedaPkg/Driver/FontDxe/FontDxe.inf`（ACPI 使用 36 字节开源 `DSDT.aml` 桩） | 原厂 `uefi.elf` 无 `FontDxe`，使用开源 `AndromedaPkg/Driver/FontDxe/FontDxe.inf`（ACPI 使用 36 字节开源 `DSDT.aml` 桩） |

## 内存映射与 `HWFence Shmem` 隔离（`haotian` / `dada` 通用）

`haotian` 与 `dada` 的原厂 `xbl_config.elf` 设备树布局及 `vendor_boot.img` 内核 DTB `/reserved-memory` 完全一致，`PlatformMemoryMapLib` 对两者采用同一保护性调整：

| 区域名称 | 起始地址 / 大小 | 说明 |
| --- | --- | --- |
| `Global SYNC` | `0x82600000`（`0x00100000`） | 全局同步保留区 |
| `Display Demura` | `0xA3500000`（`0x02C80000`） | 显示 Demura 保留区（同时覆盖原厂 DTB `ramoops-region` `0xA3500000..0xA3900000`） |
| `FD Reserved I` | `0xA7000000`（`0x00400000`） | 原厂 UEFI 固件描述符加载区（XBLCore TE 位于 `0xA7001F38`，`SecProtocolFinderLib` 解析 `SchedIntf`=`0xA703CE48`、`SecDtb`=`0xA703C0E8`） |
| `DBI Dump` | `0xB81C0000`（`0x05770000`） | DBI 异常转储保留区 |
| `DXE Heap` | `0xBD930000`（`0x174D0000`） | 截断在 `0xD4E00000` 之前，避开原厂 DTB `hwfence-shmem` 保留窗口 |
| `HWFence Shmem` | `0xD4E00000`（`0x00300000`） | 保护原厂 DTB `/reserved-memory/hwfence-shmem`（`0xD4E23000..0xD5100000`）免受 DXE 堆写入 |
| `Kernel Log` | `0xF3000000`（`0x00200000`） | 热重启 UEFI 环形日志与按需 Linux `ramoops` 窗口（位于原厂 `trust_ui_vm_region@f3800000` 下方空闲区间） |
| `Display Reserved` | `0xFC800000`（`0x02B00000`） | 显示帧缓冲保留区 |
| `UEFI FD` | `0xFF300000`（`0x00400000`） | PABL-FB UEFI 固件加载区 |

`PlatformConfigurationMapLib` 中的 `DloadCookieAddr`（`0x01FD9000`）与 `DRAM_CLK_PERIOD_ADDR`（`0x240BA050`）已分别与 `haotian` 及 `dada` 原厂 `xbl_config.elf` 核对一致，同时关闭了多线程 FV 解压与零售自动刷写 `logfs` 等 Post-ABL 不兼容开关。

## 小米厂商扩展（`OemPlatformLibXiaomi`）与 HyperOS 4 NO_AVB 适配

HyperOS 4（如 `haotian` `OS4.0.5.0.XOBCN` 与 `dada` `OS4.0.5.0.XOCCNXM`）一阶段 `/init`（或 KSU-LKM 下的 `/init.real`）在 `android::fs_mgr::ReadDefaultFstab()` 内联的 `InjectMiProductMountEntries` 中会对 `/mnt/vendor/mi_product` 动态注入 `ext4` 与 `erofs` 两个硬编码挂载项，并显式写入 `fs_mgr_flags |= 0x0004D401`（其中 bit 14 `0x4000` 为 `avb` 标志，且绑定 `vbmeta_partition = "vbmeta"`）。实测检查 `dada` `OS4.0.5.0.XOCCNXM` `init_boot.img` 的 `/init` ELF，`InjectMiProductMountEntries` 与 `0x0004D401` 装载指令对（`0x1530a8`，`w19`）均与 `OemPlatformLibXiaomi` 特征完全匹配。

`OemPlatformLibXiaomi` 在 `BootLinux` 触发 `ShouldStripFirstStageAvb()` 时，通过 `OemPlatformPatchFirstStageInit()` 对内存中的一阶段 `init` / `init.real` ELF 执行按需特征扫描与热补丁：

- 仅当 ELF 中存在 `"InjectMiProductMountEntries"` 符号特征串时才启用扫描（HyperOS 3 不触发，安全跳过）。
- 匹配装载 `0x0004D401` 的 AArch64 指令对（`MOVZ Wd, #0xD401` + `MOVK Wd, #0x4, LSL #16` 及其反序形式），将低 16 位立即数改写为 `0x9401`（即 `0x0004D401 -> 0x00049401`），精准清除 bit 14 `avb` 标志位并保留其余标志（`wait`、`first_stage_mount`、`slotselect`、`logical`、`nofail`）。

### PABL-FB 专用快捷键覆写（`Vol Up + Vol Down`）

小米设备原厂 ABL 将单按 `Vol Down` 固定分配给原厂 Fastboot、单按 `Vol Up` 分配给原厂 Recovery，若沿用通用 `SCAN_DOWN` 快捷键会在按键阶段直接与原厂 ABL 快捷键冲突。`OemPlatformLibXiaomi` 通过 `OemPlatformGetFastbootHotkey()` 将 `LinuxLoader` 判定进入 PABL-FB 菜单的快捷键覆写为 `SCAN_ESC`（`0x17`）：

- 依据原厂 `ButtonsDxe.efi` 键码映射（`haotian` 与 `dada` 二进制完全一致），同时按住音量上与音量下（`VOL+` + `VOL-`）时驱动输出 `ScanCode = 0x17`（`SCAN_ESC`）。
- 正常开机或重启过程中，在原厂 ABL 移交至 Post-ABL UEFI 后同时按住 `Vol Up + Vol Down`，即可拦截并进入 PABL-FB Fastboot 菜单（包括从 Recovery 接力或默认目标为 Android / UEFI ESP 时）。
- `MenuKeysDetection` 对 `SCAN_ESC` 不执行任何菜单移动或确认动作，同时 `GetKeyPress()` 在读取后立即重置按键缓冲，不会导致进入菜单后误触发操作。

## Post-ABL DXE 二进制兼容性补丁（共 8 个驱动）

各机型均对各自原厂 `uefi.elf` 提取的以下 8 个驱动实施了 Post-ABL 兼容性补丁（均不加载 `GlinkDxe` 与 `QRKSDxe`）。其中 Xiaomi 15 Ultra 的 `OS4.0.5.0.XOACNXM` 固件中 `ClockDxe`、`SPMIDxe`、`QcomWDogDxe`、`UsbConfigDxe`、`EXFG` 与 `haotian` 原厂未打补丁字节完全一致，而 `UFSDxe`、`PmicDxe`、`QcomChargerDxeLA` 属于较新构建批次，内部偏移已重新逆向验证（且已核实 `PmicDxe` 补丁区间无 `.reloc` 重定位项）：

### Xiaomi 15 Pro（`haotian`）补丁偏移

- `ClockDxe.efi`（`@0x040E4 -> 13000014`）：跳过 `Clock_DriverInit` 末尾的 SM8750 CESTA 重初始化循环，保留原厂 ABL 建立的显示时钟与 DSI Auto-Refresh 状态。
- `SPMIDxe.efi`（`@0x0157C -> 00008052c0035fd6`、`@0x02DC0 -> 00008052c0035fd6`）：拦截 SPMI 写路径并跳过 Post-ABL 二次初始化。
- `QcomWDogDxe.efi`（`@0x02450 -> 00008052c0035fd6`）：跳过二次看门狗初始化。
- `UFSDxe.efi`（`@0x0AFA8 -> 210080d2fe050094`、`@0x1201C -> e00313aa0100805254fcff9703000014`、`@0x1BC94 -> 00008052c0035fd6`）：保留原厂 ABL 初始化好的 UFS 控制器状态并跳过二次 IOMMU 配置。
- `UsbConfigDxe.efi`（`@0x03FE4 -> 6e000014`、`@0x04BF8 -> 09000014`）：跳过二次 USB IOMMU 绑定并在 `ExitBootServices` 时保留 USB0 控制器状态。
- `EXFG.efi`（`@0x01828 -> 0b000014`）：在 `ExFg_Init` 中强制跳过 `cp_i2c_init` 电荷泵 I2C 写初始化序列，使小米外置电量计驱动仅执行只读 I2C 遥测查询（加载于 `APRIORI.inc` 中 `I2CDxe` 之后、`SPMIDxe` 之前）。
- `PmicDxe.efi`（`@0x15DAC -> 00008052c0035fd6`、`@0x1F894 -> 00008052c0035fd6`、`@0x17350` 176 字节 AArch64 跳板）：跳过 `pm_post_pmic_initialization` 并对 SPMI 长写包装函数实施写保护；同时将 `pm_chg_get_vbatt` 重定向为通过 `gBS->LocateProtocol` 获取只读 `EXFG` 协议（`0a6063f5-8fea-4c48-9143-911c2a8e7eb6`）并调用 `EFI_GetOneVbat` 读取真实电池电压。
- `QcomChargerDxeLA.efi`（`@0x0DDB8 -> e0031faa`、`@0x0DDC0 -> 22038052`）：跳过依赖 SPMI 写的 `BATT_THERM` ADC 温度查询并固定返回 `25` °C，使 `ChargerExDxe` 在只读 PMIC 环境下为 Fastboot UI 与低电量刷机阈值保护提供实时电池电压查询。

### Xiaomi 15（`dada` / `OS4.0.5.0.XOCCNXM`）补丁偏移

- `ClockDxe.efi`（`@0x040E4 -> 13000014`）：同 `haotian`。
- `SPMIDxe.efi`（`@0x0157C -> 00008052c0035fd6`、`@0x02DC0 -> 00008052c0035fd6`）：同 `haotian`。
- `QcomWDogDxe.efi`（`@0x02450 -> 00008052c0035fd6`）：同 `haotian`。
- `UsbConfigDxe.efi`（`@0x03FE4 -> 6e000014`、`@0x04BF8 -> 09000014`）：同 `haotian`。
- `EXFG.efi`（`@0x01828 -> 0b000014`）：同 `haotian`。
- `UFSDxe.efi`（`@0x0AFA8 -> 210080d2fe050094`、`@0x12050 -> e00313aa0100805254fcff9703000014`、`@0x1BCCC -> 00008052c0035fd6`）：适配 `OS4.0.5.0.XOCCNXM` 偏移（`bl` 相对目标 `0x111a8` 保持一致）。
- `PmicDxe.efi`（`@0x15DC8 -> 00008052c0035fd6`、`@0x1F9B4 -> 00008052c0035fd6`、`@0x1736C` 176 字节 AArch64 跳板）：适配 `OS4.0.5.0.XOCCNXM` 偏移，跳板绑定当前版本 `gBS`（`0x3CC18`）、`gEfiExFgProtocolGuid`（`0x35268`）与 `.data` 未引用缓存槽位（`0x3FE50`）。
- `QcomChargerDxeLA.efi`（`@0x0DDF8 -> e0031faa`、`@0x0DE00 -> 22038052`）：跳过 `BATT_THERM` ADC 查询并固定返回 `25` °C。

### Xiaomi 15 Ultra（`xuanyuan` / `OS4.0.5.0.XOACNXM`）补丁偏移

- `ClockDxe.efi`（`@0x040E4 -> 13000014`）：同 `haotian`。
- `SPMIDxe.efi`（`@0x0157C -> 00008052c0035fd6`、`@0x02DC0 -> 00008052c0035fd6`）：同 `haotian`。
- `QcomWDogDxe.efi`（`@0x02450 -> 00008052c0035fd6`）：同 `haotian`。
- `UFSDxe.efi`（`@0x0AFA8 -> 210080d2fe050094`、`@0x12050 -> e00313aa0100805254fcff9703000014`、`@0x1BCCC -> 00008052c0035fd6`）：适配 `OS4.0.5.0.XOACNXM` 偏移，保留 ABL 初始化的 UFS 控制器状态并跳过二次 IOMMU / UFS 初始化。
- `UsbConfigDxe.efi`（`@0x03FE4 -> 6e000014`、`@0x04BF8 -> 09000014`）：同 `haotian`。
- `EXFG.efi`（`@0x01828 -> 0b000014`）：同 `haotian`。
- `PmicDxe.efi`（`@0x15DB8 -> 00008052c0035fd6`、`@0x1F9A4 -> 00008052c0035fd6`、`@0x1735C` 176 字节 AArch64 跳板）：按 15U `OS4.0.5.0.XOACNXM` 原厂 `PmicDxe.efi` 独立定位与校验；跳板将 `pm_chg_get_vbatt` 重定向到只读 `EXFG` 协议的 `EFI_GetOneVbat`，并跳过二次 PMIC 初始化与 SPMI 长写。
- `QcomChargerDxeLA.efi`（`@0x0DDF8 -> e0031faa`、`@0x0DE00 -> 22038052`）：按 15U `OS4.0.5.0.XOACNXM` 原厂 `QcomChargerDxeLA.efi` 独立定位，跳过 `BATT_THERM` ADC 查询并固定返回 `25` °C。
- 全部 8 个驱动补丁区间已核实无 `.reloc` 重定位冲突；原厂内层 Freeform 清单包含 88 项 RawFiles（补齐 `Panel_P11_42_0d_0a_p10_dsc_cmd.xml` 与 `Panel_P12X_42_02_0a_dsc_cmd.xml`）。

### Redmi K90 Ultra（`warsaw` / `OS4.0.8.0.XHPCNXM`）补丁偏移

- `ClockDxe.efi`（`@0x040E4 -> 13000014`）：跳过 `Clock_DriverInit` 末尾的二次时钟重初始化循环。
- `SPMIDxe.efi`（`@0x0157C -> 00008052c0035fd6`、`@0x02DC0 -> 00008052c0035fd6`）：拦截 SPMI 写路径并跳过 Post-ABL 二次初始化。
- `QcomWDogDxe.efi`（`@0x02450 -> 00008052c0035fd6`）：跳过二次看门狗初始化。
- `UsbConfigDxe.efi`（`@0x03FE4 -> 6e000014`、`@0x04BF8 -> 09000014`）：跳过二次 USB IOMMU 绑定并在 `ExitBootServices` 时保留 USB0 控制器状态。
- `EXFG.efi`（`@0x01828 -> 0b000014`）：跳过电荷泵 I2C 写初始化，保留只读 I2C 遥测。
- `UFSDxe.efi`（`@0x0AFA8 -> 210080d2fe050094`、`@0x12050 -> e00313aa0100805254fcff9703000014`、`@0x1BCCC -> 00008052c0035fd6`）：保留 ABL 初始化的 UFS 控制器状态并跳过二次 IOMMU / UFS 初始化。
- `PmicDxe.efi`（`@0x15DB8 -> 00008052c0035fd6`、`@0x1F9A4 -> 00008052c0035fd6`、`@0x1735C` 176 字节 AArch64 跳板）：跳过二次 PMIC 初始化并对 SPMI 长写包装函数实施写保护；跳板将 `pm_chg_get_vbatt` 重定向到只读 `EXFG` 协议的 `EFI_GetOneVbat`，绑定 `gBS`（`0x3CCA8`）、`gEfiExFgProtocolGuid`（`0x35268`）与 `.data` 缓存槽位（`0x40FE8`）。
- `QcomChargerDxeLA.efi`（`@0x0E218 -> e0031faa`、`@0x0E220 -> 22038052`）：跳过 `BATT_THERM` ADC 查询并固定返回 `25` °C。

### Redmi K90（`annibale` / `OS4.0.7.0.XPKCNXM`）补丁偏移

- `ClockDxe.efi`（`@0x040E4 -> 13000014`）、`SPMIDxe.efi`（`@0x0157C`、`@0x02DC0 -> 00008052c0035fd6`）、`QcomWDogDxe.efi`（`@0x02450 -> 00008052c0035fd6`）、`UFSDxe.efi`（`@0x0AFA8`、`@0x12050`、`@0x1BCCC`）、`UsbConfigDxe.efi`（`@0x03FE4`、`@0x04BF8`）：与 `warsaw` 原厂未打补丁字节完全一致，偏移沿用。
- `EXFG.efi`（`@0x01828 -> 0b000014`）：二进制与 `warsaw` 不同，但经 `ExFg_Init` 中 `cp_i2c_init` 调用分支独立定位确认偏移相同，跳过电荷泵 I2C 写初始化，保留只读 I2C 遥测。
- `PmicDxe.efi`（`@0x15DB8 -> 00008052c0035fd6`、`@0x1F9A4 -> 00008052c0035fd6`、`@0x1735C` 176 字节 AArch64 跳板）：三点偏移与 `warsaw` 相同（`pm_post_pmic_initialization` 特征常量、SPMI 长写包装、`pm_chg_get_vbatt` 入口均独立验证）；跳板绑定当前版本 `gBS`（`0x3CC18`）、`gEfiExFgProtocolGuid`（`0x35268`）与 `.data` 缓存槽位（`0x40FE8`），与 `warsaw` 跳板仅差 1 字节。
- `QcomChargerDxeLA.efi`（`@0x0DE98 -> e0031faa`、`@0x0DEA0 -> 22038052`）：经 `BATT_THERM` 字符串唯一引用重新定位，相对 `warsaw`（`0x0E218`/`0x0E220`）前移 `0x380`；跳过 `BATT_THERM` ADC 查询并固定返回 `25` °C。
- 全部 8 个驱动补丁区间已核实无 `.reloc` 重定位冲突。

### Xiaomi Pad 8 Pro（`piano` / `OS4.0.5.0.XPYCNXM`）补丁偏移

- `ClockDxe.efi`（`@0x040E4 -> 13000014`）：跳过 `Clock_DriverInit` 末尾的 SM8750 CESTA 重初始化循环。
- `SPMIDxe.efi`（`@0x0157C -> 00008052c0035fd6`、`@0x02DC0 -> 00008052c0035fd6`）：拦截 SPMI 写路径并跳过 Post-ABL 二次初始化。
- `QcomWDogDxe.efi`（`@0x02450 -> 00008052c0035fd6`）：跳过二次看门狗初始化。
- `UFSDxe.efi`（`@0x0AFA8 -> 210080d2fe050094`、`@0x12050 -> e00313aa0100805254fcff9703000014`、`@0x1BCCC -> 00008052c0035fd6`）：与 `dada` `OS4.0.5.0.XOCCNXM` 一致，保留 ABL 初始化的 UFS 控制器状态并跳过二次 IOMMU / UFS 初始化。`QRKSDxe` 按仓库统一方案省略，不再需要早期适配在 `UFSDxe` `GPTListenerInit`（`0x13884`）上的临时补丁。
- `UsbConfigDxe.efi`（`@0x03FE4 -> 6e000014`、`@0x04BF8 -> 09000014`）：跳过二次 USB IOMMU 绑定并在 `ExitBootServices` 时保留 USB0 控制器状态。
- `EXFG.efi`（`@0x01830 -> 0b000014`）：相对 `dada` / `warsaw`（`0x01828`）后移 8 字节，按 piano 原厂驱动独立定位；跳过电荷泵 I2C 写初始化，保留只读 I2C 遥测。
- `PmicDxe.efi`（`@0x15DB8 -> 00008052c0035fd6`、`@0x1F9A4 -> 00008052c0035fd6`、`@0x1735C` 176 字节 AArch64 跳板）：按 piano 原厂版本重算跳板绑定地址，将 `pm_chg_get_vbatt` 重定向至只读 `EXFG` 协议的 `EFI_GetOneVbat`。
- `QcomChargerDxeLA.efi`（`@0x0DDF8 -> e0031faa`、`@0x0DE00 -> 22038052`）：跳过 `BATT_THERM` ADC 查询并固定返回 `25` °C。
- 全部 8 个驱动补丁区间已核实无 `.reloc` 重定位冲突。

### Xiaomi MIX Flip 2（`bixi` / `OS4.0.4.0.XOHCNXM`）补丁偏移

- `ClockDxe.efi`（`@0x040E4 -> 13000014`）：跳过 `Clock_DriverInit` 末尾的 SM8750 CESTA 重初始化循环，保留原厂 ABL 显示时钟与 DSI Auto-Refresh 状态。
- `SPMIDxe.efi`（`@0x0157C -> 00008052c0035fd6`、`@0x02DC0 -> 00008052c0035fd6`）：拦截 SPMI 写路径并跳过 Post-ABL 二次初始化。
- `QcomWDogDxe.efi`（`@0x02450 -> 00008052c0035fd6`）：跳过二次看门狗初始化。
- `UFSDxe.efi`（`@0x0AFA8 -> 210080d2fe050094`、`@0x12050 -> e00313aa0100805254fcff9703000014`、`@0x1BCCC -> 00008052c0035fd6`）：与 `dada` / `xuanyuan` 一致，保留 ABL 初始化的 UFS 控制器状态并跳过二次 IOMMU / UFS 初始化。
- `UsbConfigDxe.efi`（`@0x03FE4 -> 6e000014`、`@0x04BF8 -> 09000014`）：跳过二次 USB IOMMU 绑定并在 `ExitBootServices` 时保留 USB0 控制器状态。
- `EXFG.efi`（`@0x0182C -> 0b000014`）：相对 `dada` / `warsaw`（`0x01828`）后移 4 字节，按 `bixi` 原厂驱动独立定位；跳过电荷泵 I2C 写初始化，仅保留只读 I2C 遥测。
- `PmicDxe.efi`（`@0x15DB8 -> 00008052c0035fd6`、`@0x1F9E0 -> 00008052c0035fd6`、`@0x17398` 176 字节 AArch64 跳板）：按 `bixi` `OS4.0.4.0.XOHCNXM` 原厂驱动独立定位与验证；跳过二次 PMIC 初始化并写保护 SPMI 长写包装，跳板将 `pm_chg_get_vbatt` 重定向至只读 `EXFG` 协议的 `EFI_GetOneVbat`，绑定 `gBS`（`0x3CC18`）、`gEfiExFgProtocolGuid`（`0x35268`）与 `.data` 缓存槽位（`0x40FE8`）。
- `QcomChargerDxeLA.efi`（`@0x0DEB8 -> e0031faa`、`@0x0DEC0 -> 22038052`）：经 `BATT_THERM` 字符串唯一引用定位，跳过 `BATT_THERM` ADC 查询并固定返回 `25` °C。
- 全部 8 个驱动补丁区间已核实无 `.reloc` 重定位冲突；原厂内层 Freeform 清单包含 88 项 RawFiles（含展开内屏 `Panel_O8_42_02_0a_prim_ltpo_dsc_cmd.xml` 与外屏 `Panel_O8_42_02_0a_sec_dsc_cmd.xml`），原厂固件基线 `uefi.elf`（`83649998...`）、`vendor_boot.img`（`42fd4205...`）与 Android DTB（`a479b122...`）均锁定于 `config/devices/sm8750/xiaomi-bixi.json`。

### Redmi Turbo 4 Pro（`onyx` / `OS4.0.4.0.XOLCNXM`）补丁偏移

- `ClockDxe.efi`（`@0x04200 -> 13000014`）：跳过 `Clock_DriverInit` 末尾的二次时钟重初始化循环（`onyx` 的 `ClockDxe` 与 `dada` 为不同构建，偏移不沿用 `0x040E4`）。
- `SPMIDxe.efi`（`@0x0157C -> 00008052c0035fd6`、`@0x02DC0 -> 00008052c0035fd6`）：拦截 SPMI 写路径并跳过 Post-ABL 二次初始化。
- `QcomWDogDxe.efi`（`@0x02450 -> 00008052c0035fd6`）：跳过二次看门狗初始化。
- `UFSDxe.efi`（`@0x0AFA8 -> 210080d2fe050094`、`@0x12050 -> e00313aa0100805254fcff9703000014`、`@0x1BCCC -> 00008052c0035fd6`）：保留原厂 ABL 初始化好的 UFS 控制器状态并跳过二次 IOMMU / UFS 初始化。
- `UsbConfigDxe.efi`（`@0x03FE4 -> 6e000014`、`@0x04BF8 -> 09000014`）：跳过二次 USB IOMMU 绑定并在 `ExitBootServices` 时保留 USB0 控制器状态。
- `EXFG.efi`（`@0x01828 -> 0b000014`）：在 `ExFg_Init` 中跳过电荷泵 I2C 写初始化序列，只保留只读 I2C 遥测查询。
- `PmicDxe.efi`（`@0x16B34 -> 00008052c0035fd6`、`@0x207DC -> 00008052c0035fd6`、`@0x18110` 176 字节 AArch64 跳板）：跳过二次 PMIC 初始化并对 SPMI 长写包装函数实施写保护；跳板将 `pm_chg_get_vbatt` 重定向到只读 `EXFG` 协议的 `EFI_GetOneVbat`，绑定 `gBS`（`0x3C740`）、`gEfiExFgProtocolGuid`（`0x36268`）与 `.data` 缓存槽位（`0x40FF8`）。
- `QcomChargerDxeLA.efi`（`@0x0DD00 -> e0031faa`、`@0x0DD08 -> 22038052`）：跳过 `BATT_THERM` ADC 查询并固定返回 `25` °C。
- 全部 8 个驱动补丁区间已核实无 `.reloc` 重定位冲突。

`warsaw` 的原厂 `uefi.elf` 无 `FontDxe`，统一使用仓库内置开源实现 `AndromedaPkg/Driver/FontDxe/FontDxe.inf` 与 36 字节开源 `ACPI/DSDT.aml` 头部桩；原厂 `dtbo` 的 `qcom,dsi-default-panel` 指向通用 `nt37801_wqhd_plus_vid`，但 `xiaomi,panel-id='P12X B'`、原厂 `Panel_P12X_42_02_0a_dsc_cmd.xml` 与触摸坐标 `1280x2772` 均指向 P12X，当前按 P12X 适配；实机运行照片已确认该适配下菜单显示正常，`dtbo` 默认面板指针与最终点亮面板仍建议结合日志复核。

> [!CAUTION]
> **未经对目标版本原厂固件逆向验证前，严禁跨版本或跨机型直接套用 `SPMIDxe`、`PmicDxe`、`EXFG` 或 `QcomChargerDxeLA` 二进制补丁偏移；错误的 PMIC / SPMI 寄存器或 I2C 电荷泵写操作可能导致供电异常甚至永久损坏设备硬件。**
>
> 由于 `QcomChargerDxeLA.efi` 的 `BATT_THERM` 温度采样已被补丁替换为恒定返回 `25` °C，Post-ABL UEFI / Fastboot 运行期间软件层无法感知真实电池温度，UEFI 阶段的软件过温与低温充电保护处于失效状态。**严禁在高温、低温、散热不良或无人值守状态下长时间停留在 Post-ABL UEFI / Fastboot 界面连接电源或充电，否则可能因电池异常发热引发鼓包、热失控起火、永久损坏硬件甚至造成人身伤害事故**（引导进入操作系统内核或重启回原厂 ABL 后将恢复由各自驱动接管温控）。
>
> **在完成原厂完整分区备份、且确认已刷回目标系统版本对应的完整原厂签名镜像之前，严禁执行 Bootloader 回锁操作（如 `fastboot oem lock` / `flash_all_lock`），否则将导致不可逆的启动失败或设备变砖。**

## 试机验证与分区备份建议

1. 备份关键原厂分区：在任何刷写操作前，先通过 `adb`（root）或 9008 模式完整备份 `boot_a`/`boot_b`、`init_boot_a`/`init_boot_b`、`vendor_boot_a`/`vendor_boot_b`、`dtbo_a`/`dtbo_b`、`vbmeta_a`/`vbmeta_b`、`vbmeta_system_a`/`vbmeta_system_b`、`gpt_main4`、`persist`、`modemst1`、`modemst2`、`fsg`、`fsc` 与 `devinfo`。
2. 优先非破坏性内存引导：在已解锁 Bootloader 的设备上进入原厂 Fastboot 后，优先使用以下命令从内存试启动 PABL-FB（不改写物理 `boot` 分区）：

```powershell
# Xiaomi 15 Pro (haotian)
fastboot boot output/target/product/sm8750/xiaomi-haotian/nosb_debug/images/uefi_haotian_nosb_v4.img

# Xiaomi 15 (dada)
fastboot boot output/target/product/sm8750/xiaomi-dada/nosb_debug/images/uefi_dada_nosb_v4.img

# Redmi K90 Ultra (warsaw)
fastboot boot output/target/product/sm8750/xiaomi-warsaw/nosb_debug/images/uefi_warsaw_nosb_v4.img

# Xiaomi Pad 8 Pro (piano)
fastboot boot output/target/product/sm8750/xiaomi-piano/nosb_debug/images/uefi_piano_nosb_v4.img

# Xiaomi MIX Flip 2 (bixi)
fastboot boot output/target/product/sm8750/xiaomi-bixi/nosb_debug/images/uefi_bixi_nosb_v4.img
```

1. Android OTA Bridge（`android_ota`）说明：使用 `scripts/gpt_tool.py`（`noavb-rename`）生成零空洞更名 LUN4 分区表（`xbmeta_a` / `qvmfw_a` / `qvmfw_b`）后，`pabld` 会零配置自动发现更名分区并在 `update_engine` 私有命名空间内动态符号链接为 `vbmeta_a`、`pvmfw_a`、`pvmfw_b`（动态解析 `/dev/block/bootdevice/by-name`；旧版打洞用户安装新版模块时自动备份并原地迁移）；同时针对 HyperOS 4 的 `update_engine_lazy` 懒加载服务架构与 KernelSU `ksu` 域权限，模块自动识别 `update_engine_lazy` / `update_engine_resident` 并通过 `LazyServiceRegistrar::forcePersist(true)` 保持私有命名空间钩子常驻，避免无客户端自动退出导致丢失映射。若无需钉住无校验 `abl`/`xbl`，建议将 `pinned_partitions` 设为 `none`，仅保留 `TrailingBoot`、`flash-pabl` 与 `init_boot` 自动修补。

## 实机验证与待测记录

已实机验证项目（Xiaomi 15 Pro / `haotian` / HyperOS `OS4.0.5.0.XOBCN`）：

- PABL-FB 菜单引导与画面输出：`Panel_O2_42_02_0a_ltpo_dsc_cmd.xml` Command-Mode Auto-Refresh、`SimpleFbDxe` 显示刷新、`logfs` 日志留存与 `KeyMint` NO_AVB 4 步状态注入（`Color=0, Unlocked=0, PkSrc=vbmeta_system_a`）均正常工作。
- NO_AVB 内核引导通过：通过 `OemPlatformLibXiaomi` 清除 `InjectMiProductMountEntries` 的硬编码 `avb` 位（`0x0004D401 -> 0x00049401`），Android 一阶段与二阶段成功挂载并启动进入系统。
- FBE 用户数据解密通过：`NoAVB KeyMint` 与原厂 KeyMint 上下文对齐，用户空间 `/data` 解密正常。
- 有/无 PABL 无损自由切换：实机验证在刷入 PABL-FB（NO_AVB / TrailingBoot）与恢复原厂无 PABL 引导之间可自由往返切换，全程不丢失用户数据（操作前仍建议自行备份个人重要数据）。

已实机验证项目（Xiaomi 15 / `dada` / HyperOS `OS4.0.5.0.XOCCNXM`）：

- `abl` / `xbl` 基线核对与更换：`OS4.0.5.0.XOCCNXM` 自带 `abl_a`（`2026-11-01` 安全补丁）已移除 `NoAVBLoadReqImage` / `LoadImageAndAuthVB1` 并将 `GetAVBVersion()` 硬编码返回 `2`；换用官方签名 `2026-01-30` 版 `abl.img`（`2026-01-01` 补丁，`ECDSA-P384` 证书链一致，MBN v7 `ARB=0`）后恢复 `NO_AVB` 并跳过 `Sending Milestone Call`。当前 `xbl_a`（`BOOT.MXF.2.5.1-00265-PAKALA-1.104421.2`）与 `2026-01-30` 版非签名区 0 差异，无需刷写 `xbl`。
- PABL-FB 启动与交互：移除 `QRKSDxe`（避免触发 TZ `GPTListener` 回调访问原厂 XBL 阶段残留句柄 `0xD701D0B0`）后，`fastboot boot` 内存引导与冷启动均一次点亮进入 PABL-FB 菜单（面板 `qcom,mdss_dsi_o3_42_0d_0a_dsc_cmd` / `Panel_O3_42_0d_0a_ltpo_dsc_cmd.xml`），菜单显示、USB Fastboot 与 `EXFG` 电量读取均正常。
- `noavb-orange` 与回锁 `noavb-green` 整链对齐：`noavb-orange` 保数据切换正常启动（KeyMint / SPU / FRS / `VBSendMilestone` 全部 `Success`）；PABL-FB 回锁（`RPMB locked` + `noavb-green`）清数据后冷启动正常，`fastboot oem verify-oem-rot` 返回 `PASS (OEM RoT active)`，系统内 `/proc/bootconfig` 对齐 `verifiedbootstate="green"`、`vbmeta.device_state="locked"`、`dp="0x0"`、`vbmeta.size="18496"`，整链 VBH 与原厂完全一致（`9f19a3374426126239c565ceccf1bd496bb572832c4c5bc187f4860f68930ad4`）。
- Android OTA Bridge 部署：`pabl_ota_bridge` 在 KernelSU 环境下安装正常，自动识别零空洞更名布局（`xbmeta_a` / `qvmfw_a` / `qvmfw_b`）并成功导入原厂基线（`xbl_a` 使用 `--stock-is-native-noavb`）。

Xiaomi Pad 8 Pro（`piano` / `OS4.0.5.0.XPYCNXM`）实机记录：

- 设备所有者已在早期 v2.x 构建上实机验证：配合 NO_AVB 分区表、尾随内核与修补版 `init_boot` 成功引导 Android 并取得 KernelSU root，PABL-FB 下 USB Fastboot 正常枚举、`battery-voltage` 可读。当时仍加载 `QRKSDxe`，启动期 TZ `GPTListener` 回调（命令 `0x402`）解引用原厂 XBL 阶段残留句柄导致缺页异常，曾以 `UFSDxe` `GPTListenerInit`（`0x13884`）直接返回 `EFI_UNSUPPORTED` 规避；v3 起随仓库统一方案省略 `QRKSDxe`，该补丁不再需要。
- 本基线的编译与 `verify_rebuilt_images.py` 静态校验已通过，最终镜像待实机复核。

已实机验证项目（Xiaomi MIX Flip 2 / `bixi` / HyperOS `OS4.0.4.0.XOHCNXM`）：

- `abl` / `xbl` 基线核对与替换：`OS4.0.4.0.XOHCNXM` 自带 `abl.img` 已裁剪 `LoadImageNoAuth`；换用官方签名 `OS3.0.6.0.WOHCNXM` `abl.img`（SHA-256 `711de955b0444b5a8d4b220f0eb1b4b25712f4c9ea81f39a66949d0ee91e99ec`，335,872 B，保留 `LoadImageNoAuthWrapper`，MBN v7 元数据与 ARB 版本与 `OS4.0.4.0` 一致，无需替换 `xbl`）后，配合零空洞更名 LUN4 GPT（`xbmeta_a` / `qvmfw_a` / `qvmfw_b`）正常进入 `NO_AVB` 路径。
- PABL-FB 菜单与底层体检：展开内屏 `1224x2912`（`Panel_O8_42_02_0a_prim_ltpo_dsc_cmd.xml`）及 `120` 像素顶部居中挖孔安全区显示清晰完整，中英文切换、按键导航、`Vol Up + Vol Down`（`SCAN_ESC`）热键拦截、`UFS` 读写、USB PHY 初始化（`ssusb_phy_init_success`）、`EXFG` 实时电池电压读取（实测 `3942 mV` / `3861 mV`）、`logfs`（`FBLOG0.TXT`）日志留存与 `Super Partition` 健康检查（10 分区全绿）均工作正常。
- `noavb-orange` 免清数据切换与尾随 Recovery 引导：开启 `noavb-orange` 后免清数据直接解密挂载 `/data` 引导进入 HyperOS 4（含 `OemPlatformLibXiaomi` 清除 `InjectMiProductMountEntries` `avb` 位）；PABL-FB 尾随内核模式下同时验证了第三方 TWRP 与原厂 `OS4.0.4.0` Recovery 5.0 均可正常启动与重启返回系统。
- `pabl_ota_bridge` 部署与 VBH 锁定：`pabl_ota_bridge v3.1.0` 在 SukiSU / KernelSU 环境下正常安装运行，自动识别零空洞更名布局（`xbmeta_a` / `qvmfw_a` / `qvmfw_b`）、完成 `PABR` RTC 同步与 WebUI 展示，并通过 `pabld sync-vbh --slot b --force` 锁定 4 分区原厂整链摘要（`18496` 字节，`chain_ok=1`）。
- 真实回锁（`RPMB locked` + `noavb-green`）：在 `RPMB Options` 中保留 `OEM Unlock: On` 并执行 `Lock BL` 触发 `--wipe_data` 后冷启动验证通过，PABL-FB 菜单显示 `Device State: Locked` 与 `Trailing Boot` OEM PK 校验通过，顺利进入 `GREEN / Locked` 真回锁 HyperOS 4 系统并保留 SukiSU Root（国行冷启 1 秒 `CheckSwRom` 双跳由 `ClearXiaomiVersionMismatchBcb()` 自动清理）。
- 待细测项目：跨版本官方系统 OTA 在线升级的长期迁移稳定性，以及合盖外屏态下的引导交互细节。

Redmi K90 Ultra（`warsaw` / `OS4.0.8.0.XHPCNXM`）实机运行记录：

> 运行环境要求：必须使用 3.0.302.0 版本的 ABL 和 XBL。

设备所有者提供的实机照片显示 PABL-FB 菜单与 Android OTA Bridge 均能正常运行。照片中的构建为 `v2.1.0 (#9, a52fab2, 2026-12-25)`，OTA 模块为 `v2.1.0 (#4)`；本 PR 的源码已完成本地复核构建，版本信息由合入主干后统一刷新，最终镜像仍建议在实机上复测一次。照片中的设备序列号已遮挡。

![warsaw PABL-FB 实机运行](../assets/xiaomi-warsaw-pabl-fb.jpg)

![warsaw Android OTA Bridge 实机界面](../assets/xiaomi-warsaw-ota-bridge.jpg)

待实机细测项目（`warsaw` 与通用细测项）：

- Redmi K90 Ultra（`warsaw` / `OS4.0.8.0.XHPCNXM`）在上述实机运行基础上继续细测 NO_AVB 零空洞更名分区表的 OTA 迁移与 `HWFence Shmem`；另需结合日志确认 `dtbo` 默认面板指针仍指向 `nt37801` 时系统实际点亮的面板。
- Xiaomi 15（`dada`）与同平台机型在零空洞更名布局下跨版本增量/全量系统 OTA 在线迁移的长期稳定性。
- `EXFG` 只读 `EFI_GetOneVbat` 经 `PmicDxe` 跳板在 Fastboot 菜单中上报的实时电池电压精度及 `UFS` / `USB` 在 Post-ABL 下的热插拔与高速传输稳定性。
- 按键驱动（`ButtonsDxe` 音量上下键与电源键）响应、`Vol Up + Vol Down`（`SCAN_ESC`）冷启动/重启进入 PABL-FB 快捷键实机触发时机，及 `PM_PON_SOFT_SPARE(0x7148)` 定向重启标志兼容性细节。

## 构建与校验命令

构建 `xiaomi-haotian`（锁定基线 `OS3.0.3.0.WOBCNXM`）、`xiaomi-dada`（锁定基线 `OS4.0.5.0.XOCCNXM`）、`xiaomi-warsaw`（锁定基线 `OS4.0.8.0.XHPCNXM`）、`xiaomi-bixi`（锁定基线 `OS4.0.4.0.XOHCNXM`）、`xiaomi-mayfly`（锁定基线 `FACTORY-MAYFLY-22.06.22_12.0`）、`xiaomi-vermeer`（锁定基线 `OS3.0.308.0.WNKCNXM`）、`xiaomi-fuxi`（锁定基线 `OS4.0.3.0.XMCCNXM`）与 `xiaomi-nuwa`（锁定基线 `OS3.0.3.0.WMBCNXM`）前，需使用统一提取脚本 `scripts/extract_dxe.py` 从对应版本的本地原厂 `.tgz` 压缩线刷包、已解压目录或最小种子包严格按配置文件固定偏移提取并修补所需 DXE、`RawFiles` 及 Android 设备树产物（36 字节开源 `ACPI/DSDT.aml` 桩与 72 字节空 Linux FDT 桩已在 `src_overlay/` 中直接提供）。脚本会自动通过 `tar` 流式提前截断读取 `uefi.elf` 与 `vendor_boot.img`（无需解压 10+ GiB 的 `super.img` 与整包文件夹），并将产物保留在本地未追踪的 `extracted/<soc>/<device>/` 目录作为加速编译中间件（传入非基线版本固件包会立即因输入/补丁后 SHA-256 不匹配报错退出）：

```powershell
# 直接传入未解压的原厂 .tgz 线刷包（也兼容传入已解压目录、最小种子包或 --firmware-dir）
python scripts\extract_dxe.py --device sm8750/xiaomi-haotian --firmware <path_to_haotian_images_OS3.0.3.0.WOBCNXM.tgz> --skip-if-cached
python scripts\extract_dxe.py --device sm8750/xiaomi-dada --firmware <path_to_dada_images_OS4.0.5.0.XOCCNXM.tgz> --skip-if-cached
python scripts\extract_dxe.py --device sm8750/xiaomi-warsaw --firmware <path_to_warsaw_images_OS4.0.8.0.XHPCNXM.tgz> --skip-if-cached
python scripts\extract_dxe.py --device sm8750/xiaomi-bixi --firmware <path_to_bixi_images_OS4.0.4.0.XOHCNXM.tgz> --skip-if-cached
python scripts\extract_dxe.py --device sm8475/xiaomi-mayfly --firmware <path_to_FACTORY-MAYFLY-22.06.22_12.0> --skip-if-cached
python scripts\extract_dxe.py --device sm8550/xiaomi-vermeer --firmware <path_to_vermeer_images_OS3.0.308.0.WNKCNXM.tgz> --skip-if-cached
python scripts\extract_dxe.py --device sm8550/xiaomi-fuxi --firmware <path_to_fuxi_images_OS4.0.3.0.XMCCNXM> --skip-if-cached
python scripts\extract_dxe.py --device sm8550/xiaomi-nuwa --firmware <path_to_nuwa_images_OS3.0.3.0.WMBCNXM.tgz> --skip-if-cached

# 或使用通用归档提取工具单独从 .tgz 中秒级提取所需原始镜像（--print-cmd 可打印原生 tar -xzf 命令）
python scripts\firmware_archive.py --archive <path_to_xiaomi_fastboot_rom.tgz> --out-dir extracted_rom_min --preset dxe

# 若高速下载通道受限，可直接从远程小米全量卡刷包（ota_full-*.zip）流式提取最小种子输入或一键生成确定性种子包（仅拉取约 4~5 MiB，无需下载 8+ GiB 整包）
python scripts\payload_extract.py --source https://cdnorg.d.miui.com/<ver>/<ota_full>.zip --list
python scripts\payload_extract.py --source https://cdnorg.d.miui.com/<ver>/<ota_full>.zip --out-dir extracted_seed_in --preset seed
python scripts\extract_dxe.py --device sm8750/xiaomi-dada --firmware https://cdnorg.d.miui.com/<ver>/<dada_ota_full>.zip --export-seed seeds/sm8750-xiaomi-dada.tar.xz
```

```bash
# Xiaomi 15 Pro (haotian)
bash scripts/build.sh --target sm8750/xiaomi-haotian

# Xiaomi 15 (dada)
bash scripts/build.sh --target sm8750/xiaomi-dada

# Redmi K90 Ultra (warsaw)
bash scripts/build.sh --target sm8750/xiaomi-warsaw

# Xiaomi MIX Flip 2 (bixi)
bash scripts/build.sh --target sm8750/xiaomi-bixi

# Xiaomi 12S (mayfly)
bash scripts/build.sh --target sm8475/xiaomi-mayfly

# Redmi K70 (vermeer)
bash scripts/build.sh --target sm8550/xiaomi-vermeer

# Xiaomi 13 (fuxi)
bash scripts/build.sh --target sm8550/xiaomi-fuxi

# Xiaomi 13 Pro (nuwa)
bash scripts/build.sh --target sm8550/xiaomi-nuwa
```

```powershell
python scripts\verify_rebuilt_images.py --device-spec sm8750/xiaomi-haotian
python scripts\verify_rebuilt_images.py --device-spec sm8750/xiaomi-dada
python scripts\verify_rebuilt_images.py --device-spec sm8750/xiaomi-warsaw
python scripts\verify_rebuilt_images.py --device-spec sm8750/xiaomi-bixi
python scripts\verify_rebuilt_images.py --device-spec sm8475/xiaomi-mayfly
python scripts\verify_rebuilt_images.py --device-spec sm8550/xiaomi-vermeer
python scripts\verify_rebuilt_images.py --device-spec sm8550/xiaomi-fuxi
python scripts\verify_rebuilt_images.py --device-spec sm8550/xiaomi-nuwa
```

## Redmi Turbo 4 Pro（`sm8735/xiaomi-onyx`）专项说明

`sm8735/xiaomi-onyx` 基于 Qualcomm SM8735（`PakalaPkg`，`silicon: Sm8750`）与 HyperOS 4 `OS4.0.4.0.XOLCNXM` 适配，复用 `haotian` / `dada` 的 NO_AVB 流程（`supports_no_avb: true`、`has_xiaomi_miproduct_noavb_patch: true`），不加载 `GlinkDxe`，`TzDxeLA.efi` 保持原厂未修改，配合 `noavb-rename` 零空洞更名分区表（`xbmeta_a` / `qvmfw_a` / `qvmfw_b`）与尾随内核使用。NO_AVB 所需的旧版 `abl` 取自 HyperOS 3 `OS3.0.11.0.WOLCNXM`（Android 16，bootloader `3.0.306.0`），仅需刷入 `abl`，无需 `xbl`。

### 硬件与固件基线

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

新增声明与覆盖层文件：

- `config/devices/sm8735/xiaomi-onyx.json`：设备声明档案。
- `src_overlay/Platforms/PakalaPkg/Device/xiaomi-onyx/`：`DXE.dsc.inc`（65 个组件）、`DXE.inc`（65 条 INF + 72 个去重 RawFiles，连同 `uefiplat.cfg` 共 73 项）、`APRIORI.inc`（89 行）、`Defines.dsc.inc`、`PcdsFixedAtBuild.dsc.inc`（GIC `0x17100000` / `0x17180000`、ITS `0x17140000`、SM8735、`1280x2772`、`PcdABLProduct = onyx`、`PcdBootHwWdogGuard = TRUE`、`PcdPablNoAvbSupported = TRUE` 等）、`Library/PlatformMemoryMapLib/`、`Library/PlatformConfigurationMapLib/` 以及 36 字节 `ACPI/DSDT.aml` 桩与 72 字节 `DeviceTreeBlob/Linux/linux-onyx.dtb` 桩。

8 个 Post-ABL DXE 补丁偏移见上文 onyx 补丁偏移小节；补丁偏移、字节与打补丁后 SHA-256 均锁定在 `config/devices/sm8735/xiaomi-onyx.json` 的 `verify.dxe_binary_patches` 与 `firmware_extract.patched_dxe_sha256` 中，提取阶段由 `scripts/extract_dxe.py` 严格校验（含 `.reloc` 重定位碰撞检查）。

### 内存映射校验（`PlatformMemoryMapLib`）

`verify_rebuilt_images.py` 按 `verify.memory_map_checks` 校验以下 9 个区域：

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

### NO_AVB 静态 VBH 兜底（`no_avb_vbh`）

首次安装且 `misc + 0x3000` 尚无 `PVH2` 记录时，使用由 `OS4.0.4.0.XOLCNXM` 原厂链计算的静态基线：

- `vbmeta_chain_size`: `18432`（`vbmeta` 10176 + `boot` 2368 + `recovery` 2240 + `vbmeta_system` 3648）
- `os_version`: `245760`（15.0.0），`security_patch`: `2474`（2026-10）
- `digest_sha256`: `c20cd664c5ac8c7724b476ffe692c5afc8393fc15cfc77f85c4ebc630bc420db`

手动更换固件版本后需通过 `pabld capture-vbh` 将新原厂链写入 `PVH2` 记录，或重新生成该静态兜底。

### GPT 与旧版引导组件

旧版 `abl`（取自 `OS3.0.11.0.WOLCNXM`，用于让原厂 ABL 进入 NO_AVB 分支；仅需刷入 `abl`，无需刷 `xbl`）：

| 文件 | SHA-256 |
| --- | --- |
| `abl.elf` | `f73791ec0d8c1c1207e7cb4284ed3f8cb20744b4f95d066efd6c72b4d652a18d` |

槽位 `a` 的零空洞更名 GPT（由 `OS4.0.4.0.XOLCNXM` 的 `gpt_main4.bin` 生成）：

```bash
python3 scripts/gpt_tool.py patch <OS4.0.4.0.XOLCNXM>/images/gpt_main4.bin \
  --mode noavb-rename --slot a --fastboot-both --out-dir out/gpt_onyx
```

- `out/gpt_onyx/Fastboot_GPT_both4_A.bin`：45056 字节，`sha256 = 5cfcf5842d300d6efdb2010da22c3da59aab1f641d600d6de0f598329796ecc0`，用于原厂 Fastboot `fastboot flash partition:4` 或 EDL 写入 LUN4 PrimaryGPT；`gpt_tool.py verify` 校验通过。
- 更名内容：`vbmeta_a -> xbmeta_a`（设回非活动 TypeGUID）、`pvmfw_a -> qvmfw_a`、`pvmfw_b -> qvmfw_b`；`vbmeta_b` 保持原名与分区表项不变（跨槽 NO_AVB 时 `ShouldStripFirstStageAvb()` 已覆盖仅 `vbmeta_a` 缺失的情形）。
- `out/gpt_onyx/NoAvb_GPT_main4_A.bin` 为中间产物，不能脱离配套 `gpt_backup4` 与 `patch4_disk.xml` 直接单独刷入。

尾随内核校验（以 `OS4.0.4.0.XOLCNXM` 的 `boot.img` 为例）：BootImg v4，kernel 36,801,024 字节，无 ramdisk，尾部紧凑 AVB0 VBMeta（2368 字节）与 `AVBf` footer；`ValidateAndPlanTrailingBootImage()` 判定为可无损紧凑存储（`orig 0x231e000 + vbmeta 0x940 + footer 64 = 36,825,472` 字节），写入尾随区起始 `0x800000`，并保留紧凑 AVB 元数据供 NO_AVB KeyMint 读取公钥与 VBH。

### 刷入与启动流程要点

1. 确认当前活动槽位为槽位 A：原厂 Fastboot 下 `fastboot getvar current-slot` 应为 `a`；若为 `b`，不要在原厂 Fastboot 下直接 `fastboot --set-active=a` 切槽（小米平台直接切槽容易黑砖），请通过系统 OTA 或完整线刷官方固件把设备刷成 A 槽（官方线刷脚本末尾自带 `set_active a`）。本机型的 GPT 更名与旧版 `abl` 流程均按槽位 `a` 适配（如使用槽位 `b` 需以 `--slot b` 重新生成 GPT 并相应刷入）。
2. 刷入旧版 `abl`（`OS3.0.11.0.WOLCNXM` 的 `abl.elf`）与修补后的分区表 `Fastboot_GPT_both4_A.bin`（原厂 Fastboot 的 `fastboot flash abl` / `fastboot flash partition:4`，或 EDL 写入对应分区），无需刷 `xbl`。
3. 刷入 PABL-FB：将 `uefi_onyx_nosb_v4.img` 写入 `boot_a`（`fastboot flash boot <uefi_onyx_nosb_v4.img>` 或 EDL）。
4. 刷入尾随内核：重启进入 PABL-FB 菜单并接受首次许可协议，在 PABL-FB 的 fastboot 下执行 `fastboot flash boot <boot.img>`（等价 `kernel_boot`，自动解析活动槽位）。更新 PABL-FB 前段使用 `fastboot flash pabl_fb <uefi_onyx_nosb_v4.img>`，不会触碰尾随内核。
5. 切换默认启动目标：`fastboot oem set-primary-boot <android|esp|pabl>`，或菜单 `Toggle Primary Boot OS`（循环顺序 `Post-ABL Fastboot -> UEFI ESP -> Android (Trailing Boot)`）。立即引导 Android 使用 `fastboot oem boot-android`。
6. 默认 NO_AVB 模式下，PABL-FB 向 KeyMint 传入 `GREEN / Locked` 与原厂 VBH 链上下文，并向 bootconfig 写入 `verifiedbootstate=green`、`vbmeta.device_state=locked` 等属性；硬件实际解锁状态不变。若原 `/data` 是在解锁态（ORANGE）下初始化的，默认模式会在解密阶段失败并重启进入 recovery；此时可开启 `fastboot oem noavb-orange 1`（需解锁且 DeviceInfo 有效，并在设备端确认）以 ORANGE 上下文引导，实测可免清数据直接进系统；也可以 `fastboot -w` 清除 `metadata` / `userdata` 后重新 `fastboot oem boot-android`。当活动槽顶层 vbmeta（`xbmeta_a`）带 `VERIFICATION_DISABLED` 标志时，bootconfig 按 AOSP libavb 规范仅写入 `verifiedbootstate` 与 `keymaster`，不写入 `vbmeta.*` / `veritymode*`。
7. 默认目标为 Android 时重新进入 PABL-FB：开机过程中同时按住音量加 + 音量减。已安装 `pabl_ota_bridge` 时也可在 Android 内执行 `adb reboot pabl`。

### 验证记录

- 提取：`Extracted 64 stock DXEs (8 patched strictly by config) + 73 RawFiles + verified DTB`。
- 构建与静态校验：WSL2（Ubuntu 26.04，LLVM 14.0.6，Python 3.11.18，`build.sh --device sm8735/xiaomi-onyx`）干净构建成功；`verify_rebuilt_images.py --device-spec sm8735/xiaomi-onyx` 输出 `ALL VERIFICATION CHECKS PASSED.`（含 EXFG / FontDxe / PmicDxe / QcomChargerDxeLA 必需项、Panel RawFiles、8 个补丁后哈希、9 个内存映射区域与 SMBIOS 断言）；`init_boot` 的 `/init` 中已核对存在 `InjectMiProductMountEntries` 与 `0x0004D401` 指令对。本 PR 分支 rebase 至最新 `main` 后重新干净构建（`v3.1.0 #249`，镜像内嵌提交号 `70d47a8`，版本码与分支提交计数一致）产物为 `uefi_onyx_nosb_v4.img`（2,686,976 字节，sha256 `9bd070592da09f8ddd8562f9dc739f3aebc7bd72a1ecfceff55165781c6a6809`），`verify_rebuilt_images.py` 校验通过；此前 `v3.1.0 #244` 构建（2,686,976 字节，sha256 `e3b9959f54b6d053ba5bf71562dced4b6233446f22fe6e8bd772a01880db2c76`，仅版本号不同）已真机复测菜单、尾随引导与系统启动通过，其余实机记录基于 `v3.0.0 #236` 构建。构建输出的镜像 BootImg v4 头 cmdline 含 `pabl_fb.device=sm8735/xiaomi-onyx` 与别名列表。
- 真机（首次安装与数据解密）：按安装步骤先切到槽位 A，刷入修补后的分区表与旧版 `abl`，再刷入 PABL-FB 后成功启动菜单；尾随内核刷入成功并引导进入内核；默认 GREEN 模式下解锁态加密的 `/data` 解密失败落回 recovery；改用 `noavb-orange` 后无需清除数据，`vold` 正常解密并挂载 `/data`、`boot_completed` 约 20s 完成。`pabl_ota_bridge` 模块真机运行正常：更名分区别名（`xbmeta_a` / `qvmfw_a` / `qvmfw_b`）建立、`update_engine` 瞬态 hook 成功、VBH 记录 `live_match=YES`、`boot_a` / `init_boot_a` RO shadow 就绪；`stock/slot_a/abl` 与 `xbl` 基线缺失，增量 OTA 待补基线。
- 真机（默认 GREEN 清数据首次启动）：清除 `metadata` / `userdata` 后默认模式首次开机成功，`/proc/bootconfig` 为 `verifiedbootstate=green`、`keymaster=1`（无 `vbmeta.*` / `veritymode` 行），`/data` 正常解密挂载，KeyMint / 锁屏正常，多次重启稳定；重刷后的新系统中 `pabl_ota_bridge` 模块运行正常（`alias-map(3)`、`UpdateEngine Hook ACTIVE`、`Full OTA Ready: READY`），`Incr OTA Ready` 待导入原厂 `abl` / `xbl` 基线。
- 真机（系统兼容与全量 OTA）：`OS4.0.4.0` 官方系统与基于其底层的 `OS4.0.100.2` 移植包均可正常启动，日常使用（含 Google 服务与 Play Integrity 检查）正常；经系统更新执行全量 OTA（A→B），`pabl_ota_bridge` 接管 `update_engine` 并完成迁移，重启后活动槽切换到 B 且正常进入系统，用户数据与 Root 保留。竖屏下 v3.1 磁贴页沿用既有横向滑动条布局。
- 待补测：增量 OTA、B→A 反向 OTA 等其余 OTA 变体。

### 构建与校验

```powershell
python scripts\extract_dxe.py --device sm8735/xiaomi-onyx --firmware <path_to_onyx_images_OS4.0.4.0.XOLCNXM> --skip-if-cached
```

```bash
bash scripts/build.sh --target sm8735/xiaomi-onyx
```

```powershell
python scripts\verify_rebuilt_images.py --device-spec sm8735/xiaomi-onyx
```

## Xiaomi 12S（`sm8475/xiaomi-mayfly` / `L3S`）专项说明

`sm8475/xiaomi-mayfly` 基于 Qualcomm SM8475（Cape，复用 `WaipioPkg` / `Sm8450` 基座）与工厂固件 `FACTORY-MAYFLY-22.06.22_12.0` 适配，与 `PakalaPkg`（SM8750）机型存在以下关键差异：

### 硬件与分区差异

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

### 关键内存映射与栈地址覆写

上游 `Silicon/QC/Sm8450/QcomPkg/QcomPkg.dsc.inc` 默认将 `PcdPrePiStackBase` 设为 `0x80C00000`，该地址与 `mayfly` Cape SoC 设备树中的 `no-map` 区域 `cdsp_secure_heap_region@80c00000..0x85200000` 直接冲突。`WaipioPkg/Device/xiaomi-mayfly/PcdsFixedAtBuild.dsc.inc` 在引入 `QcomPkg.dsc.inc` 之后将栈覆写回原厂 `uefiplat.cfg` 布局：

- `PcdPrePiStackBase = 0xA760D000`，`PcdPrePiStackSize = 0x00040000`
- `UEFI Stack`：内存表标签必须严格命名为 `"UEFI Stack"`（`PrePi.c` 在初始化串口与帧缓冲日志前就会断言查找该标签，不可沿用上游 `qcom-mtp8450` 的 `"Reserv UEFI Stack"`）。
- `CDSP Secure Heap`：`0x80C00000`（`0x04600000`，`MEM_RES` / `Reserv`）
- `FD Reserved I`：`0xA7000000`（`0x00400000`，`XBLCore.te` 由 `WaipioSecFinder` 解析 `SchedIntf`=`0xA703B920`、`SecDtb`=`0xA703B0C8`）
- `Display Reserved`：`0xB8000000`（`0x02B00000`）
- `TZApps Reserved`：`0xEA000000`（`0x0A600000`，覆写原厂 `uefiplat.cfg` 静态下限 `0x07400000` 以覆盖实机 XBL `RAM Partitions` 排除的完整 `0xEA000000..0xF4600000` 166 MiB TZApps/XPU 空洞；同时将 `HYP`、`CDSP Secure Heap`、`VM PIL`、`TZ QTEE`、`HYP Reserved` 等 `no-map` 区域统一标记为 `UNCACHED_UNBUFFERED_XN` 避免推测预取）
- `Kernel Log`：`0xF7E00000`（`0x00200000`，位于实机 XBL 开放的 `0xF4600000..0x100000000` 可用 DDR 内，避免落入 `0xEA000000..0xF4600000` TZApps 空洞导致 `InitializeSharedUartBuffers()` 早期 Stage-2/XPU 异常）
- `DXE Heap`：`0xF8000000`（`0x07C00000`）
- `UEFI FD`：`0xFFC00000`（`0x00400000`）

同时在 `src_overlay/Silicon/QC/Sm8450/` 覆盖了上游两处不兼容 Post-ABL 的早期初始化代码：

- `PlatformPrePiLib`（`PlatformUtils.c` / `PlatformPrePiLib.inf`）：移除 `PlatformInitialize()` 中在 `PrePiMain()` 之前调用的 `MmuDetach()`（上游 `Sm8450` 未配置 `PcdSMMUSIDsToKeep`，会直接触发 APPS SMMU 异常或卸载显示/存储/USB 流），改为与 `Sm8750` 一致的空实现。
- `PlatformPeiLib.c`：将 `InstallPlatformHob()` 中硬编码的 `Data3 = 0xE3414000`（落入 `mayfly` 的 `no-map` `trust_ui_vm_region@e0b00000..0xe55f3000`）改为 `(UINTN)PcdGet64(PcdFvBaseAddress)`（`0xFFC00000`）。

### 非 NO_AVB 机型参考实现（TA 加载补丁、关闭 RPMB 读写与强制 AVB2 透传）

`sm8475/xiaomi-mayfly` 是本仓库首个不支持 NO_AVB（无法移除 `vbmeta_a`、原厂 ABL 移交前已完成 TZ 封锁）机型的标准参考实现，目标场景为在已解锁或宽容内核环境下通过 AVB2 透传引导无 AVB 签名内核与 DSU。后续移植同类非 NO_AVB 设备可直接对照以下三部分配置：

1. 补丁或省略 Post-ABL 下受 TZ 封锁限制的 TA 加载调用：
   - 原厂 ABL 在非 NO_AVB 流程下进入内核前已经向 TZ 发送 milestone 锁定安全世界，Post-ABL 阶段再通过 `QseeCom` 加载 TA 会直接返回失败（`QseeAppStartSyscall Failed 1` / `Status = 0x1`）并触发 `ASSERT QseeComDxe.c +212`。
   - `mayfly` 移除了仅服务 `DisplayDxe` Demura 且会尝试加载 `featenabler` TA 的 `FeatureEnablerDxe`（GUID `1c04f529-0612-4319-9315-b2e75c16810a`），并对 `TzDxeLA.efi`（`@0x03004 -> 11000014`）打补丁跳过 `cmnlib` / `uefisecapp` / `Keymaster` TA 自动加载分支，同时保留 `gQcomQseecomProtocolGuid` 注册与 `gQseeComInitialized = 1` 以便其他驱动正常初始化。
2. 彻底关闭全部 RPMB 相关读写操作与界面信息展示：
   - 在设备档案中设置 `oem_profile.supports_no_avb: false`，并在 `PcdsFixedAtBuild.dsc.inc` 设置 `PcdPablNoAvbSupported|FALSE`。
   - Fastboot UI 与按键层（`FastbootMenu.c`、`MenuKeysDetection.c`）：隐藏主菜单中的 `RPMB Operations >` 入口、隐藏 Device Info 面板中的 `Secure Boot` 与 `Device State` 行，并屏蔽全部 RPMB 子菜单与按键操作分支。
   - Fastboot 命令与变量层（`FastbootCmds.c`）：不发布 `rollback-index:*` 与 `allow-rpmb-operations` 变量，在 `oem devinfo` 中省略解锁状态与 RPMB 允许状态行，并对 `oem allow-rpmb-operations`、`oem clearindex`、`oem rpmb-info`、`oem toggle-oem-unlock` 及 `flashing unlock/lock/unlock_critical/lock_critical/get_unlock_ability` 统一返回不支持错误（在编译期死代码消除 RPMB 读写与回滚清零路径）。
3. 强制锁定 AVB2 透传并按机型裁剪 `super` 健康检查：
   - AVB2 透传默认且强制锁定开启，`fastboot oem avb2-passthrough 0`、`fastboot oem noavb-orange 1` 会被拒绝；`LoadImageAndAuth()` 返回 `EFI_SECURITY_VIOLATION`，`ShouldStripFirstStageAvb()` 恒为 `FALSE`，`fastboot getvar noavb-supported` 返回 `no`。
   - `LoadImageAvb2Passthrough()` 通过 `LoadImageNoAuth()` 加载尾随或 `fastboot boot` 传入的无签名 `boot.img`、`vendor_boot` 与 `dtbo`，跳过 KeyMint/SPU/FRS/Milestone 二次注入，并原样合并透传原厂 ABL 的 FDT、cmdline 与 bootconfig，保留 `boot.img` cmdline 中的宽容参数以兼容 DSU 测试。
   - 针对本机 `super` 动态分区中不含 `system_dlkm` 的情况，通过 `gQcomTokenSpaceGuid.PcdPablSuperRequiredPartitions|"odm,product,system,system_ext,vendor,vendor_dlkm"` 按机型声明必检分区清单。

### Redmi K90 Ultra（`warsaw`）按 haotian 的 NO_AVB 流程适配

`warsaw` 复用 `xiaomi-haotian` 的 NO_AVB 适配流程，关键配置：

- `config/devices/sm8750/xiaomi-warsaw.json`：`oem_profile.supports_no_avb: true`、`has_xiaomi_miproduct_noavb_patch: true`，`verify.omitted_dxe_guids` 仅保留 `GlinkDxe` 与 `QRKSDxe`。
- `PcdsFixedAtBuild.dsc.inc`：不覆盖 `PcdPablNoAvbSupported`，沿用平台默认启用 NO_AVB。
- `TzDxeLA.efi` 使用原厂未修改的二进制；8 个 warsaw Post-ABL DXE 补丁保持既有 warsaw 偏移（见上文 warsaw 补丁偏移）。
- 配合 NO_AVB 零空洞更名分区表使用（`gpt_tool.py` `noavb-rename` 生成 `xbmeta_a` / `qvmfw_a` / `qvmfw_b`），不要求原厂 `vbmeta_a` / `pvmfw_*`。

### Xiaomi 12S（`mayfly` / `FACTORY-MAYFLY-22.06.22_12.0`）DXE 补丁偏移（共 8 个驱动）

不加载 `GlinkDxe`、`DisplayDxe` 与 `FeatureEnablerDxe`（`FeatureEnablerDxe` 仅服务 `DisplayDxe` Demura 且会在 TZ 封锁后尝试加载 `featenabler` TA）；所有 17 处补丁已通过 `.reloc` 冲突校验（零冲突）：

- `ClockDxe.efi`（`@0x0BF08 -> 4b000014`）：跳过 `Clock_InitTarget` 中重复的 DCD 依赖开关序列（`ClockDCDEnableDependencies` -> `0xd53c` -> `ClockDCDDisableDependencies`），防止 Post-ABL 再次关闭 `disp_cc_mdss_rscc_ahb_clk`（`0x0AF0C00C`）导致原厂 ABL 维持的 MDSS RSCC / DSI Auto-Refresh 停止刷新。
- `SPMIDxe.efi`（`@0x01554 -> 00008052c0035fd6`、`@0x02E80 -> 00008052c0035fd6`）：拦截 `ReadModifyWriteLongByte` 写路径并跳过 SPMI 通道二次初始化循环。
- `QcomWDogDxe.efi`（`@0x02340 -> 00008052c0035fd6`）：跳过 Post-ABL 二次看门狗初始化。
- `UFSDxe.efi`（`@0x09970 -> 210080d20e050094`、`@0x0F8FC -> e00313aa01008052dbfcff9703000014`、`@0x0F914 -> e00313aad6f9ff97`、`@0x168EC -> 00008052c0035fd6`）：保留原厂 ABL UFS 控制器状态，并在尝试退出 Hibern8 后立即调用 `ufs_utp_clear_uic_err`（`0xe070`）清除已唤醒链路下残留的 `IS.UE` / `UECDME` 状态位，同时跳过 `ExitBootServices` 去初始化。
- `TzDxeLA.efi`（`@0x03004 -> 11000014`）：保留 `gQcomQseecomProtocolGuid` 注册与 `gQseeComInitialized = 1`，跳过 Post-ABL 下必然被 TZ 拒绝的 `cmnlib` / `uefisecapp` / `Keymaster` TA 自动加载及 `ASSERT QseeComDxe.c +212`。
- `UsbConfigDxe.efi`（`@0x03FDC -> 96000014`、`@0x05328 -> 0e000014`）：跳过二次 HAL IOMMU 配置及 `ExitBootServices` 时的 USB0 停止/分离。
- `PmicDxe.efi`（`@0x0E2D4 -> 00008052c0035fd6`、`@0x1AF34 -> 00008052c0035fd6`）：跳过 `pm_post_pmic_initialization` 并拦截 SPMI 长写包装函数（无需 `EXFG` 跳板，保留 PM8350B QBG `ACC0` 原生只读 SPMI 电压采样）。
- `QcomChargerDxeLA.efi`（`@0x0803C -> 88018052080000b9e0031faac0035fd6`、`@0x0D148 -> 096a9852090000b9f3031faa3d000014`、`@0x0D5B8 -> e0031faa`、`@0x0D5BC -> 22038052`）：在 `ChargerPlatform_GetProjectType`（`0x803c`）直接返回 `EFI_PROJECTINFO_TYPE_L3S`（`12`）以匹配 `QcomChargerCfg.cfg` 的 `[PlatformL3S]` 段而无需加载依赖 VADC/SMEM 的 `ProjectInfoDxe`；在 `ChargerLibTarget_GetBatteryID`（`0xD148`）跳过依赖 SPMI 写的 `BATT_ID_OHMS` VADC 转换并返回常规电池默认阻值 `50000` Ω，同时跳过 `BATT_THERM` ADC 读取并固定返回 `25` °C，使 `ChargerExDxe` 得以返回 `PmicFgProtocol` 通过只读 SPMI 读取的真实 PM8350B QBG `VBatt`。

> [!CAUTION]
> **由于 `QcomChargerDxeLA.efi` 的 `BATT_THERM` 温度采样已被补丁替换为恒定返回 `25` °C，Post-ABL UEFI / Fastboot 运行期间软件层无法感知真实电池温度，UEFI 阶段的软件过温与低温充电保护处于失效状态。严禁在高温、低温、散热不良或无人值守状态下长时间停留在 Post-ABL UEFI / Fastboot 界面连接电源或充电，否则可能因电池异常发热引发鼓包、热失控起火、永久损坏硬件甚至造成人身伤害事故。**

### 构建与验证状态

```powershell
python scripts\extract_dxe.py --device sm8475/xiaomi-mayfly --firmware <path_to_FACTORY-MAYFLY-22.06.22_12.0> --skip-if-cached
```

```bash
bash scripts/build.sh --target sm8475/xiaomi-mayfly --clean
```

```powershell
fastboot boot output/target/product/sm8475/xiaomi-mayfly/nosb_debug/images/uefi_mayfly_nosb_v4.img
```

已实机验证（HyperOS `OS3.0.3.0.VLTCNXM`，全部核心功能确认工作正常）：

- 真机 `fastboot boot` 引导进入 PABL-FB 菜单，已关闭冗余调试日志，画面显示与按键交互正常。
- `PcdPablSuperRequiredPartitions`（无 `system_dlkm`）下 `super` 健康检查与 `fastboot oem super-partition-state` 正常通过。
- 非 NO_AVB 模式下 `RPMB Operations >`、`Secure Boot`、`Device State` 已隐藏，全部 RPMB 读写与查询命令已禁用。
- 经 `QcomChargerDxeLA` `@0x0803C` / `@0x0D148` / `@0x0D5B8` 补丁后，PM8350B QBG 实时电池电压显示与 `fastboot getvar battery-voltage` 正常工作。
- USB Fastboot 通信、`logfs` 日志留存与 AVB2 透传尾随引导进入 Android 均确认正常工作。
