# 联想（Lenovo）设备适配速查

[返回 README](../../README.md) | [平台适配与底层补丁](../platform-adaptation.md)

本文档汇总高通平台联想设备的 PABL-FB 适配边界、`OemPlatformLibLenovo` 能力开关矩阵、固件提取关注点与 Android OTA 桥接差异，供新增或维护联想机型时速查。

## 已建档与参考机型

- `sm8750/lenovo-tb522`（Lenovo Legion Tab Y900 13" / `TB522FU` / `mojito`，SM8750 / `PakalaPkg`）：已实机验证。具备 `oemowninfo`、RPMB `OemRegion`、`BoardIdDxe`、`BL_UNLOCK_SN1/2`、无基带 Wi-Fi-only 占位、7 个 Post-ABL 兼容性 DXE 补丁以及 NO_AVB LUN4 零空洞更名分区布局（`xbmeta_a` / `qvmfw_a` / `qvmfw_b`）。
- `TB710FU`（SM8650，分支参考）：存在 RPMB `OemRegion`、`BoardIdDxe` 与 `BL_UNLOCK_SN1/2`，但该机型分区表中不存在 `oemowninfo` 分区。

## `OemPlatformLibLenovo` 能力开关矩阵

联想私有能力通过 `QcomModulePkg/Library/OemPlatformLib/OemPlatformLibLenovo.inf` 接入，各项子能力在 `QcomModulePkg.dec` 中均默认为 `FALSE`，可在设备目录 `PcdsFixedAtBuild.dsc.inc` 中按真实硬件独立启用或关闭：

| FixedPCD | 作用范围 | `TB522FU` | `TB710FU` | 新增联想机型确认方法 |
| --- | --- | --- | --- | --- |
| `PcdOemLenovoHasOemOwnInfo` | `oemowninfo` 分区读取、保护分区追加、`oem oemowninfo-get`、GSN/PSN/机型名/显示版本号、`androidboot.lenovo.*` 与 `androidboot.countrycode=` | `TRUE` | `FALSE` | 检查原厂 GPT 是否包含 `oemowninfo` 分区 |
| `PcdOemLenovoHasRpmbRegion` | RPMB `OemRegion`（`PRC`/`ROW`）解析、`oem toggle-region`、`rpmb-region` 变量及菜单状态行 | `TRUE` | `TRUE` | 确认原厂 ABL 是否使用联想 RPMB `OemRegion` 结构 |
| `PcdOemLenovoHasBoardIdDxe` | 调用原厂 `BoardIdDxe` 协议发布 `hwboardid` | `TRUE` | `TRUE` | 解包原厂 UEFI FV 确认是否携带 `BoardIdDxe` |
| `PcdOemLenovoHasBlUnlockSn` | 结合 `ChipInfo` 与 UFS 序列号派生并发布 `BL_UNLOCK_SN1` / `BL_UNLOCK_SN2` | `TRUE` | `TRUE` | 核对原厂解锁流程是否依赖双段 SN |
| `PcdOemReportWifiOnlyNoImei` | 向 `getvar` 发布 `imei1`/`imei2`/`meid = "NotSupport!"` | `TRUE` | 按版本区分 | 纯 Wi-Fi 平板设 `TRUE`，5G/LTE 蜂窝机型保持 `FALSE` |

未匹配上述任意已确认特性的新功能不应强行修改 `QcomModulePkg` Core，而应通过 `OemPlatformLib.h` 中的 `OEM_BOOT_OPS` / `OEM_FASTBOOT_OPS` 回调扩展。

## 新增联想机型快速适配步骤

1. 设备目录与库绑定：在 `src_overlay/Platforms/<Pkg>/Device/<vendor>-<model>/` 下维护 `Defines.dsc.inc`（设置 `DEFINE OEM_PLATFORM_LIB_INF = QcomModulePkg/Library/OemPlatformLib/OemPlatformLibLenovo.inf`）、`PcdsFixedAtBuild.dsc.inc`、`PlatformMemoryMapLib`（确保 `"Kernel Log"` 供动态 `ramoops` / `LIVE_RING` 发现）及显示面板 XML。
2. 声明式设备配置：新建 `config/devices/<soc>/lenovo-<model>.json`，设置 `"aliases"`（对应 `ro.product.device` / `ro.product.model`）、`"bootshim"`、`"bootimg"`（v3/v4 与页面大小）、`"oem_profile"`（`"library": "lenovo"` 与对应的 5 项布尔字段）以及 `"verify"`（分辨率、SMBIOS、内存窗口、必要 DXE 与二进制补丁断言）。
3. 原厂 DXE 兼容性分析：从原厂读取/解包 UEFI FV 提取核心驱动，重点核对 `ClockDxe` 显示时钟投票（CESTA）、`SPMIDxe` / `PmicDxe` 只读写保护、`QcomChargerDxeLA` 电压与温度查询、`UFSDxe` / `UsbConfigDxe` 外设状态保留以及 `BoardIdDxe` 依赖协议；具体参考 [TB522FU 底层补丁说明](../platform-adaptation.md)。
4. BootImg 与 OTA 桥接核对：确认目标机型的 `boot` / `init_boot` 分区布局；使用 `scripts/gpt_tool.py`（`noavb-rename`）基于本机原厂 `gpt_main4.bin` 生成零空洞更名分区表后，`android_ota` 的 `pabld` 会零配置自动将 `xbmeta_a`、`qvmfw_a`、`qvmfw_b` 映射给 `update_engine`，无需编写机型专属 LBA 空洞表（旧版打洞用户升级新版模块时自动迁移）。

> [!CAUTION]
> **未经原厂二进制逆向确认前，严禁在新机型上盲目复用其他机型的 `SPMIDxe`、`PmicDxe` 或 `QcomChargerDxeLA` 补丁偏移；错误的 PMIC / SPMI 寄存器写入或失效的电池温控配置可能导致供电异常、热失控甚至永久损坏设备硬件。**
>
> **严禁在未保留完整原厂签名启动链分区与原厂 GPT 分区表的前提下回锁 Bootloader，否则可能造成无法逆转的启动失败或设备变砖。**

## 构建与校验命令

```bash
# 列出当前支持的所有设备配置档案
bash scripts/build.sh --list-devices

# 构建联想 TB522FU（或替换为新添加的 <soc>/<device>）
bash scripts/build.sh --device sm8750/lenovo-tb522
```

在 Windows 端运行配置驱动校验：

```powershell
python scripts\verify_rebuilt_images.py --device-spec sm8750/lenovo-tb522
```
