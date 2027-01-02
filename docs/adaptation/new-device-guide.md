# 高通平台新设备适配完整指南

[返回 README](../../README.md) | [平台适配与底层补丁](../platform-adaptation.md)

本文档面向需要在高通 SM8750（`PakalaPkg`）及其他高通平台上适配 PABL-FB（Post-ABL Fastboot）与 `android_ota` 桥接模块的新机型开发者，按真实移植顺序说明从原厂固件解包、内存映射对齐、Post-ABL DXE 二进制补丁逆向、厂商库接入、声明式档案创建、NO_AVB 分区表重命名布局到编译校验与安全试机的完整流程。

> [!IMPORTANT]
> 不支持 OPPO/OnePlus/realme 设备，它们的 NO_AVB 路径依旧引用 VBData 结构体，造成空指针解引用，整机会直接崩溃，然后由看门狗重启。

> [!CAUTION]
> **未经对目标版本原厂固件逆向验证前，严禁跨版本或跨机型直接套用 `SPMIDxe`、`PmicDxe`、`EXFG` 或 `QcomChargerDxeLA` 的二进制补丁偏移；错误的 PMIC / SPMI 寄存器写入或失控的充电/温控行为可能导致供电异常甚至永久损坏设备硬件。**
>
> **在完成原厂关键分区备份（特别是 `boot`、`init_boot`、`vbmeta*`、`gpt_main*`、基带及校准分区）、且确认已刷回目标系统版本对应的完整原厂签名镜像之前，严禁执行 Bootloader 回锁操作（如 `fastboot oem lock`），否则将导致不可逆的启动失败或设备变砖。**

## 1. 准备工作与原厂固件提取

准备目标机型对应系统版本的线刷包（含 `images/` 目录下各分区镜像与 `rawprogram*.xml`）或通过 Root / 9008 模式获取的原厂完整读回镜像。需要重点提取并检查以下文件：

- `uefi.elf`（或 `uefi_a.img`）：包含原厂 SEC（XBLCore TE）与全部原厂 DXE 驱动、显示面板 XML 及 `APRIORI` 加载列表。
- `xbl_config.elf`（或 `xbl_config_a.img`）：内含 UEFI FDT 配置节点（`/soc/memorymap`、`/soc/registermap`、`/sw/uefi/int_param`、`/sw/uefi/str_param`）。
- `boot.img`、`init_boot.img`、`vendor_boot.img`、`dtbo.img`：用于核对 Android Boot Image 版本（v3 或 v4）、`pagesize`、内核/ramdisk 分布、一阶段 `init` 挂载逻辑以及内核设备树 `/reserved-memory` 保留区。
- `gpt_main4.bin` / `rawprogram4.xml`（以及 `rawprogram0.xml`~`rawprogram5.xml`）：用于核对 UFS 各 LUN 的分区表结构、`misc`/`logfs` 位置，以及 `vbmeta_a`/`pvmfw_a`/`pvmfw_b` 在 LUN4 上的精确 LBA 区间。
- `abl.elf`（或 `abl.img`）：可使用一键脚本 `python scripts/check_abl_noavb.py <abl_or_rom>` 拆出 `LinuxLoader.efi` 并检索 UTF-16LE `L"vbmeta_a"` / `L"vbmeta"` 快速初筛是否保留 `NO_AVB`（搜不到即可直接判定不支持；搜到仅为必要不充分条件，OnePlus 全系列、OPPO / realme 及 Lenovo TB710FU 仍受 `VBData` 空指针问题影响，详见 [平台适配与底层补丁](../platform-adaptation.md)）。

仓库提供 `scripts/unpack_and_extract.py` 作为 `parse_fvs()` 与 `parse_fdt_nodes()` 的参考实现，可从 `uefi.elf` 解包全部 outer/inner FV 中的 FFS 模块、PE32 驱动、DEPEX、RawFiles 与 `xbl_config.elf` 设备树参数。

针对体积往往超过 10 GiB 的 `.tgz` / `.tar.gz` 压缩线刷包（如小米 Fastboot 线刷包），无需将整个压缩档或 `super.img` 解压落盘，可直接使用 `scripts/firmware_archive.py` 或原生 `tar -xzf` 流式按需提取并提前终止解压：

