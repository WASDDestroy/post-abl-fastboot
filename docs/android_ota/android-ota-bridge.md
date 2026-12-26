# Android 层 OTA 兼容与自动迁移方案（KernelSU 免 MetaMount 桥接）

[返回 README](../../README.md) | [pabld 命令手册](pabld-cli.md) | [OTA Bridge 事件总线与插件架构规范](ota-plugin-architecture.md)

本文档概述如何在保留 NO_AVB 分区布局、PABL-FB 引导程序及可用 `abl` / `xbl` 启动链部件的前提下，使官方增量与全量 A/B OTA 在 Android 15/17（ZUXOS）上正常完成块级 diff 与写入，并在切槽生效前自动完成 PABL-FB 无损迁移与启动链回填。由于 PABL-FB 已将 KeyMint OEM RoT 与 FRS 上下文与原厂 `AVB2` 完全对齐，即便某次 OTA 意外覆盖 PABL-FB，在同版本目标槽位还原原厂引导镜像与 GPT4 后仍可正常解密 `/data`；本模块承担 OTA 流程留存与免手动回刷职责。

## 零空洞更名 LUN4 分区布局

当前架构采用零空洞更名布局，避免高通原厂 ABL 在中段全零空洞下出现截断或槽位属性索引漂移，也无需按机型硬编码 LBA 表：

- 将 `vbmeta_a` 更名为 `xbmeta_a`（`TypeGUID` 设为 `INACTIVE_TYPE_GUID`，保留 `UniquePartitionGUID` 与 LBA）；存在 `pvmfw` 的设备同步将 `pvmfw_a`、`pvmfw_b` 更名为 `qvmfw_a`、`qvmfw_b`，保持 `vbmeta_b` 与其余表项连续无空洞。
- 原厂 ABL 因找不到 `vbmeta_a` / `pvmfw_<active>` 进入 `NO_AVB`，同时连续表项使原厂 Fastboot 与原生 A/B 切槽安全工作。
- `pabld` 启动时自动探测 `/dev/block/by-name`（及 `bootdevice/by-name`、`platform/soc/*.ufshc/by-name`）中的 `xbmeta_a`、`qvmfw_a`、`qvmfw_b`，继承原厂 `vbmeta_b` 的 SELinux 上下文（回退 `u:object_r:vendor_ab_block_device:s0`），并在 `update_engine` 私有 `by-name` `tmpfs` 中符号链接为 `vbmeta_a`、`pvmfw_a`、`pvmfw_b`，实现零拷贝直写。
- 旧版打洞布局（`legacy-hole`）在模块升级（`archVer=3`）时由 `customize.sh` 自动备份原主/备 GPT 至 `/data/adb/pabl_ota/backups/` 并执行 `pabld migrate-gpt --apply` 原地迁移，重启生效；若设备仍停留在 `legacy-hole`，守护进程在 `BOOT_COMPLETED` 发送通知并在切槽路径保持 fail-closed 拦截。

## 系统侧架构与瞬态注入

模块以独立 KernelSU 模块运行（零 `system/` 目录，无需 `hybrid_mount` 等元模块），核心组件位于 `android_ota/`：

- `pabld`：根权限守护进程、事件总线与 CLI（监听 `/dev/pabl_ota/pabld.sock`；源码位于 `android_ota/src/`，按 `pabld.c` 与 `pabld_{util,config,baseline,misc_ops,ota,daemon,status_cli,plugin_cli}.c` 拆分编译，配套 `test_pabld_*.c` 宿主机单测）。
- `pabl_ue_shim`：暂存于 `/dev/pabl_ota/pabl_ue_shim` 的轻量入口包装器。
- `libpabl_ue_hook.so`：暂存于 `/dev/pabl_ota/lib64_layer/`、仅在 `update_engine` 私有命名空间内经只读 OverlayFS 与 `LD_PRELOAD` 注入的 `IBootControl::{setSlotAsUnbootable,setActiveBootSlot}` 拦截钩子。
- 内置及用户事件插件：`$MODDIR/plugins/` 与 `/data/adb/pabl_ota/plugins/`，详见 [OTA Bridge 事件总线与插件架构规范](ota-plugin-architecture.md)。

### 1. 免元模块瞬态注入与影子块设备

