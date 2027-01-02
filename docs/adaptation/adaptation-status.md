# 支持设备与适配状态

[返回 README](../../README.md) | [新设备适配完整指南](new-device-guide.md) | [平台适配与底层补丁](../platform-adaptation.md)

本项目按厂商维护适配状态表格，并在 `docs/adaptation/<厂商>/<硅片>/<产品代号>.md` 下按单机型独立记录适配档案，不再维护全机型总表。

## 按厂商查看

- [联想（Lenovo）适配情况](lenovo/status.md)（厂商通用参考：[联想设备适配速查](lenovo.md)）
- [小米（Xiaomi）适配情况](xiaomi/status.md)（厂商通用参考：[小米设备适配速查](xiaomi.md)）

## 状态图例

- ✅：完整支持
- ⌛️：验证中 / 实验性
- ❌：不支持

## 不支持厂商说明

不支持 OPPO、OnePlus、realme 设备。它们的 NO_AVB 路径依旧引用 `VBData` 结构体，造成空指针解引用，整机会直接崩溃，然后由看门狗重启。