```powershell
# 跨平台通用工具：仅提取 DXE 构建所需的 uefi.elf 与 vendor_boot.img（命中后立即停止，耗时不足 1 秒）
python scripts\firmware_archive.py --archive <rom.tgz> --out-dir extracted_rom_min --preset dxe

# 新机型移植阶段：一次性提取全部轻量适配镜像与分区表 XML（全程跳过 super.img，零整包落盘）
python scripts\firmware_archive.py --archive <rom.tgz> --out-dir extracted_rom_port --preset adaptation

# 等价原生命令（Windows PowerShell / System32 bsdtar，-q 在匹配齐目标后立即终止读取）：
New-Item -ItemType Directory -Force extracted_rom_min | Out-Null
tar -xzf <rom.tgz> -C extracted_rom_min --strip-components=2 -q "*/images/uefi.elf" "*/images/vendor_boot.img"
```

```bash
# 等价原生命令（Linux / WSL2 GNU tar，--occurrence=1 在匹配齐目标后立即终止读取）：
mkdir -p extracted_rom_min
tar -xzf <rom.tgz> -C extracted_rom_min --strip-components=2 --wildcards --occurrence=1 '*/images/uefi.elf' '*/images/vendor_boot.img'
```

若目标厂商的完整线刷包或卡刷包下载受限速影响（例如小米全量 OTA 卡刷包），可直接通过 `scripts/payload_extract.py` 经 HTTP Range 并发分块流式从远程 `ota_full-*.zip` URL（或本地 OTA `.zip` / `payload.bin`）按需拉取所需分区镜像，无需下载完整 8+ GiB 刷机包（零第三方 Python 依赖，自动执行每个操作块与完整分区的 SHA-256 校验）：

```powershell
# 查看远程或本地 OTA 卡刷包内的分区清单与压缩体积（仅拉取约 300 KiB manifest）
python scripts\payload_extract.py --source https://<host>/<ota_full>.zip --list

# 最小种子输入模式：仅流式提取 uefi.elf + 稀疏 vendor_boot DTB（跳过约 20 MiB ramdisk，总流量通常不足 5 MiB）
python scripts\payload_extract.py --source https://<host>/<ota_full>.zip --out-dir extracted_seed_in --preset seed

# 新机移植模式：按需流式提取全部轻量引导/配置分区（uefi、xbl_config、boot、init_boot、vendor_boot、dtbo、vbmeta*、abl、xbl、pvmfw）
python scripts\payload_extract.py --source https://<host>/<ota_full>.zip --out-dir extracted_rom_port --preset adaptation

# 一键流式提取并直接喂给 scripts/extract_dxe.py 校验基线与导出确定性最小种子包（extract_dxe.py --firmware 同样原生接受 OTA URL）
python scripts\payload_extract.py --source https://<host>/<ota_full>.zip --device <soc>/<vendor>-<codename> --export-seed seeds/<soc>-<vendor>-<codename>.tar.xz
python scripts\extract_dxe.py --device <soc>/<vendor>-<codename> --firmware https://<host>/<ota_full>.zip --export-seed seeds/<soc>-<vendor>-<codename>.tar.xz
```

## 2. 内存映射与 `PlatformMemoryMapLib` / `PlatformConfigurationMapLib` 对齐

在 `src_overlay/Platforms/<Pkg>/Device/<vendor>-<device>/Library/` 下创建或适配两个基础库：

1. 核对 `xbl_config.elf` 中的 `/soc/memorymap` 与 `/soc/registermap`：
   - 扫描 `xbl_config.elf` 中的 `0xD00DFEED` FDT 头，提取主 UEFI 配置树中的所有内存与寄存器区域，确认 `Global SYNC`、`FD Reserved I`（原厂 `UEFI_FD` `0xA7000000`）、`DBI Dump`、`DXE Heap`、`Display Reserved` 等基址与长度。
   - 在 `PlatformMemoryMapLib.c` 中将自编译 PABL-FB 的 `"UEFI FD"` 放在不与原厂保留区冲突的高地址窗口（SM8750 常用 `0xFF300000`，大小 `0x00400000`），并定义合法的 `"Kernel Log"` 非/缓写保留区（SM8750 常用 `0xF3000000`，大小 `0x00200000`）供 `GetPablRamoopsRegion()` 动态绑定。
