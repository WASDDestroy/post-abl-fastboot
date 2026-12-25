# 一加（OnePlus）设备适配速查

[返回 README](../../README.md) | [平台适配与底层补丁](../platform-adaptation.md)

当前状态说明：仓库 `main` 主干已完成高通多硅片与厂商解耦架构重构，但尚未包含经过实机验证的一加（OnePlus）设备配置档案。本文档基于 PABL-FB 通用 Core 与空厂商实现（`OemPlatformLibNull`）梳理一加机型的移植起点、验证流程与待实机确认清单，未实测的硬件地址与私有驱动细节不做预先假定。

## 推荐起点：`OemPlatformLibNull` 基线

高通平台的一加机型与联想的 `oemowninfo`、`BoardIdDxe`、RPMB `OemRegion` 及 `BL_UNLOCK_SN1/2` 体系完全不同，移植初期应直接继承通用平台默认配置：

- DSC 绑定保持默认 `OEM_PLATFORM_LIB_INF = QcomModulePkg/Library/OemPlatformLib/OemPlatformLibNull.inf`，使全部 `PcdOemLenovo*` 与 `PcdOemReportWifiOnlyNoImei` 保持 `FALSE`。
- Core 层 `DeviceInfo` 偏移 `3272` 起的 `76` 字节保留区保持不透明 `OemPayload`，不会按联想结构误解析或改写原厂 RPMB / `devinfo` 字段。
- 设备日志缓冲区与内核 `ramoops` 通过 `GetPablRamoopsRegion()` 动态读取当前设备 `PlatformMemoryMapLib` 中的 `"Kernel Log"` 区域，无需改动 Core 代码。

最小声明式设备配置（`config/devices/<soc>/oneplus-<codename>.json`）参考结构：

```json
{
  "soc": "<soc>",
  "silicon": "<SiliconDir>",
  "device": "oneplus-<codename>",
  "product_tag": "<TAG>",
  "aliases": ["<ro.product.device>", "<ro.product.model>", "oneplus-<codename>"],
  "oem_profile": {
    "library": "null",
    "has_oemowninfo": false,
    "has_rpmb_region": false,
    "has_boardid_dxe": false,
    "has_bl_unlock_sn": false,
    "wifi_only_no_imei": false
  },
  "release": {
    "include_gpt_tool": false,
    "generate_update_json": true
  }
}
```

## 移植步骤与排查要点

1. 固件提取与 BootImg 格式确认：从目标一加机型提取原厂 `xbl`、`abl`、`boot`（及 `init_boot`、`vendor_boot`、`dtbo`），确认内核与 ramdisk 存放位置（Android 13+ GKI 机型通常把通用 ramdisk 放在 `init_boot`，`boot` 仅承载内核或作为 PABL-FB 载体），并核对 `header_version`（v3 或 v4）与 `pagesize`（常见为 `4096`）。
2. SoC 包与内存映射对齐：选择或新建对应高通 SoC 包（如 SM8750 `PakalaPkg` 或其他目标芯片包），根据原厂 UEFI `PlatformInfo` / XBL 日志核对 `UEFI FD`、`Display Reserved`、`DXE Heap`、`Qcom Ramoops` 等物理地址段，并在 `PlatformMemoryMapLib` 中定义合法的 `"Kernel Log"` 区域。
3. BootShim 与 SEC 协议扫描：按目标机型的 `UEFI FD` 基址与大小配置 `bootshim.uefi_base` 与 `bootshim.uefi_size`，确认 `SecProtocolFinderLib` 能正确扫描原厂 `TE` 镜像并发布 SEC/DXE 协议。
4. 显示面板与 Post-ABL DXE 兼容性：核对 AMOLED 面板工作模式（CMD Mode / Video Mode 与 DSC 参数）及帧缓冲基址；若原厂 ABL 移交后出现灰屏、掉电重启、USB 失联或 UFS 挂载失败，需逐一排查原厂 `ClockDxe`、`SPMIDxe`、`PmicDxe`、`QcomChargerDxeLA`、`QcomWDogDxe`、`UFSDxe` 与 `UsbConfigDxe` 在 Post-ABL 阶段的二次初始化行为（补丁模式可类比参考 [TB522FU 底层补丁说明](../platform-adaptation.md)，但绝对偏移必须对目标机型原厂二进制重新逆向确定）。
5. 优先非破坏性验证与关键分区备份：多数已解锁 Bootloader 的一加高通机型在原厂 Fastboot 阶段支持 `fastboot boot <pabl_fb.img>` 直接从内存引导测试。正式写入 `boot` 分区前，务必先完成原厂 `boot`、`init_boot`、`vbmeta*`、基带/校准与欧加特有配置分区（如 `persist`、`modemst1`/`modemst2`、`param`、`oplusreserve*`）的完整只读备份。
6. Android OTA Bridge（`android_ota`）适配说明：`pabld` 会零配置自动探测 `xbmeta_a` / `qvmfw_a` / `qvmfw_b` 更名分区并动态发现 `/dev/block/bootdevice/by-name` 或 `/dev/block/platform/soc/*.ufshc/by-name`（保留原厂 GPT 时自动跳过别名映射）；`update.json` WebUI 支持按 `"devices"` 键名与 `"aliases"` 精确匹配一加机型并在不匹配时阻止跨机型在线刷入。若目标一加机型无需钉住修改版 NO_AVB `abl`/`xbl`，可在 `/data/adb/pabl_ota/config.conf` 将 `pinned_partitions` 设为 `none`，仅保留 `TrailingBoot`、`flash-pabl` 与 `init_boot` 自动修补能力。

## 待实机验证项目清单

以下事项在具体一加机型真机带通前仍属未验证状态，移植时需逐项实测记录：

- 原厂 ABL 向下游 `LinuxLoader` / Post-ABL UEFI 传递 DTB、硬件配置及解锁状态的 HOB/参数格式。
- 原厂 `ClockDxe` / `DisplayDxe` 对高刷 LTPO AMOLED 面板在 ABL -> UEFI -> Android 内核切换链中的时序兼容性。
- 欧加原厂 `abl` / `KeyMint` 对 AVB 回滚索引、`green`/`orange` 状态及用户数据 FBE 密钥上下文（OEM RoT）的一致性要求。
- 如后续需要暴露一加专有硬件状态（例如工程模式参数或特殊只读分区信息），建议在 `QcomModulePkg/Include/Library/OemPlatformLib.h` 接口后新增独立 `OemPlatformLibOnePlus` 实现，保持 Core 中立。

> [!CAUTION]
> **未经对目标机型原厂固件逆向验证前，严禁套用其他厂商或机型的 `SPMIDxe`、`PmicDxe`、`ClockDxe` 二进制补丁偏移或内存映射地址；错误的电源管理写操作或电压/温控逻辑异常可能永久损坏硬件或引发电池热失控风险。**
>
> **在完成原厂完整分区备份、且确认已刷回目标系统版本对应的完整原厂签名镜像之前，严禁执行 Bootloader 回锁操作，以免触发 `dm-verity`/`AVB` 校验失败导致不可逆变砖。**

## 构建与校验命令

完成设备配置档案后，使用统一构建与校验入口：

```bash
bash scripts/build.sh --device <soc>/oneplus-<codename>
```

```powershell
python scripts\verify_rebuilt_images.py --device-spec <soc>/oneplus-<codename>
```
