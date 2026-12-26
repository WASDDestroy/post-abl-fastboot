# `pabld` 命令手册

[返回 README](../../README.md) | [Android 层 OTA 兼容与自动迁移方案](android-ota-bridge.md) | [OTA Bridge 事件总线与插件架构规范](ota-plugin-architecture.md)

设备侧二进制路径：`/data/adb/modules/pabl_ota_bridge/bin/pabld`（运行期副本位于 `/dev/pabl_ota/pabld`）。本文档按功能分组列出全部 CLI 子命令与关键选项；机制原理与部署流程请先阅读 [Android 层 OTA 兼容与自动迁移方案](android-ota-bridge.md)。

## 守护进程与生命周期

| 命令 | 用途 |
| --- | --- |
| `pabld daemon [--force-reinject] [--ue-service <svc>]` | 启动守护进程；热安装时传入 `--force-reinject` 强制重新接管 `update_engine` 私有命名空间，并通过 `--ue-service` 指定探测到的服务名（`update_engine` / `update_engine_resident` / `update_engine_lazy`）。 |
| `pabld stop-daemon [--sock <path>] [--pid-file <path>] [--timeout-ms <ms>]` | 向运行中的 `pabld` 发送 `SHUTDOWN`（不置位 `misc+0x1000` 重启标志）并校验 PID 退出，供 `hotinstall.sh` 使用。 |
| `pabld wait-ready [--sock <path>] [--timeout-ms <ms>] [--require-hook]` | 轮询 `UE_STATUS` 直至影子设备（及可选的 `update_engine` 钩子）就绪。 |
| `pabld reload` | 向运行中的守护进程发送 `RELOAD`，重载配置、刷新影子 loop 设备并重新接管私有命名空间。 |
| `pabld ota-check [--sock <path>] [--ue-pid <pid>] [--proc-root <dir>] [--boot-id-file <path>] [--completed-boot-id-file <path>] [--no-daemon]` | 检测是否存在进行中或待重启的 OTA；空闲返回退出码 `0`（`OK idle`），忙碌返回 `2`（`BUSY <reason>`），供 `customize.sh` 安装门禁使用。 |
| `pabld cleanup-preinit-mounts` | 幂等清理二阶段 `mount_all` 后不再需要的预初始化回环绑定挂载并回收 `loop29`。 |

## 状态查询、配置与基线管理

| 命令 | 用途 |
| --- | --- |
| `pabld status` | 查看基线纯净状态、当前活动槽 `boot` 容器、`misc+0x3000` 与运行态 VBH 校验结果及全量/增量 OTA 就绪度。 |
| `pabld update-prop` | 立即重新计算并原子更新 `module.prop` 的动态 `description=` 行。 |
| `pabld clear-error` | 清除持久化错误摘要 `/data/adb/pabl_ota/last_error.txt` 并刷新状态描述。 |
| `pabld config-get [--json] [--config-file <path>]` | 读取当前策略配置、`pinned/` 与 `stock/` 状态、设备可用预设分区及 `init_boot` 只读影子状态。 |
| `pabld config-set [--pinned-partitions <csv\|none>] [--ksud-restore-init-boot <0\|1>] [--ksud-patch-ota <0\|1>] [--ksud-kmi <auto\|kmi>] [--manifest-url <url>] [--no-reload] [--skip-part-check]` | 校验并原子写入 `config.conf`；默认自动抓取新增固定分区并通知守护进程热重载。 |
| `pabld config-set-url <url>` | 校验并原子更新 `config.conf` 中的 `update_manifest_url`。 |
| `pabld capture-pinned` | 从当前活动槽抓取可工作的固定启动链分区镜像存入 `/data/adb/pabl_ota/pinned/`（不触碰 `stock/`）。 |
| `pabld init-baseline [--slot a\|b] [--stock-abl <p>] [--stock-xbl <p>] [--stock-boot <p>] [--stock-init-boot <p>] [--stock-recovery <p>] [--pinned-recovery <p>] [--stock-part <name> <p>] [--pinned-part <name> <p>] [--stock-is-native-noavb] [--no-capture] [--no-reload]` | 导入纯净原厂基线或第三方 `recovery` 等镜像（按分区尺寸补零对齐、执行脏基线拦截并默认热重载影子）。 |
| `pabld restore-init-boot [--force] [--no-reload]` | 将活动槽物理 `init_boot` 拷贝至临时文件并调用 `ksud boot-restore` 无损导出原厂镜像至 `stock/slot_<active>/init_boot.img`。 |
| `pabld verify-boot <path>` | 校验指定 `boot` 分区或镜像文件的 `TrailingBoot` 容器与哈希完整性。 |

## 分区迁移与 VBH 计算