2. 结合 `vendor_boot.img` 的内核 DTB 保护 `/reserved-memory` 区域：
   - 解包 `vendor_boot.img` 携带的 DTB，检查全部 `no-map` 与共享保留区是否落在 `DXE Heap` 范围内。
   - 例如 SM8750 新机型在 `0xD4E23000..0xD5100000` 存在 `/reserved-memory/hwfence-shmem`（而 `xbl_config.elf` 原厂将 `DXE_Heap` 配到 `0xBD930000..0xD8000000`）。Post-ABL 阶段必须截断 `"DXE Heap"` 在 `0xD4E00000` 之前（长度 `0x174D0000`），并单独划出只读/非缓存保留项 `"HWFence Shmem"`（`0xD4E00000`，长度 `0x00300000`），同时确认 `"Kernel Log"` 位于 `trust_ui_vm_region`（如 `0xF3800000`）之外的空闲区间。
   - 若设备存在固定地址的 `/reserved-memory/ramoops-region`（如 `0xA3500000`）或 `/soc/qcom_ramoops`，需确保与 `PlatformMemoryMapLib` 中 `"Display Demura"` 或 `"Qcom Ramoops"` 区域一致且不被 DXE 堆覆写。
3. 对齐 `PlatformConfigurationMapLib.c`：
   - 核对 `xbl_config.elf` `/sw/uefi/int_param` 中的 `DloadCookieAddr`（SM8750 为 `0x01FD9000`）、`DRAM_CLK_PERIOD_ADDR`（SM8750 为 `0x240BA050`）、`SharedIMEMBaseAddr`、`PilSubsysDbgCookieAddr` 与 `UsbFnIoRevNum`。
   - Post-ABL 环境必须关闭多核/多线程与零售自动写盘等不兼容开关：`EnableMultiThreading = 0x0`、`EnableMultiCoreFvDecompression = 0x0`、`EnableDisplayThread = 0x0`、`EnableLogFsSyncInRetail = 0x0`、`EnableDisplayImageFv = 0x0`。

## 3. `uefi.elf` 解包、`SecProtocolFinderLib`、显示面板与缺失字体回退

1. 验证 `SecProtocolFinderLib` 协议解析：
   - 检查原厂 `uefi.elf` 外层 FV 中 `XBLCore` TE 镜像（魔数 `0xAA645A56`）的物理偏移与 `SchedIntf`、`SecDtb` 协议定位结果（可参考 `scripts/verify_rebuilt_images.py` 中的 `verify_tb522_sec_protocol_finder()` 算法）。
   - SM8750 `Pakala` 平台若 `XBLCore` 仍位于 `0xA7001F38` 且 `SchedIntf`/`SecDtb` 正常解析，可直接复用 `PakalaPkg/Library/SecProtocolFinderLib/SecProtocolFinderLib.inf`。
