# AGENTS.md

本文件面向在本仓库协作开发的 AI 代理，约定 Windows 主仓库与 WSL2 编译工作区的边界、完整端到端工作流程、WebUI 维护流程以及交付/文档规范。

## 1. 双端工作区结构与文件边界（Windows vs. WSL2）

- **Windows 端（Git 主仓库 / 真值来源）**：`f:\AgentTempWorkzone\self_compiled_edkii_bootloader`
  - 对应 WSL2 挂载路径：`/mnt/f/AgentTempWorkzone/self_compiled_edkii_bootloader`
  - 所有源码覆盖层、设备配置、Android OTA 模块、WebUI、脚本、模拟器、文档与 Git 提交均在此目录维护。
- **WSL2 端（本地 ext4 编译工作区）**：`Ubuntu-22.04` 中的 `/home/user/edkii_tb522_work`（`$WORK_DIR`），以及 Android NDK 工具链目录 `/home/user/ndk/android-ndk-r29`
  - **禁止直接将完整 EDK2 源码树放在 `/mnt/f` 下编译**；所有 Clang/Stuart 编译与 `Build/<Pkg>/` 中间产物必须保留在 WSL2 ext4 中，仅通过构建脚本同步 `src_overlay/`（约 10 MB）与回写 `output/` 成品。
  - **禁止把 `$WORK_DIR/mu_aloha_platforms/` 当作源码编辑目标**：每次构建都会从 Windows `src_overlay/` 覆盖同步（`--clean` 时还会重置平台包与 `QcomModulePkg`）；`$WORK_DIR` 仅用于只读检索上游源码与承载编译。

### 1.1 同步进入 WSL2 ext4 工作区（`$WORK_DIR`）的修改文件映射

对照 [scripts/build.sh](scripts/build.sh)，项目修改的固件与平台文件按以下路径覆盖进 WSL2 ext4（`$WORK_DIR = /home/user/edkii_tb522_work`）：

| Windows 源路径（相对仓库根） | WSL2 `$WORK_DIR` 目标路径 | 说明 |
| --- | --- | --- |
| `src_overlay/Platforms/AndromedaPkg/` | `$WORK_DIR/mu_aloha_platforms/Platforms/AndromedaPkg/` | 通用框架、FB 字体、`SimpleFbDxe`、BDS、`PrePi` 等 |
| `src_overlay/Platforms/PakalaPkg/` | `$WORK_DIR/mu_aloha_platforms/Platforms/PakalaPkg/` | SM8750 平台包、`.dsc`/`.fdf`/`PlatformBuild*.py` 及 `Device/{lenovo-tb522,nubia-rm10,xiaomi-dada,xiaomi-haotian}/` 设备 DXE 与配置 |
| `src_overlay/Platforms/QcomModulePkg/` | `$WORK_DIR/mu_aloha_platforms/Platforms/QcomModulePkg/` | 先以 `$WORK_DIR/clo_abl_edk2/QcomModulePkg/` 为 CLO 基线并恢复 `$WORK_DIR/mu_libufdt`，再用 `src_overlay/Platforms/QcomModulePkg/` 覆盖，含 `LinuxLoader`、`BootLib`、`FastbootLib`、`OemPlatformLib`、`PablI18nLib`、`avb`、`Resources/pabl_i18n.json` 等 |
| `src_overlay/Silicon/QC/Sm8750/` | `$WORK_DIR/mu_aloha_platforms/Silicon/QC/Sm8750/` | `--clean` 时按设备 JSON 的 `silicon_seed_from`（如 `Silicon/QC/Sm8850/QcomPkg`）播种后再覆盖 |
| `src_overlay/build_cfg/` | `$WORK_DIR/mu_aloha_platforms/build_cfg/` | 上游 `PostBuild.py` 使用的 SoC 打包配置（如 `sm8750.json`） |

**编译期自动生成的中间源码（勿手改）**：

