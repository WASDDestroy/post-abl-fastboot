# Xiaomi 13（`xiaomi-fuxi` / SM8550）适配记录

[返回小米适配情况](../status.md) | [小米厂商通用参考](../../xiaomi.md) | [新设备适配完整指南](../../new-device-guide.md) | [返回 README](../../../../README.md)

`sm8550/xiaomi-fuxi` 是 Xiaomi 13（`fuxi` / 型号 `2211133C`）的声明式适配档案，锁定 HyperOS `OS4.0.3.0.XMCCNXM`（Android 17）作为唯一原厂固件基线。设备配置位于 `config/devices/sm8550/xiaomi-fuxi.json`。

## 从原厂固件构建

按[构建指南](../../../build-and-flashing.md)准备 WSL2、隔离 venv 与 LLVM。在仓库根目录执行以下命令，将 `images` 改为原厂包解压后的目录。

```bash
images=/path/to/OS4.0.3.0.XMCCNXM/images
spec=sm8550/xiaomi-fuxi
source "${WORK_DIR:-$HOME/edkii_tb522_work}/venv/bin/activate"
python3 scripts/extract_dxe.py --device "$spec" --firmware "$images" --skip-if-cached
bash scripts/build.sh --lock-status
bash scripts/build.sh --target "$spec" --clean
python3 scripts/verify_rebuilt_images.py --device-spec "$spec"
```

输出位于 `output/target/product/sm8550/xiaomi-fuxi/nosb_debug/images/uefi_fuxi_nosb_v4.img`。检查最后一行是否为 `ALL VERIFICATION CHECKS PASSED.`。保留本地 `extracted/sm8550/xiaomi-fuxi/` 供再次构建与镜像比对，勿提交缓存或固件。

## 适配说明

设备使用 SM8550 `KailuaPkg` 的公共平台代码与 `Device/xiaomi-fuxi/` 覆盖层。配置声明 7 个驱动、14 处固定补丁，并锁定原厂固件、补丁后驱动和镜像的 SHA-256。`ProjectInfoDxe` 被排除。ACPI 与 Linux DTB 使用开源占位桩，本地提取的闭源驱动不进入 Git。

`scripts/devices/xiaomi-fuxi/verify.py` 作为设备验证钩子，核对补丁表、排除项、驱动哈希、锁状态交接和 HOB 相关标记。`scripts/verify_rebuilt_images.py` 会在设备构建策略允许时调用该钩子。

设备使用上游只读 `DeviceInfoInit` 逻辑，不写回 `devinfo`。默认关闭早期屏幕日志。SPSS KeyMint 共享路径通过 `PcdOemXiaomiSkipSpssShare` 控制，当前 fuxi 配置启用跳过路径。

## 已知限制

> **由于电池温度在 Post-ABL 阶段按固定值处理，软件层无法感知真实电池温度，严禁在高温或无人看管状态下长时间插线充电停留在 Fastboot 界面。** **fuxi 关闭了硬件看门狗保护，早期死循环可能无法自动复位，遇到卡死只能单独长按电源键硬复位，严禁使用电源键与音量下组合键触发不断电热复位。**

测试机的音量减键硬件失灵，`Vol Up + Vol Down` 热键拦截未实测。设备处于 NO_AVB 回锁态时，原厂 Fastboot 拒绝 `fastboot boot`，后续试机走 `pabl_fb` 刷写路径。真实增量 / 全量 OTA 及 OTA 事件向 `ksud` 修补插件的派发尚未实测。

## 验证记录

已完成的验收包括干净构建、真实镜像校验、Android 往返启动、锁定态与 NO_AVB 回锁态检查、OTA Bridge 基线导入和重启矩阵。当前设备的实际结果以构建产物校验和实机记录为准。更细的调试过程、补丁字节和逐项流水账保留在设备本地资料，不进入用户文档。
