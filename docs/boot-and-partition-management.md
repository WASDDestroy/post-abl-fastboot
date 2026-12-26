# 启动流程、菜单与分区状态管理

[返回 README](../README.md)

本文档提供 PABL-FB 启动链路、Fastboot 菜单、`misc` 分区布局、尾随内核容器与分区状态保护的全局概览，以及后续阅读源码的入口索引。扩展命令见 [Fastboot 扩展命令与安全门控](fastboot-commands.md)，重启路径见 [重启矩阵](reboot-matrix.md)，联想私有结构与偏移见 [联想设备适配速查](adaptation/lenovo.md)。

## 整体启动流向

```mermaid
flowchart LR
    ABL["原厂 ABL"] --> LL["LinuxLoader.efi"]
    LL --> MISC["读取 misc (+0x1000)"]
    MISC --> CHK{"按住快捷键 /<br/>一次性标志 / Recovery?"}
    CHK -- "进菜单" --> UI["Fastboot UI & USB"]
    CHK -- "自动引导" --> TB["Trailing Boot (Android / Recovery)"]
    CHK -- "引导 ESP" --> ESP["UEFI ESP"]
    UI -- "START / continue" --> TB
    UI -- "Reboot >" --> RST["冷重启 / EDL 暖重启 / 关机"]
```

## 核心源码入口

| 模块职责 | 主要源文件（位于 `src_overlay/Platforms/QcomModulePkg/`） |
| --- | --- |
| 启动入口、VerifiedBoot / `devinfo` 只读回退 | `Library/BootLib/LinuxLoaderLib.c`、`Application/LinuxLoader/LinuxLoader.c` |
| Fastboot 菜单、状态行刷新与按键处理 | `Library/BootLib/FastbootMenu.c`、`Library/BootLib/MenuKeysDetection.c` |
| UI 绘制、双语渲染与开机提示横幅 | `Library/BootLib/DrawUI.c`、`Resources/pabl_i18n.json` |
| 重启原因、`PM_PON_SOFT_SPARE` 与 EDL 触发 | `Library/BootLib/ShutdownServices.c` |
| 尾随内核容器规划、读写与校验 | `Library/BootLib/TrailingBoot.h`、`Library/BootLib/TrailingBoot.c` |
| `DeviceInfo` 只读读取与数据源记录 | `Library/BootLib/DeviceInfo.h`、`Library/BootLib/DeviceInfo.c` |
| OEM 扩展信息与 A/B 槽位重试保护 | `Library/BootLib/Board.c`、`Library/BootLib/PartitionTableUpdate.c` |
| Fastboot 协议命令与 USB 描述符 | `Library/FastbootLib/FastbootCmds.c`、`Library/FastbootLib/UsbDescriptors.c` |

## BDS 与 Fastboot 菜单

BDS 阶段移除多余启动项，直接引导 `LinuxLoader.efi`。Fastboot 主菜单保留 5 项：`START`、`Reboot >`、`RPMB Operations >`、`Toggle Primary Boot OS`、`Language: EN / 中文`。冷重启与电源控制收归 `Reboot >` 二级菜单（`PABL-FB`、`Bootloader`、`Recovery`、`FastbootD`、`Android`、`ESP`、`EDL`、`Power Off`），切换二级菜单时仅重绘顶部选项栏，保留中部设备信息与底部 1/3 调试日志区。

### 双语支持（`PablI18nLib`）

所有屏幕文案集中定义于 `Resources/pabl_i18n.json`，构建时由 `scripts/gen_pabl_i18n.py` 生成枚举与静态子集字库表（仅收录实际用到的非 ASCII 码点）。界面语言默认英文，可运行时切换为简体中文并持久化至 `misc + 0x1000`；切换仅影响屏幕 UI，所有 `fastboot getvar` / `oem` 协议应答与串口 / `logfs` 日志始终保持英文 ASCII。

### `RPMB Operations >` 二级菜单

在物理按键两步确认前提下提供常用 RPMB 管理入口，无需提前通过 USB 开启易失性 `oem allow-rpmb-operations`：

| 菜单项 | 作用 |
| --- | --- |
| `Reset Rollback` | 校验 `devinfo-source == rpmb` 后清零 `rollback_index[0..31]`，完成后返回菜单不重启 |
| `Toggle Region` | 仅在启用 `PcdOemLenovoHasRpmbRegion` 的设备上显示，确认后在 `PRC` / `ROW` 间切换并刷新显示 |
| `OEM Unlock: Off / On` | 就地翻转 `frp` 分区末字节 LSB，与 `fastboot flashing get_unlock_ability` 实时同步 |
| `Unlock / Lock BL`、`Unlock / Lock Critical` | 按当前锁态动态显示；解锁需 `devinfo-source == rpmb` 且 `frp` 允许，确认后按 AOSP 逻辑写入并重启进入 Recovery 擦除数据 |

