# 小米（Xiaomi）设备适配速查

[返回适配状态总入口](adaptation-status.md) | [小米设备适配情况](xiaomi/status.md) | [返回 README](../../README.md) | [平台适配与底层补丁](../platform-adaptation.md) | [新设备适配完整指南](new-device-guide.md)

本文档汇总高通平台小米设备的通用适配要点，包括 `OemPlatformLibXiaomi` 厂商扩展、HyperOS 4 一阶段 `avb` 位清除补丁、快捷键覆写、SM8750 `HWFence Shmem` 通用隔离思路与试机备份建议。各机型具体硬件规格、补丁偏移与实机验证记录见 [小米设备适配情况](xiaomi/status.md)。

## 挖孔屏幕顶部安全区

除平板设备保持默认 `PcdPablTopSafeAreaPx = 0` 外，小米居中挖孔手机机型统一启用 `PcdPablTopSafeAreaPx = 120`（`verify.top_safe_area_px: 120`）以规避顶部居中摄像头。

## SM8750 `HWFence Shmem` 内存隔离（通用布局）

对于 `xbl_config.elf` 与 `vendor_boot.img` `/reserved-memory/hwfence-shmem` 重叠的 SM8750 小米机型，`PlatformMemoryMapLib` 需在 `0xD4E00000` 处截断 `DXE Heap` 并单独保留 `HWFence Shmem`：

| 区域名称 | 起始地址 / 大小 | 说明 |
| --- | --- | --- |
| `Global SYNC` | `0x82600000`（`0x00100000`） | 全局同步保留区 |
| `Display Demura` | `0xA3500000`（`0x02C80000`） | 显示 Demura 保留区（同时覆盖原厂 DTB `ramoops-region`） |
| `FD Reserved I` | `0xA7000000`（`0x00400000`） | 原厂 UEFI 固件描述符加载区 |
| `DBI Dump` | `0xB81C0000`（`0x05770000`） | DBI 异常转储保留区 |
| `DXE Heap` | `0xBD930000`（`0x174D0000`） | 截断在 `0xD4E00000` 之前，避开 `hwfence-shmem` 窗口 |
| `HWFence Shmem` | `0xD4E00000`（`0x00300000`） | 保护原厂 `/reserved-memory/hwfence-shmem` 免受 DXE 堆写入 |
| `Kernel Log` | `0xF3000000`（`0x00200000`） | 热重启 UEFI 环形日志与按需 Linux `ramoops` 窗口 |
| `Display Reserved` | `0xFC800000`（`0x02B00000`） | 显示帧缓冲保留区 |
| `UEFI FD` | `0xFF300000`（`0x00400000`） | PABL-FB UEFI 固件加载区 |

## 小米厂商扩展（`OemPlatformLibXiaomi`）与 HyperOS 4 NO_AVB 适配

HyperOS 4 一阶段 `/init`（或 KSU-LKM 下的 `/init.real`）在 `android::fs_mgr::ReadDefaultFstab()` 内联的 `InjectMiProductMountEntries` 中会对 `/mnt/vendor/mi_product` 动态注入 `ext4` 与 `erofs` 硬编码挂载项，并显式写入 `fs_mgr_flags |= 0x0004D401`（其中 bit 14 `0x4000` 为 `avb` 标志）。

`OemPlatformLibXiaomi` 在 `BootLinux` 触发 `ShouldStripFirstStageAvb()` 时，通过 `OemPlatformPatchFirstStageInit()` 对内存中的一阶段 `init` / `init.real` ELF 执行按需特征扫描与热补丁：

- 仅当 ELF 中存在 `"InjectMiProductMountEntries"` 符号特征串时才启用扫描（HyperOS 3 不触发，安全跳过）。
- 匹配装载 `0x0004D401` 的 AArch64 指令对（`MOVZ Wd, #0xD401` + `MOVK Wd, #0x4, LSL #16` 及其反序形式），将低 16 位立即数改写为 `0x9401`（即 `0x0004D401 -> 0x00049401`），精准清除 bit 14 `avb` 标志位并保留其余标志。

### PABL-FB 专用快捷键覆写（`Vol Up + Vol Down`）

