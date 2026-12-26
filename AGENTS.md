# AGENTS.md

本文件面向在本仓库协作开发的 AI 代理，约定 Windows 主仓库与 WSL2 编译工作区的边界、全局工程红线、常用构建/校验/提交流程、专题文档路由以及文档维护规范。

## 1. 双端工作区结构与文件边界（Windows vs. WSL2）

- **Windows 端（Git 主仓库 / 真值来源）**：`<REPO_ROOT>`（WSL2 挂载路径：`<WSL_REPO_ROOT>`）
  - 所有源码覆盖层、设备配置、Android OTA 模块、WebUI、脚本、模拟器、文档与 Git 提交均在此目录维护。
- **WSL2 端（本地 ext4 编译工作区）**：`Ubuntu-22.04` 中的 `$HOME/edkii_tb522_work`（`$WORK_DIR`），Android NDK 目录 `$HOME/ndk/android-ndk-r29`
  - **禁止直接将完整 EDK2 源码树放在 `/mnt/<drive>` 下编译**；所有 Clang/Stuart 编译与 `Build/<Pkg>/` 中间产物必须保留在 WSL2 ext4 中，仅通过构建脚本同步 `src_overlay/` 与回写 `output/` 成品。
  - **禁止把 `$WORK_DIR/mu_aloha_platforms/` 当作源码编辑目标**：每次构建都会从 Windows `src_overlay/` 覆盖同步；`$WORK_DIR` 仅用于只读检索上游源码与承载编译。

### 1.1 目录归属速查

| Windows 源路径（相对仓库根） | 是否进 `$WORK_DIR` | 说明 |
| --- | --- | --- |
| `src_overlay/Platforms/{AndromedaPkg,PakalaPkg,QcomModulePkg}/` | 是 | 覆盖至 `$WORK_DIR/mu_aloha_platforms/Platforms/`（`QcomModulePkg` 先以 `clo_abl_edk2` 为基线） |
| `src_overlay/Silicon/QC/Sm8750/`、`src_overlay/build_cfg/` | 是 | 覆盖至 `$WORK_DIR/mu_aloha_platforms/` 对应目录 |
| `src_overlay/patches/` | 否 | 已在 `.gitignore` 中排除，构建默认跳过导出 |
| `config/devices/<soc>/<device>.json`、`VERSION`、`update.json` | 否 | 声明式设备配置、版本名与多设备更新清单 |
| `scripts/`、`android_ota/`、`tools/fastboot_ui_sim/` | 否 | WSL2 经 `<WSL_REPO_ROOT>/...` 直接运行或原地编译（`android_ota` 产物同步至 `output/target/common/pabl_ota_bridge.zip`） |
| `docs/`、`README.md`、`AGENTS.md`、`.github/`、`partition_table/` | 否 | 文档、CI 与预置模板 |
| `output/` | 否 | 构建/打包分层产物（已在 `.gitignore` 中排除） |
| `TB522_Readback_+2/`、`ramdump_900e/`、`extracted_*`、`unpacked_uefi_app/`、`uefi_app.img`、`reference_from_other_vendors/` | 否 | 本地只读原厂固件备份/转储与参考目录，已在 `.gitignore` 中排除且**禁止修改** |

仅存在于 WSL2 ext4 的锁定上游目录：`$WORK_DIR/mu_aloha_platforms/`（提交 `14ef986c8dd29dd82ef3067a1ebaa9cdd02450c1`）、`$WORK_DIR/clo_abl_edk2/`（标签 `KERNEL.PLATFORM.4.0.r1-15000-kernel.0` / 提交 `c63d5920b04d93c182adeb764d8befa796406ae6`）、`$WORK_DIR/mu_libufdt/`、`$WORK_DIR/venv/`、`$WORK_DIR/.nuget/packages/`。

