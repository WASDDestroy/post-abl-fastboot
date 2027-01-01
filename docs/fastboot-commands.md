# Fastboot 扩展命令与安全门控

[返回 README](../README.md)

本文档是面向用户的 Fastboot 常用与扩展命令手册。连接设备后，也可直接执行 `fastboot oem help` 查看当前机型支持的全部命令及简短用法。

## 联机帮助

```powershell
fastboot oem help          # 按分类列出常用命令
fastboot oem help all      # 列出包含原厂高通命令在内的全量列表
fastboot oem help oem      # 仅列出全部 oem 子命令
fastboot oem help flash    # 按分类过滤（支持 boot / flash / vb / cfg / diag / dev / stock）
fastboot oem help wdog     # 按关键字不区分大小写检索
```

`oem help` 会按当前机型能力自动过滤命令表，仅展示本固件支持的命令。未同意首次启动许可条款而进入恢复原厂受限模式时，`oem help` 仍可只读使用，并自动仅显示当前允许执行的命令。

## 命令放行与安全门控

在 yupei 的 `nosb_debug` 版本中，`fastboot getvar battery-voltage-source` 返回实时电压来源或错误。`fastboot getvar battery-voltage-boot` 单独返回本次 XBL 启动时的电压（mV），无有效记录时返回 `unavailable`。菜单在实时电压不可用时显示带 XBL 标记的启动值。它不会随充放电更新，也不参与 `battery-soc-ok` 判断。

来源 `vadc` 表示通过 .12 的 VBATT 通道采样。`battery-vadc` 给出最近一次转换的设备号、通道号、返回码、状态、物理值、微伏数及原始码。`battery-charger-init` 记录启动时的 ChargerEx 协议、在位、直接电压和刷写许可查询结果。两项均用于诊断。以 `battery-soc-ok` 查询当下的刷写许可，设备仍会在刷写检查时重新读取供电状态。

- 常规命令默认放行：`fetch:`、非关键分区 `flash:` / `erase:`、`set_active`、`boot`、`snapshot-update cancel` 以及 `fastboot -w` 在锁定或解锁状态下均可直接执行。
- 关键分区保护：以下分区（含 `flash:`、`erase:` 及单端 GPT 刷入）必须先执行 `fastboot flashing unlock_critical` 才能写入或擦除：
  - 引导固件与分区表：`abl`、`rpm`、`tz`、`sdi`、`xbl`、`hyp`、`pmic`、`bootloader`、`devinfo`、`partition`（含 `partition:<LUN>` 与 `partition-erase:<LUN>`）、`mibib`、`devcfg`、`ddr`、`frp`、`cdt`、`cmnlib`、`cmnlib64`、`keymaster`、`mdtp`、`aop`、`multiimgoem`、`secdata`、`imagefv`、`qupfw`、`uefisecapp`、`shrm`、`cpucp`、`storsec`、`pvmfw`、`qvmfw`
  - 底层持久化与出厂校准分区：`persist`、`oemowninfo`、`modemst`（含 `modemst1` / `modemst2`）、`fsg`

> [!WARNING]
> 解锁 `unlock_critical` 后可改写底层引导固件、GPT 分区表与出厂校准分区，**误刷或擦除关键分区及校准数据可能导致设备永久变砖或永久丢失射频与设备唯一校准信息**。

## 解锁命令

### `fastboot oem toggle-oem-unlock [0|1]`

双向查询或切换 `frp` 分区的允许 OEM 解锁标记（持久化写入 `frp` 分区末字节 `0x01` / `0x00`），行为与设备端 Fastboot 菜单中的 `RPMB Operations > OEM Unlock: Off / On` 完全对齐，并与 `fastboot flashing get_unlock_ability` 及当前界面状态实时同步：

```powershell
# 查询当前 FRP 允许解锁开关状态
fastboot oem toggle-oem-unlock

# 允许 Bootloader 解锁（写入 FRP 0x01）
fastboot oem toggle-oem-unlock 1

# 关闭 Bootloader 解锁允许标记（写入 FRP 0x00）
fastboot oem toggle-oem-unlock 0
```

启用后，即可按标准 AOSP 流程执行 `fastboot flashing unlock` 或 `fastboot flashing unlock_critical`（或在菜单 `RPMB Operations >` 中选择 `Unlock BL` / `Unlock Critical`）拉起解锁确认界面（需按音量键/电源键确认）。该命令仅在支持 NO_AVB 的机型上可用。

> [!WARNING]
> 确认解锁将清除全部用户数据并改变设备解锁状态，**错误使用或中途掉电可能导致数据丢失或设备无法正常启动，请仅在自有设备上并先完成备份后使用**。

## 分区读写与导出

