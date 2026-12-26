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

## 私有数据结构与分区偏移参考

以下偏移与解析规则来自 `TB522FU` 原厂 `LinuxLoader` 对齐实现，供适配其他联想机型或排查字段读取异常时参考。

### `DeviceInfo` 3352 字节扩展与 `OemRegionInfo`（`+0x0CC8`）

在 `DeviceInfo.h` 中，将 `DeviceInfo` 在原有 3272 字节（至 `FrsSec[32]` 结束）的基础上向后扩展至 `3352` 字节（`0x0D18`）。现有关键字段偏移保持不变（`magic` 位于 `+0x0000`，`rollback_index[32]` 位于 `+0x0898`）；非 `AUTO_VIRT_ABL` 构建下通过 `STATIC_ASSERT` 在编译期校验各偏移与尺寸。

在 `FrsSec[32]` 之后（`+0x0CC8`）追加 76 字节联想私有结构 `OemRegionInfo`（尾部带 4 字节 8 字节对齐填充）：

| 相对偏移 | 长度 | 字段名 | 说明 |
| --- | --- | --- | --- |
| `+0x00` | 8 B | `Magic1` | 固定魔数 `LENOVO_REGION_MAGIC1`（`"deadbeef"`） |
| `+0x08` | 4 B | `Version` | 区域锁结构版本号（`UINT32`，合法范围 `< 2`，即 `< LENOVO_REGION_MAX_VER`） |
| `+0x0C` | 16 B | `Region` | NUL 结尾的 3 字符 ASCII 区域码（如 `PRC` 或 `ROW`） |
| `+0x1C` | 8 B | `Magic2` | 固定魔数 `LENOVO_REGION_MAGIC2`（`"beefdead"`） |
| `+0x24` | 40 B | `Reserved` | 保留字节 |

`DeviceInfo.c` 中 `ReadOemRegionString()` 的解析规则如下：

- 若 `FirstReadDevInfo` 尚未完成初始化，或 `DevInfoSource != DEVICE_INFO_SOURCE_RPMB`，输出 `"unavailable"` 并返回 `EFI_NOT_READY`。
- 若 `Magic1` 与 `Magic2` 均不匹配，检查整个 76 字节 `OemRegion`：全为 `0x00` 或 `0xFF` 判定为 `"unset"`（`EFI_NOT_FOUND`）；含非空白数据判定为 `"corrupt"`（`EFI_COMPROMISED_DATA`）。
- 若单侧魔数无效、`Version >= 2`、遇到非可打印 ASCII 或去除尾部空白后长度不等于 3 字符，输出 `"corrupt"`（`EFI_COMPROMISED_DATA`）。
- 校验通过则输出 3 字符区域码并返回 `EFI_SUCCESS`。

### `oemowninfo` 分区常用偏移与错误码

`Board.h` 与 `Board.c` 通过 `ReadLenovoOemOwnInfoField()` 从裸 GPT 分区 `oemowninfo` 只读提取联想扩展字段（支持全部 13 个原厂字段，经 `fastboot oem oemowninfo-get <field>` 查询）。引导 Android 内核时，`UpdateCmdLine.c` 按原厂 ABL 顺序写入下列参数（BootImg v4+ 下写入 bootconfig 并在开启 StockABL 透传时自动去重合并）：

- `countrycode`（偏移 `+0x00E4`，`LENOVO_OEMOWNINFO_COUNTRYCODE_OFFSET`，长度 `0x0020` / 32 字节，如 `CNXX`）：映射为 `androidboot.countrycode=`，并供 Fastboot 菜单 `RPMB/oemowninfo Region -` 与 RPMB 区域锁比对。
- `btaddr`（偏移 `+0x0105`，6 字节逆序格式化为 `xx:xx:xx:xx:xx:xx`）：映射为 `androidboot.lenovo.btaddr=`。
- `wifiaddr`（偏移 `+0x0126`，6 字节正序格式化为 `xx:xx:xx:xx:xx:xx`）：映射为 `androidboot.lenovo.wifiaddr=`。
- `psn` / `gsn`：映射为 `androidboot.lenovo.psn=`、`androidboot.lenovo.gsn=`，并保留原始大写 GSN 作为 `serialno` 与 USB `iSerialNumber`。

`ReadLenovoOemOwnInfoField()` 返回的细分错误码：

- 未找到 `oemowninfo` 分区返回 `EFI_NO_MEDIA`；块设备协议缺失或分区尺寸不足返回 `EFI_DEVICE_ERROR`；磁盘读块失败透传底层错误码。
- 目标字段全为 `0x00` 或 `0xFF`（或裁剪空白后为空且区域内仅含 `0x00`/`0xFF`/空白符）返回 `EFI_NOT_FOUND`。
- 首字节为 `0x00`/`0xFF` 但后续含非空白残余，或存在不可打印 ASCII（`< 0x20` 或 `> 0x7E`）返回 `EFI_COMPROMISED_DATA`。
- 读取成功返回 `EFI_SUCCESS`。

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