| 命令 | 用途 |
| --- | --- |
| `pabld migrate-gpt [--dry-run\|--apply] [--disk <path>] [--backup-dir <dir>] [--no-backup] [--json]` | 检测 LUN4 GPT 布局并将 `legacy-hole` 原地迁移为零空洞更名布局（`xbmeta_a` 及可选 `qvmfw_a`/`qvmfw_b`）。默认 `--dry-run` 不写盘；`--apply` 先备份主/备 GPT 再两阶段写盘与回读校验，并清理旧版 `gpt_holes=`。原厂 GPT 返回退出码 `3`，已是更名布局或迁移成功返回 `0`。 |
| `pabld compute-vbh [--slot active\|a\|b\|ab] [--json] [--config-file <path>] [--part-dir <dir>] [--stock-dir <dir>] [--lun4-dev <path>]` | 按 AOSP `libavb` 规范只读计算整条 VBMeta 链摘要、切片明细与 `stock/` 回退标记，不写入 `misc`。 |
| `pabld sync-vbh [--slot active\|a\|b\|ab] [--config-file <path>] [--misc-file <path>] [--part-dir <dir>] [--stock-dir <dir>] [--lun4-dev <path>]` | 计算双槽或指定槽位整链 VBH 并原子更新 `misc+0x3000`（`"PVH2"`）及 `/data/adb/pabl_ota/work/noavb_vbh.bin`。 |
| `pabld capture-vbh [--slot active\|a\|b] --vbmeta <path> --boot <path> [--recovery <path>] [--vbmeta-system <path>] [--part <name>=<path>] [--misc-file <path>] [--config-file <path>]` | 使用显式给定的未修改原厂镜像文件（其余链式分区自动回退目标槽或 `stock/`）计算并更新指定槽位的 `"PVH2"` 记录。 |

## 刷入、下载与 WebUI 支撑

| 命令 | 用途 |
| --- | --- |
| `pabld webui-init [--json] [--config-file <path>] [--misc-file <path>]` | 单次合并输出 WebUI 启动所需的 `state` 与 `config` JSON 对象。 |
| `pabld list-dir [--json] [--all] [path]` | 单层高速列目录（在 `/data/media/0` 存在时绕过 Android FUSE 并映射回 `/storage/emulated/0/...`），默认仅返回非隐藏目录与 `.img` 文件。 |
| `pabld fetch-url <url> <--out <path>\|--stdout> [--sha256 <64hex>] [--min-size <bytes>] [--max-size <bytes>] [--timeout <sec>] [--ca-file <path>] [--ca-dir <dir>] [--no-curl] [--json]` | 通过系统 `curl`（优先）或内置 HTTP/1.1 + `dlopen` TLS 引擎无 CORS 下载，支持重定向、代理、大小上限、SHA-256 校验与原子落盘。 |
| `pabld stage-b64 [--target pabl\|import\|plugin] <--begin b64\|--append b64\|--begin-stdin\|--append-stdin\|--commit\|--abort>` | 将 WebUI 上传的 PABL-FB 镜像（`pabl`，上限 `0x7FF000`）、通用导入镜像（`import`，上限 128 MiB）或插件包（`plugin`，上限 32 MiB）分片暂存至 `/data/adb/pabl_ota/work/`（stdin 通道单次上限 4 MiB）。 |
| `pabld flash-pabl <img_path> [--sha256 <64hex>] [--slot auto\|a\|b\|ab]` | 校验 BootImg v3/v4 头 `pabl_fb.device=` / `pabl_fb.aliases=` 与当前机型及目标槽位已装固件标识一致（不可跳过），并就地更新包含 PABL-FB 的槽位前段（刷前备份、写后全量回读 SHA-256 与 `PABT` 校验，异常自动回滚），完成后更新 `pinned/pabl_fb.img` 并清理过期 `src_boot.meta`。 |

## `misc` 联动与重启控制

| 命令 | 用途 |
| --- | --- |
| `pabld reboot-pabl [--no-reboot] [--force] [--misc-file <path>]` | 校验活动槽含有效 PABL-FB（`--force` 跳过）后向 `misc+0x1000` 写入一次性停留标志并重启；`--no-reboot` 仅写标志。 |
| `pabld update-hint-get [--json] [--misc-file <path>]` | 读取运行版本、模块版本、双槽 PABL-FB 状态、`pinned/pabl_fb.img` 哈希、`misc+0x1000` 启动标志及 `misc+0x2000` 提示状态。 |
| `pabld update-hint-set --pabl-code <u32> --pabl-name <str> [--mod-code <u32>] [--mod-name <str>] [--module-upd <0\|1>] [--enabled <0\|1>] [--reset-dismiss] [--misc-file <path>]` | 在 `misc+0x2000` 写入带 IEEE CRC32 校验的更新提示并回读验证（不触碰 BCB、`+0x1000` 与 Virtual A/B 区域）。 |
| `pabld update-hint-dismiss [--pabl-code <u32>] [--misc-file <path>]` | 记录已忽略版本号，抑制 PABL-FB 重复提示直到出现更高版本。 |
| `pabld update-hint-clear [--misc-file <path>]` | 清零 `misc+0x2000` 更新提示结构体并回读验证。 |
| `pabld sync-rtc-anchor [--force] [--misc-file <path>]` | 将硬件 RTC 原始计数、系统 UTC 与本地时区偏移写入 `misc+0x2100`（`PABL_RTC_ANCHOR`）；开机完成与关机退出前自动执行，偏差 <= 60 秒且时区未变时默认跳过以减少擦写。 |

## 插件与块设备原语

插件管理与短生命周期插件调用的辅助原语完整规范见 [OTA Bridge 事件总线与插件架构规范](ota-plugin-architecture.md)，主要包括：

- `pabld plugins <list [--json]|install <zip_path>|remove <id>|enable <id>|disable <id>|config-get <id> [--json]|config-set <id> ...|web-read <id>|trigger <event>>`
- `pabld notify`、`pabld notify-boot-completed`、`pabld report`、`pabld heartbeat`
- `pabld shadow-add`、`pabld plugin-meta`
- `pabld block-backup`、`pabld block-write`、`pabld block-exec-rw`
