<p align="center">
  <img src="docs/assets/pabl-fb-logo.svg" alt="PABL-FB Logo" width="160" height="160">
</p>

# Post-ABL Fastboot (PABL-FB)

面向高通平台 Android 设备的 Project Mu / EDK2 Post-ABL UEFI 引导与多设备适配项目，基于 `Project-Aloha/mu_aloha_platforms` 构建，在原厂 ABL 之后运行图形化 Fastboot 菜单、UEFI ESP 系统引导及增强调试环境。

> [!CAUTION]
> 本项目仍处于早期实验阶段（Alpha）。
>
> 电池安全警告：不充分的温控和充电设置可能导致意外伤害或者设备掉电，请勿在无人看管时长期令设备处于 PABL-FB 或在 PABL-FB 充电！

> [!IMPORTANT]
> 不支持 OPPO/OnePlus/realme 设备，它们的 NO_AVB 路径依旧引用 VBData 结构体，造成空指针解引用，整机会直接崩溃，然后由看门狗重启。

## 支持设备与适配状态

| 设备档案 | 机型与代号 | SoC 平台 | 状态 |
| --- | --- | --- | --- |
| `sm8750/lenovo-tb522` | Lenovo Legion Tab Y900 13"（TB522FU / mojito） | SM8750 | ✅ |
| `sm8750/xiaomi-haotian` | Xiaomi 15 Pro（haotian / O2） | SM8750 | ✅ |
| `sm8750/xiaomi-xuanyuan` | Xiaomi 15 Ultra（xuanyuan / O1，25010PN30C / 25019PNF3C） | SM8750 | ✅ |
| `sm8750/xiaomi-dada` | Xiaomi 15（dada / O3） | SM8750 | ✅ |
| `sm8750/xiaomi-warsaw` | Redmi K90 Ultra（warsaw / M332BF） | SM8750 | ✅ |
| `sm8750/xiaomi-annibale` | Redmi K90（annibale / P11） | SM8750 | ✅ |
| `sm8750/xiaomi-piano` | Xiaomi Pad 8 Pro（piano / 25091RP04C） | SM8750 | ✅ |
| `sm8750/xiaomi-bixi` | Xiaomi MIX Flip 2（bixi / O8，2505APX7BC / 2505APX7BG） | SM8750 | ✅ |
| `sm8735/xiaomi-onyx` | Redmi Turbo 4 Pro（onyx / 25053RT47C） | SM8735 | ✅ |
| [`sm8735/xiaomi-yupei`](docs/adaptation/yupei.md) | Xiaomi Pad 8（yupei / 25097RP43C） | SM8735P | ⌛️ 实验性本地构建（`nosb_debug`）。历史镜像已验证显示、实时电压、Android 启动及一次全量 OTA；验证镜像 `#330` 已临时引导验证菜单、按键、Fastboot/VADC、Android 交接及槽位 B 前段安装，安装后复测设备信息、实时电压变化与 Android 启动通过。充电、增量 OTA 未验证 |
| `sm8475/xiaomi-mayfly` | Xiaomi 12S（mayfly / L3S，非 NO_AVB / AVB2 透传参考实现） | SM8475 | ✅ |
| `sm8550/xiaomi-vermeer` | Redmi K70（vermeer / 23113RKC6C） | SM8550 | ✅ |

✅：完整支持；⌛️：验证中；❌：不支持

其他厂商或新增机型请参阅下方多设备适配与厂商速查入口。

## 主要功能