- `scripts/no_avb_preinit.c` -> 在 WSL2 编译为 `$WORK_DIR/no_avb_preinit.elf` 与 `$WORK_DIR/NoAvbPreInitBlob.h.tmp` -> 直接写入 `$WORK_DIR/mu_aloha_platforms/Platforms/QcomModulePkg/Library/BootLib/NoAvbPreInitBlob.h`（不回写 Windows `src_overlay/`，已在 `.gitignore` 中忽略）。
- `VERSION` + Git 提交计数/SHA -> 生成 `$WORK_DIR/FastbootVersionInfo.h.tmp` -> 直接写入 `$WORK_DIR/mu_aloha_platforms/Platforms/QcomModulePkg/Library/BootLib/FastbootVersionInfo.h`（不回写 Windows `src_overlay/`，已在 `.gitignore` 中忽略；宿主机 Fastboot UI 模拟器会在 `tools/fastboot_ui_sim/build/gen_include/` 中自动生成独立副本）。
- `config/devices/<soc>/<device>.json`（可选 `no_avb_vbh`）-> `scripts/gen_noavb_vbh_header.py` 生成 `$WORK_DIR/NoAvbStockVbh.h.tmp` -> 直接写入 `$WORK_DIR/mu_aloha_platforms/Platforms/QcomModulePkg/Library/avb/NoAvbStockVbh.h`（不回写 Windows `src_overlay/`，已在 `.gitignore` 中忽略）。
- `src_overlay/Platforms/QcomModulePkg/Resources/fastboot_help.json` + `FastbootCmds.c` / `OemPlatformLib*.c` + 设备 `oem_profile` -> `scripts/gen_fastboot_oem_help.py` 生成 `$WORK_DIR/FastbootOemHelpGen.h.tmp`（含自动生成的 `CmdOemHelp()` 命令处理器与机型裁剪帮助表）-> 直接写入 `$WORK_DIR/mu_aloha_platforms/Platforms/QcomModulePkg/Library/FastbootLib/FastbootOemHelpGen.h`（不回写 Windows `src_overlay/`，已在 `.gitignore` 中忽略）。
- `src_overlay/Platforms/QcomModulePkg/Resources/pabl_i18n.json` -> `scripts/gen_pabl_i18n.py` 生成 `src_overlay/Platforms/QcomModulePkg/Include/Library/PablI18nIds.h` 与 `src_overlay/Platforms/QcomModulePkg/Library/PablI18nLib/PablI18nData.h` -> 随 `src_overlay/` 同步入 `$WORK_DIR/mu_aloha_platforms/`。

**例外（不进入 `$WORK_DIR` 且不纳入 Git 跟踪）**：`src_overlay/patches/` 已加入 `.gitignore` 并在同步时被 `--exclude=patches` 排除；[scripts/build.sh](scripts/build.sh) 步骤 `[2/6]` 默认跳过导出（`EXPORT_PATCH=0`），仅在手动指定 `EXPORT_PATCH=1` 时对比 `$WORK_DIR/clo_abl_edk2/QcomModulePkg` 与 `$WORK_DIR/mu_aloha_platforms/Platforms/QcomModulePkg` 反向导出至 `src_overlay/patches/qcom_fastboot_esp_menu.patch`。

### 1.2 仅存在于 WSL2 ext4、不回写 Windows 仓库的目录

- `$WORK_DIR/mu_aloha_platforms/`（锁定上游提交 `14ef986c8dd29dd82ef3067a1ebaa9cdd02450c1`、EDK2 子模块、`BootShim/`、`Build/<Pkg>/`）
- `$WORK_DIR/clo_abl_edk2/`（锁定 CLO ABL 标签 `KERNEL.PLATFORM.4.0.r1-15000-kernel.0` / 提交 `c63d5920b04d93c182adeb764d8befa796406ae6`）
- `$WORK_DIR/mu_libufdt/`、`$WORK_DIR/venv/`、`$WORK_DIR/.nuget/packages/`、`$WORK_DIR/bin/nuget(.exe)` 及临时文件（`no_avb_preinit.elf`、`NoAvbPreInitBlob.h.tmp`、`FastbootVersionInfo.h.tmp`、`NoAvbStockVbh.h.tmp`、`FastbootOemHelpGen.h.tmp`）
- `/home/user/ndk/android-ndk-r29/`（WSL2 侧 Android NDK）