编译期自动生成的头文件（勿手改，严禁重新加入 Git 跟踪）：`NoAvbPreInitBlob.h`、`FastbootVersionInfo.h`、`NoAvbStockVbh.h`、`FastbootOemHelpGen.h`（直接写入 `$WORK_DIR`）以及 `PablI18nIds.h`、`PablI18nData.h`（改 `pabl_i18n.json` 后由脚本生成）。生成规则详见 [docs/build-and-flashing.md](docs/build-and-flashing.md)。

## 2. 全局工程约束与常用工作流

### 2.1 核心约束

- 所有源码与修改集中在 `src_overlay/`、`config/devices/<soc>/<device>.json`、`android_ota/`；改 `pabl_i18n.json`、`fastboot_help.json`、`scripts/no_avb_preinit.c`、`VERSION`，勿手改自动生成文件。
- 所有文本文件（`.c`、`.h`、`.cpp`、`.inc`、`.dsc`、`.fdf`、`.dec`、`.inf`、`.py`、`.sh`、`.md`、`.json`、`.html`、`.js`、`.svg`、`.prop`、`.rule` 等）**必须保持纯 LF（`\n`）换行**；Windows 侧编辑后如有 CRLF 风险，在 WSL2 执行 `sed -i 's/\r$//'` 去回车。
- **禁止修改本地只读原厂备份/转储目录**（见 1.1 节末行）。
- 禁止在代码或校验脚本中硬编码个人设备的真实 GSN / PSN 序列号，所有设备标识必须在运行时从分区动态读取。
- 严禁把 `DeviceInfoInit` 的初始化回退写成 `WRITE_CONFIG`（初始化流程必须保持只读）。

### 2.2 常用命令

1. **环境初始化（首次或依赖锁变更时）**

   ```bash
   wsl -d Ubuntu-22.04 -e bash <WSL_REPO_ROOT>/scripts/setup_wsl_env.sh
   ```

2. **固件构建（仅交付 BootImg v4 格式镜像）**

   ```bash
   # 查看已配置设备
   wsl -d Ubuntu-22.04 -e bash <WSL_REPO_ROOT>/scripts/build.sh --list-devices
   # 日常增量编译（同包切换不同设备时自动清理 Build/<Pkg>）
   wsl -d Ubuntu-22.04 -e bash <WSL_REPO_ROOT>/scripts/build.sh --device sm8750/lenovo-tb522 --incremental
   # 阶段性交付、新增设备或修改核心头文件 / .dsc / .fdf / .dec 后必须干净编译
   wsl -d Ubuntu-22.04 -e bash <WSL_REPO_ROOT>/scripts/build.sh --device sm8750/lenovo-tb522 --clean
   ```

   默认输出位于 `output/target/product/sm8750/lenovo-tb522/nosb_debug/images/uefi_tb522_nosb_v4.img`（伴随中间件在同级 `intermediates/`，`build.sh` 各阶段明细见 [docs/build-and-flashing.md](docs/build-and-flashing.md)）。

3. **仅构建 Android OTA Bridge / WebUI**

   ```bash
   wsl -d Ubuntu-22.04 -e bash <WSL_REPO_ROOT>/android_ota/build_module.sh
   ```

4. **自动化校验与可选发布打包（必做）**

   ```powershell
   # 确认输出 ALL VERIFICATION CHECKS PASSED.
   python <REPO_ROOT>\scripts\verify_rebuilt_images.py
   python scripts/verify_rebuilt_images.py --device-spec <soc>/<device>
   python scripts/verify_rebuilt_images.py --all-built
   # 可选：整理 output/dist/<soc>/<device>/
   python scripts/package_release.py --device-spec sm8750/lenovo-tb522 --generate-update-json
   ```

   新增或调整关键驱动补丁/行为时，需同步补充 [scripts/verify_rebuilt_images.py](scripts/verify_rebuilt_images.py) 的断言。

### 2.3 Windows Git 本地提交规范（每次交付必做，默认不要推送）