## 重启机制：`PM_PON_SOFT_SPARE` 与 EDL

- 定向 `PM_PON_SOFT_SPARE` 写入：为使 `Reboot > Bootloader` 与 `fastboot reboot bootloader` 能冷重启进入原厂 ABL Fastboot，系统保留启动期 `SPMIDxe` / `PmicDxe` 的全部 PMIC 写屏蔽补丁不动，仅在 `ShutdownServices.c` 的 `RebootDevice()` 即将重启前通过 `gQcomSpmiProtocolGuid` 按需写入 `PMK8550 SDAM_2` 地址 `0x7148`（仅操作 `bits[7:1]`）；`NORMAL_MODE` 且对应位域已清零时不额外写入。
- Reboot to EDL（高通 9008）：通过 `Reboot > EDL` 或 `fastboot oem reboot-edl` 统一调用 `RebootDevice(EMERGENCY_DLOAD)`，在锁定态与解锁态下均无额外门控。流程跳过 `0x7148` 写入、刷盘日志后经 `EfiResetPlatformSpecific(L"EDL")` 交由原厂 `ResetRuntimeDxe` 暖重启进入 9008。该模式不改写闪存，误触发时长按电源键 + 音量下键约 10 至 15 秒即可硬复位退出。

> [!CAUTION]
> **请勿移除启动期 PMIC 写屏蔽补丁或向未验证的 PMIC / SPMI 寄存器执行写操作，错误的电源管理寄存器写入可能导致供电异常或永久损坏设备硬件。**

## `misc` 分区布局与启动提示

UFS `misc` 分区按偏移物理隔离各类跨层状态（结构体字段与 CRC32 校验细节见对应头文件）：

| 偏移 | 区域 / 结构 | 读写方 | 用途 |
| --- | --- | --- | --- |
| `0x0000` | AOSP BCB | 标准 / PABL-FB | `Recovery` 与 `FastbootD` 引导标志 |
| `0x1000` | `POST_ABL_MISC_CFG`（`'PABL'`） | PABL-FB 读写 | 默认启动目标（`pabl` / `esp` / `android`）、屏幕日志开关、早期内核日志开关（`ramoops`）、界面语言、`AVB2 Passthrough` / `NO_AVB ORANGE` 开关、一次性跳转标志（启动后即清零） |
| `0x2000` | `PABL_UPDATE_HINT`（`'PABU'`） | `pabld` 写 / PABL-FB 只读 | 远端最新版本与忽略版本，驱动开机更新提示横幅与菜单 `[Update: ...]` 标记 |
| `0x2100` | `PABL_RTC_ANCHOR`（`'PABR'`） | `pabld` 写 / PABL-FB 只读 | 配合 PMIC RTC 原始计数器推算本地时间，在 `00:00–05:59` 显示深夜刷机提示（无锚点或异常时静默跳过） |
| `0x2200` | `PABL_BOOT_VER_STAMP`（`'PABV'`） | PABL-FB 写 / `pabld` 只读 | 跨层传递当前 PABL-FB 版本，避免向全局可读的 `ro.boot.*` 暴露引导器特征（内容未变时跳过写盘） |
| `0x8000` | Virtual A/B | Android | 原厂保留 |

启动判定与提示要点：

- 进菜单快捷键默认 `Vol Down`（小米设备覆写为 `Vol Up + Vol Down`）。当检测到 BCB 或原厂 ABL 传递的 Recovery 特征且未按住快捷键或触发 `oem reboot-post-abl` 时，无论默认启动项为何，均直接尝试通过尾随内核引导 Recovery。
- 启动早期会先备份原厂开机 Logo 并默认保持屏显静默；交接 Linux 内核前恢复纯净 Logo 以清除运行提示与屏显日志，若检测到有效且未忽略的更新，再居中绘制黄色更新提示横幅。
- 版本名与线性提交计数版本号生成规则见 [编译与刷机指引](build-and-flashing.md)。

## 尾随内核容器布局（`boot_a` / `boot_b`）

为在不修改 GPT 分区表的前提下实现 PABL-FB 与 Android/Linux 内核共存，96 MiB 物理 `boot_a` / `boot_b` 分区采用固定分界布局（`TrailingBoot.h` / `TrailingBoot.c`）：

| 字节偏移区间 | 大小 | 用途 |
| --- | --- | --- |
| `0x000000 .. 0x7FEFFF` | `8 MiB - 4 KiB` | 前置 PABL-FB UEFI 镜像（单独刷写尾随内核时保持只读） |
| `0x7FF000 .. 0x7FFFFF` | `4 KiB` | `PABL_TRAILING_BOOT_META` 元数据块（魔数 `'PABT'`、偏移、大小、CRC32 与无损 AVB 还原参数） |
| `0x800000 .. PartitionSize` | `88 MiB`（TB522FU） | 剥离中间零填充后的尾随 `ANDROID!` 内核镜像（含可选紧凑型 `AVB0` VBMeta 与重写 `AVBf` footer） |