### 1.3 留在 Windows 主仓库、不拷贝进 `$WORK_DIR` ext4 的文件与目录

| Windows 路径 | 用途与访问方式 |
| --- | --- |
| `config/devices/<soc>/<device>.json`、`VERSION`、`update.json` | 声明式设备配置、版本名与多设备更新清单；构建/校验脚本经 `/mnt/f/...` 直接读取或回写 |
| `scripts/` | 全部自动化脚本（`setup_wsl_env.sh`、`build.sh`、`build_pakala.sh`、`device_config.py`、`gen_pabl_i18n.py`、`verify_rebuilt_images.py`、`package_release.py`、`generate_update_json.py`、`gpt_tool.py` 等）；WSL2 经挂载路径直接运行 |
| `android_ota/` | Android OTA Bridge 模块（含 `src/`、`module_template/`、`module_template/webroot/`、`build_module.sh`）；在 WSL2 中调用 NDK 与宿主 `clang` 直接针对 `/mnt/f/.../android_ota/` 原地编译到 `android_ota/build/`、`android_ota/output/pabl_ota_bridge.zip` 并同步至 `output/target/common/pabl_ota_bridge.zip`，不进 `$WORK_DIR` |
| `tools/fastboot_ui_sim/` | Fastboot UI 宿主机渲染模拟器（含 `shim/`、`web/index.html`、`sim_server.py`、`imagefv_extract.py`）；直接在 Windows/宿主机引用 `src_overlay/` 源码编译运行，不进 `$WORK_DIR` |
| `docs/`、`README.md`、`AGENTS.md`、`.github/workflows/build.yml`、`partition_table/`、`.git/`、`.gitignore`、`.gitattributes` | 文档、CI、预置分区表模板与 Git 元数据 |
| `output/` | 构建/打包回写的分层产物（`target/common/`、`target/product/<soc>/<device>/<variant>/`、`dist/<soc>/<device>/`），已在 `.gitignore` 中排除 |
| `TB522_Readback_+2/`、`ramdump_900e/`、`extracted_*`、`unpacked_uefi_app/`、`uefi_app.img`、`reference_from_other_vendors/` | 本地只读原厂固件备份/转储与参考目录，已在 `.gitignore` 中排除且**禁止修改** |

## 2. 完整端到端工作流程

1. **环境初始化（首次或依赖锁变更时）**
   - 运行 [scripts/setup_wsl_env.sh](scripts/setup_wsl_env.sh) 初始化或校验锁定上游提交、`clo_abl_edk2`、NuGet 与 [scripts/requirements.lock.txt](scripts/requirements.lock.txt) Python 3.11 依赖：

     ```bash
     wsl -d Ubuntu-22.04 -e bash /mnt/f/AgentTempWorkzone/self_compiled_edkii_bootloader/scripts/setup_wsl_env.sh
     ```