小米设备原厂 ABL 将单按 `Vol Down` 固定分配给原厂 Fastboot、单按 `Vol Up` 分配给原厂 Recovery。`OemPlatformLibXiaomi` 通过 `OemPlatformGetFastbootHotkey()` 将进入 PABL-FB 菜单的快捷键覆写为 `SCAN_ESC`（`0x17`，对应原厂 `ButtonsDxe.efi` 下同时按住 `Vol Up + Vol Down`）。

- 正常开机或重启过程中，在原厂 ABL 移交至 Post-ABL UEFI 后同时按住 `Vol Up + Vol Down`，即可拦截并进入 PABL-FB Fastboot 菜单。
- `MenuKeysDetection` 对 `SCAN_ESC` 不执行任何菜单移动或确认动作，同时 `GetKeyPress()` 在读取后立即重置按键缓冲。

## 安全警告

> [!CAUTION]
> **未经对目标版本原厂固件逆向验证前，严禁跨版本或跨机型直接套用 `SPMIDxe`、`PmicDxe`、`EXFG` 或 `QcomChargerDxeLA` 二进制补丁偏移；错误的 PMIC / SPMI 寄存器或 I2C 电荷泵写操作可能导致供电异常甚至永久损坏设备硬件。**
>
> 由于部分机型补丁将 `QcomChargerDxeLA.efi` 的 `BATT_THERM` 温度采样替换为恒定返回 `25` °C，Post-ABL UEFI / Fastboot 运行期间软件层无法感知真实电池温度，UEFI 阶段的软件过温与低温充电保护处于失效状态。**严禁在高温、低温、散热不良或无人值守状态下长时间停留在 Post-ABL UEFI / Fastboot 界面连接电源或充电，否则可能因电池异常发热引发鼓包、热失控起火、永久损坏硬件甚至造成人身伤害事故**（引导进入操作系统内核或重启回原厂 ABL 后将恢复由各自驱动接管温控）。
>
> **在完成原厂完整分区备份、且确认已刷回目标系统版本对应的完整原厂签名镜像之前，严禁执行 Bootloader 回锁操作（如 `fastboot oem lock` / `flash_all_lock`），否则将导致不可逆的启动失败或设备变砖。**

## 试机验证与分区备份建议

1. 备份关键原厂分区：在任何刷写操作前，先通过 `adb`（root）或 9008 模式完整备份 `boot_a`/`boot_b`、`init_boot_a`/`init_boot_b`、`vendor_boot_a`/`vendor_boot_b`、`dtbo_a`/`dtbo_b`、`vbmeta_a`/`vbmeta_b`、`vbmeta_system_a`/`vbmeta_system_b`、`gpt_main4`、`persist`、`modemst1`、`modemst2`、`fsg`、`fsc` 与 `devinfo`。
2. 优先非破坏性内存引导：在已解锁 Bootloader 的设备上进入原厂 Fastboot 后，优先使用 `fastboot boot output/target/product/<soc>/<device>/nosb_debug/images/<output_image_name>` 从内存试启动 PABL-FB。
3. Android OTA Bridge（`android_ota`）：使用 `scripts/gpt_tool.py`（`noavb-rename`）生成零空洞更名 LUN4 分区表（`xbmeta_a` / `qvmfw_a` / `qvmfw_b`）后，`pabld` 会零配置自动发现更名分区并在 `update_engine` 私有命名空间内动态符号链接回原名；同时针对 HyperOS 4 的 `update_engine_lazy` 懒加载服务架构自动保持私有命名空间钩子常驻。

## 通用构建与校验入口

构建任意小米机型前，通过统一提取脚本 `scripts/extract_dxe.py` 从对应版本的本地原厂 `.tgz` 线刷包、已解压目录、远程卡刷包 URL 或最小种子包提取缓存（种子包维护见 [固件种子包维护与发布指南](../seed-maintenance.md)）：

```bash
python3 scripts/extract_dxe.py --device <soc>/xiaomi-<codename> --firmware <path_or_url> --skip-if-cached
bash scripts/build.sh --target <soc>/xiaomi-<codename>
python3 scripts/verify_rebuilt_images.py --device-spec <soc>/xiaomi-<codename>
```