2. 提取原厂 DXE 驱动包与 `APRIORI.inc`：
   - 按 `scripts/unpack_and_extract.py` 中的 `QCOM_INF_PATHS` 映射表，从目标机型的 `uefi.elf` 中逐一提取每个驱动的 PE32（`.efi`）与 `DXE_DEPEX`（`.depex`），生成对应 `.inf` 及 `DXE.dsc.inc`、`DXE.inc`。
   - 常规 Post-ABL 适配不加载 `GlinkDxe`（GUID `7942a7eb-b7d5-4e2e-b908-831e4de55b58`）与 `QRKSDxe`（GUID `3cf7f36e-5a97-496a-bb4b-d4f9937fa311`），分别避免在 `ExitBootServices` 阶段触发冲突以及在启动期触发 TZ `GPTListener`（命令 `0x402`）回调解引用原厂 XBL 阶段残留的 32 位 `EFI_BLOCK_IO_PROTOCOL*` 句柄导致缺页崩溃。
   - 若设备使用外置 I2C 电量计或需要电压/充电阈值检查，需同步提取 `EXFG`（或同类电量计驱动）、`QcomChargerDxeLA` 与 `ChargerExDxe`，并按原厂 `APRIORI` 顺序编排 `APRIORI.inc`（如 `I2CDxe` -> `EXFG` -> `SPMIDxe` -> `PmicDxe` -> `UsbPwrCtrlDxe` -> `QcomChargerDxeLA` -> `ChargerExDxe` -> `UsbfnDwc3Dxe`）。
   - 核对 `FontDxe`（GUID `ed15ffd5-bc96-4107-9118-95366600188e`）是否存在于原厂 `uefi.elf`：若原厂未打包 `FontDxe`（例如小米 SM8750 系列机型），必须直接引用仓库内置的开源实现 `AndromedaPkg/Driver/FontDxe/FontDxe.inf`（注册 `sysfont2x`..`sysfont8x` HII 窄体 ASCII 字库），并在 `APRIORI.inc` 中置于 `HiiDatabaseDxe` 之后、`BdsDxe` 之前，禁止从其他机型复制闭源 `FontDxe.efi`。
   - Android 原厂固件不含 ACPI 表时，`ACPI/DSDT.aml` 直接使用 36 字节开源合法 ACPI `DSDT` 头部桩，禁止从第三方 WoA 或 MTP 包复制闭源 `DSDT.aml`。
3. 配置显示面板与分辨率：
   - 在设备提取脚本中从 `uefi.elf` 的 `FREEFORM` 段提取全部 `Panel_*.xml`、`sprconfig_*.xml`、`PanelSimConfig.csv`、`logo1.bmp` 与 `*.cfg` 至本地未追踪缓存目录 `extracted/<soc>/<device>/Binaries/RawFiles/`（严禁提交进 Git），并在 `DXE.inc` 中保留原厂 FFS GUID（`uefiplat.cfg` 仅由脚本提取存放即可，由 `Pakala.fdf` 打包进外层 FV）。
   - 查看目标机型面板 XML 中的 `HorizontalActive`、`VerticalActive`、`DSIDSCEnable` 与 `DSIEnableAutoRefresh`，在 `PcdsFixedAtBuild.dsc.inc` 中设置对应的分辨率与字符行列数（列数 `width / 8`、行数 `height / 19` 向下取整，例如 `1200x2670` 对应 `150` 列 x `140` 行）。
   - 若目标机型采用居中挖孔或刘海屏幕导致主标题被摄像头遮挡，可在设备 `PcdsFixedAtBuild.dsc.inc` 中按需启用可选 PCD `gQcomTokenSpaceGuid.PcdPablTopSafeAreaPx|<像素值>`（默认 `0` 表示关闭，不影响平板等非挖孔设备；例如 `sm8750/xiaomi-dada` 配置为 `120`），并在 `config/devices/<soc>/<device>.json` 的 `verify.top_safe_area_px` 中登记相同值以便校验与模拟器联动。启用后 `PablCanvas` 会自动将全屏菜单、确认弹窗、许可条款与精简界面的页眉整体下移至安全区域以下，顶部安全区背景仍与当前日夜主题底色无缝一致。

## 4. Post-ABL DXE 二进制兼容性补丁逆向定位

由于原厂 ABL 已经完成一次底层硬件初始化并建立了显示投票与外设上下文，自编译 UEFI 在 Post-ABL 接管后若任由原厂二进制 DXE 驱动重复初始化硬件或在 `ExitBootServices` 中复位控制器，会导致灰屏、看门狗复位、SPMI 权限冲突、USB 断连或 UFS 异常。

同平台不同系统版本（例如 Xiaomi 15 Pro 的 `OS3.0.3.0.WOBCNXM` 与 Xiaomi 15 的 `OS4.0.5.0.XOCCNXM`）即便 PE 文件总大小相同，内部函数偏移也可能整体漂移。适配新机型或新固件时，必须对提取出的 `.efi` 使用 `llvm-objdump` / IDA / Ghidra 逐一定位补丁点：

