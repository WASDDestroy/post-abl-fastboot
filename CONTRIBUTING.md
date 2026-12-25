# 参与贡献指南 (Contributing to PABL-FB)

欢迎向 Post-ABL Fastboot (PABL-FB) 提交缺陷修复、功能改进、文档完善以及新机型适配支持。在提交 Pull Request（PR）或补丁之前，请仔细阅读本指南中的许可授权条款、闭源固件边界要求及工程规范。

---

## 1. 贡献者许可条款（Contributor License Terms）

本项目采用自定义非商业个人使用许可（详见 [LICENSE](LICENSE)）。你保留对自己原创贡献的著作权，但通过 GitHub Pull Request、Issue 补丁、邮件或其他方式向本项目提交任何原创或开源代码、设备配置、补丁元数据、脚本或文档（合称“贡献”）时，即表示你确认并同意以下条款：

> **重要范围排除（闭源固件提取物不属于“贡献”）**：[LICENSE](LICENSE) 第 1.3 条所述第三方闭源专有“排除项”（例如过渡期内按第 2.1 条隔离存放于 `Binaries/`、`DeviceTreeBlob/`、`ACPI/` 的原厂提取物）**不属于**本节所定义的“贡献”。贡献者不对排除项作出原创性或可授权保证，亦不就排除项授予任何许可，仅须严格遵守第 2.1 条过渡期底线与第 2.2 条禁令。

1. **权利来源与雇主/机构权限合法**：你确认所提交的贡献系你本人独立原创，或你已获得合法授权（含必要的雇主、学校或机构许可）可按本条款提交；如贡献中包含来自第三方开源项目的代码，必须仅限与本项目上游兼容的宽松许可（见第 2.3 条），并完整保留原文件头版权与许可声明，同时同步更新 [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)。
2. **向本项目授予非商业使用、统一维护与维权代理授权**：你向本项目维护者（`WASDDestroy` 及其指定的后续或共同项目维护者）及本项目用户授予一项永久、全球性、非独占、免版税、不可撤销的著作权许可，允许在 [LICENSE](LICENSE) 条款下复制、修改、集成、编译并分发你的贡献；同时授权上述项目维护者在保持“禁止商业盈利与付费代刷”核心原则不变的前提下，对 [LICENSE](LICENSE) 文本进行必要的清晰化修订与版本演进，并明确委任项目维护者作为你的**维权受托人（Authorized Enforcement Agent）**，就违反 [LICENSE](LICENSE) 的商业侵权、二次搬运或付费代刷行为统一开展平台投诉、DMCA 下架通知及相关维权行动。
3. **无商业变现承诺**：项目维护者不会将你按本条款提交的贡献用于闭源商业售卖或对外商业授权（除非另行取得你本人的单独书面同意）。
4. **无专利授权要求**：与 [LICENSE](LICENSE) 第四条及上游 CodeLinaro `BSD-3-Clause-Clear` 保持一致，除非你引入了本身附带专利条款的上游开源代码，否则本贡献条款不要求亦不授予任何明示或默示专利许可。
5. **公开记录与非贡献内容声明**：你知悉 Git 提交历史中的作者名、邮箱及提交记录将作为项目公开记录长期保留；若你在 Issue 讨论中仅出于排查目的贴出不打算合入仓库的内容，请显式标注 `Not a Contribution`。

---

## 2. 闭源 DXE、许可证兼容与合规红线

### 2.1 闭源 DXE 迁移路线与新机型提交规则

本项目正在逐步移除仓库中存留的高通/OEM 闭源 DXE 二进制文件，转向**由自动化脚本从用户本地原厂固件中提取并按声明式规则打补丁**的架构。

