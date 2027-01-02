# 构建、校验、目录结构与刷入指南

[返回 README](../README.md)

本文档提供仓库目录说明、WSL2 Ubuntu 22.04 编译与自动化校验步骤，以及将构建产物刷入设备的具体方式。

## 1. 目录结构

```text
.
├── .github/workflows/
│   ├── build-firmware.yml # 独立固件构建工作流（支持手动指定机型与 workflow_call 复用，不连带构建 OTA 模块）
│   ├── build-ota.yml      # 独立 Android OTA Bridge 模块构建与宿主单测工作流（支持手动触发与 workflow_call 复用）
│   ├── nightly.yml        # UTC+8 00:00 定时增量 Nightly 调度与不可变标签 Pre-release 发布工作流
│   └── release.yml        # 统一正式发布编排工作流（并行复用固件与 OTA 工作流，打 Tag、发 Draft Release 并同步 update.json）
├── config/devices/
│   ├── qcom_dxe_guids.json       # 跨机型共享的高通闭源 DXE 驱动目录名与 FILE_GUID 注册表
│   └── <soc>/<device>.json       # 声明式设备构建、固件提取基线、OEM 能力与自动化校验配置
├── docs/                 # 分类技术文档
├── src_overlay/          # 覆盖至 mu_aloha_platforms 的平台配置、源码修改、补丁与设备 DXE
│   ├── Platforms/
│   │   ├── AndromedaPkg/ # FB 3x 字体、开源 HII FontDxe、SimpleFbDxe D-Cache flush、BDS 直通 LinuxLoade
│   │   ├── PakalaPkg/    # SM8750 平台包与 Device/<vendor>-<model>/ 设备目录
│   │   └── QcomModulePkg/# Core（LinuxLoader / Fastboot UI / TrailingBoot）与 OemPlatformLib
│   ├── Silicon/QC/Sm8750/
│   └── build_cfg/        # 上游 PostBuild.py 使用的 SoC 打包参数
├── scripts/
│   ├── setup_wsl_env.sh          # 初始化并校验锁定上游提交、关键子模块、NuGet 与 Python 3.11 依赖
│   ├── init_mu_submodules.sh     # 浅克隆锁定提交的 mu_aloha_platforms 与 15 个必需子模块（跳过冗余嵌套历史）
│   ├── requirements.lock.txt     # 锁定的 Python 3.11 依赖版本清单
│   ├── device_config.py          # 解析并导出 config/devices/<soc>/<device>.json 配置
│   ├── build.sh                  # 唯一构建入口与派发器（全局 flock 锁与状态查询、目标解析、冲突校验、串行调度与日志留存）
│   ├── build_device.sh           # 单设备固件内部构建脚本（由 build.sh 调度；同步 src_overlay、BootShim、镜像打包与 update.json）
│   ├── generate_update_json.py   # 读取 VERSION、提交计数与镜像 SHA-256 生成 update.json
│   ├── package_release.py        # 按设备配置整理 dist 发布目录并打包 _intermediates.zip
│   ├── ci_plan.py                # CI 矩阵解析与 Nightly 路径变更分类器（区分单设备、平台/SoC 共享、全量固件与 OTA 模块）
│   ├── ci_nightly_publish.py     # Nightly Pre-release 发布助手（创建不可变 nightly-YYYYMMDD-<sha> 标签与新 Pre-release，沿用未变更机型资产、合并 SHA256SUMS.txt 并清理旧 Nightly）
│   ├── gpt_tool.py               # LUN4 GPT4 解析、CRC32 校验修复、差异比对与零空洞更名（noavb-rename / restore）工具
│   ├── no_avb_preinit.c          # 独立 AArch64 预初始化助手（用于 NO_AVB 场景二阶段 fstab 绑定）
│   ├── verify_rebuilt_images.py  # 按设备配置驱动的多维度校验脚本（Core + OEM 能力矩阵 + 硬件补丁）
│   ├── verify_oem_rot.py         # 在线/离线校验 OEM RoT、FRS devinfo 状态与 KMKD 密钥链
│   ├── check_abl_noavb.py        # 一键拆解 abl LinuxLoader.efi 检索 UTF-16LE L"vbmeta_a"/L"vbmeta" 快速初筛 NO_AVB 支持（必要不充分条件）
│   ├── extract_logfs.py          # 从导出的 logfs 镜像提取启动与内核崩溃日志
│   ├── firmware_archive.py       # 从 .tgz/.tar.*/.zip 线刷包按需快速提取轻量镜像（跳过 super.img 与整包解压）
│   ├── payload_extract.py        # 基于 HTTP Range 流式从远程/本地 Android A/B OTA payload 卡刷包按需提取分区或最小种子输入
│   ├── extract_dxe.py            # 按设备 JSON 与 DXE.dsc.inc/DXE.inc 声明统一提取修补原厂 DXE、校验哈希并支持导出最小种子包
│   ├── resolve_xiaomirom.py      # 按代号与 ROM 识别号从 xiaomirom.com 解析首选卡刷包直链（UNIX 风格 stdout/退出码）
│   ├── publish_seed.py           # 串联导出、本地回验并上传最小固件种子包至私有 GitHub Release
│   ├── unpack_and_extract.py     # 参考/固件解包与新机移植探查工具
│   └── sahara_900e_dump.py       # 900E Sahara 内存转储脚本
└── README.md
```

