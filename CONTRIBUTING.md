# 参与贡献指南 (Contributing to PABL-FB)

欢迎向 Post-ABL Fastboot (PABL-FB) 提交缺陷修复、功能改进、文档完善以及新机型适配支持。在提交 Pull Request（PR）或补丁之前，请仔细阅读本指南中的许可授权条款、闭源固件边界要求及工程规范。

---

## 1. 贡献者许可条款（Contributor License Terms）

本项目采用自定义非商业个人使用许可（详见 [LICENSE](LICENSE)）。你保留对自己原创贡献的著作权，但通过 GitHub Pull Request、Issue 补丁、邮件或其他方式向本项目提交任何原创或开源代码、设备配置、补丁元数据、脚本或文档（合称“贡献”）时，即表示你确认并同意以下条款：

> **重要范围排除（闭源固件提取物不属于“贡献”）**：[LICENSE](LICENSE) 第 1.3 条所述第三方闭源专有“排除项”（例如由自动化脚本从用户本地原厂固件提取、并在编译期叠加至构建产物中的 `.efi` DXE 驱动、`.depex`、面板配置、DTB 等原厂资产）**不属于**本节所定义的“贡献”。贡献者不对排除项作出原创性或可授权保证，亦不就排除项授予任何许可，且严禁将其提交至仓库（见第 2.1 与第 2.2 条）。

1. **权利来源与雇主/机构权限合法**：你确认所提交的贡献系你本人独立原创，或你已获得合法授权（含必要的雇主、学校或机构许可）可按本条款提交；如贡献中包含来自第三方开源项目的代码，必须仅限与本项目上游兼容的宽松许可（见第 2.3 条），并完整保留原文件头版权与许可声明，同时同步更新 [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)。
2. **向本项目授予非商业使用、统一维护与维权代理授权**：你向本项目维护者（`WASDDestroy` 及其指定的后续或共同项目维护者）及本项目用户授予一项永久、全球性、非独占、免版税、不可撤销的著作权许可，允许在 [LICENSE](LICENSE) 条款下复制、修改、集成、编译并分发你的贡献；同时授权上述项目维护者在保持“禁止商业盈利与付费代刷”核心原则不变的前提下，对 [LICENSE](LICENSE) 文本进行必要的清晰化修订与版本演进，并明确委任项目维护者作为你的**维权受托人（Authorized Enforcement Agent）**，就违反 [LICENSE](LICENSE) 的商业侵权、二次搬运或付费代刷行为统一开展平台投诉、DMCA 下架通知及相关维权行动。
3. **无商业变现承诺**：项目维护者不会将你按本条款提交的贡献用于闭源商业售卖或对外商业授权（除非另行取得你本人的单独书面同意）。
4. **无专利授权要求**：与 [LICENSE](LICENSE) 第四条及上游 CodeLinaro `BSD-3-Clause-Clear` 保持一致，除非你引入了本身附带专利条款的上游开源代码，否则本贡献条款不要求亦不授予任何明示或默示专利许可。
5. **公开记录与非贡献内容声明**：你知悉 Git 提交历史中的作者名、邮箱及提交记录将作为项目公开记录长期保留；若你在 Issue 讨论中仅出于排查目的贴出不打算合入仓库的内容，请显式标注 `Not a Contribution`。

---

## 2. 闭源 DXE、许可证兼容与合规红线

### 2.1 单一基线提取架构与新机型 PR 提交规则

本仓库已全面移除所有特定机型的闭源 DXE 二进制与原厂固件提取物，不再接受任何沿用旧方式直接提交闭源二进制文件的设备适配 PR。所有新机型适配均必须采用**锁定单一原厂固件基线、由自动化脚本从用户本地同名版本固件中严格按声明式偏移提取并打补丁**的架构。