- **优先方式（面向未来）**：提交新机型适配时，优先只提交纯文本/源码资产，包括：
  - 声明式设备档案 `config/devices/<soc>/<device>.json`；
  - `PlatformMemoryMapLib`、`PlatformConfigurationMapLib`、`PcdsFixedAtBuild.dsc.inc`、`Defines.dsc.inc`、`DXE.dsc.inc`、`DXE.inc`、`APRIORI.inc`；
  - 厂商扩展库 `OemPlatformLib` 与构建/校验脚本规则；
  - 二进制补丁定位特征/偏移说明与提取脚本配置（参考 `scripts/unpack_and_extract.py`）；
  - 对应的厂商/机型适配文档（`docs/adaptation/`）。
- **过渡期规则**：在目标平台的自动提取流水线尚未完全覆盖前，如你的新机型 PR 暂时仍需遵循现有目录结构，请遵守以下底线：
  1. 将原厂提取物严格隔离在目标机型的 `Binaries/`、`DeviceTreeBlob/`、`ACPI/` 目录内，**严禁**向任何厂商闭源文件添加本项目版权头或 `LICENSE` 声明；
  2. 必须在 `docs/adaptation/` 中完整记录来源原厂固件版本号、提取文件清单及每项 DXE 补丁的定位方法与偏移，便于后续统一切换为脚本自动提取；
  3. 确认你并未重新分发包含敏感密钥、私密校准数据或非公开内部工程固件（如未发布保密样机固件）的文件。

### 2.2 严禁提交的内容

以下内容一概拒收，提交前务必自检：

- **个人设备标识与隐私信息**：严禁在代码、配置、校验脚本或文档中硬编码个人设备的真实 `GSN`、`PSN`、`IMEI`、序列号、MAC 地址或私密分区备份；
- **原厂读回与临时产物**：严禁提交 `TB522_Readback_+2/`、`ramdump_900e/`、`extracted_*`、`unpacked_*`、`output/`、`*.log` 或完整原厂分区镜像；
- **专有商业字体及其生成字模**：严禁使用 Windows 商业字体（如 `msyh.ttc` 微软雅黑、`simhei.ttf` 中易黑体）重新生成并提交 `PablI18nData.h`。若修改多语言文案，必须使用经认可的开源字体（优先使用 `DroidSansFallbackFull.ttf`，Apache-2.0；若使用 `NotoSansCJK` 等 `OFL-1.1` 字体，须保留 OFL-1.1 声明并同步更新 `THIRD_PARTY_NOTICES.md`）运行 `scripts/gen_pabl_i18n.py`；
- **不兼容许可证的第三方代码**（见下节）。

### 2.3 允许与禁止引入的第三方开源许可证

由于本项目上游 `QcomModulePkg` 主体采用 `BSD-3-Clause-Clear` 且项目本身采用非商业许可：

- **允许引入的宽松许可**：`BSD-2-Clause`、`BSD-2-Clause-Patent`、`BSD-3-Clause`、`BSD-3-Clause-Clear`、`MIT`、`Apache-2.0`、`Zlib`、`ISC`（引入时必须保留原版权头并在 `THIRD_PARTY_NOTICES.md` 中登记）；仅限字体资源允许额外使用 `OFL-1.1`（须保留原字体版权与 OFL-1.1 声明）。
- **禁止引入的许可**：`GPL-2.0`、`GPL-3.0`、`AGPL-3.0`、`LGPL-*`、`MPL-2.0`（弱传染文件）、`CC-BY-NC-SA`（ShareAlike 冲突）或任何来源不明/无许可说明的第三方代码（若上游本身为 `GPL / BSD` 双许可如 `libfdt`，须显式声明按 BSD 条款选用）。

---

## 3. 新机型适配与工程开发规范

新增高通机型适配请先通读 [高通平台新设备适配完整指南](docs/adaptation/new-device-guide.md) 及对应厂商速查文档（[联想](docs/adaptation/lenovo.md)、[小米](docs/adaptation/xiaomi.md)、[一加](docs/adaptation/oneplus.md)），并遵守以下仓库工程约束：

