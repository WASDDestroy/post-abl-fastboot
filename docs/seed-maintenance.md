# 固件种子包维护与发布指南

[返回 README](../README.md) | [构建、校验、目录结构与刷入指南](build-and-flashing.md)

本文档说明最小未打补丁固件种子包（`seed_asset`）的本地生成、校验、加密上传、卡刷包直链解析以及 GitHub Actions CI 拉取配置。

## 1. 种子包定位与边界

对于已移除仓库内闭源 `Binaries/` 追踪并声明 `firmware_extract` 的机型，CI 构建需要从私有种子仓库 Release 获取对应的最小未打补丁固件种子归档（默认 `<owner>/post-abl-fastboot-seeds`，标签 `seeds-v1`）。

- 种子包仅包含用于按设备 JSON 重新提取并打补丁的最小原始输入（如未打补丁的 `uefi.elf` 与目标 `stock_dtb.dtb`）。
- 种子包不进入主仓库 Git 历史，也不写入 `actions/cache`；CI 在临时目录完成 SHA-256 强校验与补丁提取后立即销毁种子副本。
- 种子包中的原厂专有组件归高通及对应设备厂商所有，详见 [THIRD_PARTY_NOTICES.md](../THIRD_PARTY_NOTICES.md)。

## 2. 卡刷包直链解析（`scripts/resolve_xiaomirom.py`）

维护人员可使用 `scripts/resolve_xiaomirom.py` 从 `xiaomirom.com` 检索目标小米卡刷包（`.zip`）直链：

```bash
# 传入 <soc>/<device> 并省略 --version 时，自动读取设备 JSON 中的 firmware_extract.baseline_version
python3 scripts/resolve_xiaomirom.py --device <soc>/<device>

# 显式指定代号与 ROM 识别号（兼容可选 OS 前缀）
python3 scripts/resolve_xiaomirom.py --device <codename> --version <a.b.c.d.七位识别号>

# 可选：跳过 sitemap 缓存或指定 /rom/.../ slug，并校验 HTTP Range 可用性
python3 scripts/resolve_xiaomirom.py --device <soc>/<device> --no-cache --check-head
python3 scripts/resolve_xiaomirom.py --device <soc>/<device> --rom-slug <slug>
```

行为与退出码约定：

- 镜像按 `cdnorg.d.miui.com`（优先）-> `bkt-sgp*.aliyuncs.com`（次选）挑选。
- 定位优先读取本地缓存的 `en/sitemap.xml`（默认 TTL 24 小时，位于 `~/.cache/pabl_xiaomirom/en_sitemap.xml`，可用 `--no-cache` 跳过）；未直接命中下载页时按识别号推导区域抓取 `/rom/.../` 列表页。
- `--check-head` 校验 HTTP 200/206 与 `Accept-Ranges: bytes`。
- 遵循 UNIX 风格：成功时 `stdout` 仅输出一条直链并退出 `0`；失败时 `stdout` 为空且诊断信息走 `stderr`。退出码依次为：`2`（参数或版本格式错误）、`3`（未找到设备页）、`4`（未找到目标版本或歧义）、`5`（无匹配偏好镜像）、`6`（网络/HTTP/反爬/HEAD 校验失败）。

## 3. 从远程卡刷包流式提取最小种子输入（`scripts/payload_extract.py`）

若高速下载完整线刷包受限，可使用 `scripts/payload_extract.py` 基于并发分块 HTTP Range 与稀疏 `vendor_boot` DTB 读取，从远程 `ota_full-*.zip` URL（或本地 OTA `.zip` / `payload.bin`）仅拉取数 MiB 即可完成种子输入提取：

```bash
# 查看分区清单与压缩体积
python3 scripts/payload_extract.py --source https://<host>/<ota_full>.zip --list

# 仅拉取 uefi.elf + 稀疏 vendor_boot DTB
python3 scripts/payload_extract.py --source https://<host>/<ota_full>.zip --out-dir extracted_seed_in --preset seed

# 一键导出确定性最小种子归档
python3 scripts/extract_dxe.py --device <soc>/<device> --firmware https://<host>/<ota_full>.zip --export-seed seeds/<soc>-<device>.tar.xz
```

## 4. 本地导出、回验与发布（`scripts/publish_seed.py`）

维护人员可使用 `scripts/publish_seed.py` 串联种子导出、临时目录回验、`gh release upload --clobber` 上传、LF 规范化更新 `SHA256SUMS.txt`、远端资产复核与可选单机型云端固件构建触发：

```bash
# 预演（不实际上传）
python3 scripts/publish_seed.py --device <soc>/<device> --firmware <本地线刷包/目录或远程 OTA URL> --dry-run

# 与直链解析助手管道组合
url="$(python3 scripts/resolve_xiaomirom.py --device <soc>/<device>)" && \
  python3 scripts/publish_seed.py --device <soc>/<device> --firmware "$url" --dry-run

# 实际上传并触发单机型云端固件构建（可选 --encrypt 使用 FW_SEED_PASSPHRASE 或交互密码加密）
python3 scripts/publish_seed.py --device <soc>/<device> --firmware "$url" --trigger-build
```

脚本仅复用本机已登录的 `gh` CLI 会话（不接受也不保存任何 token），默认从 `origin` 推导 `<owner>/post-abl-fastboot-seeds@seeds-v1`，退出时自动清理临时文件。

上传完成后，确保目标设备 JSON 的 `firmware_extract.seed_asset` 与发布的归档文件名一致。

## 5. GitHub Actions CI 种子拉取配置

在 [.github/workflows/build-firmware.yml](../.github/workflows/build-firmware.yml) 的 `build` 矩阵中：

- Secret `FW_SEED_GH_TOKEN`：仅对私有种子仓库具备 `Contents: Read-only` 权限的 Fine-grained PAT。
- Variable `FW_SEED_REPO`：可选，覆盖默认种子仓库 `<owner>/post-abl-fastboot-seeds`。
- Variable `FW_SEED_TAG`：可选，覆盖默认 Release 标签 `seeds-v1`。
- Secret `FW_SEED_PASSPHRASE`：可选，用于解密 `.enc` 加密种子包。
- 外部 Fork 未配置 `FW_SEED_GH_TOKEN` 时，在非严格模式（未显式指定 `devices` 且非 `release.yml`）下会自动跳过需要种子的固件矩阵。