- 三引导目标，可在 PABL-FB, UEFI ESP, Android 三个引导目标之间切换
> [!TIP]
> 还支持按住音量减（小米机型为同时按住音量加和音量减）强制进入 PABL-FB，或通过菜单项、命令行进入指定目标，参阅 [重启矩阵](docs/reboot-matrix.md) 了解完整信息。
- 图形化双色磁贴菜单与状态看板：采用对齐 WebUI 的 Breed 极简控制台风格与横竖屏自适应 Metro 大磁贴导航（纯高亮反色焦点，竖屏设备支持纵向滚动磁贴），支持基于 RTC 锚点的日夜双色主题（无锚点或夜间默认纯黑底匹配开机第一屏，07:00 至 17:59 自动切换浅色）、抗锯齿中/英双语界面，以及独立的设备信息页（逐行对齐场宽展示引导状态、板号与系统版本、电池电压与深夜提示）
  ![中文模式的 PABL-FB](docs/assets/pabl_menu_zh_cn.png)
- 增强体验的 USB Fastboot：
  - 低电压禁止刷机并提供醒目警告
  - 小米风格的 `partition_ab` 刷入目标，使用一条命令刷写两个插槽
  - 支持按 UFS LUN 刷入分区表（`fastboot flash partition:<LUN>`，默认不擦除 LUN 数据）
  - `fastboot fetch` 导出设备物理分区和逻辑分区（实验性）
  - 支持 `fastboot boot` 从内存引导二进制
  - `fastboot oem toggle-oem-unlock <0|1>` 可双向切换 FRP 允许解锁开关，配合 `fastboot flashing unlock` 解锁或保护 Bootloader
- NO_AVB 高级支持：
  - 通过 `fastboot boot` 或尾随的  `kernel_boot` 引导内核
  - 查询或清零 RPMB 回滚索引（具体风险请先评估相关说明）
  - 完善的 Android 引导支持
- 支持增量 OTA（需要辅助模块）
- 保留用户数据：在锁定设备上保留用户数据刷入，就算 OTA 将固件抹去也可以安全留存数据
- 自动日志留存：自动把启动与内核异常日志留存到 `logfs` 日志分区，方便事后导出排查
- 分级安全门控：
  - 常规操作默认放行；
  - 关键底层校准分区与单端分区表写操作受 `flashing unlock_critical` 保护；
  - RPMB 写操作通过易失开关单独门控

## 多设备适配与厂商速查

新增高通 SoC 或不同 OEM 机型时，通用核心与各厂商扩展能力完全解耦，可按厂商速查指引快速核对配置与兼容性要点：

- [新设备适配完整指南](docs/adaptation/new-device-guide.md)：从原厂固件解包、内存对齐、DXE 补丁逆向、声明式建档到 NO_AVB 分区表重命名布局的完整移植步骤。
- [联想（Lenovo）设备适配速查](docs/adaptation/lenovo.md)：涵盖已验证的 TB522FU 与 TB710FU 等机型的能力开关差异、联想 DXE 补丁经验与 OTA 布局说明。
- [小米（Xiaomi）设备适配速查](docs/adaptation/xiaomi.md)：Xiaomi 15 Pro（`haotian`）、Xiaomi 15（`dada`）、Xiaomi 15 Ultra（`xuanyuan`）、Xiaomi MIX Flip 2（`bixi`）、Redmi K90 Ultra（`warsaw`）、Redmi K90（`annibale`）、Xiaomi Pad 8 Pro（`piano`）、Redmi Turbo 4 Pro（`onyx`）、Xiaomi 12S（`mayfly`）与 Redmi K70（`vermeer`）的硬件规格、内存隔离、Post-ABL DXE 补丁与试机清单。
- [平台底层适配参考](docs/platform-adaptation.md)：高通平台通用硬件内存布局、帧缓冲日志以及多硅片抽象框架说明。

## 快速开始

从零准备受支持固件、读出并修补 LUN4 分区表、备份关键数据、刷入 PABL-FB 与尾随内核、配置启动目标与 GREEN/ORANGE 模式以及从 PABL-FB 恢复原厂的完整指引，请参阅 [快速开始指南](docs/quick-start.md)。

## 更新 PABL-FB

### 附加模块和更新提示