1. **纯 LF 换行符**：所有文本文件（`.c`、`.h`、`.cpp`、`.inc`、`.dsc`、`.fdf`、`.dec`、`.inf`、`.py`、`.sh`、`.md`、`.json`、`.html`、`.js`、`.svg` 等）必须保持纯 LF（`\n`）换行，严禁引入 CRLF（`\r\n`）。
2. **原创源码文件头标识**：本项目原创的新增源码文件如需标注许可头，请使用 `SPDX-License-Identifier: LicenseRef-PABL-FB-NonCommercial`（切勿误贴 `BSD-2-Clause-Patent` 或 `MIT`）。
3. **勿手改或提交构建期自动生成文件**：以下文件由构建流程自动生成，请修改其上游源文件而非直接编辑生成结果：
   - 仓库内受控生成文件：`PablI18nIds.h` / `PablI18nData.h`（源：`src_overlay/Platforms/QcomModulePkg/Resources/pabl_i18n.json`）、`NoAvbStockVbh.h`（源：`config/devices/<soc>/<device>.json`）
   - 构建期未跟踪产物（已列入 `.gitignore`，严禁强制提交）：`NoAvbPreInitBlob.h`（源：`scripts/no_avb_preinit.c`）、`FastbootVersionInfo.h`（源：`VERSION` 与 Git 提交信息）、`src_overlay/patches/qcom_fastboot_esp_menu.patch`（`EXPORT_PATCH=1` 时按需导出）
4. **关键安全不变量**：
   - `DeviceInfoInit` 的初始化回退必须保持只读，严禁改为写分区（`WRITE_CONFIG`）；
   - 未经针对目标固件版本逆向验证前，严禁跨版本直接套用 PMIC / SPMI / 电量计 / 充电驱动的二进制补丁偏移；
   - 若新增或修改 Fastboot 写操作，必须遵循分级安全门控规范。
5. **必须通过本地编译与自动化校验**：
   - 固件改动：运行 `bash scripts/build.sh --device <soc>/<device> --clean`（首次或改核心配置时）并执行 `python3 scripts/verify_rebuilt_images.py --device-spec <soc>/<device>`，确认输出 `ALL VERIFICATION CHECKS PASSED.`；
   - Android OTA Bridge / WebUI 改动：运行 `bash android_ota/build_module.sh`，确认所有单测、WebUI i18n 1:1 键校验、防回流检查与零 `system/` 检查全部通过。
6. **文档与提交历史规范**：
   - 新增设备时同步更新 [README.md](README.md) 支持设备表与 `docs/adaptation/` 文档；`docs/` 中仅对可能永久损坏设备或导致不可逆变砖的警告使用粗体；
   - 本仓库的整数版本号（`versionCode`）直接来源于线性提交计数（`git rev-list --count HEAD`），**合并 PR 时严禁使用 Squash Merge 或改写主干历史**，请保持清晰、合理的独立提交（Conventional Commits 风格，如 `feat(xiaomi-mayfly): ...`）。

---

## 4. Pull Request 提交前自检清单

- [ ] 我已阅读并同意 [LICENSE](LICENSE) 与本文件第 1 节的贡献者许可条款（知悉排除项不在贡献授权范围内）；
- [ ] 所有新增/修改文本文件均为纯 LF 换行；
- [ ] 原创代码文件头未误用宽松开源 SPDX 标识符；
- [ ] 未包含个人设备序列号、原厂读回转储、专有商业字体位图或不兼容许可证代码；
- [ ] 若引入新的宽松开源代码，已保留原版权头并更新 [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)；
- [ ] 若为新机型适配，已在 PR 描述中写明实机验证状态（启动 PABL-FB / Android 引导 / Fastboot / 电量与充电检查 / OTA 兼容性）及对应原厂固件版本；
- [ ] 已运行 `scripts/verify_rebuilt_images.py`（及/或 `android_ota/build_module.sh`）并全部通过。