2. **源码修改与核心约束（Windows 主仓库侧）**
   - 固件、平台、Fastboot UI 与多语言修改集中在 `src_overlay/`（改 `pabl_i18n.json`、`fastboot_help.json`、`scripts/no_avb_preinit.c`、`VERSION`，勿手改自动生成的 `PablI18nIds.h`、`PablI18nData.h`；`NoAvbPreInitBlob.h`、`FastbootVersionInfo.h`、`NoAvbStockVbh.h`、`FastbootOemHelpGen.h` 与 `src_overlay/patches/` 为构建期未跟踪产物，严禁重新加入 Git 跟踪）。
   - 多机型声明式配置修改在 `config/devices/<soc>/<device>.json`。
   - Android OTA Bridge 守护进程、钩子与 WebUI 修改在 `android_ota/`。
   - 所有文本文件（`.c`、`.h`、`.cpp`、`.inc`、`.dsc`、`.fdf`、`.dec`、`.inf`、`.py`、`.sh`、`.md`、`.json`、`.html`、`.js`、`.svg`、`.prop`、`.rule` 等）**必须保持纯 LF（`\n`）换行**；在 Windows 侧编辑后如有 CRLF 风险，需在 WSL2 中执行 `sed -i 's/\r$//'` 去回车。
   - **禁止修改本地只读原厂备份/转储目录**（`extracted_*`、`TB522_Readback_+2/`、`ramdump_900e/`、`unpacked_uefi_app/`、`uefi_app.img`、`reference_from_other_vendors/`，已在 `.gitignore` 中排除）。
   - 禁止在代码或校验脚本中硬编码个人设备的真实 GSN / PSN 序列号，所有设备标识必须在运行时从分区动态读取。
   - 严禁把 `DeviceInfoInit` 的初始化回退写成 `WRITE_CONFIG`（初始化流程必须保持只读）。

3. **快速界面预览（可选，修改 Fastboot UI / i18n / 开机叠加提示时推荐）**
   - 在 Windows 仓库根目录启动宿主机渲染模拟器（参见 [docs/fastboot-ui-simulator.md](docs/fastboot-ui-simulator.md)），直接编译真实 `src_overlay/` C 源码验证绘制效果、缩放、中文字模与开机画面叠加：

     ```powershell
     python tools/fastboot_ui_sim/sim_server.py
     # 无头渲染截图示例：
     python tools/fastboot_ui_sim/sim_server.py --headless --device sm8750/lenovo-tb522 --scene fastboot --dump-png out.png
     ```

4. **WSL2 编译构建（按改动模块选择）**
   - **固件构建（统一入口 [scripts/build.sh](scripts/build.sh)，兼容包装 [scripts/build_pakala.sh](scripts/build_pakala.sh)）**：
     - 查看已配置的设备列表：

       ```bash
       wsl -d Ubuntu-22.04 -e bash /mnt/f/AgentTempWorkzone/self_compiled_edkii_bootloader/scripts/build.sh --list-devices
       ```

     - 日常开发修改可启用增量编译以缩短耗时（保留 `$WORK_DIR/mu_aloha_platforms/Build/<Pkg>` 与匹配规格的 `BootShim.bin`；同包切换不同设备时脚本会自动清理 `Build/<Pkg>`）：

       ```bash
       wsl -d Ubuntu-22.04 -e bash /mnt/f/AgentTempWorkzone/self_compiled_edkii_bootloader/scripts/build.sh --device sm8750/lenovo-tb522 --incremental
       # 或兼容包装脚本：
       wsl -d Ubuntu-22.04 -e env CLEAN_BUILD=0 bash /mnt/f/AgentTempWorkzone/self_compiled_edkii_bootloader/scripts/build_pakala.sh
       ```

     - 阶段性完整交付、新增设备或修改核心头文件 / `.dsc` / `.fdf` / `.dec` 后，必须执行全量干净编译：

       ```bash
       wsl -d Ubuntu-22.04 -e bash /mnt/f/AgentTempWorkzone/self_compiled_edkii_bootloader/scripts/build.sh --device sm8750/lenovo-tb522 --clean
       # 或兼容包装脚本：
       wsl -d Ubuntu-22.04 -e env CLEAN_BUILD=1 bash /mnt/f/AgentTempWorkzone/self_compiled_edkii_bootloader/scripts/build_pakala.sh
       ```

     - [scripts/build.sh](scripts/build.sh) 自动串联的完整阶段：`[0/6]` 上游提交校验 -> `[0.5/6]` 编译 `no_avb_preinit` 临时头文件 -> `[0.6/6]` 生成 `FastbootVersionInfo.h` 临时头文件 -> `[0.7/6]` 生成 PABL i18n 字模/表 -> `[0.75/6]` 生成 `NoAvbStockVbh.h` 临时头文件 -> `[0.8/6]` 生成 `FastbootOemHelpGen.h`（自动生成 `oem help` 命令处理器）-> `[1/6]` 同步 `src_overlay/` 并将 `NoAvbPreInitBlob.h` / `FastbootVersionInfo.h` / `NoAvbStockVbh.h` / `FastbootOemHelpGen.h` 写入 `$WORK_DIR` 工作区 -> `[2/6]` 可选导出 `qcom_fastboot_esp_menu.patch`（默认跳过，`EXPORT_PATCH=1` 启用）-> `[3/6]`~`[6/6]` 子模块 / BaseTools / BootShim / Stuart 编译并打包 BootImg v4 镜像回写 `output/target/product/<soc>/<device>/<variant>/{images,intermediates}/` -> `[7/7]` 检测到 NDK 时自动构建 `android_ota` 模块至 `output/target/common/pabl_ota_bridge.zip`（可用 `BUILD_MODULE=0` 跳过）-> `[8/8]` 按设备配置生成 `update.json`。
     - 仅交付 BootImg **v4** 格式镜像：默认机型按 `<soc>/<device>/<variant>` 分层输出至 `output/target/product/sm8750/lenovo-tb522/nosb_debug/images/uefi_tb522_nosb_v4.img`（伴随中间件位于同级 `intermediates/SM8750_EFI_TB522_NOSB.fd`，发布打包归档位于 `output/dist/sm8750/lenovo-tb522/`）。
   - **仅修改 Android OTA Bridge / WebUI 时的快速构建**：

     ```bash
     wsl -d Ubuntu-22.04 -e bash /mnt/f/AgentTempWorkzone/self_compiled_edkii_bootloader/android_ota/build_module.sh
     ```