## 2. 构建与校验（WSL2 Ubuntu 22.04）

完整 EDK2 源码树与编译中间产物保留在 WSL2 ext4 工作区，构建脚本会自动同步 `src_overlay/` 并按 AOSP 风格的产品/目标层级回写至 `output/`：

```text
output/
├── logs/
│   └── <run_id>/                            # build.sh 每次派发的各目标完整构建日志
├── target/
│   ├── common/
│   │   └── pabl_ota_bridge.zip
│   └── product/
│       └── <soc>/<device>/<variant>/        # 默认 sm8750/lenovo-tb522/nosb_debug/
│           ├── images/
│           │   └── uefi_tb522_nosb_v4.img
│           ├── intermediates/
│           │   ├── SM8750_EFI_TB522_NOSB.fd
│           │   ├── tb522_sm8750_mojito.dtb
│           │   └── verification_report.json
│           └── update.json
└── dist/
    └── <soc>/<device>/                      # 执行 package_release.py 后生成的精简发布包
```

统一构建入口 `scripts/build.sh` 为本地开发与自动化构建的唯一调度入口，通过逗号分隔的 `--target <t1,t2,...>` 串行调度具体目标，底层分别调用 `scripts/build_device.sh --device <soc>/<device>`（设备固件）与 `android_ota/build_module.sh`（OTA 模块）：

- 支持的目标：具体设备 `<soc>/<device>`、`ota_module`、`all_devices`（默认设备集合）与 `all`（默认设备集合 + `ota_module`）。未传入目标或目标列表为空时仅显示帮助信息，不会自动触发全量构建。
- `analysis_only` 档案只供提取。`experimental` 档案需显式指定目标，默认列表、全量展开和 CI 矩阵均排除它们。用 `bash scripts/build.sh --list-targets --include-experimental` 查看实验档案。`--dry-run` 只解析计划，不占用构建锁。
- 可选的 `build_policy` 由设备 JSON 定义。`exclusive` 要求单独构建，`require_clean` 禁止增量，`variants` 限定构建和验证允许的变体。`allow_update_json: false` 优先于环境变量。未设置策略的设备沿用默认行为。
- `precheck` 和 `verify_hook` 相对于 `scripts/devices/<device>/` 解析。前者接收 `--check-tree <暂存目录>`，后者的 `verify(cfg, boot, outer, inner, ll_pe, extract_profile)` 返回附加校验结果。`firmware_extract.source_dxe_sha256` 用于在应用配方前核对原厂驱动摘要。
- 冲突校验与执行顺序：`all` 与任意其他目标同时出现或 `all_devices` 与具体设备同时出现时直接返回退出码 1 并提示冲突；实际构建始终先串行构建设备固件，最后构建 `ota_module`（`ota_module` 固定执行全量干净构建）。
- 全局互斥锁与状态查询：`scripts/build.sh` 为全部构建目标统一接管基于内核 `flock` 的全局互斥锁（默认锁文件位于 WSL2 ext4 的 `$WORK_DIR/.pabl_build.lock`，可通过 `PABL_BUILD_LOCK_FILE` 覆盖），防止多个操作者或 AI Agent 并发改写 `$WORK_DIR`、`src_overlay/` 自动生成文件与中间产物；底层 `scripts/build_device.sh` 与 `android_ota/build_module.sh` 不单独加锁，因此本地构建应统一通过 `scripts/build.sh` 触发（透传 `BUILD_TARGET`、`BUILD_FLAVOR`、`BUILD_VARIANT`、`GENERATE_UPDATE_JSON`、`EXPORT_PATCH`、`PABL_BUILD_CALLER` 等环境变量），发起构建前建议先运行 `bash scripts/build.sh --lock-status` 检查锁状态（退出码 `0` 表示空闲、`75` 表示被占用并打印持锁者 PID、当前目标、启动时间与日志路径）。
- 锁冲突策略：默认采用阻塞排队等待（直到前序构建完成或异常退出由内核自动释放锁）；传入 `--no-wait` 时遇锁立即以退出码 `75` 返回，传入 `--lock-timeout <秒>`（别名 `--timeout <秒>`，亦可通过 `PABL_BUILD_LOCK_TIMEOUT` 指定，`0` 等效于 `--no-wait`）时最多排队等待指定秒数，超时后以退出码 `75` 退出。`--help`、`--list-targets`、`--dry-run` 与 `--lock-status` 均为只读操作，不会阻塞或抢占锁。
- 常用参数：`--clean`（默认）/ `--incremental`（仅作用于设备目标，`ota_module` 始终为 `CLEAN`）、`--dry-run`（展平 `all` / `all_devices` 并以极简对齐表格预览执行计划）、`--quiet`（抑制内部编译日志上屏，完整历程写入 `output/logs/<run_id>/`，仅在非零退出时输出尾部日志与日志路径）、`--fail-fast`（默认，遇错即停）/ `--ignore-errors`（编完全部目标后汇总失败项并以退出码 1 结束）、`--lock-status`、`--no-wait`、`--lock-timeout <秒>`、`--list-targets` 与 `-h` / `--help`。