- **强制要求（纯源码 + 声明式设备配置 + 对应固件版本，无需新增提取脚本）**：仓库已提供零机型硬编码的统一提取器 `scripts/extract_dxe.py`（自动按设备 JSON、`config/devices/qcom_dxe_guids.json` 与设备 `DXE.dsc.inc` / `DXE.inc` 清单驱动）。提交新机型适配 PR 时，**必须**同时提供以下纯文本/源码与开源占位资产，且**严禁**提交任何闭源二进制文件或新增单机型提取脚本：
  - **声明式设备配置与锁定固件版本**：`config/devices/<soc>/<device>.json`，在 `firmware_extract` 中明确锁定唯一原厂固件基线版本 `baseline_version`、`uefi_elf_sha256`、`android_dtb_sha256`（及可选的 `vendor_boot_sha256`、`android_dtb_model`、`seed_asset`）、`expected_raw_files_count`、平台公共表之外的新增厂商驱动 GUID 映射 `dxe_guids` 以及所有补丁后 `.efi` 的精确哈希 `patched_dxe_sha256`，并在 `verify.dxe_binary_patches` 中声明固定补丁偏移与期望字节；
  - **纯文本设备覆盖层与开源占位桩**：
    - `PlatformMemoryMapLib`、`PlatformConfigurationMapLib`、`PcdsFixedAtBuild.dsc.inc`、`Defines.dsc.inc`、`DXE.dsc.inc`、`DXE.inc`、`APRIORI.inc`（与所锁定的单一基线 `uefi.elf` 1:1 严格对齐）；
    - **字体驱动（`FontDxe`）**：若目标机型原厂 `uefi.elf` 未打包 `FontDxe`（如小米 SM8750 系列），必须统一引用仓库内置开源实现 `AndromedaPkg/Driver/FontDxe/FontDxe.inf`，**严禁**从其他机型复制闭源 `FontDxe.efi`；
    - **ACPI 与 Linux DTB 占位桩**：Android 原厂固件不含 ACPI 表时，`ACPI/DSDT.aml` 统一使用 36 字节开源合法 ACPI `DSDT` 头部桩（无需也不得从第三方 WoA 或 MTP 包借用闭源 `DSDT.aml`）；`DeviceTreeBlob/Linux/linux-<device>.dtb` 统一使用 72 字节空 FDT 占位桩；
    - 厂商扩展库 `OemPlatformLib` 与构建/校验脚本规则；
  - **对应固件版本与适配文档**：在 PR 描述与 `docs/adaptation/` 文档中明确记录所锁定的单一原厂固件版本号、提取文件清单、关键补丁偏移及实机验证状态。
- **单一固件基线锁定与跨版本兼容边界（贡献者与维护者共同准则）**：
  1. **每台设备仅锁定单一原厂固件基线版本**：用户自行获取并持有与 `firmware_extract.baseline_version` 完全一致的原厂固件包属于提取前置条件，用户持有其他版本固件包与适配提取脚本无关。由于锁定单一基线后 `uefi.elf` 内的 `RawFiles` 文件清单、FFS GUID 与 PE 段布局固定不变，`DXE.inc` 静态列表与固定偏移补丁均不存在跨版本漂移问题。
  2. **提取脚本严禁做跨版本主动探测或启发式偏移猜测**：提取脚本必须严格按照配置文件中的固定 `(offset, patch_hex)` 打补丁，检查 PE `.reloc` 重定位表零重叠，并对补丁后 `.efi` 执行 SHA-256 精确比对；当输入固件版本不匹配时必须立即报错退出（Fail-Fast），禁止尝试动态指令扫描或跨版本偏移兼容。
  3. **维护者审核要求**：项目维护者在评审新机型适配或日常维护 PR 时，**不要求**贡献者实现跨原厂固件版本的提取兼容，且**应当拒绝**未经逐版本逆向核实与真机验证的启发式跨版本动态补丁逻辑。若后续确需升级某机型的锁定基线版本，必须通过专门的基线迁移 PR 重新逆向核验全部偏移、`.reloc` 表、补丁后 SHA-256、`DXE.inc` 及实机运行状态。