### `fastboot flash` / `erase` `pabl_fb`、`boot`、`kernel_boot` 与 `raw_boot`

在已安装 PABL-FB 的设备上，`boot_a` / `boot_b` 前段存放 PABL-FB，后段（尾随区）存放 Android / Linux 内核。为防止误覆盖 PABL-FB，`fastboot flash boot[_a|_b|_ab]` 与 `fastboot erase boot[_a|_b|_ab]` 会自动重定向到尾随内核区。

```powershell
# 仅更新前段 PABL-FB（保留尾随内核）
fastboot flash pabl_fb <uefi.img>
fastboot flash pabl_fb_a <uefi.img>
fastboot flash pabl_fb_b <uefi.img>
fastboot flash pabl_fb_ab <uefi.img>

# 刷写或擦除尾随内核区（flash/erase boot[_a|_b|_ab] 等效于对应 kernel_boot 目标）
fastboot flash boot <boot.img>
fastboot flash kernel_boot <boot.img>
fastboot flash kernel_boot_a <boot.img>
fastboot flash kernel_boot_b <boot.img>
fastboot flash kernel_boot_ab <boot.img>
fastboot erase boot
fastboot erase kernel_boot[_a|_b|_ab]

# 整分区操作物理 boot（用于恢复原厂或覆盖未安装 PABL-FB 的槽位）
fastboot flash raw_boot <stock_boot.img>
fastboot erase raw_boot[_a|_b|_ab]
fastboot fetch raw_boot[_a|_b] out.img
```

使用限制：

- `fastboot erase pabl_fb[_a|_b|_ab]` 会被拒绝，如需清空整个物理分区请改用 `erase raw_boot`。
- `fastboot flash pabl_fb[_a|_b|_ab]` 强制校验镜像 BootImg v4 头命令行中的 `pabl_fb.device=` 与当前设备（可通过 `fastboot getvar pabl-fb-device` 查看）一致，且为有效 PABL-FB UEFI 镜像；缺少设备标识或机型不匹配时直接拒绝刷入，不提供强制跳过开关。
- 刷入 `boot` / `kernel_boot` 时仅接受未稀疏化的原始 Android Boot Image（v0–v4），并会拒绝将 PABL-FB 镜像误刷入尾随区。
- `fastboot fetch boot[_a|_b]` 始终导出完整物理 `boot` 分区（与 `fetch raw_boot[_a|_b]` 一致）。

> [!CAUTION]
> **在当前槽位使用尾随内核布局且不处于 NO_AVB 期间切勿重新锁定 Bootloader，否则可能触发校验失败导致无法启动。**

### `fastboot flash <part>_ab <img_file>`

在 A/B 多槽设备上一次刷写 `<part>_a` 与 `<part>_b` 两个槽位（若 GPT 中实际存在同名 `*_ab` 分区则按原名直刷）。

### `fastboot fetch`（物理与逻辑分区导出）

支持导出任意物理 GPT 分区及 `super` 内的动态逻辑分区（支持按偏移与长度分片读取）：

```powershell
fastboot fetch logfs logfs.img
fastboot fetch boot_a boot_a.img
fastboot fetch system_a system_a.img
```

单次读取上限为 768 MiB；拉取 `super` 逻辑分区属于实验性功能，客户端会在开始前收到 `INFO` 提示。若目标分区存在非致命健康异常，会发送 `INFO WARNING: ...` 但仍继续导出。

### `fastboot flash partition:<LUN>`（GPT 分区表刷入）

```powershell
fastboot flash partition:4 gpt_lun4.bin         # 仅更新 LUN4 的 GPT，保留现有分区数据
fastboot flash partition-erase:4 gpt_lun4.bin   # 先擦除整个 LUN4 再写入 GPT
```

支持完整双端 GPT、单端主表 GPT 与单端备表 GPT（单端 GPT 需先执行 `fastboot flashing unlock_critical`）。

> [!WARNING]
> `fastboot flash partition-erase:<LUN>` 会**先清空目标 LUN 上的全部分区数据**；改写 GPT 本身也可能使现有分区不可访问，请确认镜像与 LUN 编号完全对应。

### `fastboot -w` 与 `userdata` / `metadata` 擦除

```powershell
fastboot -w
fastboot erase userdata
fastboot erase metadata
```

默认直接放行，无需预先切换解锁开关；擦除时会自动清零分区首尾元数据以触发系统重建文件系统。

### `fastboot oem migrate-gpt [dry-run|apply]`

将旧版 NO_AVB 删分区打洞的 LUN4 GPT 无损原地迁移为零空洞更名布局。传入 `dry-run` 仅预演不写盘；传入 `apply`（或省略参数）执行落盘并刷新分区表。

### 零空洞更名分区的标准 Fastboot 兼容重定向