```bash
# 1. 首次初始化 WSL2 构建环境（克隆 mu_aloha_platforms、创建隔离的 $WORK_DIR/venv 并安装 Python 3.11 依赖、nuget 与 Linux Node.js LTS）
bash scripts/setup_wsl_env.sh
```

所有 EDK2 / Stuart Python 依赖（`edk2-pytool-extensions`、`edk2-pytool-library`、`cryptography`、`xmlschema`、`fdt`、`backports.zstd` 等）均通过 `scripts/setup_wsl_env.sh` 严格隔离安装于 `$WORK_DIR/venv`（默认 `$HOME/edkii_tb522_work/venv`，禁用系统与 `~/.local` user-site 包），不要使用 `pip install --user` 安装 EDK2 依赖，以免新版 `cryptography` 遮蔽 Ubuntu 系统 `python3-cryptography` 并导致 `landscape-sysinfo` 等系统工具报错。`scripts/build_device.sh` 在执行提取检查与编译前会自动校验并激活该虚拟环境；手动运行 `scripts/extract_dxe.py` 或 `scripts/payload_extract.py` 处理 zstd 压缩 OTA 包时，也可直接使用 `$HOME/edkii_tb522_work/venv/bin/python3`。

```bash
# 2. 检查当前全局构建锁状态（0=空闲，75=有构建进行中）与全部可用目标
bash scripts/build.sh --lock-status
bash scripts/build.sh --list-targets

# 3. 预览解析后的构建计划（不实际编译也不占锁）
bash scripts/build.sh --target all --incremental --dry-run

# 4. 提取锁定基线原厂 DXE 缓存中间件并干净构建指定设备（可选逗号追加 ota_module；遇锁默认排队，可加 --no-wait 或 --lock-timeout 60）
python3 scripts/extract_dxe.py --device sm8750/lenovo-tb522 --firmware <path_to_TB522_Readback_or_ROM> --skip-if-cached
bash scripts/build.sh --target sm8750/lenovo-tb522 --clean
# 一次串行构建全部设备固件与 OTA 模块（静默模式，完整日志写入 output/logs/）：
bash scripts/build.sh --target all --clean --quiet
# 仅构建 Android OTA Bridge 模块：
bash scripts/build.sh --target ota_module

# 日常增量开发编译可使用（切换同包下的不同设备时会自动清理 Build/<Pkg> 缓存）：
bash scripts/build.sh --target sm8750/lenovo-tb522 --incremental

# 5. 校验生成的镜像、OEM 能力边界与硬件补丁（需确认输出 ALL VERIFICATION CHECKS PASSED.）
python3 scripts/verify_rebuilt_images.py
python3 scripts/verify_rebuilt_images.py --device-spec sm8750/lenovo-tb522
python3 scripts/verify_rebuilt_images.py --all-built

# 6. 可选：按设备配置归档产物到 output/dist/<soc>/<device>/
python3 scripts/package_release.py --device-spec sm8750/lenovo-tb522 --generate-update-json
```

在 Windows 侧亦可直接调用 WSL2 触发构建、校验与打包：

```powershell
wsl -d Ubuntu-22.04 -e bash <WSL_REPO_ROOT>/scripts/build.sh --target sm8750/lenovo-tb522 --clean
python scripts/verify_rebuilt_images.py --all-built
python scripts/package_release.py --device-spec sm8750/lenovo-tb522 --generate-update-json
```

### 编译期自动生成的中间源码与 `build_device.sh` 流水线阶段

每次设备固件构建均由 `scripts/build.sh --target ...` 派发至内部脚本 `scripts/build_device.sh`，从仓库 `src_overlay/` 覆盖同步到 WSL2 ext4 工作区 `$WORK_DIR/mu_aloha_platforms/`：