- **本地未追踪编译加速中间件（`extracted/<soc>/<device>/`）**：
  - 提取脚本可将解包并修补后的 `.efi`、`.depex`、`RawFiles` 与 `DeviceTreeBlob` 保留在本地 `extracted/<soc>/<device>/` 目录（含 `.extract_stamp.json` 校验戳，配合 `--skip-if-cached` 跳过重复提取，并由 `scripts/build_device.sh` 在编译同步阶段自动叠加至 `$WORK_DIR`）。该目录仅作为本地加速编译中间件，已在 `.gitignore` 中忽略，**严禁**纳入 Git 追踪或提交。
- **拒绝旧式闭源提交**：任何包含特定机型 `Binaries/`、`DeviceTreeBlob/Android/`、闭源 `DSDT.aml`、`partition_table/*.bin` 或其他原厂提取二进制的 PR 将被直接退回，请改按上述“声明式设备配置 + `src_overlay` 设备覆盖层 + 对应固件版本（由 `scripts/extract_dxe.py` 统一提取校验）”方式重新提交。

### 2.2 严禁提交的内容

以下内容一概拒收，提交前务必自检：

- **任何特定机型的闭源二进制与原厂提取物**：严禁提交各机型 `Binaries/` 目录、`.efi` DXE 驱动、`.depex`、面板 `.xml`、`.cfg`、`.csv`、`logo*.bmp`、`DeviceTreeBlob/Android/*.dtb`、闭源 `ACPI/DSDT.aml` 或 `partition_table/*.bin`；
- **个人设备标识与隐私信息**：严禁在代码、配置、校验脚本或文档中硬编码个人设备的真实 `GSN`、`PSN`、`IMEI`、序列号、MAC 地址或私密分区备份；
- **原厂读回、本地提取缓存与临时产物**：严禁提交 `TB522_Readback_+2/`、`ramdump_900e/`、`extracted/`、`extracted_*`、`unpacked_*`、`output/`、`*.log` 或完整原厂分区镜像；
- **跨机型借用的闭源替代组件**：当目标机型原厂固件本身不含 `FontDxe` 或 ACPI 表时，严禁从其他机型或第三方 WoA 包复制闭源 `FontDxe.efi` 或专有 `DSDT.aml` 提交入库；
- **专有商业字体及其生成字模**：严禁使用 Windows 商业字体（如 `msyh.ttc` 微软雅黑、`simhei.ttf` 中易黑体）重新生成并提交 `PablI18nData.h`。若修改多语言文案，必须使用经认可的开源字体（优先使用 `DroidSansFallbackFull.ttf`，Apache-2.0；若使用 `NotoSansCJK` 等 `OFL-1.1` 字体，须保留 OFL-1.1 声明并同步更新 `THIRD_PARTY_NOTICES.md`）运行 `scripts/gen_pabl_i18n.py`；
- **不兼容许可证的第三方代码**（见下节）。

### 2.3 允许与禁止引入的第三方开源许可证

由于本项目上游 `QcomModulePkg` 主体采用 `BSD-3-Clause-Clear` 且项目本身采用非商业许可：

- **允许引入的宽松许可**：`BSD-2-Clause`、`BSD-2-Clause-Patent`、`BSD-3-Clause`、`BSD-3-Clause-Clear`、`MIT`、`Apache-2.0`、`Zlib`、`ISC`（引入时必须保留原版权头并在 `THIRD_PARTY_NOTICES.md` 中登记）；仅限字体资源允许额外使用 `OFL-1.1`（须保留原字体版权与 OFL-1.1 声明）。
- **禁止引入的许可**：`GPL-2.0`、`GPL-3.0`、`AGPL-3.0`、`LGPL-*`、`MPL-2.0`（弱传染文件）、`CC-BY-NC-SA`（ShareAlike 冲突）或任何来源不明/无许可说明的第三方代码（若上游本身为 `GPL / BSD` 双许可如 `libfdt`，须显式声明按 BSD 条款选用）。

