<!--
请根据本次 PR 的类型选择对应模板，不要直接提交本引导页。
Please select the matching PR template below instead of submitting this chooser notice directly.
-->

## 请选择 PR 模板 / Please Select a PR Template

本仓库提供两套中英双语 PR 模板，请按变更类型选择：

This repository provides two bilingual PR templates. Please choose the one matching your change:

1. **新机型适配 / 设备基线迁移与维护（Device Adaptation & Baseline Maintenance）**
   - 模板文件：[`.github/PULL_REQUEST_TEMPLATE/device_adaptation.md`](https://github.com/WASDDestroy/post-abl-fastboot/blob/main/.github/PULL_REQUEST_TEMPLATE/device_adaptation.md)
   - 快速切换：点击 [使用设备适配模板新建 PR](https://github.com/WASDDestroy/post-abl-fastboot/compare?expand=1&template=device_adaptation.md)，或在当前 PR 对比页 URL 末尾追加 `&template=device_adaptation.md`（若 URL 无 `?` 则追加 `?template=device_adaptation.md`）并刷新。
   - Quick switch: [Open PR with Device Adaptation template](https://github.com/WASDDestroy/post-abl-fastboot/compare?expand=1&template=device_adaptation.md), or append `&template=device_adaptation.md` (or `?template=device_adaptation.md`) to the current compare URL and reload.

2. **通用变更：核心 UEFI / 平台 / Android OTA Bridge & WebUI / 脚本 / 文档（General Changes）**
   - 模板文件：[`.github/PULL_REQUEST_TEMPLATE/general.md`](https://github.com/WASDDestroy/post-abl-fastboot/blob/main/.github/PULL_REQUEST_TEMPLATE/general.md)
   - 快速切换：点击 [使用通用变更模板新建 PR](https://github.com/WASDDestroy/post-abl-fastboot/compare?expand=1&template=general.md)，或在当前 PR 对比页 URL 末尾追加 `&template=general.md`（若 URL 无 `?` 则追加 `?template=general.md`）并刷新。
   - Quick switch: [Open PR with General template](https://github.com/WASDDestroy/post-abl-fastboot/compare?expand=1&template=general.md), or append `&template=general.md` (or `?template=general.md`) to the current compare URL and reload.

> [!IMPORTANT]
> 提交前请先阅读 [CONTRIBUTING.md](https://github.com/WASDDestroy/post-abl-fastboot/blob/main/CONTRIBUTING.md) 与 [LICENSE](https://github.com/WASDDestroy/post-abl-fastboot/blob/main/LICENSE)。严禁提交闭源二进制或原厂固件提取物；涉及设备启动的 PR 必须在成功刷入 `boot` 分区并持久引导进入 PABL-FB 后提交（不允许仅通过 `fastboot boot` 临时测试后合并）。
>
> Please read [CONTRIBUTING.md](https://github.com/WASDDestroy/post-abl-fastboot/blob/main/CONTRIBUTING.md) and [LICENSE](https://github.com/WASDDestroy/post-abl-fastboot/blob/main/LICENSE) first. Proprietary binaries and stock firmware extractions are strictly forbidden. PRs involving device boot MUST verify persistent boot into PABL-FB after flashing the `boot` partition (`fastboot boot` is for temporary testing only and is not eligible for merge).