1. `ClockDxe.efi`（新增硅片重点避坑点）：
   - 不同高通硅片代际在 `ClockDxe` 中破坏原厂 ABL 显示时钟与 DSI Auto-Refresh 的路径并不相同，新增硅片时切忌机械套用旧平台的补丁特征，必须结合目标 `ClockDxe.efi` 完整检查初始化路径中所有涉及 `disp_cc_*`、`disp_cesta`、`mdss_rscc` 或 DCD 开关的时钟操作：
   - SM8750（`Pakala`）路径：在 `Clock_DriverInit` 末尾执行 SM8750 CESTA（`disp_cesta` `/soc/cesta@af27000`）重初始化循环，清除 ABL 留下的显示投票导致灰屏/卡死；需跳过该 CESTA 循环。
   - SM8475（`Cape` / `Waipio`）踩坑案例：SM8475 并不存在 `disp_cesta` 循环，而是在 `Clock_InitTarget` 中执行了一段 DCD（Dynamic Clock Division）依赖开关序列（`ClockDCDEnableDependencies` -> DCD 初始化 -> `ClockDCDDisableDependencies`），其中先拉起再关闭了 `disp_cc_mdss_rscc_ahb_clk`（寄存器 `0x0AF0C00C`）。一旦该时钟被关断，原厂 ABL 维持的 MDSS RSCC / DSI Command-Mode Auto-Refresh 会立刻停止刷新，表现为 `ClockDxe` 加载瞬间屏幕画面静默冻结（此时帧缓冲内存仍可被写入、后端 UEFI 可能仍在继续运行甚至进入 Fastboot，但屏幕完全不再更新，极易被误判为早期卡死或显示内存配置错误）。补丁需直接跳过该 DCD 开关序列（如 `mayfly` `@0x0BF08 -> b 0xc034`），避免二次触碰显示时钟域。
   - 排查建议：新增硅片首次点亮若出现画面卡在早期日志或某驱动加载处冻结，除检查 `PlatformMemoryMapLib` 保留区外，应优先通过 `logfs` 确认是否已跨过 `ClockDxe`，并用 `llvm-objdump` 检索 `ClockDxe.efi` 内全部 `disp_cc` / `rscc` / `cesta` / `DCD` 寄存器与表项，确认没有在初始化阶段对显示时钟执行 disable/reset。
2. `SPMIDxe.efi`：定位 `ExitBootServices` 回调与 SPMI 写保护/二次初始化入口，替换为 `mov w0, #0; ret`（`00008052c0035fd6`）。
3. `QcomWDogDxe.efi`：定位 Post-ABL 二次看门狗初始化入口，替换为 `mov w0, #0; ret`（`00008052c0035fd6`）。
4. `UFSDxe.efi`：定位关键点——保留 ABL 已初始化 UFS 控制器状态（`mov x1, #1; bl <init_helper>`）、跳过二次 IOMMU/复位分支（直接调用只读查询函数并跳过错误分支）、以及跳过 `ExitBootServices` 时的 UFS 关闭/去初始化回调（`mov w0, #0; ret`）。在部分平台（如 SM8475 `Waipio`）上，原厂 ABL 移交时 UFS 链路已处于唤醒态（非 Hibern8），驱动试探发送 `DME_HIBERNATE_EXIT` 会留下未清除的 `IS.UE` / `UECDME` 错误位，导致紧随其后的 `DME_PEER_GET` 触发 `ASSERT UFS.c +1724`（`ufs_error_log: 11 / 96 / 97`）；需在退出 Hibern8 试探后补调驱动内置的 `ufs_utp_clear_uic_err` 清除残留错误位。可通过匹配邻近常量特征指令（如 `cmp w20, #208`、`mov w23, #31073` 等）交叉定位真实偏移并重新计算 `bl` 相对跳转编码。
5. `UsbConfigDxe.efi`：定位二次 USB IOMMU 绑定分支与 `ExitBootServices` 中关闭 USB0 控制器的分支，改为无条件跳转跳过。
6. `EXFG.efi`（小米外置电量计机型）：在 `ExFg_Init` 中定位 `cp_i2c_init` 电荷泵 I2C 写初始化调用分支，改写为无条件跳过分支，使驱动仅以只读方式读取 I2C 遥测。
7. `PmicDxe.efi`：
   - 拦截 `pm_post_pmic_initialization`（特征：`mov w1, #2161; mov w2, #9` 所在函数入口）及 SPMI 长写包装函数（特征：`ldr x7, [x8, #16]` 后依次转发参数并 `br x7`），均替换为 `mov w0, #0; ret`。
   - 重写 `pm_chg_get_vbatt` 为只读 `EXFG` `EFI_GetOneVbat` 跳板（或对应机型的只读电量计接口）：通过 `llvm-objdump` 扫描 `.text` 对 `gBS` 的 `LocateProtocol`（`[reg, #320]`）引用确认当前版本的 `gBS` 指针地址、确认 `.data` 中 `EXFG` Protocol GUID（`0a6063f5-8fea-4c48-9143-911c2a8e7eb6`）地址，在 `.data` 末尾未引用零填充区分配 8 字节缓存指针槽位，重新编码 `adr`/`adrp`/`ldr` 指令生成跳板机器码。
   - 检查目标 `.efi` 的 `.reloc` 重定位表，确认所有被覆写或被跳板占用的 RVA 区间内没有任何重定位项，否则 UEFI 加载器在重定位后会破坏补丁指令。