---

## 3. 新机型适配与工程开发规范

新增高通机型适配请先通读 [高通平台新设备适配完整指南](docs/adaptation/new-device-guide.md) 及对应厂商速查文档（[联想](docs/adaptation/lenovo.md)、[小米](docs/adaptation/xiaomi.md)），并遵守以下仓库工程约束：

1. **纯 LF 换行符**：所有文本文件（`.c`、`.h`、`.cpp`、`.inc`、`.dsc`、`.fdf`、`.dec`、`.inf`、`.py`、`.sh`、`.md`、`.json`、`.html`、`.js`、`.svg` 等）必须保持纯 LF（`\n`）换行，严禁引入 CRLF（`\r\n`）。
2. **原创源码文件头标识**：本项目原创的新增源码文件如需标注许可头，请使用 `SPDX-License-Identifier: LicenseRef-PABL-FB-NonCommercial`（切勿误贴 `BSD-2-Clause-Patent` 或 `MIT`）。
3. **勿手改或提交构建期自动生成文件**：以下文件由构建流程自动生成，请修改其上游源文件而非直接编辑生成结果：
   - 仓库内受控生成文件：`PablI18nIds.h` / `PablI18nData.h`（源：`src_overlay/Platforms/QcomModulePkg/Resources/pabl_i18n.json`）
   - 构建期未跟踪产物（已列入 `.gitignore`，严禁强制提交）：`NoAvbPreInitBlob.h`（源：`scripts/no_avb_preinit.c`）、`FastbootVersionInfo.h`（源：`VERSION` 与 Git 提交信息）、`NoAvbStockVbh.h`（源：`config/devices/<soc>/<device>.json`）、`src_overlay/patches/qcom_fastboot_esp_menu.patch`（`EXPORT_PATCH=1` 时按需导出）
4. **关键安全不变量**：
   - `DeviceInfoInit` 的初始化回退必须保持只读，严禁改为写分区（`WRITE_CONFIG`）；
   - 未经针对目标固件版本逆向验证前，严禁跨版本直接套用或由脚本启发式猜测 PMIC / SPMI / 电量计 / 充电驱动的二进制补丁偏移（提取流程必须锁定单一基线版本并强校验补丁后 SHA-256）；
   - 若新增或修改 Fastboot 写操作，必须遵循分级安全门控规范。
5. **必须通过本地编译与自动化校验**：
   - 固件改动：运行 `bash scripts/build.sh --target <soc>/<device> --clean`（首次或改核心配置时）并执行 `python3 scripts/verify_rebuilt_images.py --device-spec <soc>/<device>`，确认输出 `ALL VERIFICATION CHECKS PASSED.`；
   - Android OTA Bridge / WebUI 改动：运行 `bash scripts/build.sh --target ota_module`（或直接运行 `bash android_ota/build_module.sh`），确认所有单测、WebUI i18n 1:1 键校验、防回流检查与零 `system/` 检查全部通过。