附加模块支持从 GitHub 仓库检测模块自身和 PABL-FB 的版本更新。当 PABL-FB 固件有可用的版本更新时，将在启动界面和 PABL-FB 菜单提示您：

![开机画面更新提示](docs/assets/update_notification_splash.png)

![PABL-FB 菜单内的更新提示](docs/assets/update_notification_pabl_menu.png)

此时可以启动到系统，前往 WebUI 下载并更新固件。

### 使用电脑刷入

也可以在电脑上下载最新版固件后进入 PABL-FB 刷入：

```shell
fastboot flash pabl_fb path/to/pablfb/firmware.img # 自动检测活动插槽，保留尾随内核
```

## 从源码构建

构建环境基于 WSL2 Ubuntu 22.04，可使用统一派发脚本查看并构建任意设备固件或 OTA 模块：

```bash
bash scripts/setup_wsl_env.sh
bash scripts/build.sh --list-targets
python3 scripts/extract_dxe.py --device sm8750/lenovo-tb522 --firmware <path_to_tb522_firmware> --skip-if-cached
bash scripts/build.sh --target sm8750/lenovo-tb522 --clean
python3 scripts/verify_rebuilt_images.py --device-spec sm8750/lenovo-tb522
```

支持通过逗号分隔的 `--target` 组合多目标（如 `sm8750/lenovo-tb522,ota_module`、`all_devices`、`all`），并可搭配 `--lock-status`、`--no-wait`、`--lock-timeout`、`--dry-run`、`--quiet`、`--incremental` 与 `--ignore-errors`（全局锁默认对并发构建自动排队）。构建产物按 `<soc>/<device>/<variant>` 输出至 `output/target/product/`，发布打包与详细构建参数请见 [构建、校验、目录结构与刷入指南](docs/build-and-flashing.md)。

## 详细文档

项目的所有底层技术细节、命令用法与编译刷入说明已按类别整理至 `docs/` 目录：

- [快速开始指南](docs/quick-start.md)：从准备受支持固件、读出并修补 LUN4 分区表、备份关键数据、原厂 Fastboot 刷入、阅读许可协议、刷入尾随内核、浏览菜单与调整 GREEN/ORANGE 启动模式到从 PABL-FB 恢复原厂的完整入门指引。
- [新设备适配完整指南](docs/adaptation/new-device-guide.md)：新机型解包、内存映射、DXE 补丁逆向、声明式建档与 OTA 桥接配置全流程。
- [联想设备适配速查](docs/adaptation/lenovo.md)：联想机型能力开关矩阵（含 TB522FU 与 TB710FU 差异）、DXE 适配要点与校验命令。
- [小米设备适配速查](docs/adaptation/xiaomi.md)：Xiaomi 15 Pro（`haotian`）、Xiaomi 15（`dada`）、Redmi K90 Ultra（`warsaw`）与 Xiaomi 12S（`mayfly`，非 NO_AVB 参考实现）的内存映射、电量计与 DXE 补丁及实机验证记录。
- [Xiaomi Pad 8（yupei）设备档案](docs/adaptation/yupei.md)：SM8735P 平板在 OS4.0.12.0.XPZCNXM 上的 PABL-FB 适配，含设备覆盖层、DXE 补丁、NO_AVB 路径 A、实时电量读取、构建校验与实机验证状态；记录全量 OTA 实机结果以及充电、增量 OTA 等未验证项与实验性本地构建限制。
- [平台适配与底层补丁](docs/platform-adaptation.md)：内存映射、高分屏帧缓冲适配、Post-ABL DXE 驱动补丁与多硅片厂商解耦架构。
- [启动流程、菜单与分区状态管理](docs/boot-and-partition-management.md)：BDS 启动链路、PMIC 定向重启、`misc` 持久化标志、VerifiedBoot 状态与 A/B 槽位保护。
- [`misc` 分区布局与空间规划](docs/misc-partition-layout.md)：`misc` 分区完整字节偏移映射表、各 PABL-FB 结构体内部保留空间、剩余容量统计与新增功能分配核查清单。
- [重启方式矩阵](docs/reboot-matrix.md)：按默认启动目标（PABL-FB / Android / UEFI ESP）拆分的各模式间切换与重启速查表。
- [NO_AVB 场景下的 Android 引导实现与限制](docs/android-no-avb-boot.md)：无 `vbmeta` 槽位下引导 Android 与密钥上下文对齐说明。
- [Android 层 OTA 兼容与自动迁移方案](docs/android_ota/android-ota-bridge.md)：基于无损尾随内核格式、可配置分区策略、多设备清单与瞬态注入的系统更新桥接方案。
- [pabld 命令手册](docs/android_ota/pabld-cli.md)：守护进程控制、基线管理、GPT 迁移、VBH 计算、在线刷入与 `misc` 联动子命令参考。
- [OTA Bridge 事件总线与插件架构规范](docs/android_ota/ota-plugin-architecture.md)：`pabld` 全生命周期事件钩子、双目录插件叠加、双向消息通道、只读影子注册与下游动态修补插件开发指南。
- [Fastboot 扩展命令与安全门控](docs/fastboot-commands.md)：分区导出、按 LUN 刷入分区表、分级解锁门控、RPMB 与扩展 OEM 命令速查。
- [日志持久化与排障](docs/logging-and-troubleshooting.md)：保留内存窗口、`logfs` 目录布局、接力刷盘时机与日志导出方式。
- [构建、校验、目录结构与刷入指南](docs/build-and-flashing.md)：仓库结构、WSL2 编译校验流程、多设备发布打包与多种刷入方式详解。