在已启用零空洞更名布局（GPT 内使用 `xbmeta_a` 与可选的 `qvmfw_a` / `qvmfw_b`）的 NO_AVB 设备上，标准 Fastboot 协议层会自动将改名分区映射回标准名称，以完整兼容现有刷机脚本与主机端 `fastboot` 客户端：

- 标准分区变量（`getvar all`、`partition-size:*`、`partition-type:*`、`has-slot:vbmeta`、`has-slot:pvmfw`）统一以 `vbmeta_a`、`pvmfw_a`、`pvmfw_b` 对外发布，不再暴露 `xbmeta_a` / `qvmfw_a` / `qvmfw_b`；
- `fastboot flash`（含不带槽位、`*_a`、`*_b`、`*_ab`、sparse 与 meta 镜像）、`fastboot erase` 及 `fastboot fetch` 对 `vbmeta_a` / `pvmfw_a` / `pvmfw_b` 的请求自动重定向至物理 `xbmeta_a` / `qvmfw_a` / `qvmfw_b`，对外部直接请求的 `xbmeta_a` / `qvmfw_*` 返回不存在；
- `pvmfw` 与 `qvmfw` 继续保持关键分区保护（需先执行 `fastboot flashing unlock_critical`）；
- PABL-FB 自有诊断变量与命令（`oem-rot-source`、`oem-rot-vbh-source`、`oem verify-oem-rot`、`oem migrate-gpt`）仍保持展示真实内部分区名，便于排障核验。

## 启动、重启与电源控制

| 命令 | 说明 |
| --- | --- |
| `fastboot oem boot-android` | 立即从当前活动槽位尾随区启动 Android / Linux 内核 |
| `fastboot oem boot-recovery` | 立即从当前活动槽位尾随区引导进入 Recovery |
| `fastboot oem set-primary-boot [android\|esp\|pabl]` | 查询或持久化切换默认启动目标（亦接受 `fastboot` 作为 `pabl` 别名） |
| `fastboot oem reboot-post-abl` | 重启并强制停留在 Post-ABL Fastboot 菜单 |
| `fastboot oem reboot-edl` | 重启进入高通 9008（EDL）模式 |
| `fastboot reboot bootloader` | 重启进入原厂 ABL Fastboot |
| `fastboot continue` | 退出当前 Fastboot 菜单并继续引导默认启动目标 |
| `fastboot oem poweroff` | 立即关闭设备电源 |

## RPMB 与 Verified Boot

会改写 RPMB 的命令（`oem clearindex`、`oem toggle-region`、`flash avb_custom_key`、`erase avb_custom_key`）受当次启动易失开关 `allow-rpmb-operations` 保护，重启后自动关闭。

```powershell
fastboot oem allow-rpmb-operations 1   # 开启当次启动 RPMB 写操作
fastboot oem allow-rpmb-operations 0   # 关闭
fastboot oem allow-rpmb-operations     # 查询当前状态
```

| 命令 | 说明 |
| --- | --- |
| `fastboot oem allow-rpmb-operations [0\|1]` | 查询或切换当次启动易失性 RPMB 写操作开关 |
| `fastboot oem rpmb-info [all]` | 只读汇总查询 RPMB 数据源、写门控、区域锁、密钥/FRS 状态与回滚索引（默认输出核心槽位 `0..3` 与非零槽位，加 `all` 展开全部 `0..31`） |
| `fastboot oem clearindex` | 将 RPMB 回滚索引 `0..31` 全部清零（需先开启 `allow-rpmb-operations`；也可在菜单 `RPMB Operations > RPMB > Reset Rollback` 执行） |
| `fastboot oem toggle-region <PRC\|ROW>` | 切换联想区域锁（需先开启 `allow-rpmb-operations`；也可在菜单 `RPMB Operations > RPMB > Toggle Region` 执行） |
| `fastboot oem avb2-passthrough [0\|1]` | 查询或切换 `AVB2` 透传模式（切换需在设备屏幕按键确认） |
| `fastboot oem noavb-orange [0\|1]` | 查询或切换 `NO_AVB` 真实 `ORANGE` 模式（仅已解锁且存在有效 RPMB 数据时可开启，切换需在设备屏幕按键确认） |
| `fastboot oem verify-oem-rot` | 只读检查当前生效的 `NO_AVB` OEM RoT 与 VBH 状态 |

> [!WARNING]
> 区域锁写入 RPMB 后立即生效，**错误的区域值可能导致系统或原厂组件行为异常，且无法在丢失 RPMB 写权限后回退**。请确认目标地区后再执行。

## 显示、语言、日志与诊断

