# 构建、校验、目录结构与刷入指南

[返回 README](../README.md)

本文档提供仓库目录说明、WSL2 Ubuntu 22.04 编译与自动化校验步骤，以及将构建产物刷入设备的具体方式。

## 1. 目录结构

```text
.
├── .github/workflows/
│   └── build.yml         # GitHub Actions Ubuntu 24.04 + LLVM-14 自动构建与 Draft Release 工作流
├── config/devices/
│   └── <soc>/<device>.json       # 声明式设备构建、OEM 能力与自动化校验配置
├── docs/                 # 分类技术文档
├── src_overlay/          # 覆盖至 mu_aloha_platforms 的平台配置、源码修改、补丁与设备 DXE
│   ├── Platforms/
│   │   ├── AndromedaPkg/ # FB 3x 字体、SimpleFbDxe D-Cache flush、BDS 直通 LinuxLoade
│   │   ├── PakalaPkg/    # SM8750 平台包与 Device/<vendor>-<model>/ 设备目录
│   │   └── QcomModulePkg/# Core（LinuxLoader / Fastboot UI / TrailingBoot）与 OemPlatformLib
│   ├── Silicon/QC/Sm8750/
│   └── build_cfg/        # 上游 PostBuild.py 使用的 SoC 打包参数
├── scripts/
│   ├── setup_wsl_env.sh          # 初始化并校验锁定上游提交、NuGet 与 Python 3.11 依赖
│   ├── requirements.lock.txt     # 锁定的 Python 3.11 依赖版本清单
│   ├── device_config.py          # 解析并导出 config/devices/<soc>/<device>.json 配置
│   ├── build.sh                  # 统一多硅片/多机型构建入口（同步 src_overlay、BootShim、镜像打包、模块与 update.json）
│   ├── build_pakala.sh           # 向后兼容包装脚本（调用 build.sh，支持 BUILD_RM10=1）
│   ├── generate_update_json.py   # 读取 VERSION、提交计数与镜像 SHA-256 生成 update.json
│   ├── package_release.py        # 按设备配置整理 dist 发布目录并打包 _intermediates.zip
│   ├── gpt_tool.py               # LUN4 GPT4 解析、CRC32 校验修复、差异比对与零空洞更名（noavb-rename / restore）工具
│   ├── no_avb_preinit.c          # 独立 AArch64 预初始化助手（用于 NO_AVB 场景二阶段 fstab 绑定）
│   ├── verify_rebuilt_images.py  # 按设备配置驱动的多维度校验脚本（Core + OEM 能力矩阵 + 硬件补丁）
│   ├── verify_oem_rot.py         # 在线/离线校验 OEM RoT、FRS devinfo 状态与 KMKD 密钥链
│   ├── extract_logfs.py          # 从导出的 logfs 镜像提取启动与内核崩溃日志
│   ├── unpack_and_extract.py     # 参考/固件解包与 DXE 提取工具
│   └── sahara_900e_dump.py       # 900E Sahara 内存转储脚本
└── README.md
```

## 2. 构建与校验（WSL2 Ubuntu 22.04）

完整 EDK2 源码树与编译中间产物保留在 WSL2 ext4 工作区，构建脚本会自动同步 `src_overlay/` 并按 AOSP 风格的产品/目标层级回写至 `output/`：

```text
output/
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

可通过 `scripts/build.sh --device <soc>/<device>` 指定 `config/devices/<soc>/<device>.json` 中的任意设备配置（兼容包装脚本 `scripts/build_pakala.sh` 以及 `BUILD_SOC`、`TARGET_DEVICE`、`BUILD_TARGET`、`BUILD_FLAVOR`、`BUILD_VARIANT`、`BUILD_MODULE`、`GENERATE_UPDATE_JSON`、`BUILD_RM10` 等原有环境变量）：

```bash
# 1. 首次初始化 WSL2 构建环境（克隆 mu_aloha_platforms、安装 Python 3.11 依赖与 nuget）
bash scripts/setup_wsl_env.sh