5. **自动化校验与可选发布打包（必做）**
   - 每次固件构建完成后，必须运行校验脚本并确认输出 `ALL VERIFICATION CHECKS PASSED.`：

     ```powershell
     python f:\AgentTempWorkzone\self_compiled_edkii_bootloader\scripts\verify_rebuilt_images.py
     # 多机型校验：
     python scripts/verify_rebuilt_images.py --device-spec <soc>/<device>
     python scripts/verify_rebuilt_images.py --all-built
     ```

   - 若新增/调整关键驱动补丁或行为，需同步补充 [scripts/verify_rebuilt_images.py](scripts/verify_rebuilt_images.py) 的断言。
   - 每次 Android OTA Bridge / WebUI 构建后，确认 [android_ota/build_module.sh](android_ota/build_module.sh) 内置的宿主 C/Python 单元测试、WebUI i18n 键一致性检查、ELF BTI/PAC 符号校验与零 `system/` 校验全部通过。
   - 如需整理发布归档目录 `output/dist/<soc>/<device>/`：

     ```powershell
     python scripts/package_release.py --device-spec sm8750/lenovo-tb522 --generate-update-json
     ```

   - 更多构建、刷入与 CI 细节见 [docs/build-and-flashing.md](docs/build-and-flashing.md)。