- `src_overlay/Platforms/QcomModulePkg/`：先以 `$WORK_DIR/clo_abl_edk2/QcomModulePkg/` 为 CLO 基线并恢复 `$WORK_DIR/mu_libufdt`，再用 `src_overlay/Platforms/QcomModulePkg/` 覆盖。
- `src_overlay/Silicon/QC/Sm8750/`：`--clean` 时按设备 JSON 的 `silicon_seed_from`（如 `Silicon/QC/Sm8850/QcomPkg`）播种后再覆盖。
- `src_overlay/patches/` 例外：已加入 `.gitignore` 并在同步时被 `--exclude=patches` 排除；`scripts/build_device.sh` 步骤 `[2/6]` 默认跳过导出（`EXPORT_PATCH=0`），仅在手动指定 `EXPORT_PATCH=1` 时对比 `$WORK_DIR/clo_abl_edk2/QcomModulePkg` 与 `$WORK_DIR/mu_aloha_platforms/Platforms/QcomModulePkg` 反向导出至 `src_overlay/patches/qcom_fastboot_esp_menu.patch`。
- `extracted/<soc>/<device>/` 本地未追踪提取缓存（可选）：已加入 `.gitignore`。当通过统一提取脚本 `scripts/extract_dxe.py --device <soc>/<device>`（支持传入原厂 `.tgz`/`.zip` 线刷包、远程 HTTP(S) 或本地 Android A/B OTA `payload.bin` 卡刷包、9008 分区读回目录或通过 `--export-seed` 导出的最小未打补丁种子包，并配合 `--skip-if-cached`）按锁定基线生成本地 DXE 与 Android 设备树缓存中间件后，`scripts/build_device.sh` 步骤 `[1/6]` 会在同步 `src_overlay/` 之后自动将其叠加至 `$WORK_DIR/mu_aloha_platforms/Platforms/<Pkg>/Device/<device>/`（排除 `.extract_stamp.json` 等元数据），从而跳过重复提取以加速编译。当需要从限速 CDN 托管的全量卡刷包（`ota_full-*.zip`）流式提取镜像或直接喂给种子生成器时，亦可使用 `scripts/payload_extract.py`（默认启用并发分块 HTTP Range 与稀疏 `vendor_boot` DTB 读取，仅拉取数 MiB 即可完成种子输入提取与 SHA-256 校验）。

以下中间源码在编译期由 `scripts/build_device.sh` 自动生成，请勿手改。除 `PablI18nIds.h` / `PablI18nData.h` 外，其余均直接写入 `$WORK_DIR` 且不回写 `src_overlay/`（已在 `.gitignore` 中忽略）：

| 阶段 | 输入 / 生成脚本 | 产物与去向 |
| --- | --- | --- |
| `[0/6]` | — | 上游提交校验 |
| `[0.5/6]` | `scripts/no_avb_preinit.c` | 编译为 `$WORK_DIR/no_avb_preinit.elf` 与 `NoAvbPreInitBlob.h.tmp` -> `$WORK_DIR/mu_aloha_platforms/Platforms/QcomModulePkg/Library/BootLib/NoAvbPreInitBlob.h` |
| `[0.6/6]` | `VERSION` + Git 提交计数/SHA | `FastbootVersionInfo.h.tmp` -> `$WORK_DIR/mu_aloha_platforms/Platforms/QcomModulePkg/Library/BootLib/FastbootVersionInfo.h`（宿主机模拟器另在 `tools/fastboot_ui_sim/build/gen_include/` 生成副本） |
| `[0.7/6]` | `src_overlay/Platforms/QcomModulePkg/Resources/pabl_i18n.json` + `scripts/gen_pabl_i18n.py` | `src_overlay/Platforms/QcomModulePkg/Include/Library/PablI18nIds.h` 与 `Library/PablI18nLib/PablI18nData.h`（随 `src_overlay/` 同步入 `$WORK_DIR`） |
| `[0.75/6]` | 设备 JSON（可选 `no_avb_vbh`）+ `scripts/gen_noavb_vbh_header.py` | `NoAvbStockVbh.h.tmp` -> `$WORK_DIR/mu_aloha_platforms/Platforms/QcomModulePkg/Library/avb/NoAvbStockVbh.h` |
| `[0.8/6]` | `Resources/fastboot_help.json` + `FastbootCmds.c` / `OemPlatformLib*.c` + `oem_profile` + `scripts/gen_fastboot_oem_help.py` | `FastbootOemHelpGen.h.tmp`（含 `CmdOemHelp()` 与机型裁剪帮助表）-> `$WORK_DIR/mu_aloha_platforms/Platforms/QcomModulePkg/Library/FastbootLib/FastbootOemHelpGen.h` |
| `[1/6]` | — | 同步 `src_overlay/`（及可选的本地 `extracted/<soc>/<device>/` 提取缓存）并将上述临时头文件写入 `$WORK_DIR` |
| `[2/6]` | — | 可选导出 `qcom_fastboot_esp_menu.patch`（默认跳过，`EXPORT_PATCH=1` 启用） |
| `[3/6]`~`[6/6]` | — | 子模块 / BaseTools / BootShim / Stuart 编译并打包 BootImg v4 镜像回写 `output/target/product/<soc>/<device>/<variant>/{images,intermediates}/` |
| `[7/7]` | — | 按设备配置生成 `update.json` |