- **每次交付更改后必须提交代码**：无论本次更改是否已完全正常工作（包括阶段性进展、半成品或调试改动），在向用户交付结果前都**必须**在 Windows 仓库根目录 `<REPO_ROOT>` 使用 Windows `git` 执行本地提交；不要在 WSL2 中单独初始化或篡改 `.git` 状态：

  ```powershell
  git status --short
  git add -A
  git commit -m "<type>(<scope>): <summary>"
  ```

- 若代码尚不能完全正常工作，须在 commit message 中如实标注（如 `wip` 并说明当前验证状态与未解决问题）。
- 提交前确认 `git status --short` **不包含** `TB522_Readback_+2/`、`ramdump_900e/`、`extracted_*`、`unpacked_*`、`output/`、`android_ota/build/`、`android_ota/output/`、`tools/fastboot_ui_sim/build/`、`tools/fastboot_ui_sim/sim_config.local.json`、`uefi_app.img` 或 `*.log`。
- **严禁 Squash Merge 与改写主干历史**：`main` 分支（及所有发布分支）**严禁使用 `git merge --squash`、GitHub Squash Merge、rebase 压缩或历史改写**。PABL-FB 与 Android 模块的整数版本号（`versionCode`）均直接来源于线性提交计数（`git rev-list --count HEAD`）。
- **不要推送（`git push`）或发布 Release**，除非用户明确指令要求推送。

## 3. 专题维护文档路由

改动以下模块或查询细节前，先读取对应文档：

| 触发场景 | 必读/参考文档 |
| --- | --- |
| 修改 `android_ota/`、`module_template/webroot/` 或 `pabld*.c` | [docs/android_ota/android-ota-bridge.md](docs/android_ota/android-ota-bridge.md)（含 WebUI i18n 1:1 硬门禁、`shQuote()`、零 `system/`、防回流检查与单测步骤；子命令参数见 [docs/android_ota/pabld-cli.md](docs/android_ota/pabld-cli.md)） |
| 查阅 `build.sh` `[0/6]~[8/8]` 阶段、自动生成头文件、刷入、GPT4 或 CI 细节 | [docs/build-and-flashing.md](docs/build-and-flashing.md) |
| 修改 Fastboot UI / i18n / 开机叠加提示并需宿主机预览截图 | [docs/fastboot-ui-simulator.md](docs/fastboot-ui-simulator.md)（模拟器前端 `tools/fastboot_ui_sim/web/index.html` 不进 `$WORK_DIR` 也不打包进模块 ZIP） |

## 4. 文档维护规范

1. **`README.md`（用户向项目介绍）**
   - 保持用户友好、简明直观的项目概述：**少粗体、少技术细节**（尽量不使用装饰性粗体，不堆砌底层寄存器/内存地址、驱动补丁偏移或内部源码文件名）。
   - 聚焦项目定位、支持设备、主要功能、快速刷入与构建入口，以及指向 `docs/` 的分类文档导航。

2. **`docs/`（分类技术文档）**
   - 所有底层技术细节（内存映射、DXE 补丁、启动与分区机制、Fastboot 扩展命令、`logfs` / `ramoops` 排障、详细编译与刷机指引等）按类别放入 `docs/` 目录新建或更新独立文档；新增文档时同步更新 `README.md` 的文档索引，保持双向相对链接有效。
   - **严格粗体规范**：`docs/` 下的技术细节文档中，**只有可能永久损坏设备或导致不可逆变砖的操作/警告才打粗体标记**；严禁对普通列表项前缀、技术名词或一般性提示使用粗体。
   - 所有文档文件必须保持纯 LF（`\n`）换行，且不得出现个人设备的真实 GSN / PSN 序列号。
   - 每次交付代码并提交后，若引入了面向用户的新功能、命令或流程变更，应同步检查并更新 `README.md` 与 `docs/`；若暂未补全对应技术文档，需在交付回复中向用户明确指出缺乏文档的技术部分。
