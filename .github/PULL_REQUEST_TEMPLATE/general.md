<!--
通用变更 PR 模板（核心 UEFI / 平台 / Android OTA Bridge & WebUI / 脚本 / 文档）
General Changes PR Template (Core UEFI / Platform / Android OTA Bridge & WebUI / Scripts / Docs)
若本次 PR 属于新机型适配、设备基线迁移或单机型维护，请改用 device_adaptation.md（在 URL 末尾追加 &template=device_adaptation.md 并刷新）。
For device adaptation, baseline migration, or device maintenance PRs, switch to device_adaptation.md (append &template=device_adaptation.md to the URL and reload).
-->

## 1. 协议、合规与许可确认 / License, Contributing & Compliance

- [ ] 我已完整阅读并同意 [LICENSE](https://github.com/WASDDestroy/post-abl-fastboot/blob/main/LICENSE) 与 [CONTRIBUTING.md](https://github.com/WASDDestroy/post-abl-fastboot/blob/main/CONTRIBUTING.md)（含第 1 节贡献者许可与维权受托条款，并知悉原厂闭源排除项不在贡献授权范围内）。
      *I have read and agree to [LICENSE](https://github.com/WASDDestroy/post-abl-fastboot/blob/main/LICENSE) and [CONTRIBUTING.md](https://github.com/WASDDestroy/post-abl-fastboot/blob/main/CONTRIBUTING.md) (including Section 1 Contributor License & Authorized Enforcement Agent terms; proprietary stock exclusions are outside contribution licensing).*
- [ ] 本次 PR **未包含**任何闭源二进制、原厂固件提取物、`extracted/` 本地缓存或个人设备隐私标识（真实 `GSN`、`PSN`、`IMEI`、序列号、MAC 地址）。
      *No proprietary binaries, stock extractions, `extracted/` cache, or personal device identifiers (`GSN`, `PSN`, `IMEI`, serial numbers, MAC addresses) are included.*
- [ ] 未引入不兼容开源许可的代码（`GPL`/`LGPL`/`AGPL`/`MPL` 等）或商业字体字模；若引入兼容宽松开源代码或 `OFL-1.1` 字体，已保留原版权头并同步更新 [THIRD_PARTY_NOTICES.md](https://github.com/WASDDestroy/post-abl-fastboot/blob/main/THIRD_PARTY_NOTICES.md)；本项目原创源码文件头使用 `SPDX-License-Identifier: LicenseRef-PABL-FB-NonCommercial`。
      *No incompatible-license code or commercial font bitmaps; any added permissive OSS / `OFL-1.1` fonts preserve headers and update `THIRD_PARTY_NOTICES.md`; original source files use `LicenseRef-PABL-FB-NonCommercial`.*

---

## 2. 变更类型与摘要 / Change Type & Summary

### 2.1 变更类型 / Change Type（可多选 / Select all that apply）
- [ ] 核心 UEFI / Fastboot / UI / i18n（`QcomModulePkg`、`AndromedaPkg`）
- [ ] SoC 公共平台层或厂商抽象层（`Silicon/`、`PakalaPkg`、`KailuaPkg`、`WaipioPkg`、`OemPlatformLib`）
- [ ] Android OTA Bridge / `pabld` / WebUI / 插件（`android_ota/`）
- [ ] 构建、提取、校验、种子包脚本或 CI（`scripts/`、`.github/`）
- [ ] 文档、示例或模拟器（`docs/`、`README.md`、`tools/fastboot_ui_sim/`）

### 2.2 变更动机与内容 / Motivation & Summary
<!-- 说明要解决的问题、实现方式、破坏性变更（如有）以及影响范围 / Describe the problem, solution, breaking changes (if any), and blast radius -->

- **关联 Issue / Related Issues**: <!-- e.g. Closes #123 或 N/A -->
- **受影响模块或设备范围 / Affected Modules or Devices**: <!-- e.g. 全部设备 / SM8750 平台 / 仅 android_ota / 仅文档 -->

---

## 3. 构建、校验与测试状况 / Build, Verification & Testing Status

### 3.1 工程红线与离线校验 / Engineering Invariants & Automated Checks
- [ ] 所有新增/修改文本文件均为纯 LF（`\n`）换行，未手改构建期自动生成头文件（`NoAvbPreInitBlob.h`、`FastbootVersionInfo.h`、`NoAvbStockVbh.h`、`FastbootOemHelpGen.h` 等）。
      *All text files use pure LF line endings and no generated headers were hand-edited.*
- [ ] 遵守关键工程不变量：`DeviceInfoInit` 保持只读、新增 Fastboot 写操作遵循分级安全门控、公共层不硬编码具体设备名。
      *Core invariants preserved (`DeviceInfoInit` read-only, tiered Fastboot write gating, no device-specific hardcoding in common layers).*
- [ ] （若改动 UEFI 固件或构建/校验脚本）已运行 `bash scripts/build.sh --target <soc>/<device>` 与 `python3 scripts/verify_rebuilt_images.py --device-spec <soc>/<device>`，确认输出 `ALL VERIFICATION CHECKS PASSED.`。
      *If UEFI firmware or build/verify scripts changed: `build.sh` and `verify_rebuilt_images.py` passed.*
- [ ] （若改动 `android_ota/` 或 WebUI）已运行 `bash scripts/build.sh --target ota_module`，确认所有主机单测、WebUI i18n 1:1 键校验、防回流检查、`shQuote()` 安全转义与零 `system/` 检查全部通过。
      *If `android_ota/` or WebUI changed: `build.sh --target ota_module` passed all unit tests, i18n 1:1 gate, anti-regression checks, and zero `system/` check.*

### 3.2 真机验证记录（如改动涉及运行时行为）/ On-Device Verification (If Runtime Behavior Changed)

> [!IMPORTANT]
> 若本次改动涉及 UEFI 固件运行时启动链路，真机启动验证**必须**在成功刷入 `boot` 分区（`fastboot flash boot` / `fastboot flash pabl_fb`）后持久引导进入 PABL-FB 完成；`fastboot boot` 仅用于临时调试，不允许合并仅靠 `fastboot boot` 验证的固件启动改动。
>
> If this PR modifies UEFI runtime/boot behavior, on-device boot verification **MUST** boot PABL-FB persistently after flashing the `boot` partition (`fastboot flash boot` / `fastboot flash pabl_fb`). `fastboot boot` is for temporary debugging only and is not eligible for merge.

- **测试设备 (`<soc>/<device>`) / Tested Device(s)**: <!-- e.g. sm8550/xiaomi-fuxi 或 N/A（纯文档/纯脚本） -->
- **设备适配基线版本 / Device Baseline OS Version**: <!-- e.g. 3.0.310.0.WMCCNXM 或 N/A -->
- **实测 `abl`/`xbl` 对应系统版本 / Tested `abl`/`xbl` OS Version**: <!-- e.g. 3.0.2.0.WMCCNXM 或 N/A -->
- **真机实测对应的 Commit SHA / On-Device Tested Commit SHA**: <!-- commit hash 或 N/A -->
- [ ] （如涉及固件运行时改动）已刷入 `boot` 分区并持久引导进入 PABL-FB 验证通过（非仅 `fastboot boot`）/ Persistently booted PABL-FB after flashing `boot` partition (NOT `fastboot boot` only).
- [ ] （如涉及 `android_ota` / WebUI 改动）已在实机部署验证 `pabld` / WebUI / OTA 相关功能 / Verified `pabld` / WebUI / OTA behavior on device.

### 3.3 测试细节与佐证 / Test Details & Evidence
<!-- 简述具体测试场景与结果；如有需要可附脱敏日志或截图 / Summarize test cases & outcomes; attach redacted logs or screenshots if helpful -->

---

## 4. 文档、Git 历史卫生与 AI 辅助声明 / Docs, Git Hygiene & AI Disclosure

- [ ] 若引入面向用户的新功能、命令或流程变更，已同步更新 `README.md` 与 `docs/`，并遵守 `docs/` 严格粗体规范（仅可能永久损坏硬件或不可逆变砖的警告使用粗体）。
      *Updated `README.md` and `docs/` for user-facing changes, following the strict bold rule in `docs/`.*
- [ ] 本仓库 `versionCode` 来自线性提交计数（**合并时严禁 Squash Merge**），我已整理清晰的独立提交（Conventional Commits），且所有提交的 `user.name` / `user.email` 均绑定本人 GitHub 账号（或 `users.noreply.github.com` 隐私邮箱），不含 `localhost`、`local`、`example.local` 等本地占位身份。
      *Clean linear commit history (Squash Merge is forbidden due to commit-count `versionCode`) with valid GitHub author identity (no placeholder emails).*
- [ ] **AI 辅助开发核查**：若本次变更使用了 AI 辅助编写代码或分析，我已人工审查全部改动并核实其正确性（未使用 AI 可直接勾选）。
      *If AI assistance was used, I have manually reviewed and verified all changes (check directly if AI was not used).*