`ota_module` 目标由 `scripts/build.sh` 独立派发至 `android_ota/build_module.sh` 执行全量编译、主机单元测试并同步产物至 `output/target/common/pabl_ota_bridge.zip`。

## 3. 刷入与测试

> [!IMPORTANT]
> 操作前必须先备份原厂 `boot` 分区与 LUN4 `gpt_main4` 分区表，如果更换了 `abl` 固件则需要一同备份。如有可能，进行全分区备份。
>
> 若已启用尾随内核共存布局并希望在不覆盖内核的情况下更新 Post-ABL Fastboot，请使用 `fastboot flash pabl_fb`；在 PABL-FB 内 `fastboot flash boot` 与 `fastboot erase boot` 会自动保护前段固件并重定向至尾随内核区，如需整分区覆盖或恢复完整原厂镜像，请使用 `fastboot flash raw_boot`。
>
> 在相同系统版本与安全补丁级别的槽位上，原厂 Android 与当前版 PABL-FB 之间的双向切换与回退均已支持保留 `/data` 用户数据（还原原厂 LUN4 GPT 时请确认活动槽位与目标系统一致；改动引导分区前仍建议提前备份个人数据）。

> [!CAUTION]
> **在 EDL（9008）模式下操作时，务必确认只写入当前活动槽位的 `boot_a` 或 `boot_b` 分区；误刷或误擦除 XBL、ABL、GPT 等关键引导分区，或在未备份的情况下破坏设备唯一出厂分区，可能导致设备永久变砖或不可逆损坏。**

### 通过 EDL（9008）刷入

进入高通 9008 下载模式后，使用 EDL 刷机工具将 `output/target/product/sm8750/lenovo-tb522/nosb_debug/images/uefi_tb522_nosb_v4.img` 写入当前活动槽位的 `boot_a` 或 `boot_b` 分区即可。

### 在本 Fastboot 内直接更新

若设备当前已经运行本项目的 Post-ABL Fastboot 界面，且槽位尾随区已刷入 Android/Linux 内核（`kernel_boot`），请使用 `pabl_fb` 仅就地更新前段固件并保留尾随内核：

```powershell
fastboot flash pabl_fb output/target/product/sm8750/lenovo-tb522/nosb_debug/images/uefi_tb522_nosb_v4.img
```

如需覆盖整个 `boot` 分区（例如彻底还原原厂完整 `boot.img` 或覆盖未安装 PABL-FB 的槽位）：

```powershell
fastboot flash raw_boot <stock_boot.img>
```

## 4. LUN4 GPT4 解析、修复与零空洞更名布局（`gpt_tool.py`）

仓库与 Release 均随附零外部依赖的 `gpt_tool.py`（位于 `scripts/gpt_tool.py`）。工具用于校验、比对、修复损坏的 Header/Array CRC32，并基于用户从本机导出的原厂 `gpt_main4.bin` 现场生成适配自身硬件 LBA 布局的零空洞更名 GPT4（`noavb-rename` 模式：将 `vbmeta_a` 更名为 `xbmeta_a` 并设为非活动 `TypeGUID`，若存在 `pvmfw_a`/`pvmfw_b` 则分别更名为 `qvmfw_a`/`qvmfw_b`；保持连续表项索引与 `vbmeta_b` 不变，彻底规避高通原厂 ABL `PatchGpt` / `UpdatePartitionAttributes` 遇到中间全零空洞时的截断与索引漂移变砖缺陷）；同时也支持 `restore` 模式无损还原为原厂分区名，以及直接解析未展开 `last_parti` 的产线原厂 `gpt_main4.bin` 模板：

