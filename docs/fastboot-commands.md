# Fastboot 扩展命令与安全门控

[返回 README](../README.md)

本文档介绍在 `FastbootLib` 与 `FastbootCmds` 中实现的物理分区导出命令、AOSP `unlock_critical` 关键分区门控、RPMB 易失性门控开关、编译期自动生成的 `oem help` 联机帮助以及其他扩展 Fastboot 命令。

## `fastboot oem help [topic|keyword]`（编译期自动生成的联机命令帮助）

`oem help` 的帮助表与命令处理器 `CmdOemHelp()` 在编译期由 `scripts/gen_fastboot_oem_help.py` 根据 `src_overlay/Platforms/QcomModulePkg/Resources/fastboot_help.json`、目标机型 `oem_profile` 以及 `FastbootCmds.c` / `OemPlatformLib*.c` 中实际注册的命令自动生成（写入工作区 `FastbootOemHelpGen.h`），向 Fastboot 上位机逐行发送不超过 60 字节的纯 ASCII `INFO` 消息汇报用法与一句话简述，避免旧版 64 字节 USB Fastboot 协议截断并省去翻阅手册。

用法示例：

```powershell
fastboot oem help          # 按分类列出当前机型支持的全部常用 PABL-FB 命令与用法
fastboot oem help all      # 包含原厂高通 OEM 命令在内的全量列表
fastboot oem help oem      # 仅列出全部 oem 子命令
fastboot oem help flash    # 按分类过滤（支持 boot / flash / vb / cfg / diag / dev / stock）
fastboot oem help wdog     # 按关键字不区分大小写模糊检索（如 wdog、gpt、pabl_fb、region）
```

行为与编译期约束：

- 机型裁剪：构建脚本会按目标机型能力自动过滤命令表（例如非 `NO_AVB` 机型自动排除 RPMB / `NO_AVB` 专属命令，非联想机型自动排除 `oem toggle-region` 与 `oem oemowninfo-get`），不会汇报当前固件不支持的命令。
- 源码覆盖门禁：编译期脚本自动解析 `FastbootCmds.c` 与 `OemPlatformLib*.c` 全部注册项并与 `fastboot_help.json` 做 1:1 校验，若新增或删除命令却未同步更新目录，或者任意输出行超过 60 字节 ASCII，构建会直接报错中止。
- 拒绝许可条款受限模式：未同意许可条款进入仅恢复原厂模式时，`oem help` 仍可只读执行，自动切换为仅展示允许的恢复原厂目标（`PcdPablDeclinedRestoreTargets`）及电源/重启/查询命令。

## 兼容解锁入口：`stage emergencyunlockplz` + `oem unlock-go`

本固件提供面向 AOSP `fastboot` 客户端的兼容解锁入口，将两步命令映射到现有 AOSP 解锁状态机。标准 AOSP `fastboot stage <file>` 是主机侧命令，实际线上发送的是 `download:<len>` 与文件原始字节，设备不会收到文件名或 `stage` 字符串。仓库根目录的 `emergencyunlockplz` 为固定 18 字节 ASCII 令牌文件（无换行）。

在仓库根目录执行：

```powershell
fastboot stage emergencyunlockplz
fastboot oem unlock-go
```

处理顺序与边界：

- `stage` 仅把令牌下载到 Fastboot 缓冲区，不写盘，也不改变解锁状态。
- `oem unlock-go` 先校验暂存载荷必须与 `emergencyunlockplz` 完全一致。未先 stage、载荷不符、带多余参数或设备已解锁时返回 `FAIL`，且不写 FRP。
- 校验通过后读取 `frp` 最后一块，只把该块最后一个字节设为 `0x01`，回写并调用 `FlushBlocks`。只有持久化成功才把内存中的 `IsAllowUnlock` 置为 1；FRP 原本已是 `0x01` 时跳过写盘，直接更新内存状态。
- 随后调用与 `fastboot flashing unlock` 相同的 `SetDeviceUnlock (UNLOCK, TRUE)`。显示菜单可用时仍显示 AOSP 解锁确认界面并等待音量键/电源键选择；确认后由现有 `SetDeviceUnlockValue` 写入 RPMB 解锁状态、清除设备状态，并在 `misc` 写入清除用户数据消息后重启进入 recovery。没有显示菜单支持时沿用 AOSP 逻辑直接执行同一解锁值设置流程。
- 在设备端 Fastboot 菜单 `RPMB Operations >` 中，也可通过 `RPMB > OEM Unlock: Off / On` 直接切换 `frp` 分区最后一个字节为 `0x00`（Dismiss）或 `0x01`（Allow），无需重启即同步影响 `fastboot flashing get_unlock_ability` 与 `flashing unlock` / `unlock_critical`，且 `Unlock BL` / `Unlock Critical` 在已解锁状态下会自动切换为 `Lock BL` / `Lock Critical`。

> [!WARNING]
> 该入口不是认证机制：任何能发送 Fastboot 命令的人都可暂存这个公开令牌；安全边界仍是设备端的标准解锁确认流程。命令会持久把 FRP 最后字节置为 `0x01`，使后续 `flashing unlock` 获得许可；确认解锁将清除全部用户数据并改变 RPMB 设备状态，**错误使用或中途掉电可能导致数据丢失或设备无法正常启动，请仅在自有设备上并先完成备份后使用**。

## `fastboot fetch`（物理与 `super` 逻辑分区导出）

在 `FastbootLib` 中实现了标准 `fetch:<partition>[:<offset>[:<size>]]` 协议命令，并同步修复了长命令（256 字节）、长分区名 `partition-size:` 查询与 USB 断连状态机复位问题：

- 报告上限：`max-fetch-size` 对外报告为十进制 `805306368`（768 MiB，`0x30000000`）。
- 流式传输：内部复用 16 MiB `gTxBuffer`，按 4 MiB 分块流式读盘发送。
- 适用范围：支持 UFS 上的任意物理 GPT 分区，并支持基于 AOSP `liblp` 元数据的 `super` 动态逻辑分区直接拉取（按 `extents[]` 映射读取，兼容多 Extent 碎片化布局与 `ZERO` Extent 补零）；同时按需响应 `getvar partition-size:<logical_partition>`，以便客户端自动按 `max-fetch-size` 分片拉取大分区。
- 实验性提示：仅当目标为 `super` 内的逻辑分区名且 `offset == 0` 时，会在 `DATA` 头之前发送一次 `INFO NOTE: fetching logical partition is experimental`（避免多分片拉取时重复刷屏）；读取物理 GPT 分区（包括 `platform-tools` 试探性 `fetch` 物理 `super` 前若干字节）不会触发该提示。
- 非阻断健康告警：拉取逻辑分区前会自动校验该分区与 `super` 整体健康状态；若分区缺失文件系统魔数、处于 VAB 未合并状态或 `super` 整体存在异常，将在 `DATA` 头之前通过 `INFO WARNING: ...` 告警并同步刷新屏幕警告行，但仍继续完成数据拉取（仅 0-extent 空分区或 Extent 物理越界时拒绝）。

使用示例：

```powershell
fastboot getvar max-fetch-size
fastboot getvar partition-size:system_a
fastboot fetch logfs logfs.img
fastboot fetch boot_a boot_a.img
fastboot fetch system_a system_a.img
```

## `fastboot flash partition:<LUN>`（UFS 分区表刷入）

实现与小米 ABL 一致的两档 GPT 更新目标，用于把一份完整的分区表镜像写回指定 UFS LUN：

- `fastboot flash partition:<LUN> <GPT_TABLE_FILE>`：只重写保护性 MBR、主 GPT 头、主/备分区项数组与备份 GPT 头；按目标 LUN 的实际容量重新计算备用 GPT 位置与 CRC，不擦除 LUN 上已有的任何分区数据。
- `fastboot flash partition-erase:<LUN> <GPT_TABLE_FILE>`：在写入上述 GPT 结构前先擦除整个 LUN（上游原厂行为），会清空该 LUN 上的全部分区数据，仅在需要彻底重建该 LUN 时使用。