1. `post-fs-data.sh` 首先调用 `pabld cleanup-preinit-mounts` 清理二阶段 `mount_all` 后的预初始化回环绑定挂载并回收 `loop29`，随后创建 `0700` 纯内存目录 `/dev/pabl_ota`，将三大二进制复制至 `tmpfs` 并启动守护进程（不执行全局挂载，不保留常驻 `/data` fd）。影子后备文件绑定前标记为 `u:object_r:media_rw_data_file:s0`，`sepolicy.rule` 仅保留最小必要规则。
2. `pabld` 准备私有命名空间别名映射与只读影子设备（4096 字节块大小、对齐原厂 SELinux 上下文）：
   - `xbmeta_a`、`qvmfw_a`、`qvmfw_b` 按上述规则直接符号链接映射。
   - `boot_<active>` 首次启动由无损 `TrailingBoot` 重建至 `/data/adb/pabl_ota/work/src_boot.img` 并缓存紧凑指纹 `src_boot.meta`，未变化时直接复用避免重复读写。
   - `pinned_partitions`（默认 `abl,xbl`）逐分区校验基线并挂出只读影子；存在 `stock/slot_<active>/init_boot.img`（或按配置自动导出）时同步挂出 `init_boot_<active>` 只读影子。
3. 关机卸载与 `pabl` 重启拦截：`pabld` 并行监听 `/dev/kmsg`（解析 `sys.powerctl`）与属性变化（`sys.shutdown.requested`、`init.svc.vold`）。检测到 `adb reboot pabl` / `svc power reboot pabl` 且活动槽含有效 PABL-FB 时，不触碰 `/data` 立即写入 `misc+0x1000` 一次性停留标志（`OneShotAction = 1`）；关机或重启初期先于 `init` 卸载 `/data` 同步清理挂载并卸载全部影子 loop 设备后退出。
4. 瞬态热切接管：按 `update_engine` -> `update_engine_resident` -> `update_engine_lazy` 顺序探测服务。确认 `zygote` 完成命名空间隔离后执行 `ctl.stop <svc>` -> 临时 bind-mount `pabl_ue_shim` 至 `/system/bin/update_engine` -> `ctl.start <svc>`。`pabl_ue_shim` 调用 `unshare(CLONE_NEWNS)` 并发起 `PREPARE_NS <pid>`；`pabld` 进入其私有命名空间卸载顶层 shim、以只读 OverlayFS 暴露 `libpabl_ue_hook.so` 并用 `tmpfs` 接管 `by-name` 目录（对 `update_engine_lazy` 自动调用 `LazyServiceRegistrar::forcePersist(true)`）。完成后立即在全局命名空间卸载临时挂载，实现全局 `/proc/self/mountinfo` 零残留，并通过 `pidfd_open` 监控存活以支持意外退出自动重注。

OTA 下载、校验与写入期间，当前活动槽的 `boot`、`abl`、`xbl` 与 LUN4 GPT 保持一字节未动；中途断电或取消均可无损回到当前系统。

### 2. Fail-Closed 切槽拦截与自动迁移流水线

OTA 开始前，`libpabl_ue_hook.so` 拦截 `setSlotAsUnbootable(target_slot)` 并发起 `PRE_OTA`，触发 `ota_pre_start` 同步门禁插件。全部写入与校验完成后，拦截 `setActiveBootSlot(target_slot)` 并发起 `MIGRATE`：