- 通过 `--fastboot-both` 可直接生成小米/高通原厂 Fastboot（`fastboot flash partition:4`）原生接受的 45,056 字节双端 `Fastboot_GPT_both4_<A|B>.bin`（无中间空洞，可安全通过原厂 Fastboot 在不擦除 LUN 数据的前提下自动展开 `last_parti`）。
- 通过 `--patch-xml` 可传入高通 `patch4.xml` 或回读 `rawprogram4.xml`（若 XML 含具体数值则自动检测并填充 LUN4 总扇区数；若为带 `NUM_DISK_SECTORS` 符号占位符的产线 `patch4.xml` 且输入尚未展开，工具会自动校验偏移与 CRC 规则兼容性，并一并生成配套 `Both_GPT_backup4_*.bin`、仅含主备表写入项的 `rawprogram4_gpt_<A|B>.xml` 以及仅含 `DISK` 修补项的 `patch4_disk.xml` 供 9008 使用）。
- 旧版打洞布局用户升级：已使用旧版删去 `vbmeta_a` / `pvmfw_a` / `pvmfw_b` 空洞布局的设备，安装新版 `pabl_ota_bridge.zip` 时会由 `customize.sh` 自动备份原 GPT4 并迁移至零空洞更名布局，也可随时在 Android 执行 `pabld migrate-gpt --apply` 或在 PABL-FB 执行 `fastboot oem migrate-gpt`。

```powershell
# 查看分区表概览、CRC 状态、布局分类（stock / noavb-rename / legacy-hole）、当前活动槽位与关键分区 LBA
python scripts/gpt_tool.py inspect stock_gpt_main4.bin

# 校验签名、双端 CRC32、LBA 边界、无重叠、无中段全零空洞以及 A/B TypeGUID 一致性
python scripts/gpt_tool.py verify stock_gpt_main4.bin

# 推荐（Xiaomi/Qualcomm 原厂 Fastboot 免 9008 刷写）：生成 45056B 零空洞更名双端 gpt_both4（按当前活动槽刷入对应 A 或 B）
python scripts/gpt_tool.py patch gpt_main4_original.bin --both --fastboot-both --out-dir patched_gpt
fastboot flash partition:4 patched_gpt/Fastboot_GPT_both4_B.bin

# 9008/EDL 刷写：传入符号版 patch4.xml 时自动生成成对 main/backup 分区表、rawprogram4_gpt_*.xml 与 patch4_disk.xml
python scripts/gpt_tool.py patch gpt_main4_original.bin --both --patch-xml patch4.xml --out-dir patched_gpt

# 若输入为真机已展开的 gpt_main4.bin（或附带 --disk-sectors / 回读 rawprogram4.xml），生成可直接单刷的 main/backup
python scripts/gpt_tool.py patch stock_gpt_main4.bin --both --with-backup --out-dir patched_gpt

# 将零空洞更名 GPT（或零属性出厂 gpt_main4/gpt_both4）还原为带合法 A/B 属性位的原厂恢复镜像
python scripts/gpt_tool.py patch renamed_gpt_main4.bin --mode restore -o restored_stock_gpt_main4.bin
python scripts/gpt_tool.py patch gpt_main4_or_both4_original.bin --mode restore --both --fastboot-both --out-dir restore_gpt

# 仅修复手改分区表后的 CRC32（若为未展开 last_parti 的产线模板可附加 --disk-sectors）
python scripts/gpt_tool.py patch broken_gpt_main4.bin --mode fix-crc -o fixed_gpt_main4.bin
```

> [!CAUTION]
> **刷入通过 `gpt_tool.py` 或模板生成的 GPT 前，务必先使用 `verify` 确认无重叠或越界错误并完整备份原厂 GPT；严禁将未展开 `last_parti` 的产线 `gpt_main4` 脱离配套 `gpt_backup4` 与 `patch4_disk.xml` 单独强刷进 9008，也严禁在 EDL 模式下刷入与当前 UFS Boot LUN（Slot A 对应 LUN 1 / `xbl_a`，Slot B 对应 LUN 2 / `xbl_b`）不匹配的槽位分区表，否则会导致设备无法启动或需要完整 9008 线刷救援甚至造成不可逆损坏。**

## 5. GitHub Actions 自动构建、Nightly 与 Draft Release

GitHub Actions 流水线拆分为四个职责清晰的工作流，并通过 `workflow_call` 复用共享构建逻辑：