# 2. 查看已配置的设备清单
bash scripts/build.sh --list-devices

# 3. 全量干净构建指定设备（默认 sm8750/lenovo-tb522）
bash scripts/build.sh --device sm8750/lenovo-tb522 --clean
# 或继续使用兼容包装脚本：
bash scripts/build_pakala.sh

# 日常增量开发编译可使用（切换同包下的不同设备时会自动清理 Build/<Pkg> 缓存）：
bash scripts/build.sh --device sm8750/lenovo-tb522 --incremental

# 4. 校验生成的镜像、OEM 能力边界与硬件补丁（需确认输出 ALL VERIFICATION CHECKS PASSED.）
python3 scripts/verify_rebuilt_images.py
python3 scripts/verify_rebuilt_images.py --device-spec sm8750/nubia-rm10
python3 scripts/verify_rebuilt_images.py --all-built

# 5. 可选：按设备配置归档产物到 output/dist/<soc>/<device>/
python3 scripts/package_release.py --device-spec sm8750/lenovo-tb522 --generate-update-json
```

在 Windows 侧亦可直接调用 WSL2 触发构建、校验与打包：

```powershell
wsl -d Ubuntu-22.04 -e bash <WSL_REPO_ROOT>/scripts/build.sh --device sm8750/lenovo-tb522 --clean
python scripts/verify_rebuilt_images.py --all-built
python scripts/package_release.py --device-spec sm8750/lenovo-tb522 --generate-update-json
```

### 编译期自动生成的中间源码与 `build.sh` 流水线阶段

每次构建都会从仓库 `src_overlay/` 覆盖同步到 WSL2 ext4 工作区 `$WORK_DIR/mu_aloha_platforms/`：

- `src_overlay/Platforms/QcomModulePkg/`：先以 `$WORK_DIR/clo_abl_edk2/QcomModulePkg/` 为 CLO 基线并恢复 `$WORK_DIR/mu_libufdt`，再用 `src_overlay/Platforms/QcomModulePkg/` 覆盖。
- `src_overlay/Silicon/QC/Sm8750/`：`--clean` 时按设备 JSON 的 `silicon_seed_from`（如 `Silicon/QC/Sm8850/QcomPkg`）播种后再覆盖。
- `src_overlay/patches/` 例外：已加入 `.gitignore` 并在同步时被 `--exclude=patches` 排除；`scripts/build.sh` 步骤 `[2/6]` 默认跳过导出（`EXPORT_PATCH=0`），仅在手动指定 `EXPORT_PATCH=1` 时对比 `$WORK_DIR/clo_abl_edk2/QcomModulePkg` 与 `$WORK_DIR/mu_aloha_platforms/Platforms/QcomModulePkg` 反向导出至 `src_overlay/patches/qcom_fastboot_esp_menu.patch`。

以下中间源码在编译期由 `scripts/build.sh` 自动生成，请勿手改。除 `PablI18nIds.h` / `PablI18nData.h` 外，其余均直接写入 `$WORK_DIR` 且不回写 `src_overlay/`（已在 `.gitignore` 中忽略）：

| 阶段 | 输入 / 生成脚本 | 产物与去向 |
| --- | --- | --- |
| `[0/6]` | — | 上游提交校验 |
| `[0.5/6]` | `scripts/no_avb_preinit.c` | 编译为 `$WORK_DIR/no_avb_preinit.elf` 与 `NoAvbPreInitBlob.h.tmp` -> `$WORK_DIR/mu_aloha_platforms/Platforms/QcomModulePkg/Library/BootLib/NoAvbPreInitBlob.h` |
| `[0.6/6]` | `VERSION` + Git 提交计数/SHA | `FastbootVersionInfo.h.tmp` -> `$WORK_DIR/mu_aloha_platforms/Platforms/QcomModulePkg/Library/BootLib/FastbootVersionInfo.h`（宿主机模拟器另在 `tools/fastboot_ui_sim/build/gen_include/` 生成副本） |
| `[0.7/6]` | `src_overlay/Platforms/QcomModulePkg/Resources/pabl_i18n.json` + `scripts/gen_pabl_i18n.py` | `src_overlay/Platforms/QcomModulePkg/Include/Library/PablI18nIds.h` 与 `Library/PablI18nLib/PablI18nData.h`（随 `src_overlay/` 同步入 `$WORK_DIR`） |
| `[0.75/6]` | 设备 JSON（可选 `no_avb_vbh`）+ `scripts/gen_noavb_vbh_header.py` | `NoAvbStockVbh.h.tmp` -> `$WORK_DIR/mu_aloha_platforms/Platforms/QcomModulePkg/Library/avb/NoAvbStockVbh.h` |
| `[0.8/6]` | `Resources/fastboot_help.json` + `FastbootCmds.c` / `OemPlatformLib*.c` + `oem_profile` + `scripts/gen_fastboot_oem_help.py` | `FastbootOemHelpGen.h.tmp`（含 `CmdOemHelp()` 与机型裁剪帮助表）-> `$WORK_DIR/mu_aloha_platforms/Platforms/QcomModulePkg/Library/FastbootLib/FastbootOemHelpGen.h` |
| `[1/6]` | — | 同步 `src_overlay/` 并将上述临时头文件写入 `$WORK_DIR` |
| `[2/6]` | — | 可选导出 `qcom_fastboot_esp_menu.patch`（默认跳过，`EXPORT_PATCH=1` 启用） |
| `[3/6]`~`[6/6]` | — | 子模块 / BaseTools / BootShim / Stuart 编译并打包 BootImg v4 镜像回写 `output/target/product/<soc>/<device>/<variant>/{images,intermediates}/` |
| `[7/7]` | — | 检测到 NDK 时自动构建 `android_ota` 模块至 `output/target/common/pabl_ota_bridge.zip`（可用 `BUILD_MODULE=0` 跳过） |
| `[8/8]` | — | 按设备配置生成 `update.json` |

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

# 将零空洞更名 GPT 无损还原回原厂分区名（xbmeta_a -> vbmeta_a, qvmfw_a/b -> pvmfw_a/b）
python scripts/gpt_tool.py patch renamed_gpt_main4.bin --mode restore -o restored_stock_gpt_main4.bin

# 仅修复手改分区表后的 CRC32（若为未展开 last_parti 的产线模板可附加 --disk-sectors）
python scripts/gpt_tool.py patch broken_gpt_main4.bin --mode fix-crc -o fixed_gpt_main4.bin
```