6. **文档同步与 Windows Git 本地提交规范（每次交付必做，默认不要推送）**
   - **每次交付更改后必须提交代码**：无论本次更改是否已经完全正常工作（包括阶段性进展、半成品或仍存在已知问题的调试改动），在向用户交付结果前都**必须**在 Windows 仓库根目录 `f:\AgentTempWorkzone\self_compiled_edkii_bootloader` 使用 Windows `git` 执行本地提交，禁止因“尚未完全修好”而跳过提交；不要在 WSL2 中单独初始化或篡改 `.git` 状态：

     ```powershell
     git status --short
     git add -A
     git commit -m "<type>(<scope>): <summary>"
     ```

   - 若本次交付的代码尚不能完全正常工作，须在 commit message 中如实标注（如 `wip` 或在提交说明中注明当前验证状态与未解决问题），以便后续追溯与回滚。
   - 提交前务必确认 `git status --short` 中**不包含** `TB522_Readback_+2/`、`ramdump_900e/`、`extracted_*`、`unpacked_*`、`output/`、`android_ota/build/`、`android_ota/output/`、`tools/fastboot_ui_sim/build/`、`tools/fastboot_ui_sim/sim_config.local.json`、`uefi_app.img` 或 `*.log`。
   - **严禁 Squash Merge 与改写主干历史**：`main` 分支（及所有发布分支）**严禁使用 `git merge --squash`、GitHub Squash Merge、rebase 压缩或历史改写**。PABL-FB 与 Android 模块的整数版本号（`versionCode`）均直接来源于线性提交计数（`git rev-list --count HEAD`），压缩提交会导致版本号倒退或冲突。
   - **不要推送（`git push`）或发布 Release**，除非用户明确指令要求推送（未明确授权前仅保留本地提交）。

## 3. WebUI 维护流程

### 3.1 文件位置与架构（全部留在 Windows 仓库，随模块脚本打包）

KernelSU OTA Bridge 模块 WebUI 位于 `android_ota/module_template/webroot/`，不进入 WSL2 `$WORK_DIR`，由 [android_ota/build_module.sh](android_ota/build_module.sh) 原地打包进 `pabl_ota_bridge.zip`：

- `android_ota/module_template/webroot/index.html`：极简单页控制台（零打包工具、零外部 CDN/第三方框架依赖，纯原生 HTML/CSS/JS，供 KernelSU WebView 离线加载）。
- `android_ota/module_template/webroot/i18n.js`：前端国际化加载器（解析顺序：`?lang=` -> `localStorage` -> `navigator.languages` -> 默认 `en`）。
- `android_ota/module_template/webroot/locales/en.js` 与 `zh-CN.js`：拆分的双语语言包（通过 `window.PablI18n.register(code, { ... })` 注册）。
- `android_ota/module_template/webroot/logo.svg`：页面图标。
- 配套后端 CLI：`android_ota/src/pabld.c` 及拆分功能模块 `pabld_{util,config,baseline,misc_ops,ota,daemon,status_cli,plugin_cli}.c`（联合编译为单一 `/data/adb/modules/pabl_ota_bridge/bin/pabld` 二进制；WebUI 经 `ksu.exec()` 调用其子命令，如 `webui-init --json`、`list-dir --json`、`config-get`/`config-set`、`stage-b64`、`flash-pabl`、`init-baseline`、`reboot-pabl`、`restore-init-boot`、`update-hint-*`、`status`）。

### 3.2 必须遵守的工程与安全约束

- **i18n 严格 1:1 对齐（构建硬门禁）**：
  - 凡是 `index.html` 中通过 `data-i18n` / `data-i18n-*`、`t("...")`、`setMsgKey("...")` 引用的键（以及 `i18n.js` 内部使用的 `page.title`），必须在 `locales/en.js` 与 `locales/zh-CN.js` 中**同时定义**。
  - 严禁出现缺失键或残留未使用的死键；`en.js` 与 `zh-CN.js` 内的对象字面量必须是严格合法的 JSON（双引号、无尾逗号、无注释），因为 [android_ota/build_module.sh](android_ota/build_module.sh) 会使用 Python `json.loads` 与正则校验全量键集合，不匹配或有冗余键会直接导致构建失败。
- **Shell 安全与零残留布局**：
  - 拼装传给 `ksu.exec()` 的任意路径或用户输入必须使用 `shQuote()` 转义。
  - 保持免 MetaMount 零 `system/` 布局，严禁添加 `system/` 目录或恢复已废弃的 `action.sh`。