- [.github/workflows/build-firmware.yml](../.github/workflows/build-firmware.yml)（固件纯构建）：支持手动触发（`workflow_dispatch`）与复用调用（`workflow_call`），按 `devices`（逗号分隔的 `<soc>/<device>`）或 `include_all_devices` 解析目标矩阵，完成干净编译、多维度校验与产物归档，不再连带触发 Android OTA Bridge 模块构建。
- [.github/workflows/build-ota.yml](../.github/workflows/build-ota.yml)（OTA 模块纯构建）：独立负责 Android OTA Bridge（`pabl_ota_bridge.zip`）的 WebUI 打包、NDK r29 交叉编译与宿主单元测试，支持手动单独运行及供 `release.yml` / `nightly.yml` 复用。
- [.github/workflows/nightly.yml](../.github/workflows/nightly.yml)（Nightly 按需构建与不可变标签 Pre-release）：于每日 `UTC+8 00:00`（`cron: "0 16 * * *"`）自动触发，亦支持手动触发（含 `force_build_all`、`dry_run` 与 `base_sha` 覆盖）。由 `scripts/ci_plan.py nightly` 以最新 `nightly-*` 标签（首次迁移时自动回退至旧 `nightly` 标签）指向的提交作为基线执行 `git diff --no-renames`：
  - 新增或修改单个设备适配（`config/devices/<soc>/<device>.json`、`src_overlay/Platforms/<Pkg>/Device/<device>/**`、`scripts/devices/<device>/**`）：仅构建受影响的对应机型。
  - 修改单个平台包、硅片或打包配置（如 `src_overlay/Platforms/WaipioPkg/**`、`src_overlay/Silicon/QC/Sm8450/**`、`src_overlay/build_cfg/sm8750.json`）：按设备 JSON 中的 `package` / `silicon` / `soc` 精准匹配受影响机型。
  - 修改全局固件共享层（`AndromedaPkg`、`QcomModulePkg`、`qcom_dxe_guids.json`、固件构建/校验/代码生成脚本、`VERSION` 等）：构建全部已配置机型。
  - 修改 OTA 模块路径（`android_ota/**`、`.github/workflows/build-ota.yml`）或固件与 OTA 跨界共享依赖（`NoAvbStockVbhRecord.c`、`QcomModulePkg/Include/**`、`gen_noavb_vbh_header.py`、`scripts/build.sh`、`VERSION`、`LICENSE`、`THIRD_PARTY_NOTICES.md`）：构建 OTA 模块（跨界文件同时触发全量固件）。
  - 仓库变量 `NIGHTLY_ALWAYS_BUILD_ALL` 为真（`true` / `1` / `yes` / `on`，不区分大小写）或首次运行尚无 Nightly 基线标签（或基线不可达）时：总是构建全部已配置机型与 OTA 模块。
  - 若无相关变更（例如仅修改文档或 `update.json`）且未启用强制全量：跳过所有构建与发布步骤并正常结束。
  - 构建成功后由 `scripts/ci_nightly_publish.py` 为本次运行创建全新的不可变标签 `nightly-YYYYMMDD-<short_sha>`（同日同提交重跑时自动追加 `-r<run_number>`，永不强推覆盖已有标签）与全新的 GitHub Pre-release（使发布时间始终跟随实际构建日期）；未变更机型的上次 Nightly 产物会经 SHA-256 校验后自动沿用至新 Pre-release，并与本次新产物合并生成 `SHA256SUMS.txt` 与说明表。新 Pre-release 发布成功后，再按仓库变量 `NIGHTLY_RETAIN_COUNT`（默认 `1`）清理被替代的旧 Nightly Pre-release 及远端旧标签（并自动退役历史遗留的 `nightly` 标签）；始终不修改 `main/update.json`。