> [!CAUTION]
> **刷入通过 `gpt_tool.py` 或模板生成的 GPT 前，务必先使用 `verify` 确认无重叠或越界错误并完整备份原厂 GPT；严禁将未展开 `last_parti` 的产线 `gpt_main4` 脱离配套 `gpt_backup4` 与 `patch4_disk.xml` 单独强刷进 9008，也严禁在 EDL 模式下刷入与当前 UFS Boot LUN（Slot A 对应 LUN 1 / `xbl_a`，Slot B 对应 LUN 2 / `xbl_b`）不匹配的槽位分区表，否则会导致设备无法启动或需要完整 9008 线刷救援甚至造成不可逆损坏。**

## 5. GitHub Actions 自动构建与 Draft Release

多设备自动构建、校验、模块打包与 Draft Release 由 [.github/workflows/build.yml](../.github/workflows/build.yml) 定义。触发输入参数、工具链与上游版本锁定、缓存策略以及产物汇总逻辑均以该 YAML 为准：

- `prepare` -> `build`（并行矩阵，默认选取 `release.generate_update_json=true` 的机型）与 `build-module`（Android OTA Bridge）全部通过后，`draft-release` 会按输入选项创建 Git Tag、汇总多设备产物与 `update.json` 并发布 Draft Release。
- 若在 `main` 分支触发并启用 `sync_update_json`，需提前在仓库 Settings -> Actions -> General 中允许工作流创建 Tag、Release 并写入分支，且 `main` 分支保护未拦截 `github-actions[bot]`。