## 参与贡献

欢迎社区开发者提交代码改进、文档完善以及新机型适配支持。提交 Pull Request 前请先阅读 [贡献指南](CONTRIBUTING.md) 中的贡献者许可条款、合规红线与校验流程。

## 致谢

- Android OTA Bridge 内置的实验性高通 MBN 防回滚（ARB）扫描插件（`arb_guard`）为纯 C 独立实现（不引入 Rust 依赖），其启发式高通 MBN 元数据校验思路参考并致谢 [syedinsaf/otaripper](https://github.com/syedinsaf/otaripper) 与 [syedinsaf/arbscan](https://github.com/syedinsaf/arbscan)（Apache-2.0）。

## 许可证与合规声明

本项目采用自定义非商业个人使用许可协议，完整条款请参阅 [LICENSE](LICENSE)：

- 允许个人免费下载、学习研究、从源码构建，以及刷入并运行于本人合法拥有的个人设备；
- 严禁将本项目用于任何直接或间接的盈利或商业用途，明确禁止售卖或变相收费分发、预装至待售/改装设备，以及提供任何形式的付费刷机、远程代刷或有偿协助服务（无论收费名义为手工费、远程费、教程费或赞助门槛）；
- 本项目基于 CodeLinaro `QcomModulePkg`（`BSD-3-Clause-Clear` 等）、TianoCore EDK2 / Microsoft Project Mu（`BSD-2-Clause-Patent`）与 `Project-Aloha/mu_aloha_platforms`（`BSD-2-Clause`、`MIT`）等上游开源项目构建，上游原始代码继续受各自原开源协议约束，完整归属与声明见 [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)。

关于闭源 DXE 与原厂提取物的说明：

- 本仓库已不再跟踪任何特定机型的闭源 DXE 二进制或原厂固件提取物，所需组件统一由 `scripts/` 下的自动化脚本从用户本地持有的同名版本原厂固件包中提取并应用补丁；
- 上述原厂组件归高通及对应设备厂商所有，明确排除在本项目许可授权范围之外（详见 [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)）。新机型适配 PR 必须提供提取脚本、设备配置与对应原厂固件版本，不接受直接提交闭源二进制。