- [.github/workflows/release.yml](../.github/workflows/release.yml)（统一正式 Draft Release 编排）：手动触发后统一生成构建时间戳，并行调用 `build-firmware.yml`（支持手动指定 `devices` 与 `include_all_devices`）与 `build-ota.yml`，全部通过后创建/复用 Git Tag（计算变更记录与贡献者时自动排除 `nightly` 与 `nightly-*` 标签）、汇总多设备产物与 `pabl_ota_bridge.zip` 生成 `update.json`、发布 Draft Release，并按 `sync_update_json` 选项将 `update.json` 同步回 `main`。
- `mu_aloha_platforms` 与关键子模块缓存：`build-firmware.yml` 的 `prepare` 在 `has_targets=true` 时通过 `actions/cache/restore@v4`（`lookup-only: true`）检查键为 `mu-aloha-submods-<MU_ALOHA_COMMIT>-<hash(scripts/init_mu_submodules.sh)>` 的只读开源缓存；仅在未命中时运行 `scripts/init_mu_submodules.sh` 对 9 个顶层子模块与 6 个 `MU_BASECORE` 一级子模块执行非递归 `--depth 1` 浅克隆并提前 `save`（不含 `stuart_update` 的 `CryptoPkg/Binaries`、`Build/`、`src_overlay/` 及私有固件种子），各并行 `build` 矩阵 job 仅执行 `actions/cache/restore@v4` 复原该干净树并直接跳过 `stuart --setup`。
- 闭源固件种子拉取：已移除仓库内闭源 `Binaries/` 追踪并声明 `firmware_extract` 的机型，会在固件 `build` 矩阵中通过 Actions Secret `FW_SEED_GH_TOKEN`（仅对私有种子仓库具备 `Contents: Read-only` 权限的 Fine-grained PAT）从私有种子仓库 Release（可通过 Repository Variables `FW_SEED_REPO` 与 `FW_SEED_TAG` 覆盖，默认 `<owner>/post-abl-fastboot-seeds` 与 `seeds-v1`；可选通过 `FW_SEED_PASSPHRASE` 解密 `.enc` 种子包）下载通过 `scripts/extract_dxe.py --export-seed` 导出的最小未打补丁种子归档（`seed_asset`），并在临时目录完成 SHA-256 强校验与补丁提取后立即销毁种子副本，不写入 `actions/cache`；未配置 `FW_SEED_GH_TOKEN` 的外部 Fork 在非严格模式（未显式指定 `devices` 且非 `release.yml`）下会自动跳过需种子的固件矩阵。
- 卡刷包直链解析助手：维护人员可使用 `scripts/resolve_xiaomirom.py --device <codename 或 soc/device> [--version <a.b.c.d.七位识别号>]` 从 `xiaomirom.com` 检索目标卡刷包（`.zip`）直链（兼容可选 `OS` 前缀；传入 `<soc>/<device>` 且省略 `--version` 时自动读取设备 JSON 中的 `firmware_extract.baseline_version`）。镜像严格按 `cdnorg.d.miui.com`（优先）-> `bkt-sgp*.aliyuncs.com`（次选）挑选；定位优先读取本地缓存的 `en/sitemap.xml`（默认 TTL 24 小时，位于 `~/.cache/pabl_xiaomirom/en_sitemap.xml`，可用 `--no-cache` 跳过），未直接命中下载页时按识别号推导区域抓取 `/rom/.../` 列表页（亦可用 `--rom-slug` 跳过 sitemap）；可选 `--check-head` 校验 HTTP 200/206 与 `Accept-Ranges: bytes`。脚本遵循 UNIX 风格：成功时 `stdout` 仅输出一条直链并退出 `0`，失败时 `stdout` 为空且诊断信息走 `stderr`，退出码依次为 `2`（参数或版本格式错误）、`3`（未找到设备页）、`4`（未找到目标版本或歧义）、`5`（无匹配偏好镜像）、`6`（网络/HTTP/反爬/HEAD 校验失败），可直接管道传给 `publish_seed.py`（如 `url="$(python3 scripts/resolve_xiaomirom.py --device <soc>/<device>)" && python3 scripts/publish_seed.py --device <soc>/<device> --firmware "$url" --dry-run`）。
- 本地种子生成与发布助手：维护人员可使用 `scripts/publish_seed.py --device <soc>/<device> --firmware <本地线刷包/目录或远程 OTA payload URL>` 串联导出、临时目录回验、`gh release upload --clobber` 上传、LF 规范化更新 `SHA256SUMS.txt`、远端资产复核与可选 `--trigger-build` 触发单机型云端固件构建（`build-firmware.yml`）。脚本仅复用本机已登录的 `gh` CLI 会话（不接受也不保存任何 token），默认从 `origin` 推导 `<owner>/post-abl-fastboot-seeds@seeds-v1`，支持 `--dry-run` 预演、`--encrypt`（经 `FW_SEED_PASSPHRASE` 或交互输入加密）与退出自动清理临时文件。
- 若在 `main` 分支触发 `release.yml` 并启用 `sync_update_json`，或运行 `nightly.yml` 发布 `nightly-*` 标签与 Pre-release，需提前在仓库 Settings -> Actions -> General 中允许工作流写入仓库内容、创建 Tag 与 Release，且分支保护未拦截 `github-actions[bot]`。
- 版本更新日志约定（`docs/changelog/<tag>.md`）：触发 `release.yml` 且手动填写 `tag_name`（不含 `/`）时，若仓库中存在同名文件 `docs/changelog/<tag>.md`，`draft-release` 会将其内容置于 Draft Release 正文顶部（位于 `Automated CI Build` 元数据与 SHA-256 之前），并通过 `--changelog-url` 将 `update.json` 顶层 `changelog` 指向 `https://raw.githubusercontent.com/<repo>/<tag>/docs/changelog/<tag>.md`（供 KernelSU / APatch 管理器拉取纯 Markdown）；使用自动生成 tag（`vYYYY.MM.DD-<short_sha>`）或文件不存在时跳过注入，顶层 `changelog` 回退到 `main/README.md`。`pabl_fb.changelog` 与 `devices.<spec>.changelog` 始终保持指向对应的 GitHub Release 页面。触发带手动 `tag_name` 的 `release.yml` 前需先将该 changelog 文件提交并推送到目标分支。