6. **文档与提交历史规范**：
   - 新增设备时同步更新 `docs/adaptation/<厂商>/status.md` 适配情况表与 `docs/adaptation/<厂商>/<硅片>/<产品代号>.md` 单机型记录；`docs/` 中仅对可能永久损坏设备或导致不可逆变砖的警告使用粗体；
   - 本仓库的整数版本号（`versionCode`）直接来源于线性提交计数（`git rev-list --count HEAD`），**合并 PR 时严禁使用 Squash Merge 或改写主干历史**，请保持清晰、合理的独立提交（Conventional Commits 风格，如 `feat(xiaomi-mayfly): ...`）。
   - **提交身份建议（人类与 AI 编程代理通用）**：提交前请确认本地 `git config user.name` 与 `git config user.email` 已设置为与本人 GitHub 账号绑定的身份（不愿公开真实邮箱时，推荐使用 GitHub 隐私邮箱 `<id>+<username>@users.noreply.github.com` 或 `<username>@users.noreply.github.com`）。在新建的 WSL/容器环境或使用 AI 编程代理自动提交时，请避免留下 `localhost`、`local`、`example.local` 等本地占位邮箱或代理默认名称。由于本仓库合并 PR 时禁止 Squash Merge，占位作者信息会长期保留在主干历史中；若误提交，可在 PR 合并前通过 `git commit --amend --reset-author`（单条提交）或交互式 rebase 修正作者信息后重新推送。

---

## 4. Pull Request 模板与提交前自检清单

本仓库在 `.github/PULL_REQUEST_TEMPLATE/` 下提供两套中英双语 PR 模板，创建 PR 时请按变更类型选择对应模板（或在 GitHub PR 对比页 URL 末尾追加 `&template=<文件名>` 并刷新）：

- **新机型适配 / 设备基线迁移与维护**：[`.github/PULL_REQUEST_TEMPLATE/device_adaptation.md`](.github/PULL_REQUEST_TEMPLATE/device_adaptation.md)（`?template=device_adaptation.md`）
- **通用代码 / 平台 / Android OTA Bridge & WebUI / 脚本 / 文档**：[`.github/PULL_REQUEST_TEMPLATE/general.md`](.github/PULL_REQUEST_TEMPLATE/general.md)（`?template=general.md`）

> **实机启动验证硬性要求**：涉及设备适配或 UEFI 固件启动链路的 PR，**必须**在成功将固件刷入 `boot` 分区（如 `fastboot flash boot` 或 `fastboot flash pabl_fb`）后持久引导进入 PABL-FB 并完成验证。`fastboot boot` 仅用于开发阶段临时调试，**不允许合并仅通过 `fastboot boot` 测试的 PR**。

提交前请完成以下自检：

- [ ] 我已阅读并同意 [LICENSE](LICENSE) 与本文件第 1 节的贡献者许可条款（知悉排除项不在贡献授权范围内）；
- [ ] 所有新增/修改文本文件均为纯 LF 换行；
- [ ] 原创代码文件头未误用宽松开源 SPDX 标识符；
- [ ] 未包含任何特定机型的闭源二进制与原厂提取物（`Binaries/`、`.efi`、`.depex`、面板配置、`logo*.bmp`、`android-*.dtb`、闭源 `DSDT.aml`、`partition_table/*.bin`）、个人设备序列号、原厂读回转储、`extracted/` 本地缓存中间件、跨机型借用的闭源替代组件、专有商业字体位图或不兼容许可证代码；
- [ ] 若引入新的宽松开源代码，已保留原版权头并更新 [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)；
- [ ] 若为新机型适配，已在声明式设备配置（`config/devices/<soc>/<device>.json`）中锁定单一原厂固件基线版本、输入/DTB 哈希、新增驱动 `dxe_guids`（如有）与补丁后驱动 SHA-256，确认可通过统一脚本 `scripts/extract_dxe.py --device <soc>/<device>` 完成提取校验，并在 `docs/adaptation/` 及 PR 模板中写明硅片/代号、锁定基线版本、实测可用的 `abl`/`xbl` 对应系统版本与实机验证状态（必须已刷入 `boot` 分区启动 PABL-FB，而非仅 `fastboot boot`）；
- [ ] 已运行 `scripts/verify_rebuilt_images.py`（及/或 `bash scripts/build.sh --target ota_module`）并全部通过；
- [ ] （建议）已确认所有提交的 `user.name` / `user.email` 绑定本人 GitHub 账号（可使用 `users.noreply.github.com` 隐私邮箱），无 `localhost`、`local`、`example.local` 等本地占位身份。