```powershell
fastboot flash partition:4 gpt_lun4.bin          # 安全更新 LUN4 GPT，保留分区数据
fastboot flash partition-erase:4 gpt_lun4.bin   # 先擦除整个 LUN4 再写入 GPT
```

支持三种输入 GPT 镜像格式（均须与目标 LUN 对应）：

- 完整双端 `gpt_both` 镜像（保护性 MBR + 主 GPT 头 + 主分区项数组 + 备分区项数组 + 备份 GPT 头）：在 `unlock_critical` 已解锁时允许刷入，校验主/备头 CRC、主/备分区项数组 CRC 与主/备内容一致性。
- 单端主表 `gpt_main` 镜像（保护性 MBR + 主 GPT 头 + 主分区项数组，兼容原厂 `0x4000` 对齐或按实际表项块数紧凑对齐）：默认拒绝（即使处于常规 `unlocked` 状态），须先通过 `fastboot flashing unlock_critical` 解锁关键分区；校验主头与主分区项数组 CRC 后在内存中补全备份 GPT，并通过 `INFO PABL-FB: primary-only GPT; synthesizing backup GPT` 提示用户。
- 单端备表 `gpt_backup` 镜像（备分区项数组 + 备份 GPT 头）：默认拒绝（即使处于常规 `unlocked` 状态），须先通过 `fastboot flashing unlock_critical` 解锁关键分区；严格校验备份头位置字段（`MyLBA`、`AlternateLBA == 1`、`PartitionEntryLBA`）、头 CRC 与分区项数组 CRC 后，在内存中保留或重建标准保护性 MBR 并构造主 GPT，并通过 `INFO PABL-FB: backup-only GPT; synthesizing primary GPT` 提示用户。

命令通过 `flash:` 下发，`partition*` 属于关键分区（`CriticalPartitions[]`），需 `IsUnlockCritical()` 为真方可写入；`partition:<LUN>` 默认不再擦除 LUN，但改写 GPT 本身仍可能使现有分区不可访问。

PABL-FB 同时修复了高通上游 ABL 中 `PatchGpt` 与 `WriteGpt` 的多处边界与安全缺陷：

- 全表扫描且容忍中间全零空洞：遍历主分区项数组的全部槽位并按最高起始 LBA 识别尾部有效分区，避免中间存在已删除/全零表项时在首个全零条目处提前截断并误将前一个分区拉伸覆盖后续表项。
- 仅在末分区属于可扩容表项时更新末尾 LBA：当尾部有效分区原本延伸至原头部 `LastUsableLBA`、`LastUsableLBA` 为 `0` 或 `EndingLBA < StartingLBA` 时才扩容至目标 `LastUsableLBA`，固定大小分区保留原始结束 LBA。
- 严格输入校验与分区项数组 CRC32 检查：校验 GPT 修订号（`1.0`）、保留字段、主/备头 CRC、主/备分区项数组 CRC（`PartitionEntryArrayCRC32`）、可用 LBA 边界，以及 `gpt_both` 主/备头几何字段、`DiskGUID` 与分区项数组逐字节一致性。
- 按实际表项数组大小计算备份 GPT 位置并校验一致：根据 `PartEntryArrSz` 计算备份表项数组 LBA 与末可用 LBA，将主分区项数组镜像至备份数组，分别写入正确的备份头 `MyLBA`（备份头所在 LBA）与 `AlternateLBA`（`1`）。
- 落盘前预检越界与 LBA 重叠：写入 UFS 前检查所有非空分区的 LBA 范围与两两重叠关系，若校验失败直接返回错误，避免把损坏或重叠的 GPT 写入存储。
- 先备后主两阶段安全落盘：先写入并刷新备份 GPT 分区项数组与备份 GPT 头（`Backup Entries -> Backup Header -> Flush`），确认成功后再写入并刷新主分区项数组、主 GPT 头与保护性 MBR（`Primary Entries -> Primary Header -> Protective MBR -> Flush`），降低写入过程中掉电导致主/备双表同时失效的风险。

## `flashing unlock_critical` 关键分区保护与命令放行边界

本固件已取消早期易失性 `oem allow-dangerous-commands` 开关，改为与 AOSP `unlock_critical` 语义对齐：

> [!WARNING]
> 解锁 `unlock_critical` 后可改写底层引导固件、GPT 分区表与出厂校准分区，**误刷或擦除关键分区及校准数据可能导致设备永久变砖或永久丢失射频与设备唯一校准信息**。

- 常规命令默认始终放行：`fetch:`、`flash:`（非关键分区）、`erase:`（非关键分区）、`set_active`、`boot`、`snapshot-update cancel` 不再检查设备锁状态，在锁定或解锁状态下均可直接执行。
- 关键分区与分区表写保护：以下前缀匹配的分区在 `flash:`（含 meta 镜像内嵌子分区）、`erase:` 及单端 GPT 合成路径中均强制要求 `IsUnlockCritical()` 为真（即已执行 `fastboot flashing unlock_critical`），否则拒绝并返回 `FAIL Flashing/Erase is not allowed for Critical Partitions` 或 `FAIL Single-sided GPT requires unlock_critical`：
  - 引导固件与分区表：`abl`、`rpm`、`tz`、`sdi`、`xbl`、`hyp`、`pmic`、`bootloader`、`devinfo`、`partition`（含 `partition:<LUN>` 与 `partition-erase:<LUN>`）、`mibib`、`devcfg`、`ddr`、`frp`、`cdt`、`cmnlib`、`cmnlib64`、`keymaster`、`mdtp`、`aop`、`multiimgoem`、`secdata`、`imagefv`、`qupfw`、`uefisecapp`、`shrm`、`cpucp`、`storsec`、`pvmfw`、`qvmfw`
  - 底层持久化与出厂校准分区：`persist`、`oemowninfo`、`modemst`（覆盖 `modemst1`/`modemst2`）、`fsg`
- `misc` 分区刷新提示：`misc` 可直接通过 `fastboot flash misc` / `fastboot erase misc` 写入或擦除；操作完成后固件会立即重载 `misc + 0x1000` 的 `POST_ABL_MISC_CFG` 缓存及关联 Fastboot 变量（`log-display`、`record-early-klog`、`primary-boot-os`），并通过 `INFO misc cleared; Post-ABL persistent config reset and reloaded` 或 `INFO misc flashed; Post-ABL persistent config reloaded` 提示用户持久化配置已重置或重载。

## `fastboot oem allow-rpmb-operations <0|1>`（RPMB 写操作易失开关）

当次启动易失开关，只门控会改写 RPMB `DeviceInfo` 的命令（`oem clearindex`、`oem toggle-region`、`flash avb_custom_key` 与 `erase avb_custom_key`），不影响解锁状态判定，也不会改变普通分区 `fetch` / `flash` / `erase` 等命令的放行规则。开关仅保存在易失内存中，重启后自动失效（默认关闭）。

用法与状态查询：

```powershell
fastboot oem allow-rpmb-operations 1   # 开启当次启动 RPMB 写操作（返回 allow-rpmb-operations: 1 (volatile)）
fastboot oem allow-rpmb-operations 0   # 关闭（返回 allow-rpmb-operations: 0）
fastboot oem allow-rpmb-operations     # 查询当前状态
fastboot getvar allow-rpmb-operations  # 返回 yes / no（亦会在 oem device-info 中显示）
```

未开启时执行 RPMB 写命令（包括 `flash avb_custom_key` 与 `erase avb_custom_key`）会返回 `FAIL RPMB operations disabled, enable allow-rpmb-operations first`。