关键边界与保护规则：

- 操作 `boot[_a|_b|_ab]` 时，`fastboot flash boot` 与 `erase boot` 固定重定向至尾随区（并拒绝写入 PABL-FB 自身）；`fastboot flash pabl_fb` 仅写前段且不触碰 `0x7FF000` 元数据与尾随内核（`erase pabl_fb` 被拒绝），刷入前会强制校验镜像 BootImg v4 头命令行中的 `pabl_fb.device=` 与当前运行固件的设备标识完全一致（无强制跳过开关），并拒绝非 UEFI/PABL-FB 镜像；整分区还原或擦除物理 `boot` 须显式使用 `raw_boot[_a|_b|_ab]`。
- PABL-FB 引导 Android 时会从原厂 ABL 透传的 `/chosen/bootargs` 中剥离 `pabl_fb.device=` 与 `pabl_fb.aliases=`，避免在 Android `/proc/cmdline` 中残留额外参数。
- 写入或擦除尾随区前均校验前段已存在有效 PABL-FB；擦除时先清零并刷盘元数据区，再分块清零尾随区；写入时最后落盘元数据块以保证掉电安全。
- 对带 AVB 的镜像会剥离中间零填充并紧凑保留 `AVB0` VBMeta 与重写后的 `AVBf` footer，既让 `NoAVB KeyMint` 读取真实公钥与 `VBH`，也支持 OTA 桥接服务无损还原完整原厂 `boot.img`。

> [!CAUTION]
> 尾随内核存储格式会剥离 `boot` 分区的 AVB 签名与 `AVBf` footer。**在通过 `boot_<slot>` 恢复写入完整原厂签名镜像之前，切勿执行回锁 Bootloader 操作，否则设备将因校验失败无法启动且可能失去 Fastboot 恢复能力。**

## VerifiedBoot、设备信息与状态展示

- `DeviceInfo` 只读约束：`DeviceInfoInit()` 通过 `QCOM_VERIFIEDBOOT_PROTOCOL` 读取状态，失败时只读回退解析 GPT `devinfo` 分区，严禁触发 `WRITE_CONFIG`；同时记录实际命中的数据源（`rpmb` / `devinfo-part` / `defaults` / `unknown`）。
- USB 描述符：`UsbDescriptors.c` 使用标准 Android Fastboot VID/PID `0x18D1:0xD00D`（`Google` / `Android` / `fastboot`）。
- OEM 扩展信息：联想机型的 `oemowninfo` 字段、`DeviceInfo` 3352 字节扩展与 `OemRegionInfo` 布局详见 [联想设备适配速查](adaptation/lenovo.md)。
- 屏幕状态行：中部信息区（定义于 `FastbootMenu.c`）集中展示 `Trailing Boot`（尾随内核存在性与 OEM 公钥匹配状态）、`RPMB/oemowninfo Region`（地区一致性）、`Super Partition`、`Battery Voltage`（由 `gChargerExProtocolGuid` 每 30 秒刷新，读取失败时告警并放行刷入以免阻断恢复）以及深夜动态提示行。

> [!CAUTION]
> Fastboot 界面的 `Battery Voltage` 与 `OK` / `LOW` 状态仅反映基于只读 I2C 电量计的电压阈值判断（`3150 mV`）；由于 `QcomChargerDxeLA.efi` 在 Post-ABL 环境下跳过 `BATT_THERM` ADC 查询并恒定返回 `25` °C，UEFI 阶段不具备软件电池过温/低温监测与保护能力。**请勿在高温、低温、散热受阻或无人值守状态下长时间停留在 Post-ABL Fastboot / UEFI 界面连接电源或充电，以免发生电池过热、鼓包、永久硬件损坏或人身伤害事故**。

## A/B 槽位重试计数保护

原厂 `abl` 每次启动都会扣减 LUN4 GPT 中的 `RetryCount`，连续重启 7 次未标记成功将触发切槽。`PartitionTableUpdate.c` 恢复了 GPT 属性写回并在 `LinuxLoader` 启动时调用 `MarkCurrentSlotSuccessful()`：

- 当前槽位已处于已验证态（`Successful == 1`）时，幂等地将 LUN4 主/备 GPT 属性维持为 `Successful=1`、`RetryCount=7`、`Unbootable=0`。
- 当前槽位处于 Virtual A/B OTA 后首次启动的待验证态（`Successful == 0`）时，保持只读不动，将最终标记成功与回滚判定交由 Android 侧 `update_engine` / `update_verifier` 与原生 XBL/ABL 机制处理。