| 命令 | 说明 |
| --- | --- |
| `fastboot oem set-ui-lang [en\|zh]` | 查询或持久化切换界面语言（英文 / 简体中文，不影响命令行回包语言） |
| `fastboot oem set-ui-mode [auto\|minimal\|console]` | 查询或持久化切换 Fastboot 界面模式（`auto` 随编译期 PCD 与按键探测自动选择；`minimal` 单屏状态与实时日志；`console` 全屏 Metro 控制台） |
| `fastboot oem set-color-mode [auto\|dark\|light]` | 查询或持久化切换控制台色彩模式（`auto` 随 RTC 日夜自动切换；`dark` 强制纯黑深色；`light` 强制浅色） |
| `fastboot oem set-boot-splash [executing\|state-warn\|0\|1]` | 查询或持久化切换开机提示枚举（`0`/`executing` 为运行横幅；`1`/`state-warn` 为 AOSP 风格 5 秒阻塞 `GREEN STATE` / `ORANGE STATE` 提示，按电源键一次立即继续；仅 `NO_AVB` 设备支持，AVB2 Passthrough 拒绝设为 `1` 且始终允许重置为 `0`） |
| `fastboot oem toggle-log-display [0\|1]` | 查询或持久化切换裸 `FbCon` 早期屏幕日志输出（不影响 `logfs` 日志归档；Fastboot 界面日志在 `console` 模式的 `System Logs` 页或 `minimal` 模式下查看） |
| `fastboot oem record-early-klog [0\|1]` | 查询或持久化切换是否录制内核早期 `ramoops` 日志（默认 `0` 使用原厂配置；设 `1` 时归档至 `logfs` `\KERNEL\`） |
| `fastboot oem super-partition-state [all]` | 只读校验 `super` 动态分区元数据与健康度（加 `all` 展开每个 Extent 明细） |
| `fastboot oem oemowninfo-get <field>` | 只读读取 `oemowninfo` 分区中的指定字段（不传参数报错，未知字段返回 `null`） |
| `fastboot oem wdog-test [status\|probe\|bite [ms]]` | 硬件看门狗诊断：`status` 查状态，`probe` 非复位试探链路，`bite [ms]`（100..30000，默认 2000）触发硬件看门狗复位测试 |
| `fastboot oem boot-wdog [0\|1\|default]` | 查询或持久化切换启动阶段硬件看门狗保护开关 |

## 变量查询

执行 `fastboot getvar all` 可查看当前设备支持的全部 Fastboot 变量；单个回滚索引可通过 `fastboot getvar rollback-index:<0..31>` 按需查询（不出现在 `getvar all` 中，批量查看请使用 `fastboot oem rpmb-info`）。

> [!CAUTION]
> UEFI 阶段软件电池温控保护处于失效状态（仅检查电压阈值）。**切勿在异常环境温度、散热不良或无人值守情况下长时间停留在 Post-ABL Fastboot 界面供电或充电，以免引发电池过热、永久损坏设备硬件甚至人身伤害事故**。

## 首次启动许可条款与仅限恢复原厂模式

首次启动会显示非商业个人使用许可条款页：

- 许可条款页默认以简体中文启动显示（独立于 `misc + 0x1000` 持久化的全局界面语言）；可随时在中文与英文之间切换条款页阅读语言，且不会重置倒计时或改写 `misc`。
- 「同意条款并继续」在进入页面 10 秒后可选，按电源键确认后将同意状态持久化保存，后续正常菜单与开机提示继续遵循 `misc` 中的界面语言设置。
- 选择「不同意条款，进入恢复原厂模式」后仅在本次启动生效，恢复原厂页面会在内存中继承许可条款页当前的语言状态（不写 `misc`），并可随时重启或选择「立即重新阅读条款」。

受限模式下允许的 USB Fastboot 命令：

- 只读 `getvar:*`、`download:<size>`、`reboot`、`reboot-bootloader`、`reboot-recovery`、`oem reboot-post-abl`、`oem reboot-edl`、`oem poweroff`、`oem help [keyword]`。
- 白名单恢复原厂 `flash:` 目标（默认 `raw_boot`、`abl`、`xbl`、`partition:4`，其中非 `partition:*` 目标支持 `_a` / `_b` / `_ab` 槽位后缀），并免除 `unlock_critical` 门控；其余命令（含 `erase:`、`fetch:`、`boot`、`continue`、`partition-erase:4` 等）均会被拒绝。

> [!WARNING]
> 在已锁定的设备上恢复原厂时，请先刷入原厂 `partition:4`（及曾改动过的原厂 `abl` / `xbl`），最后再刷入 `raw_boot` 后重启。**切勿在尚未恢复 `partition:4`（`vbmeta_a`）的情况下先刷入原厂 `raw_boot` 并重启，否则可能因缺失 `vbmeta_a` 而无法启动**。