## `fastboot oem rpmb-info [all]`（查询 RPMB 状态、回滚索引与地区码）

只读汇总查询当前 RPMB `DeviceInfo` 数据源状态、写门控开关、联想区域锁与 `oemowninfo` 国家码、`avb_custom_key` 写入状态、`frs_devinfo` 种子状态以及 AVB 回滚索引（`rollback_index[0..31]`），无需先开启 `allow-rpmb-operations`：

```powershell
fastboot oem rpmb-info      # 默认摘要：数据源、门控、地区码、密钥/FRS 状态，核心槽位 0..3 及非零扩展槽位
fastboot oem rpmb-info all  # 完整展开输出全部 rollback_index[0..31]
```

输出说明：

- `devinfo_source` 与 `allow_rpmb_operations`：标明当前 `DeviceInfo` 是否真实来自 `rpmb`（或回退为 `devinfo-part` / `defaults`）以及当次启动 RPMB 写门控状态；非 `rpmb` 数据源时，回滚索引统一输出 `rollback_index: unavailable (source!=rpmb)`，避免将回退默认值误认作真实 RPMB 基线。
- `rpmb_region` 与 `oemowninfo_region`：并列展示 RPMB 尾部区域锁（如 `PRC (ver=1)`、`unset`、`corrupt`、`unavailable`）与 `oemowninfo` 分区国家码（如 `CNXX`）。
- `avb_custom_key` 与 `frs_devinfo`：仅输出是否已写入及字节长度/标志状态，不打印任何密钥或种子明文。
- `rollback_index`：默认模式输出 4 个核心槽位（`0: vbmeta`、`1: recovery`、`2: vbmeta_system`、`3: boot`）以及 `4..31` 中的所有非零槽位（全零时合并提示 `rollback_index[4..31]: all 0`）；传入 `all` 参数时逐行展开 `0..31` 全部槽位。

## `fastboot oem clearindex`（清空全部回滚索引）

将 RPMB `DeviceInfo.rollback_index[0..31]` 全部写为 `0` 并回写 RPMB，用于在 `NO_AVB` 布局下把回滚基线复位。写入前要求 `allow-rpmb-operations 1`，且当前 `devinfo-source` 必须为 `rpmb`（否则返回 `FAIL RPMB DeviceInfo unavailable`）。成功后可通过 `fastboot oem rpmb-info` 或按需 `fastboot getvar rollback-index:<0..31>` 验证。

```powershell
fastboot oem allow-rpmb-operations 1
fastboot oem clearindex                # 返回 OKAY Cleared rollback indices: 0..31
fastboot oem rpmb-info                 # 汇总查看回滚索引与区域锁状态
fastboot getvar rollback-index:0       # 按需单点查询（不出现在 getvar all 中），返回 0
```

该命令会整体重写 3352 字节 `DeviceInfo`，其余字段（解锁状态、user key、persistent value、区域锁）沿用内存中的当前值。也可在设备端 Fastboot 菜单进入 `RPMB Operations >` 选择 `RPMB > Reset Rollback` 经两步按键确认直接执行（无需开启 USB `allow-rpmb-operations`，完成后返回菜单且不自动重启）。

## `fastboot oem toggle-region <PRC|ROW>`（切换联想区域锁）

重写 `DeviceInfo` 尾部 `+0x0CC8` 的 76 字节 `OemRegionInfo`：写入 `Magic1 = "deadbeef"`、`Version = 1`、`Region = <PRC|ROW>`、`Magic2 = "beefdead"`，其余保留字节清零，然后整结构回写 RPMB；写入成功后同步刷新 `getvar rpmb-region` 与屏幕菜单中的 `RPMB/oemowninfo Region -` 状态行及颜色。写入前要求 `allow-rpmb-operations 1` 且数据源为 `rpmb`；参数字母大小写均可，长度必须为 3。

```powershell
fastboot oem allow-rpmb-operations 1
fastboot oem toggle-region PRC         # 返回 OKAY RPMB region set to PRC
fastboot getvar rpmb-region            # 返回 PRC
```

> [!WARNING]
> 区域锁写入 RPMB 后立即生效且会改变设备地区判定，**错误的区域值可能导致系统或原厂组件行为异常，且无法在丢失 RPMB 写权限后回退**。请在确认目标地区后再执行。

在支持联想区域锁的设备上，也可在设备端 Fastboot 菜单进入 `RPMB Operations >` 选择 `RPMB > Toggle Region` 经两步按键确认在 `PRC` 与 `ROW` 之间直接切换（无需开启 USB `allow-rpmb-operations`，完成后返回菜单刷新地区状态且不自动重启）。

## `fastboot oem toggle-log-display <0|1>`（持久化屏幕日志开关）

控制 `LinuxLoader` 启动后是否在屏幕帧缓冲上打印文本日志（持久化保存在 `misc` `+0x1000` 的 `POST_ABL_MISC_CFG.DisableScreenLog` 字段中，默认为开启）。固件采取开机早期静默策略（粒度 2）：PrePi 与 DXE 启动阶段默认仅将日志写入 `MU_RING_LOG` 而不覆盖屏幕，完整保留原厂开机 Logo；进入 `LinuxLoader` 并连接块设备后，先读取 `misc +0x1000` 配置再决定是否开启屏显。开启屏显前会先通过 `BackUpBootLogoBltBuffer()` 备份纯净的原厂开机 Logo，因此无论是开启还是关闭状态，在 `fastboot boot` 退出菜单时都会恢复显示真实的原厂开机 Logo，而不会残留 UEFI 日志截图。该开关始终不影响 `MU_RING_LOG` 与 `logfs` 日志归档，也不影响 Fastboot 图形菜单及严重异常（`SerialPortWriteCritical`）的屏幕输出。

用法与状态查询：

```powershell
fastboot oem toggle-log-display 0   # 关闭 LinuxLoader 阶段屏幕日志（返回 log-display: 0 (persistent)）
fastboot oem toggle-log-display 1   # 开启 LinuxLoader 阶段屏幕日志（返回 log-display: 1 (persistent)）
fastboot oem toggle-log-display     # 查询当前状态（返回 log-display: 0 / 1）
fastboot getvar log-display         # 返回 yes / no
```

在 Fastboot 界面中执行 `oem toggle-log-display 0` 会立即清屏释放底部 1/3 日志区，并屏蔽后续 `LinuxLoader` 日志输出；执行 `oem toggle-log-display 1` 会立即恢复底部 1/3 区域日志输出。

## `fastboot oem record-early-klog <0|1>`（持久化内核早期 `ramoops` 开关）

控制引导 Linux 内核时是否注入自定义 `ramoops`（`0xF3000000`）命令行参数并在 DTB 中禁用原厂 `/soc/qcom_ramoops`（持久化保存在 `misc` `+0x1000` 的 `POST_ABL_MISC_CFG.RecordEarlyKlog` 字段中，默认为关闭 `0`）：