8. `QcomChargerDxeLA.efi`：通过 `"BATT_THERM"` 字符串引用与紧随其后的转换计算定位电池温度 ADC 查询调用点，将调用指令替换为 `mov x0, xzr`（`e0031faa`），并将结果读取指令替换为常量 `25` °C（`mov w2, #25`，`22038052`）。若机型使用高通原生 QBG/PMIC 电量计而非外置 I2C `EXFG`（如 `sm8475/xiaomi-mayfly`），还需检查两处额外路径：其一是 `ChargerLibTarget_GetBatteryID` 会调用依赖 SPMI 写的 `BATT_ID_OHMS` VADC 转换（失败后会丢弃已读出的真实 `VBatt`，需打补丁返回位于 `RegularBatteryIdMin..RegularBatteryIdMax` 内的默认阻值，如 `50000` Ω）；其二是厂商私有初始化依赖（例如小米 `QcomChargerDxeLA` 在入口依赖 `ProjectInfoDxe` 返回项目代号以读取 `QcomChargerCfg.cfg` 对应段，若未加载 `ProjectInfoDxe`，需对查询桩函数打补丁直接返回当前机型编号）。
9. 非 NO_AVB 机型专项适配（参考实现：`sm8475/xiaomi-mayfly`，详见 [小米设备适配速查](xiaomi.md)）：
   - 当目标机型不支持移除 `vbmeta_a`（原厂 ABL 移交前已封锁 TZ）时，在设备档案设置 `oem_profile.supports_no_avb: false`，并在 `PcdsFixedAtBuild.dsc.inc` 设置 `PcdPablNoAvbSupported|FALSE`。
   - 补丁或省略 Post-ABL 下尝试加载 TA 的驱动：省略 `FeatureEnablerDxe`（加载 `featenabler` TA），并对 `TzDxeLA.efi` 打补丁跳过 `cmnlib` / `uefisecapp` / `Keymaster` TA 自动加载循环（避免 `QseeAppStartSyscall Failed 1` 触发 `ASSERT QseeComDxe.c +212`），同时保留 `gQcomQseecomProtocolGuid` 注册与已初始化标志。
   - 关闭全部 RPMB 读写操作与信息展示：配置 `PcdPablNoAvbSupported = FALSE` 后，Fastboot UI 自动隐藏 `RPMB Operations >` 菜单与 `Secure Boot` / `Device State` 信息行，并禁用全部 RPMB / 解回锁命令及 `rollback-index:*` 变量，同时强制锁定开启 AVB2 透传以引导无签名内核与 DSU。
   - 若目标机型的 `super` 动态分区组成与默认清单不同（如无 `system_dlkm`），在设备 `PcdsFixedAtBuild.dsc.inc` 中通过 `gQcomTokenSpaceGuid.PcdPablSuperRequiredPartitions` 覆写必检逻辑分区列表。