- **性能、向后兼容与已移除特性防回流**：
  - 启动初始化优先使用单次合并命令 `pabld webui-init --json`（并在旧版守护进程不支持时优雅回退至分步调用）；新增 `pabld` 能力（如 `stage-b64 --begin-stdin`）需保留旧版回退路径。
  - 本地文件选择统一走内置 `pabld list-dir` 单层浏览弹窗（绕过 Android FUSE，避免全盘递归搜索）与 SAF stdin 流式上传；不得重新引入已淘汰标记/逻辑（`build_module.sh` 会校验 `index.html` 中不得再次出现 `writeManualHint`、`dismissHint`、`clearHint`、`m_code`、`m_name`、`resolve-local-file`）。
  - 在线刷入 PABL-FB 必须保留设备 `aliases` 精确匹配与 64 位 SHA-256 强制校验，未匹配或缺失有效哈希时必须阻断刷入。

### 3.3 修改、验证与交付步骤

1. 编辑 `android_ota/module_template/webroot/` 下对应文件，并同步更新 `locales/en.js` 与 `locales/zh-CN.js`；若新增或变更 `pabld` 子命令/JSON 字段，同步修改 `android_ota/src/pabld*.c` 对应职责模块并在 `android_ota/src/test_pabld_*.c` 与 [android_ota/build_module.sh](android_ota/build_module.sh) 的内嵌 Python 回归测试中补充断言。
2. 确认所有改动文件保持纯 LF（`\n`）换行。
3. 在 WSL2 中运行模块构建脚本完成编译、宿主单测、WebUI i18n/防回流断言与 ZIP 校验打包：

   ```bash
   wsl -d Ubuntu-22.04 -e bash /mnt/f/AgentTempWorkzone/self_compiled_edkii_bootloader/android_ota/build_module.sh
   ```

   确认输出 `test_config_policy & i18n_parity & webui_init & list_dir: ALL PASSED` 与 `Created .../pabl_ota_bridge.zip ... (verified zero system/ entries)`，并已同步至 `output/target/common/pabl_ota_bridge.zip`。
4. 如涉及面向用户的交互或功能变更，同步更新 [docs/android-ota-bridge.md](docs/android-ota-bridge.md)（必要时更新 [README.md](README.md)），并在 Windows 侧执行 Git 本地提交。

### 3.4 区分说明：Fastboot UI 模拟器前端（`tools/fastboot_ui_sim/web/index.html`）

`tools/fastboot_ui_sim/web/index.html` 仅用于宿主机本地调试/预览 Fastboot 画面（由 `tools/fastboot_ui_sim/sim_server.py` 托管），既不进入 WSL2 `$WORK_DIR` 也不打包进 `pabl_ota_bridge.zip`；修改后直接运行 `python tools/fastboot_ui_sim/sim_server.py` 本地测试即可。

## 4. 文档维护规范

1. **`README.md`（用户向项目介绍）**
   - 保持用户友好、简明直观的项目概述：**少粗体、少技术细节**（尽量不使用装饰性粗体，不堆砌底层寄存器/内存地址、驱动补丁偏移或内部源码文件名）。
   - 聚焦项目定位、支持设备、主要功能、快速刷入与构建入口，以及指向 `docs/` 的分类文档导航。

2. **`docs/`（分类技术文档）**
   - 所有底层技术细节（内存映射、DXE 补丁、启动与分区机制、Fastboot 扩展命令、`logfs` / `ramoops` 排障、详细编译与刷机指引等）按类别放入 `docs/` 目录新建或更新独立文档；新增文档时同步更新 `README.md` 的文档索引，保持双向相对链接有效。
   - **严格粗体规范**：`docs/` 下的技术细节文档中，**只有可能永久损坏设备或导致不可逆变砖的操作/警告才打粗体标记**；严禁对普通列表项前缀、技术名词或一般性提示使用粗体。
   - 所有文档文件必须保持纯 LF（`\n`）换行，且不得出现个人设备的真实 GSN / PSN 序列号。
   - 每次交付代码并提交后，若引入了面向用户的新功能、命令或流程变更，应同步检查并更新 `README.md` 与 `docs/`；若暂未补全对应技术文档，需在交付回复中向用户明确指出缺乏文档的技术部分。