1. 预检 `pinned/` 下全部固定镜像完整性、`.sha256` 与分区尺寸，并调度 `ota_pre_migrate` 门禁插件。
2. 核验运行时 GPT 非 `legacy-hole` 状态。
3. 将新槽纯净原厂 `abl_<target>`、`xbl_<target>` 原子备份至 `/data/adb/pabl_ota/stock/slot_<target>/` 供下次增量 OTA 使用。
4. 暂存原厂 `boot_<target>` 并校验其 1032 字节 OEM AVB 公钥与当前活动槽一致，随后封装当前活动槽（或 `pinned/pabl_fb.img`）的 PABL-FB 前端为无损 `TrailingBoot` 写回 `boot_<target>`，并完成 CRC32 与 SHA-256 双重回读验证。
   - 在覆写 `boot_<target>` 前，`pabld` 按 AOSP `libavb` 规范计算双槽整链 VBH（`"PVH2"`）更新至 `misc+0x3000` 并镜像至 `/data/adb/pabl_ota/work/noavb_vbh.bin`（开机与 `init-baseline` 亦自动执行 `sync-vbh`）。算法细节与回退规则见 [NO_AVB 场景下的 Android 引导实现与限制](../android-no-avb-boot.md#标准-aosp-libavb-整链-verifiedboothash-计算与双槽-misc0x3000-协调)。
5. 动态解析并临时解除目标分区 `force_ro` / `BLKROSET`，回填 `pinned/` 镜像并全盘回读校验 SHA-256。
6. 调度 `ota_post_migrate` 门禁插件（内置 `ksud_init_boot` 插件先备份目标槽原厂 `init_boot` 再调用 `ksud boot-patch --ota`；其余插件按优先级执行）。任一 `fail_closed` 插件报错即中止切槽并触发 `ota_migrate_failed`。
7. 以上全部成功后才放行真正的 `setActiveBootSlot(target_slot)`，并异步触发 `ota_slot_switched`。

> [!CAUTION]
> **切勿在未准备完整原厂基线与可用 NO_AVB `abl`/`xbl` 镜像的情况下强制修改槽位或跳过迁移校验；在未还原全套原厂签名镜像与原厂 GPT 前也严禁回锁 Bootloader，否则新旧槽均可能失去 NO_AVB 引导能力并触发无法启动。**

## `init_boot` 与 KernelSU 自动修补

由于 PABL-FB 占据 `boot` 前端，KernelSU App 无法自动识别 KMI，模块默认启用 `ksud_patch_ota=1` 与 `ksud_restore_init_boot=1`：

- 切槽前修补（`ksud_patch_ota=1`）：`ksud_kmi=auto` 时优先取 `ksud boot-info current-kmi`，回退解析 `uname -r`。迁移末尾先归档原厂 `init_boot_<target>`，再经 `pabld block-exec-rw` 执行 `ksud boot-patch --ota --kmi <kmi> --flash`（日志见 `logs/ksud_patch.log`）。任一环节失败即 fail-closed 拦截切槽。
- 活动槽基线导出（`ksud_restore_init_boot=1`）：若安装前已修补当前槽且缺少原厂 `init_boot` 备份，启动或执行 `pabld restore-init-boot` 时会拷贝物理 `init_boot_<active>` 至临时文件并调用 `ksud boot-restore` 无损还原至 `stock/slot_<active>/init_boot.img`，不触碰物理分区、不丢失 Root。

关闭自动修补：`pabld config-set --ksud-patch-ota 0`（或通过 WebUI / `config.conf` 修改）。

## 可选分区固定（如第三方 Recovery）

默认 `pinned_partitions=abl,xbl`；设为 `pinned_partitions=none` 可跳过所有启动链基线检查与写回。具备独立 `recovery_a`/`recovery_b` 的设备可按如下方式保留 TWRP / OrangeFox：

```sh
/data/adb/modules/pabl_ota_bridge/bin/pabld config-set --pinned-partitions abl,xbl,recovery
```

- 启用前需先刷入第三方 Recovery，`pinned/recovery.img` 与双槽 `stock/` 合计约占用 200~300 MiB `/data` 空间。
- 若需立即支持增量 OTA，使用 `pabld init-baseline --stock-recovery <path>`（或通用参数 `--stock-part` / `--pinned-part`）导入对应版本的原厂镜像。

## 构建、安装与 Day-0 部署

### 1. 编译打包与安装判定

在 WSL2 中（需准备 Android NDK r29，默认 `$HOME/ndk/android-ndk-r29`）执行：

```bash
bash android_ota/build_module.sh
```

产物输出至 `android_ota/output/pabl_ota_bridge.zip`（同步至 `output/target/common/pabl_ota_bridge.zip`）。安装流程含两层判定：

- OTA 忙碌门禁与 GPT 迁移：`customize.sh` 首先调用 `pabld ota-check`，若 OTA 正在迁移、已完成待重启或 `update_engine` 正占用块设备则直接 `abort`；随后运行 `pabld migrate-gpt --apply`，检测到 `legacy-hole` 时先备份并原地迁移，强制冷安装重启生效。
- 条件热安装（免重启）：未触发 GPT 迁移、管理器支持热安装、运行态/已安装版/新包 `archVer` 一致（当前 `archVer=3`）且 `sepolicy.rule` 字节一致时，由 `hotinstall.sh` 停止旧服务、原子替换 `/dev/pabl_ota/`、以 `--force-reinject` 拉起新守护进程并等待 `wait-ready --require-hook`；其余情况自动回退为冷安装重启。

### 2. Day-0 基线导入

刷入 PABL-FB 与可用 NO_AVB `abl`/`xbl` 并开机后安装模块，`customize.sh` 会自动执行 `pabld capture-pinned` 将现役 `abl`/`xbl` 存入 `/data/adb/pabl_ota/pinned/`（不触碰 `stock/`）。全量 OTA 随即就绪；增量 OTA 按手头备份二选一：

- 路径 A（保留纯净原厂镜像，立即可用增量 OTA）：

  ```sh
  /data/adb/modules/pabl_ota_bridge/bin/pabld init-baseline \
    --stock-abl /data/local/tmp/stock_abl_b.img \
    --stock-xbl /data/local/tmp/stock_xbl_b.img \
    --stock-boot /data/local/tmp/stock_boot_b.img
  ```

- 路径 B（未留存当前版本原厂备份）：切勿将已替换的现役分区导入 `stock/`（内置脏基线拦截会主动拒绝；原生支持 NO_AVB 的原厂镜像才可附加 `--stock-is-native-noavb`）。直接执行一次全量 OTA 即可自动归档纯净原厂基线并切换为无损 `LOSSLESS_V2` 容器。

### 3. 状态检查、日志与常用路径

```sh
/data/adb/modules/pabl_ota_bridge/bin/pabld status
/data/adb/modules/pabl_ota_bridge/bin/pabld verify-boot /dev/block/by-name/boot_b
```

- 动态模块描述：`pabld` 自动原子更新 `module.prop` 的 `description=`（如 `[Status: Baseline ✅ | Pinned ✅ | VBHash ✅]`，`VBHash ✅` 要求 `misc+0x3000` 当前槽 `chain_ok=1` 且与运行态 `ro.boot.vbmeta.digest` / `ro.boot.veritymode` 一致；存在高于当前版本的更新提示时附加 `Available FW ⬆️`）。
- 配置文件：`/data/adb/pabl_ota/config.conf`（`pinned_partitions`、`check_oem_pubkey`、`use_pinned_pabl_fb`、`ksud_restore_init_boot`、`ksud_patch_ota`、`ksud_kmi`、`update_manifest_url`、`device_id`）。
- 日志文件：`/data/adb/pabl_ota/logs/{pabld,service,ksud_patch,ksud_restore}.log`。
- 状态与镜像：`/data/adb/pabl_ota/work/noavb_vbh.bin`、`/data/adb/pabl_ota/last_migration.txt`、`/data/adb/pabl_ota/last_error.txt`。
- 全量子命令与参数见 [pabld 命令手册](pabld-cli.md)。

## 自更新与极简 WebUI

模块通过 `module.prop` 的 `updateJson` 对接多设备清单 `update.json`（`schemaVersion: 2`，支持 `devices` 与 `aliases`，由 `scripts/generate_update_json.py` 生成；`versionCode` 取自 `git rev-list --count HEAD`，版本名取自根目录 `VERSION`）。内置零依赖单页 WebUI 位于 `android_ota/module_template/webroot/`：

- 展示模块/固件版本、`Primary Boot OS` 与 `misc+0x2000` 更新提示；提供一键 `Reboot to PABL-FB`（写入 `misc+0x1000` 一次性标志并重启）。
- 支持多语言切换（`i18n.js` 按需加载 `locales/en.js` 与 `locales/zh-CN.js`），启动时经 `pabld webui-init --json` 合并获取状态与配置。
- 在线刷入 PABL-FB 前段时严格校验设备 `aliases` 匹配与 64 位 SHA-256，由 `pabld fetch-url` 流式下载（绕过 WebView CORS，支持继承反代前缀），先写非活动槽再写活动槽并保留 `0x7FF000` `PABT` 元数据。
- 本地镜像与插件选择统一使用 `pabld list-dir` 单层浏览弹窗（绕过 FUSE，直读 `/data/media/0`）与 SAF `stage-b64` stdin 流式上传。
- 支持策略配置、原厂 `init_boot` 影子导出、镜像导入以及插件管理（安装/启停/配置/沙箱 `<iframe srcdoc>` 页面）。
- 首次打开弹出带 10 秒倒计时的非商业许可声明弹窗；顶部提示横幅在 `ksud_restore_init_boot` 开启时显示。

## WebUI 维护流程与构建门禁

文件位置：`android_ota/module_template/webroot/{index.html,i18n.js,logo.svg,locales/en.js,locales/zh-CN.js}`（不进入 WSL2 `$WORK_DIR`，由 `build_module.sh` 原地打包）。注意宿主机 Fastboot 预览器 `tools/fastboot_ui_sim/web/index.html` 与模块 WebUI 完全独立。

必须遵守的硬门禁：

- i18n 1:1 对齐：`index.html` 引用的全部键（及 `page.title`）必须在 `locales/en.js` 与 `locales/zh-CN.js` 同时定义且无死键，对象字面量须为严格合法 JSON。
- Shell 安全与零残留：传给 `ksu.exec()` 的任何路径或用户输入必须经过 `shQuote()` 转义；严禁添加 `system/` 目录或恢复 `action.sh`。
- 兼容与防回流：保留 `build_module.sh` 中对已移除旧接口的防回流校验，在线刷入须保留设备匹配与 SHA-256 强制门禁，新增 `pabld` 子命令能力时兼顾旧版回退路径。
- 验证与交付：所有改动保持纯 LF（`\n`）；同步更新 `test_pabld_*.c` 或内嵌断言后，在 WSL2 执行 `bash <WSL_REPO_ROOT>/android_ota/build_module.sh`，确认单测、`i18n_parity` 与 zero `system/` ZIP 校验通过，随后在 Windows 侧提交 Git。