- 关闭状态（默认 `0`）：不向 `cmdline` 注入 `ramoops.*`，直接保留原厂 `/soc/qcom_ramoops`（`0xC2000000`）与 `qcom_dynamic_ramoops` 模块，避免 `-EEXIST` 探测冲突与早期 `ramoops-1` 同步控制台开销；`0xF3000000..0xF3200000` 的 `no-map` 保留窗口仍保持注入，用于保护 UEFI 环形日志 `LIVE_RING` / `PREV_RING`。
- 开启状态（`1`）：向 `cmdline` 注入 `0xF3000000` 的 `ramoops.*` 参数并在 FDT 中将 `/soc/qcom_ramoops` 的 `status` 设为 `"disabled"`，从而在保留不冲突的前提下采集 `t=0.000s` 起的完整早期内核控制台与 Panic 日志并归档至 `logfs` `\KERNEL\`。

用法与状态查询：

```powershell
fastboot oem record-early-klog 0   # 恢复默认使用原厂 qcom_ramoops（返回 record-early-klog: 0 (persistent)）
fastboot oem record-early-klog 1   # 开启内核 t=0 早期日志录制并禁用 /soc/qcom_ramoops（返回 record-early-klog: 1 (persistent)）
fastboot oem record-early-klog     # 查询当前状态（返回 record-early-klog: 0 / 1）
fastboot getvar record-early-klog  # 返回 no / yes
```

## `fastboot oem set-primary-boot <android|esp|pabl>`（持久化切换默认启动目标）

从命令行直接查询或持久化切换 `misc + 0x1000`（`POST_ABL_MISC_CFG`）中的默认启动目标，与 Fastboot 菜单中的 `Toggle Primary Boot OS` 写入同一持久化配置块，锁定态与解锁态下均可用：

- 接受参数（不区分大小写）：`android`（尾随 Android 内核）、`esp`（UEFI ESP）、`pabl`（Post-ABL Fastboot 菜单，亦接受 `fastboot` 别名）；不带参数执行则返回当前状态 `OKAY primary-boot-os: <fastboot|esp|android>`。
- 写入成功后立即刷新 `getvar primary-boot-os` 变量缓存与屏幕上的 `Primary Boot OS -` 状态行，并返回 `OKAY primary-boot-os: <target> (persistent)`；同时清零 `OneShotAction` 避免旧一次性标志干扰后续启动。

用法与状态查询：

```powershell
fastboot oem set-primary-boot android  # 设为默认引导 Android（返回 primary-boot-os: android (persistent)）
fastboot oem set-primary-boot esp      # 设为默认引导 UEFI ESP（返回 primary-boot-os: esp (persistent)）
fastboot oem set-primary-boot pabl     # 设为默认停留 PABL-FB（返回 primary-boot-os: fastboot (persistent)）
fastboot oem set-primary-boot          # 查询当前默认启动目标
fastboot getvar primary-boot-os        # 返回 fastboot / esp / android
```

## `fastboot oem set-ui-lang <en|zh>`（持久化切换界面语言）

从命令行查询或持久化切换 `misc + 0x1000`（`POST_ABL_MISC_CFG.UiLanguage`）中的引导界面显示语言，与 Fastboot 主菜单中的 `Language: EN / 中文` / `语言: 中文 / EN` 项共享同一持久化配置（支持英文与简体中文，默认英文，锁定态与解锁态下均可用）：

- 接受参数（不区分大小写）：`en`（英文）或 `zh`（简体中文）；不带参数执行返回 `OKAY ui-lang: <en|zh>`。
- 写入成功后立即更新 `getvar ui-lang` 变量缓存，若当前正处于 Fastboot 图形菜单，将立即原地重绘菜单、设备信息与状态行并返回 `OKAY ui-lang: <en|zh> (persistent)`；Fastboot 命令行协议回包与串口/`logfs` 调试日志始终保持英文 ASCII，不受界面语言影响。

用法与状态查询：

```powershell
fastboot oem set-ui-lang zh   # 切换界面为简体中文（返回 ui-lang: zh (persistent)）
fastboot oem set-ui-lang en   # 切换界面为英文（返回 ui-lang: en (persistent)）
fastboot oem set-ui-lang      # 查询当前界面语言（返回 ui-lang: en / zh）
fastboot getvar ui-lang       # 返回 en / zh
```

## `fastboot flash` / `erase` `boot` 保护、`kernel_boot`、`pabl_fb` 与 `raw_boot`

用于在已安装 Post-ABL Fastboot 的 `boot_a` / `boot_b` 分区后段（偏移 `0x800000` 处）写入、擦除并持久化引导 Android / Linux `boot.img`，或仅更新前段 `[0x000000, 0x7FF000)` 的 Post-ABL Fastboot（`pabl_fb`）而完整保留尾随内核与 `0x7FF000` 元数据块。为防止用户按肌肉记忆执行 `fastboot flash boot` 或 `fastboot erase boot` 意外覆盖前段 PABL-FB，在本 Fastboot 内 `boot[_a|_b|_ab]` 的写入与擦除操作固定重定向至尾随内核区，完整物理 `boot` 写入与擦除则通过 `raw_boot[_a|_b|_ab]` 显式触发（`boot` 与全部虚拟目标均不受设备锁态限制）：

```powershell
fastboot flash pabl_fb output/target/product/sm8750/lenovo-tb522/nosb_debug/images/uefi_tb522_nosb_v4.img   # 仅更新当前槽位前段 PABL-FB，保留尾随内核
fastboot flash pabl_fb_a output/target/product/sm8750/lenovo-tb522/nosb_debug/images/uefi_tb522_nosb_v4.img # 指定更新 boot_a 前段 PABL-FB
fastboot flash pabl_fb_b output/target/product/sm8750/lenovo-tb522/nosb_debug/images/uefi_tb522_nosb_v4.img # 指定更新 boot_b 前段 PABL-FB
fastboot flash pabl_fb_ab output/target/product/sm8750/lenovo-tb522/nosb_debug/images/uefi_tb522_nosb_v4.img# 同时校验并更新 boot_a / boot_b 前段 PABL-FB
fastboot getvar partition-size:pabl_fb                 # 返回前段可写容量上限 0x7ff000
fastboot flash boot boot.img                           # 自动重定向至 kernel_boot 尾随区（保留前段 PABL-FB）
fastboot flash kernel_boot boot.img                    # 刷写至当前活动槽位 boot_<slot> 尾随区
fastboot flash kernel_boot_a boot.img                  # 指定刷写至 boot_a 尾随区
fastboot flash kernel_boot_b boot.img                  # 指定刷写至 boot_b 尾随区
fastboot flash kernel_boot_ab boot.img                 # 同时校验并刷写至 boot_a 与 boot_b 尾随区
fastboot erase boot                                    # 自动重定向为清除当前槽位尾随区，保留前段 PABL-FB
fastboot erase kernel_boot[_a|_b|_ab]                  # 清除对应槽位 0x7FF000 元数据与尾随区，保留前段 PABL-FB
fastboot flash raw_boot <stock_boot.img>               # 整分区刷写物理 boot_<slot>（支持 _a/_b/_ab，用于恢复原厂）
fastboot erase raw_boot[_a|_b|_ab]                     # 擦除完整物理 boot 分区
fastboot fetch raw_boot[_a|_b] out.img                 # 导出物理 boot_<slot>（与 fetch boot[_a|_b] 一致）
fastboot getvar partition-size:raw_boot                # 返回物理 boot_<slot> 分区完整容量
fastboot oem boot-android                              # 立即从当前活动槽位尾随区加载并启动内核
fastboot oem boot-recovery                             # 立即从当前活动槽位尾随区引导进入 Recovery
fastboot getvar trailing-boot                          # 查询当前槽位尾随内核状态与有效字节数
fastboot getvar primary-boot-os                        # 查询持久化默认启动目标（fastboot / esp / android）
```

刷写与保护边界说明：

- `boot[_a|_b|_ab]` 重定向与显式提示：在 `fastboot flash boot[_a|_b|_ab]` 与 `fastboot erase boot[_a|_b|_ab]` 时，固件分别重定向到尾随内核刷写与尾随区擦除路径，并输出 `INFO Redirected boot_<slot> -> trailing kernel (PABL-FB kept)` 或 `INFO Redirected erase boot_<slot> -> trailing (PABL-FB kept)`；若目标槽位尚未安装 PABL-FB（如仅单槽已刷入 PABL-FB 的备用槽位），则会报错拒绝并提示使用 `pabl_fb` 或 `raw_boot`。
- 防止误将 PABL-FB 刷入尾随区：`ValidateAndPlanTrailingBootImage()` 会探测内嵌或 gzip 压缩负载中的 UEFI FV（`_FVH` + `FFS2`/`FFS3` GUID）特征，若检测到正在向 `boot` 或 `kernel_boot` 刷入 UEFI/PABL-FB 镜像，直接拒绝并返回 `FAIL UEFI/PABL-FB image detected; use 'flash pabl_fb'`。
- `erase pabl_fb` 保护：`fastboot erase pabl_fb[_a|_b|_ab]` 会被拒绝（返回 `FAIL Refusing to erase pabl_fb; use 'erase raw_boot'`），防止误擦除前段固件。
- `fetch boot[_a|_b]` 物理语义不变：`fastboot fetch boot` / `boot_a` / `boot_b` 始终导出完整物理 GPT 分区镜像；`fetch raw_boot[_a|_b]` 作为别名与其行为一致。
- 仅接受未稀疏化的原始 Android Boot Image（v0–v4），拒绝 sparse / meta / UBI 格式镜像（`raw_boot` 除外，其沿用标准整分区刷写路径）。
- `pabl_fb` 前段严格限制：`ValidateAndPlanFrontPablImage()` 校验有效负载及扇区对齐后尺寸不得超过 `0x7FF000`（保留 `0x7FF000` 元数据块与 `0x800000..` 尾随区不写入），尾部若有多余字节必须全为 `0x00`；多槽位写完后会同步刷新对应槽位 `boot` GPT 启动属性与重试计数，并通过 `INFO Flashed PABL-FB to <slot> (<bytes> B)` 及 `INFO Trailing kernel preserved (<bytes> B)`（当检测到尾随内核保留完整时）回报结果。
- 严格校验负载边界与尾部填充：若文件大小超出 `PurePayloadEnd`，会优先检测末尾 64 字节 `AVBf` footer 并以 64 字节展开扫描全零填充，确保单遍扫描；发现其他非零字节立即报错拒绝。
- 紧凑型 AVB 元数据保留与硬件 CRC32：对带有 `AVB0` VBMeta 与 `AVBf` footer 的原厂或 Magisk 修补镜像，自动剥离中间数十 MiB 零填充并将约 2.4 KiB 的 `AVB0` VBMeta 与重写偏移后的 `AVBf` 紧凑拼接在 `PurePayloadEnd` 之后（利用 ARMv8 硬件 `crc32x` 指令加速计算有效负载 CRC32，刷写完毕后分条输出不超过 60 字节的 `INFO Flashed <slot> @ 0x... (<bytes> B)` 与 `INFO Kept compact AVB meta (<bytes> B) for KeyMint` 提示，避免 USB Fastboot 64 字节包截断），确保 `ProvisionKeyMintForNoAvb()` 能提供与 `/data` 加密一致的公钥与 VBH；同时清零物理 `boot` 分区末尾扇区以不干扰原厂启动布局。
- 目标槽位偏移 `0` 必须已存放负载终点不超过 `0x7FF000` 的有效镜像（防止误覆盖尚未刷入 Post-ABL Fastboot 的原厂 `boot` 分区）。

> [!CAUTION]
> 尾随内核容器中的 `AVB0` / `AVBf` 元数据仅用于向 KeyMint 传递公钥与版本哈希，且物理分区末尾已不再保持完整原厂 `boot` 校验布局。**在当前槽位使用尾随内核布局且不处于 NO_AVB 期间切勿重新锁定 Bootloader，否则可能触发校验失败导致无法启动。**

## `fastboot -w` 与 `userdata` / `metadata` 清零擦除

`ErasePartition()`、`GetPartitionSizeViaName()` 与稀疏镜像刷写路径已针对 `fastboot -w` 与 `fastboot erase` 修复四处上游缺陷：

- 分区擦除实际清零首尾元数据：`ErasePartition()` 在执行 `EraseBlocks()` 块擦除协议后，追加写入全零数据清零目标分区头部 4 MiB 与尾部 1 MiB（包含 F2FS/ext4 超级块、备份超级块与元数据尾部）。
- 默认上报 `userdata` 类型为 `f2fs`：`part_info` 中 `userdata` 默认 `partition-type` 与 `USERDATA_FS_TYPE` 设为 `f2fs`（与设备 `fstab.qcom` 一致），使 `fastboot -w` 在主机侧按 `f2fs`（`make_f2fs`）而非 `ext4`（`mke2fs`）处理，避免明文 `ext4` 超级块干扰系统重建 F2FS + `metadata_encryption`。
- 修复 `partition-size:` 前导空格：`GetPartitionSizeViaName()` 输出改为无前导空格格式（`0x%llx`），使客户端 `fastboot -w` 可正常解析 `userdata` 与 `metadata` 分区容量。
- `userdata` 擦除不因 `ResetDeviceState()` 中断：`FastbootErasePartition()` 对 `userdata` 调用 `ResetDeviceState()` 失败时仅打印警告并保持擦除流程成功完成。
- 稀疏填零分块与单线程同步应答：`HandleChunkTypeFill()` 按最多 1 MiB 批量写盘以加速稀疏格式化；在单线程 UEFI 环境下 `FlashPartitionTarget()` 同步等待全部分块写盘完成后再回送 `OKAY`。

`fastboot -w` 与 `fastboot erase userdata` / `metadata` 默认直接放行，无需预先切换解锁开关。

## 其他扩展与常用命令速查

| 命令 | 说明 |
| --- | --- |
| `fastboot flash <part>_ab <img_file>` | 在 A/B 多槽设备上一次刷写 `<part>_a` 与 `<part>_b` 两个槽位；预先校验两个槽位均存在，每刷完一个槽位发送一条 `INFO` 消息 `Flash <part>_a success` / `Flash <part>_b success`（若 GPT 中实际存在同名 `*_ab` 分区则按原名直刷） |
| `fastboot flash partition:<LUN> <gpt>` | 仅更新指定 UFS LUN 的主/备 GPT，保留该 LUN 现有分区数据 |
| `fastboot flash partition-erase:<LUN> <gpt>` | 先擦除整个指定 UFS LUN 再写入主/备 GPT（**警告：会清空该 LUN 全部分区数据**） |
| `fastboot -w` / `fastboot erase userdata` | 擦除并清零 `userdata` / `metadata` 首尾超级块与尾部，触发重建用户数据加密与文件系统 |
| `fastboot flash pabl_fb[_a\|_b\|_ab] <uefi.img>` | 仅更新对应 `boot` 槽位前段 `[0x000000, 0x7FF000)` 中的 Post-ABL Fastboot，完整保留 `0x7FF000` 元数据块与尾随 Android/Linux 内核 |
| `fastboot flash kernel_boot[_a\|_b\|_ab] <boot.img>` | 严格校验负载与尾部填充（自动剥离零填充并保留紧凑 AVB 元数据供 KeyMint 对齐）后将内核镜像持久化写入对应 `boot` 槽位尾随区（`fastboot flash boot[_a\|_b\|_ab]` 固定重定向至此路径） |
| `fastboot erase kernel_boot[_a\|_b\|_ab]` | 先清零并刷新 `0x7FF000` 元数据块，再清零 `0x800000..` 尾随区并保留前段 PABL-FB（`fastboot erase boot[_a\|_b\|_ab]` 固定重定向至此路径） |
| `fastboot flash raw_boot[_a\|_b\|_ab] <boot.img>` | 绕过尾随内核重定向，直接整分区写入物理 `boot` 分区（用于还原完整原厂镜像或覆写尚未安装 PABL-FB 的槽位） |
| `fastboot erase raw_boot[_a\|_b\|_ab]` | 直接擦除完整物理 `boot` 分区 |
| `fastboot oem boot-android` | 校验并从当前活动槽位的尾随区加载引导 Android / Linux 内核 |
| `fastboot oem boot-recovery` | 校验并从当前活动槽位的尾随区以 Recovery 模式加载引导内核与 `recovery` ramdisk |
| `fastboot oem allow-rpmb-operations <0\|1>` | 当次启动易失性 RPMB 写操作开关，门控 `oem clearindex`、`oem toggle-region`、`flash avb_custom_key` 与 `erase avb_custom_key` |
| `fastboot oem rpmb-info [all]` | 只读汇总查询 `devinfo_source`、区域锁与 `oemowninfo` 国家码、`avb_custom_key` / `frs_devinfo` 状态及回滚索引（默认输出核心槽位 `0..3` 与非零 `4..31`，加 `all` 展开 `0..31`） |
| `fastboot oem clearindex` | 将 RPMB `DeviceInfo.rollback_index[0..31]` 全部清零并回写（需先开启 `allow-rpmb-operations`） |
| `fastboot oem toggle-region <PRC\|ROW>` | 重写 RPMB `DeviceInfo` 尾部联想区域锁结构（需先开启 `allow-rpmb-operations`） |
| `fastboot oem reboot-post-abl` | 写入 `misc` `+0x1000` 一次性标志并重启，下次启动强制停留在 Post-ABL Fastboot 菜单 |
| `fastboot oem toggle-log-display <0\|1>` | 持久化切换 `LinuxLoader` 阶段屏幕文本日志输出开关（PrePi / DXE 默认静默以保留原厂开机 Logo，不带参数查询当前状态，不影响 `logfs` 归档） |
| `fastboot oem record-early-klog <0\|1>` | 持久化切换是否录制 `t=0` 早期内核 `ramoops`（默认 `0` 使用原厂 `/soc/qcom_ramoops`；设 `1` 时注入 `0xF3000000` 参数并禁用 `/soc/qcom_ramoops` 以归档 `\KERNEL\KLOG*.TXT`） |
| `fastboot oem set-primary-boot <android\|esp\|pabl>` | 持久化切换 `misc + 0x1000` 默认启动目标（亦接受 `fastboot` 别名，不带参数查询当前目标），立即刷新 `getvar primary-boot-os` 与屏幕 `Primary Boot OS -` 状态行 |
| `fastboot oem reboot-edl` | 调用 UEFI `ResetSystem(EfiResetPlatformSpecific, L"EDL")` 暖重启进入高通 9008（EDL）模式（亦可通过 Fastboot 菜单 `Reboot > EDL` 触发，锁定态与解锁态均可用） |
| `fastboot oem poweroff` | 调用 `ShutdownDevice()` 立即关闭设备电源（正常模式与拒绝条款后的恢复原厂模式均可用） |
| `fastboot oem help [topic\|keyword]` | 编译期自动生成的联机命令帮助，通过 <= 60 字节 `INFO` 消息回报当前机型支持的命令用法与一句话简述；支持按分类（`boot`/`flash`/`vb`/`cfg`/`diag`/`dev`/`stock`/`oem`/`all`）或关键字过滤，正常模式与拒绝条款受限模式均可用 |
| `fastboot oem oemowninfo-get <field>` | 只读读取 `oemowninfo` 分区中指定的原厂字段（锁定态与解锁态均可用）；不传参数返回 `FAIL No arg input,please check`，未知字段名返回 `INFO \tnull` + `OKAY` |
| `fastboot oem migrate-gpt [dry-run\|apply]` | 将旧版 NO_AVB 删分区打洞 LUN4 GPT 无损原地迁移为零空洞更名布局（`xbmeta_a` 及可选 `qvmfw_a`/`qvmfw_b`）：基于纯 GPT A/B 拓扑对称性定位空洞（无需 AVB Footer 或原厂签名，兼容第三方 ROM 与全零空洞），按 `StartingLBA` 排序消除中段全零项并经两阶段安全写盘；`dry-run` 仅预演不写盘，`apply`（默认）落盘并立即重枚举分区表与刷新界面 |
| `fastboot oem verify-oem-rot` | 只读检查当前生效的 `NO_AVB` OEM Root of Trust 来源、公钥 SHA-256、RoT 摘要、`OsVer`/`SPL`、`frs_devinfo` 种子状态、标准 AOSP `libavb` 整链 VBH 来源/摘要/切片数与尾随内核公钥匹配状态，返回详细 `INFO` 与 `OEM RoT PASS` / `FAIL` |
| `fastboot oem super-partition-state [all]` | 解析 AOSP `liblp` 元数据并核验 `super` 主/备 Geometry 与 Metadata SHA-256、组配额、各逻辑分区偏移范围及文件系统魔数、TB522 当前槽位 7 个必需逻辑分区完整性与 VAB 快照态；健康返回 `OKAY`，检出异常返回 `FAIL`（传入 `all` 展开每个 Extent 明细） |
| `fastboot oem wdog-test [status\|probe\|bite [ms]]` | 诊断 Gunyah Hypervisor 硬件看门狗 SMC（`0x86000005`..`0x86000008`）：`status` 查询状态，`probe` 非复位试探设时/启用/喂狗/关闭链路，`bite [ms]`（100..30000 ms，默认 2000）在刷盘 `logfs` 后启用硬件看门狗并死循环等待硬件咬死触发以验证复位行为 |
| `fastboot oem boot-wdog [0\|1\|default]` | 查询或持久化切换启动阶段 Gunyah 硬件看门狗保护开关（写入 `misc + 0x1000`，默认随设备能力：Xiaomi 15 Pro 默认开启以防卡第一屏烧屏且咬死后通过 Minidump 自动硬重启，TB522 默认关闭因咬死会进入 900E 挂起；进入 Fastboot UI、引导 ESP、`ExitBootServices()`、`Reboot` 与 `Shutdown` 前均会严格撤防） |
| `fastboot oem avb2-passthrough [0\|1]` | 查询或请求切换 `AVB2` 透传模式（仅检测到 `vbmeta` 时允许开启；切换变更与 `flashing unlock` 相同，会在设备屏幕弹出两步确认页，需按音量键与电源键确认后生效并持久化至 `misc + 0x1000`；`AVB2` 下关闭时拒绝启动 Android） |
| `fastboot oem noavb-orange [0\|1]` | 查询或请求切换 `NO_AVB` 真实 `ORANGE` 模式（仅 `NO_AVB` + 已解锁 + 有效 `DeviceInfo` 时允许开启；切换变更同样需在设备屏幕两步确认后持久化至 `misc + 0x1000`，保持一/二阶段 EROFS `fstab` 去 `avb`） |
| `fastboot reboot bootloader` | 通过 `PM_PON_SOFT_SPARE` 冷重启进入原厂 ABL Fastboot |
| `fastboot continue` | 退出当前 Fastboot 菜单并继续引导默认启动目标 |
| `fastboot getvar gserialno` | 读取从 `oemowninfo` 解析的设备 GSN |
| `fastboot getvar pserialno` | 读取从 `oemowninfo` 解析的设备 PSN |
| `fastboot getvar serialno` | 读取用于 Fastboot 与 USB `iSerialNumber` 的序列号（优先大写 GSN） |
| `fastboot getvar build.display.id` | 读取 `oemowninfo` 中的系统显示版本号（`displayid`） |
| `fastboot getvar modelname` | 读取 `oemowninfo` 中的设备型号名称（`model`） |
| `fastboot getvar hwboardid` | 读取 `BoardIdDxe` 提供的硬件板号（`GetProjectHwID`） |
| `fastboot getvar BL_UNLOCK_SN1` / `BL_UNLOCK_SN2` | 读取由 SoC 序列号与 UFS 产品序列号 SHA-256 派生的两部分解锁校验串 |
| `fastboot getvar devinfo-source` | 读取当前 `DeviceInfo` 的实际数据源：`rpmb`、`devinfo-part` 或 `defaults` |
| `fastboot getvar allow-rpmb-operations` | 读取当次启动 RPMB 写操作开关状态：`yes` / `no` |
| `fastboot getvar log-display` | 读取 `misc` 中持久化的 `LinuxLoader` 屏幕日志输出开关状态：`yes` / `no` |
| `fastboot getvar record-early-klog` | 读取 `misc` 中持久化的 `t=0` 早期内核 `ramoops` 录制开关状态：`yes` / `no` |
| `fastboot getvar boot-wdog` | 查询启动阶段 Gunyah 硬件看门狗保护有效状态及来源：`on (default)`、`off (default)`、`on (override)` 或 `off (override)` |
| `fastboot getvar avb2-passthrough` | 查询 `misc` 中持久化的 `AVB2` 透传模式开关：`yes` / `no` |
| `fastboot getvar noavb-orange` | 查询 `misc` 中持久化的 `NO_AVB` 真实 `ORANGE` 模式开关：`yes` / `no` |
| `fastboot getvar vb-mode` | 查询当前生效的 Verified Boot 模式：`avb2-passthrough`、`avb2-blocked`、`noavb-orange` 或 `noavb-green` |
| `fastboot getvar trailing-boot` | 查询当前活动槽位尾随内核的存在性、有效大小、头版本与偏移 |
| `fastboot getvar primary-boot-os` | 查询持久化默认启动目标：`fastboot`、`esp` 或 `android` |
| `fastboot getvar oem-rot-status` | 查询 `NO_AVB` OEM RoT 状态：`ok`、`unlocked`、`fallback` 或 `error` |
| `fastboot getvar oem-rot-source` | 查询当前解析到 OEM 公钥的分区或回退来源（优先顶层 `vbmeta_<slot>` 与 `xbmeta_a`，回退 `vbmeta_system_<slot>`） |
| `fastboot getvar oem-rot-pk-len` | 查询送入 KeyMint 的 `PublicKey` 字节长度（原厂 RSA-4096 为 `1032`） |
| `fastboot getvar oem-rot-pk-sha256` | 查询 `PublicKey` 的 64 位小写 SHA-256 十六进制摘要 |
| `fastboot getvar oem-rot-digest-sha256` | 查询按 `GREEN/Locked` 计算的 `RotDigest`（`SHA256(PublicKey \|\| 0x00)`）64 位小写十六进制摘要 |
| `fastboot getvar oem-rot-os-ver` / `oem-rot-spl` | 查询 `NO_AVB` 路径拟送入 KeyMint BootState 的 `SystemVersion` 与 `SystemSecurityLevel` 十六进制值 |
| `fastboot getvar oem-rot-frs` | 只读查询 `DeviceInfo` 中 FRS（Factory Reset Secret）种子状态：`ready`、`pending-fdr`、`absent` 或 `unknown`（不输出种子明文） |
| `fastboot getvar oem-rot-vbh-source` | 查询当前生效的 `NO_AVB` VerifiedBootHash 来源（如 `avb2-live-chain`、`avb2-live-chain(xbmeta_a)`、`avb2-misc-record`、`stock-avb-chain-static-first-install` 等） |
| `fastboot getvar oem-rot-vbh-sha256` | 查询送入 KeyMint / SPU `SetVerifiedBootHash()` 的 32 字节整链 SHA-256 摘要（64 位小写十六进制） |
| `fastboot getvar oem-rot-vbh-size` | 查询整条 VBMeta 链切片拼接后的总字节长度（对应 `androidboot.vbmeta.size`） |
| `fastboot getvar oem-rot-vbh-slices` | 查询整条 VBMeta 链包含的 `AVB0` 切片数量（顶层 `vbmeta` + 全部链式分区） |
| `fastboot getvar oem-rot-vbh-alg` | 查询顶层 `vbmeta` 使用的摘要算法（`sha256` 或 `sha512`，对应 `androidboot.vbmeta.hash_alg`） |
| `fastboot getvar rpmb-region` | 只读解析 RPMB `DeviceInfo` 尾部（`+0x0CC8`）联想区域锁：`PRC`、`ROW`、`unset`、`corrupt` 或 `unavailable` |
| `fastboot getvar oemowninfo-region` | 只读读取 `oemowninfo` 分区 `+0x00E4` 的 `countrycode` 字段（例如 `CNXX`） |
| `fastboot getvar rollback-index:0` ~ `31` | 按需动态只读查询 RPMB `DeviceInfo.rollback_index[0..31]`（`0` 为 `vbmeta`、`1` 为 `recovery`、`2` 为 `vbmeta_system`、`3` 为 `boot`）；非 RPMB 数据源时返回 `unavailable`（已从 `getvar all` 静态列表移除，批量查看请使用 `fastboot oem rpmb-info`） |
| `fastboot getvar battery-voltage` | 通过 `ChargerExDxe`（只读 I2C MM8013 电量计）读取当前电池电压（单位 mV） |
| `fastboot getvar battery-soc-ok` | 返回当前电量是否达到刷机安全阈值：`yes` / `no`（`TargetBatterySocOk()`；传感器读取失败时默认放行） |
| `fastboot getvar terms-status` | 查询首次启动许可条款确认状态：`accepted`（已持久化同意）、`declined`（本次启动已拒绝，处于仅恢复原厂受限模式）或 `pending` |
| `fastboot getvar stock-restore-targets` | 查询当前机型声明的拒绝条款恢复原厂白名单基础目标列表（默认 `raw_boot,abl,xbl,partition:4`） |

> [!CAUTION]
> `battery-soc-ok` 仅代表当前电池电压是否达到刷机最低电压阈值（`3150 mV`），不包含电池温度安全校验：`QcomChargerDxeLA.efi` 在 Post-ABL 环境下已跳过 `BATT_THERM` 采样并恒定返回 `25` °C，UEFI 阶段的软件电池温控保护处于失效状态。**切勿在异常环境温度、散热不良或无人值守情况下长时间停留在 Post-ABL Fastboot 界面供电或充电，以免引发电池过热、永久损坏设备硬件甚至人身伤害事故**。

### `oem oemowninfo-get` 支持字段表

该命令仅执行只读 `BlkIo->ReadBlocks`，支持原厂 ABL 的全部 13 个字段（命令名为 `oemowninfo-get`，与 GPT 分区名 `oemowninfo` 一致）：

| 字段名 | 偏移 | 长度（字节） | 说明 |
| --- | --- | --- | --- |
| `sn` | `0x0000` | 32 | 设备 GSN |
| `psn` | `0x0021` | 32 | 设备 PSN |
| `skuid` | `0x0042` | 32 | 联想 SKU 标识 |
| `fingerprint` | `0x0063` | 128 | 联想指纹信息 |
| `countrycode` | `0x00E4` | 32 | 国家 / 地区码（如 `CNXX`） |
| `btmac` | `0x0105` | 32 | 蓝牙 MAC 原始槽位（前 6 字节按逆序存放） |
| `wifimac` | `0x0126` | 32 | Wi-Fi MAC 原始槽位（前 6 字节按正序存放） |
| `usbdebugflag` | `0x0147` | 32 | USB 调试标志 |
| `vibcalil` | `0x0168` | 16 | 左振动马达校准数据 |
| `vibcalir` | `0x0179` | 16 | 右振动马达校准数据 |
| `displayid` | `0x018A` | 128 | 系统显示版本号 |
| `model` | `0x020B` | 32 | 设备型号名称 |
| `channelid` | `0x022E` | 1 | 渠道标识字节 |

## `fastboot oem super-partition-state [all]`（`super` 元数据与健康度诊断）

只读解析 `super` 分区内的 AOSP `liblp` v10.0–v10.2 元数据，并将完整分区布局与健康诊断结论通过 `INFO` 行暴露到 USB，同时驱动 Fastboot 屏幕上的 `Super Partition -` 状态行（正常绿色，异常红色告警）：

```powershell
fastboot oem super-partition-state      # 输出摘要（单 Extent 分区显示 super: start..end 区间）
fastboot oem super-partition-state all  # 展开输出每个逻辑分区的全部线性/零填充 Extent
```

诊断覆盖范围与判定规则：

- 元数据与冗余校验：同时检查偏移 `4096`/`8192` 的主/备 `LpMetadataGeometry` 与主/备 `LpMetadataHeader`/Tables 的 SHA-256；若主副本损坏而回退至备份副本，会在结论中标记为不健康。
- 必需逻辑分区缺失检测：针对 TB522 当前活动槽位（或非 A/B 设备的裸名称），核验 `odm`、`product`、`system`、`system_ext`、`system_dlkm`、`vendor`、`vendor_dlkm` 共 7 个动态分区是否全部存在且非空，缺失任一分区即判定不健康并列出 `missing_required`。
- Extent 与魔数健康度检查：检查线性 Extent 是否越界或相互重叠；对所有非空逻辑分区按逻辑偏移读取头部 4 KiB，识别 `erofs`（`0xE0F5E1E2`）、`ext4`（`0xEF53`）、`f2fs`（`0xF2F52010`）、`squashfs`（`hsqs`）及 VAB `*-cow`（`CowC` 或全零），并探测末尾 64 字节 `AVBf` Footer。当处于 Virtual A/B `snapshotted` / `merging` 未合并状态时，底层 base Extent 无法匹配文件系统魔数会被标记为 `vab-unmerged` 以避免误报；非活跃槽位 0-extent 分区标记为 `inactive-empty`。
- 结束状态码与缓存刷新：所有健康检查均通过时返回 `OKAY super partition healthy`，任一项异常均返回 `FAIL Super partition unhealthy`；在 `flash super`、`erase super`、`flash partition:<LUN>`、`set_active` 与 `snapshot-update cancel` 之后会自动失效缓存并刷新屏幕状态。

## 首次启动许可条款提示与“未同意条款 — 仅限恢复原厂”受限模式

PABL-FB 在 `misc + 0x1000`（`POST_ABL_MISC_CFG.LicenseTermsAccepted`）记录用户是否已同意本项目非商业个人使用许可协议。首次启动（或 `misc` 配置未记录已同意标志）时，系统在引导 Android / UEFI ESP 或进入正常 Fastboot 主界面前会先撤防硬件看门狗并复用 Bootloader 解锁确认屏（`UnlockMenu.c`）以普通白色字体展示许可条款提示页：

- 反倒卖与买家保护提示：明确告知项目完全免费、严禁售卖/付费代刷/商业预装，若用户为此付费则遭遇了违规倒卖，应保留证据向平台投诉退款。
- 10 秒阅读倒计时：「同意条款并继续」选项在进入页面 10 秒内呈灰显不可选状态，倒计时每秒原地刷新；倒计时结束恢复白色后按电源键确认，才将 `LicenseTermsAccepted = 1` 与当前选定的界面语言一并持久化写入 `misc + 0x1000`。
- 界面语言切换：提供「语言: 中文 / English」选项，可随时在中文与英文之间临时切换而不写入 `misc`，且切换语言不会重置剩余的 10 秒倒计时。
- 不同意条款与反悔路径：「不同意条款，进入恢复原厂模式」可立即选择，且仅在本次运行有效（不向 `misc` 或 RPMB 写入任何持久化封禁标记）。随后进入标注「未同意许可条款 - 仅限恢复原厂模式」/ `License Not Accepted - Stock Restore Mode` 的受限 Fastboot 主界面，提供「重启 / 重新阅读条款」、「立即重新阅读条款」、「关机」、「语言切换」、「重启 > Bootloader」与次级手动「重启 > 9008 (EDL)」选项，防止手滑误触且不自动触发 EDL。

受限模式下的 USB Fastboot 命令放行与安全门控边界：

- 基础协议与电源控制放行：允许只读 `getvar:*`（保障主机侧 `fastboot` 客户端正常查询 `max-download-size`、`has-slot`、`current-slot`、`partition-type`、`is-logical` 等）、`download:<size>`，以及 `reboot`、`reboot-bootloader`、`reboot-recovery`、`oem reboot-post-abl`、`oem reboot-edl`、`oem poweroff` 与 `oem help [keyword]`。
- 原厂恢复白名单：默认允许 `flash:` 写入 `PcdPablDeclinedRestoreTargets`（默认 `raw_boot,abl,xbl,partition:4`，可按机型在 `PcdsFixedAtBuild.dsc.inc` 中扩展）及其槽位变体（非 `partition:*` 目标自动允许 `<name>`、`<name>_a`、`<name>_b`、`<name>_ab`；`partition:4` 仅精确匹配，禁止 `partition-erase:4`），且拒绝 `META_HEADER_MAGIC` 复合包以防绕过白名单。
- 关键分区与单端 GPT 免门控放行：在拒绝条款受限模式下，对上述白名单目标自动豁免 `flashing unlock_critical` 关键分区保护与单端主/备 GPT 合成门控（并输出 `INFO Stock restore mode: unlock_critical bypassed`），确保锁定设备也能直接执行 `fastboot flash partition:4 <gpt4.bin>`、`fastboot flash abl <abl.img>`、`fastboot flash xbl <xbl.img>` 与 `fastboot flash raw_boot <boot.img>`；其余一切命令（`erase:`、`boot`、`continue`、`set_active`、`fetch:`、`flashing *`、`snapshot-update`、非白名单 `flash:` 及其他 `oem *`）均返回 `FAIL Terms declined: ...`。
- 恢复顺序要求：在 GREEN + LOCKED 设备上，界面会醒目提示先刷入原厂 `partition:4`（以及如曾改动过的原厂 `abl` / `xbl`），最后再刷入 `raw_boot` 后重启；**切勿在尚未恢复 `partition:4`（`vbmeta_a`）的情况下先刷入原厂 `raw_boot` 并重启，否则失去 PABL-FB 后可能因缺失 `vbmeta_a` 而无法启动**。

## RPMB 状态与回滚索引说明

- 只读访问约束：`DeviceInfoInit()` 仅通过 `QCOM_VERIFIEDBOOT_PROTOCOL->VBRwDeviceState(READ_CONFIG)` 读取 `DeviceInfo`（扩展至 3352 字节以覆盖联想 76 字节区域锁结构），初始化与 Fastboot 变量读取全程不触发 `WRITE_CONFIG`；受 `allow-rpmb-operations` 门控的 RPMB 写入路径为 `oem clearindex`、`oem toggle-region`、`flash avb_custom_key` 与 `erase avb_custom_key`。
- `TZ_HLOS_BL_MILESTONE_FUSE` 门控：`keymaster64` TA 在读写 RPMB `DeviceInfo` 前会检查软件熔丝 `TZ_HLOS_BL_MILESTONE_FUSE`。在当前 `NO_AVB`（活动槽位无 `vbmeta`）布局下，原厂 ABL 在启动前不发送里程碑调用，Post-ABL 阶段可正常通过 RPMB 读取 `rpmb-region` 与 `rollback-index:0`..`31`（`devinfo-source` 为 `rpmb`）；若原厂槽位保留了完整 `vbmeta` 并经过原厂 ABL 的 `VBSendMilestone()` 流程，则进入 Post-ABL 后 `keymaster64` 会拒绝 RPMB 读写（返回 `-15` / `0x50`），此时 `devinfo-source` 会回退为 `devinfo-part` 或 `defaults`，并将 `rpmb-region` 与 `rollback-index:0`..`31` 标记为 `unavailable` 以避免误把默认值 `0` 当作真实 RPMB 基线。
