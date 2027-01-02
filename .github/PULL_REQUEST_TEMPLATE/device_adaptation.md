<!--
新机型适配 / 设备基线维护 PR 模板 (Device Adaptation & Baseline Maintenance PR Template)
若本次 PR 属于通用代码、Android OTA Bridge/WebUI、脚本或文档变更，请改用 general.md（在 URL 末尾追加 &template=general.md 并刷新）。
For general core/platform/OTA/script/doc changes, switch to general.md (append &template=general.md to the URL and reload).
-->

## 1. 协议、合规与许可确认 / License, Contributing & Compliance

- [ ] 我已完整阅读并同意 [LICENSE](https://github.com/WASDDestroy/post-abl-fastboot/blob/main/LICENSE) 与 [CONTRIBUTING.md](https://github.com/WASDDestroy/post-abl-fastboot/blob/main/CONTRIBUTING.md)（含第 1 节贡献者许可与维权受托条款，并知悉原厂闭源排除项不在贡献授权范围内）。
      *I have read and agree to [LICENSE](https://github.com/WASDDestroy/post-abl-fastboot/blob/main/LICENSE) and [CONTRIBUTING.md](https://github.com/WASDDestroy/post-abl-fastboot/blob/main/CONTRIBUTING.md) (including Section 1 Contributor License & Authorized Enforcement Agent terms; proprietary stock exclusions are outside contribution licensing).*
- [ ] 本次 PR **未包含**任何特定机型的闭源二进制或原厂固件提取物（如 `Binaries/`、`.efi`、`.depex`、面板配置、`logo*.bmp`、`android-*.dtb`、闭源 `DSDT.aml`、`partition_table/*.bin`、`extracted/` 本地缓存，或跨机型借用的 `FontDxe.efi`）。
      *No proprietary binaries or stock firmware extractions are included (`Binaries/`, `.efi`, `.depex`, panel configs, `logo*.bmp`, `android-*.dtb`, proprietary `DSDT.aml`, `partition_table/*.bin`, `extracted/` cache, or borrowed `FontDxe.efi`).*
- [ ] 本次 PR 及贴出的日志中**未包含**个人设备隐私标识（真实 `GSN`、`PSN`、`IMEI`、序列号、MAC 地址或私密分区备份）。
      *No personal device identifiers (`GSN`, `PSN`, `IMEI`, serial numbers, MAC addresses, or private partition dumps) are included in code, docs, or logs.*
- [ ] 未引入不兼容开源许可的代码（`GPL`/`LGPL`/`AGPL`/`MPL` 等）或商业字体字模；若引入兼容宽松开源代码或 `OFL-1.1` 字体，已保留原版权头并同步更新 [THIRD_PARTY_NOTICES.md](https://github.com/WASDDestroy/post-abl-fastboot/blob/main/THIRD_PARTY_NOTICES.md)；本项目原创源码文件头使用 `SPDX-License-Identifier: LicenseRef-PABL-FB-NonCommercial`。
      *No incompatible-license code or commercial font bitmaps; any added permissive OSS / `OFL-1.1` fonts preserve headers and update `THIRD_PARTY_NOTICES.md`; original source files use `LicenseRef-PABL-FB-NonCommercial`.*

---

## 2. 设备与适配信息 / Device & Adaptation Information

| 项目 / Field | 内容 / Details |
| --- | --- |
| PR 类型 / PR Type | <!-- 保留其一 / Keep one --> 新机型适配 (New Device) / 基线迁移 (Baseline Migration) / 现有设备修复或维护 (Device Fix or Maintenance) |
| 硅片 / 代号 (`<soc>/<device>`) / Silicon & Codename | <!-- 例 / e.g. sm8550/xiaomi-fuxi --> |
| 机型名称、零售型号与变体 / Model, SKU(s) & Variants | <!-- 例 / e.g. Xiaomi 13 (2211133C, CN)；如存在多地区 SKU、Wi-Fi/蜂窝差异或多供应商屏幕面板，请注明本次实测变体与面板 --> |
| 设备适配状况 / Adaptation Status | <!-- 保留其一 / Keep one --> ✅ 完整支持 (Full) / ⌛️ 验证中或实验性 (Experimental / WIP)<!-- 若为实验性，说明 build_policy 是否排除在 all_devices 与 update.json 之外 --> |
| 锁定适配基线版本 / Locked Baseline OS Version | <!-- 例 / e.g. 3.0.310.0.WMCCNXM（与设备 JSON firmware_extract.baseline_version 一致） --> |
| 基线固件获取来源 / Baseline Firmware Source | <!-- 官方卡刷包/线刷包直链、下载页或是否可由 scripts/resolve_xiaomirom.py 解析；如为工厂包/内测包请说明，便于维护者制作 CI 种子包与复现构建 --> |
| 实测可用的 `abl`/`xbl` 对应系统版本 / Tested Working `abl`/`xbl` OS Version | <!-- 例 / e.g. 3.0.2.0.WMCCNXM（可与基线不同；若不同请说明是否存在降级前提或 ARB 防回滚风险） --> |
| NO_AVB 支持情况 / NO_AVB Support | <!-- 保留其一 / Keep one --> 支持 NO_AVB (`supports_no_avb: true`) / 非 NO_AVB・AVB2 透传 (`supports_no_avb: false`) |
| 关联 Issue / Related Issues | <!-- e.g. Closes #123 或 N/A --> |

---

## 3. 变更摘要、补丁与硬件安全说明 / Summary, Patches & Hardware Safety

### 3.1 变更概述与影响范围 / Change Summary & Scope
<!-- 简述本次适配或修改的核心内容 / Briefly describe the adaptation or changes -->

- [ ] 仅修改目标设备专属文件与适配文档 / Changes are confined to device-specific files and adaptation docs.
- [ ] 涉及公共层变更（`QcomModulePkg`、`Silicon/`、通用 `scripts/`、`android_ota/` 等）— 已在上方说明改动原因及对其他已适配机型的影响评估 / Touches common layers (reason and cross-device impact explained above).

### 3.2 单一基线提取与 DXE 补丁概要 / Single-Baseline Extraction & DXE Patch Summary
- 涉及打补丁的驱动清单与补丁数 / Patched DXE drivers & patch count: <!-- 例 / e.g. 7 drivers, 14 patches (ClockDxe, SPMIDxe, UFSDxe, PmicDxe, QcomWDogDxe, QcomChargerDxeLA, UsbConfigDxe) -->
- 是否严格按单一基线通过 `scripts/extract_dxe.py` 提取（无新增单机型提取脚本、无跨版本启发式探测）并完成 `.reloc` 零冲突校验 / Strictly single-baseline via `scripts/extract_dxe.py` (no per-device extractor, no heuristic cross-version probing) with zero `.reloc` overlap: <!-- 是 / Yes -->

### 3.3 电池、温控与看门狗安全边界 / Battery, Thermal & Watchdog Safety
- **电量计方案 / Fuel Gauge**: <!-- e.g. EXFG / PMIC QBG / VADC；是否已确认实时电压为真实采样而非占位值 -->
- **电池温度补丁 / Battery Thermal Patch**: <!-- 是否替换为恒定值如 25 °C；若是，确认已在设备文档中醒目标注高温/无人值守充电警告 -->
- **硬件看门狗保护 (`boot_hw_wdog_guard`) / Hardware Watchdog Guard**: <!-- true / false；若关闭，注明卡死后的安全硬复位按键方式 -->
- **已知限制 / Known Limitations**: <!-- 列出未解决项、硬件缺测项、未验证的面板/区域变体或未测真实 OTA 等，并确保已写入设备文档 -->

---

## 4. 离线构建与自动化校验（必选）/ Offline Build & Automated Verification (Required)

- [ ] 已运行 `python3 scripts/extract_dxe.py --device <soc>/<device> --firmware <...>`，通过输入哈希、`.reloc` 冲突及补丁后驱动 SHA-256 校验。
      *`scripts/extract_dxe.py` passed input hash, `.reloc` overlap, and patched DXE SHA-256 checks.*
- [ ] 已通过统一入口执行干净构建：`bash scripts/build.sh --target <soc>/<device> --clean` 成功。
      *Clean build passed via `bash scripts/build.sh --target <soc>/<device> --clean`.*
- [ ] 已运行 `python3 scripts/verify_rebuilt_images.py --device-spec <soc>/<device>`（含设备钩子 `verify.py`，如有），确认输出 `ALL VERIFICATION CHECKS PASSED.`。
      *`verify_rebuilt_images.py` (and device `verify.py` hook if present) printed `ALL VERIFICATION CHECKS PASSED.`*
- [ ] （如涉及 `android_ota/` 或 WebUI）已运行 `bash scripts/build.sh --target ota_module`，所有单测、WebUI i18n 1:1 校验、防回流检查与零 `system/` 检查全部通过（未涉及可直接勾选）。
      *If `android_ota/` or WebUI was modified, `build.sh --target ota_module` passed all tests and gates (check directly if N/A).*
- [ ] 所有新增/修改文本文件均为纯 LF（`\n`）换行，未手改自动生成头文件，且满足安全不变量（`DeviceInfoInit` 保持只读、公共层无设备硬编码）。
      *All modified text files use LF line endings, no generated headers were hand-edited, and safety invariants are preserved (`DeviceInfoInit` read-only, no device hardcoding in common layers).*

---

## 5. 真机实测状况 / On-Device Testing Status

> [!CAUTION]
> **强制准入要求 / Mandatory Merge Requirement**
> 启动测试**必须**在成功将固件刷入 `boot` 分区（例如 `fastboot flash boot` 或 `fastboot flash pabl_fb`）后持久引导进入 PABL-FB 并完成验证。`fastboot boot` 仅用于开发阶段临时调试，**不允许合并仅通过 `fastboot boot` 验证的 PR**。
>
> Boot verification **MUST** succeed by persistently booting PABL-FB after flashing the `boot` partition (e.g., `fastboot flash boot` or `fastboot flash pabl_fb`). `fastboot boot` is for temporary debugging only; **PRs tested only via `fastboot boot` will NOT be merged**.

- **真机实测对应的 Commit SHA / On-Device Tested Commit SHA**: <!-- 填写具体 commit hash；若后续仅 rebase/文档调整未重新上机请如实注明 -->
- **实测刷入方式 / Flash Method Used**: <!-- e.g. fastboot flash boot_a / fastboot flash pabl_fb -->

### 5.1 核心实机验证项 / Core On-Device Checks
- [ ] **刷入 `boot` 分区后持久启动 PABL-FB（必选，不可仅用 `fastboot boot`）** / Persistent boot into PABL-FB after flashing the `boot` partition (**REQUIRED**, NOT `fastboot boot` only).
- [ ] **屏幕显示与 UI**：正常点亮无灰屏/花屏/冻结（`ClockDxe`），分辨率、横竖屏方向及顶部安全区/挖孔避让（如有）正常 / Display renders cleanly without freeze/artifacts; resolution, orientation, and safe area OK.
- [ ] **按键与热键**：PABL-FB 菜单物理按键导航正常，开机强进 PABL-FB 快捷键正常 / Menu keys and force-entry hotkey verified.
- [ ] **USB Fastboot 与 UFS 存储**：USB 枚举稳定，常规 Fastboot 命令与 UFS 读写无崩溃或断言错误（`UFSDxe`）/ USB Fastboot and UFS read/write verified without crash/assert.
- [ ] **电池电压与低电门禁**：实时电池电压读数准确（非假值/占位值），低电压刷机拦截状态符合预期 / Real-time battery voltage accurate and low-voltage flash guard verified.
- [ ] **Android 引导往返**：从 PABL-FB 正常引导进入 Android，分区挂载与系统基础功能正常 / Android boot from PABL-FB verified (mounts and basic OS functionality OK).
- [ ] **重启矩阵**：Android ↔ PABL-FB ↔ 原厂 Fastboot ↔ 关机/重启路径均正常 / Reboot matrix verified across targets.
- [ ] **日志留存 (`logfs`)**：`logfs` 启动与异常日志正常落盘/导出，`Kernel Log` / `ramoops` 区域无冲突 / `logfs` persistence and export verified.

### 5.2 按机型能力验证项（未测或不适用请勿勾选，并在下方备注）/ Capability-Specific Checks (leave unchecked & note below if N/A or untested)
- [ ] **NO_AVB 与回锁态**：零空洞 GPT4（`xbmeta`/`qvmfw`）、NO_AVB 回锁态（GREEN/ORANGE）及 RPMB 查询正常 / NO_AVB GPT4, relocked GREEN/ORANGE states & RPMB queries verified.
- [ ] **非 NO_AVB 隔离**：UI 已隐藏 `RPMB Operations` / `Secure Boot` / `Device State`，RPMB 与解回锁命令已禁用，AVB2 透传正常 / Non-NO_AVB UI/RPMB lockout & AVB2 passthrough verified.
- [ ] **UEFI ESP 引导**：已验证引导至 UEFI ESP / UEFI ESP boot verified.
- [ ] **Android OTA Bridge 基础联动**：`pabld` 基线导入与 WebUI 设备匹配（`aliases`）正常 / `pabld` baseline import and WebUI device matching verified.
- [ ] **真实 OTA 升级**：已实测真实全量 / 增量 OTA 升级流程（含插件派发，如有）/ Real full/incremental OTA verified.

### 5.3 未勾选项目说明与验证佐证 / Notes on Unchecked Items & Verification Evidence
<!-- 说明任何未勾选项目的原因（未测 / 不适用 / 硬件限制）。建议粘贴 verify_rebuilt_images.py 末尾摘要、脱敏后的关键 fastboot getvar 输出或真机实拍图。 -->

---

## 6. 文档、Git 历史卫生与 AI 辅助声明 / Docs, Git Hygiene & AI Disclosure

- [ ] 已同步更新 `docs/adaptation/<厂商>/status.md` 与 `docs/adaptation/<厂商>/<硅片>/<产品代号>.md`，遵守 `docs/` 严格粗体规范（仅可能永久损坏硬件或不可逆变砖的警告使用粗体），且未将逆向流水账塞入用户文档。
      *Updated vendor `status.md` and per-device doc following the strict bold rule and keeping reverse-engineering logs out of user docs.*
- [ ] 本仓库 `versionCode` 来自线性提交计数（**合并时严禁 Squash Merge**），我已整理清晰的独立提交（Conventional Commits），且所有提交的 `user.name` / `user.email` 均绑定本人 GitHub 账号（或 `users.noreply.github.com` 隐私邮箱），不含 `localhost`、`local`、`example.local` 等本地占位身份。
      *Clean linear commit history (Squash Merge is forbidden due to commit-count `versionCode`) with valid GitHub author identity (no placeholder emails).*
- [ ] **AI 辅助开发核查**：若本次适配使用了 AI 辅助逆向或编写代码/补丁，我已**逐一人工核实**全部补丁偏移、汇编载荷与真机实测行为（未使用 AI 可直接勾选）。
      *If AI assistance was used, I have manually verified all patch offsets, assembly payloads, and on-device behavior (check directly if AI was not used).*