> [!CAUTION]
> **采用恒定温度替换补丁后，UEFI / Fastboot 运行期间软件层无法感知真实电池温度；严禁在高温、低温、散热不良或无人值守状态下长时间停留在 Post-ABL UEFI / Fastboot 界面连接电源充电，以免引发电池异常发热或热失控损坏设备及造成人身伤害。**

## 5. `OemPlatformLib` 厂商解耦与 `init_boot` 检查

1. 若目标机型属于已有通用或特定厂商逻辑（如 `OemPlatformLibNull.inf`、`OemPlatformLibXiaomi.inf`、`OemPlatformLibLenovo.inf`），在设备目录下 `Defines.dsc.inc` 指定 `OEM_PLATFORM_LIB_INF`。
2. 针对小米 HyperOS 4 机型，需解压 `init_boot.img`（常见为 LZ4 Legacy 格式 `02 21 4c 18`），从 CPIO 中提取一阶段 `/init` ELF 并检查：
   - 是否存在 `"InjectMiProductMountEntries"` 字符串及加载 `0x0004D401` 的 `MOVZ`/`MOVK` 指令对。若匹配，则 `OemPlatformLibXiaomi` 的运行时一阶段 `avb` 位清除补丁可直接生效；若特征常量发生变化，需扩展 `OemPlatformLibXiaomi.c` 的匹配逻辑。
   - 核对原厂 `ButtonsDxe.efi` 按键映射与原厂 ABL 快捷键冲突情况（小米机型使用 `Vol Up + Vol Down` 即 `SCAN_ESC` 作为进入 PABL-FB 的快捷键）。
3. 若新厂商需要自定义快启变量、OEM 命令或启动参数，应在 `QcomModulePkg/Include/Library/OemPlatformLib.h` 后新增独立 `OemPlatformLib<Vendor>` 实现，避免修改通用 Core 代码。

## 6. 创建声明式设备档案（`config/devices/<soc>/<device>.json`）

在 `config/devices/<soc>/<vendor>-<codename>.json` 创建设备构建与校验档案，关键字段包括：

- 基本标识：`soc`、`silicon`、`device`、`product_tag`、`aliases`（填入 `ro.product.device`、各地区型号 SKU、市场机型名等，供 `update.json` 与 WebUI 防误刷匹配）。
- 镜像与 BootShim：`bootshim.uefi_base` / `uefi_size`、`bootimg.header_version`（v3 或 v4）、`pagesize`、`output_image_name`、`intermediate_fd_name` 与 `intermediate_dtb`。
- 厂商能力配置：`oem_profile`（`library`、各布尔开关、`fastboot_hotkey`、`boot_hw_wdog_guard`）。
- 自动化校验断言：`verify` 下的 `expected_resolution`、可选 `top_safe_area_px`、`smbios_tokens`、`abl_product`、`banner_model`、`omitted_dxe_guids`、`required_dxe_guids`、`required_raw_files`、`apriori_order`、`dxe_binary_patches`（推荐优先使用按真实 PE `RVA` 汇编链接的内联 `asm` 或 `scripts/devices/<device>/asm/` 下的 `asm_file`，可配合 `symbols`、`rva_0x<hex>` 自动符号、`orig` 原厂字节核对与 `note` 说明；同时兼容 `[offset, hex]` 或 `hex` 原始十六进制字节补丁）、`memory_map_checks`、`sec_finder_token`、`dload_cookie_addr` 与 `check_bds_linuxloader_only`。
- 单一固件基线与本地提取缓存配置：在 `firmware_extract` 中锁定唯一原厂固件基线版本 `baseline_version`、`uefi_elf_sha256`、`android_dtb_sha256`（以及可选的 `vendor_boot_sha256`、`android_dtb_model`、`seed_asset`）、`expected_raw_files_count`、平台共享表 `config/devices/qcom_dxe_guids.json` 之外的新增厂商驱动 GUID 映射 `dxe_guids`，以及所有补丁后驱动的精确哈希 `patched_dxe_sha256`。统一提取脚本 `scripts/extract_dxe.py --device <soc>/<vendor>-<codename>` 会自动读取该机型的 `DXE.dsc.inc` 与 `DXE.inc` 清单，严格按固定偏移打补丁并执行 `.reloc` 与补丁后哈希强校验（不做跨版本启发式偏移探测，无需为新机型另写提取脚本）；提取产物默认写入本地未追踪的 `extracted/<soc>/<device>/` 目录，可配合 `--skip-if-cached` 作为编译中间件由 `scripts/build_device.sh` 自动叠加至编译工作区，亦可附加 `--export-seed <out.tar.xz>` 导出仅含未打补丁 `uefi.elf` 与 `stock_dtb.dtb` 的最小种子归档。

## 7. NO_AVB 分区表重命名布局与 `android_ota` 零配置适配

在零空洞更名布局下，`android_ota` 模块已不再需要按机型在源码中硬编码 LUN4 LBA 空洞表：

1. 使用 `scripts/gpt_tool.py patch <stock_gpt_main4.bin> --both --fastboot-both`（或配合 `--patch-xml`）直接基于目标机型的原厂 `gpt_main4.bin` 生成零空洞更名 GPT4（`vbmeta_a -> xbmeta_a` 并设为非活动 `TypeGUID`，若机型存在 `pvmfw_a`/`pvmfw_b` 则自动更名为 `qvmfw_a`/`qvmfw_b`）。
2. `pabld` 在开机后会自动发现 `/dev/block/by-name` 中的 `xbmeta_a`、`qvmfw_a`、`qvmfw_b`，自动对齐其 SELinux 安全上下文并在 `update_engine` 私有命名空间内符号链接回 `vbmeta_a`、`pvmfw_a`、`pvmfw_b`，无需为新机型修改 `android_ota` C 源码或手动填写 `config.conf`。
3. 如目标机型原厂不存在 `pvmfw` 分区，工具与守护进程均会自动仅处理 `xbmeta_a`；若目标机型为非 NO_AVB 机型（保留原厂 `vbmeta_a`），守护进程自动跳过别名映射，仅保留 `boot`/`init_boot` 与 `pinned_partitions` 影子。

## 8. 构建、校验与非破坏性试机

1. 在提交或编译前确保所有文本文件保持纯 LF（`\n`）换行。
2. 在 WSL2 中执行全量干净编译（如需一并编译 `android_ota` 并运行全部主机单元测试，可在目标列表中追加 `ota_module`）：

```bash
wsl -d Ubuntu-22.04 -e bash scripts/build.sh --target <soc>/<vendor>-<codename>,ota_module --clean
```

3. 在 Windows 或 WSL2 中运行配置驱动镜像校验脚本，确认输出 `ALL VERIFICATION CHECKS PASSED.`：

```powershell
python scripts\verify_rebuilt_images.py --device-spec <soc>/<vendor>-<codename>
```

4. 非破坏性真机试机流程：
   - 试机前必须先通过 `adb`（root）或高通 9008 模式完整备份 `boot_a`/`boot_b`、`init_boot_a`/`init_boot_b`、`vendor_boot_a`/`vendor_boot_b`、`dtbo_a`/`dtbo_b`、`vbmeta_a`/`vbmeta_b`、`vbmeta_system_a`/`vbmeta_system_b`、`gpt_main4`、`persist`、`modemst1`、`modemst2`、`fsg`、`fsc` 与 `devinfo`。
   - 在已解锁 Bootloader 的设备进入原厂 Fastboot 后，优先通过 `fastboot boot output/target/product/<soc>/<device>/nosb_debug/images/<output_image_name>` 从内存引导测试 PABL-FB 界面、面板显示（无灰屏/花屏）、按键检测、USB Fastboot 枚举、`EXFG`/电量读取以及热重启进入 Android/UEFI ESP，确认稳定后再考虑写入 `boot` 分区并部署 `pabl_ota_bridge.zip`。
