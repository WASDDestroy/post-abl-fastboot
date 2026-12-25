# NO_AVB 场景下的 Android 引导实现与限制

[返回 README](../README.md)

本文档说明当当前活动槽位缺失 `vbmeta` 分区时，如何通过 Post-ABL Fastboot APP（`fastboot boot`）完整引导原厂 Android 15（ZUXOS），并在对齐 TEE KeyMint/SPU 与 Android `green` / `locked` 启动属性的同时正常挂载 `/dataext` 与全部 vendor 分区。

## 背景与阻塞链路

在目标槽位通过零空洞更名布局隐藏 `vbmeta_a`（更名为 `xbmeta_a`）与 `pvmfw_a` / `pvmfw_b`（更名为 `qvmfw_a` / `qvmfw_b`）的分区表下，原厂 ABL 与自编译 Post-ABL Fastboot 在启动 Linux 时均会判定 `GetAVBVersion() == NO_AVB`，进而走 `LoadImageNoAuthWrapper()` 无校验分支。此前在该模式下直接通过 `fastboot boot` 拉起原厂 `boot_a.img`，会依次触发四层阻塞：

1. 原厂 ABL 交接与 UEFI 退出异常：若沿用 EDK2 默认空设备树或退出 UEFI 时触发 AArch64 全缓存维护断言，会导致黑屏或死锁；若在 `ExitBootServices` 后误触栈内存，会在开启内核前崩溃。
2. 一阶段 `first_stage_ramdisk` 等待 `vbmeta` 超时：`vendor_boot` 内置的 `first_stage_ramdisk/fstab.qcom` 带有 `avb=vbmeta` 与 `avb=vbmeta_system` 标志，一阶段 `init` 轮询 10 秒找不到 `vbmeta_a` 后直接触发内核崩溃或重启进入 900E。
3. TEE KeyMint 与 StrongBox SPU 未初始化：`NO_AVB` 路径原本不会调用 `KeyMasterSetRotAndBootState()` 与 `SetVerifiedBootHash()`（及联动 `ShareKeyMintInfoWithSPU()`），同时也不向 `bootconfig` 写入 VerifiedBoot 参数，导致 `vold` 尝试初始化或解密 `/data` 时从 Keystore2 / KeyMint 收到 `-30`（`VERIFICATION_FAILED`）与 `-45`（`SECURE_HW_ACCESS_DENIED`），并伴随 `spss_utils` 30 秒事件等待超时，最终自动重启进入 recovery。
4. 二阶段 `mount_all --early` 在 `/dataext` 处中止：一阶段挂载 `/vendor` 之后，二阶段 `init` 会执行 `mount_all /vendor/etc/fstab.qcom --early` 读取只读分区中的 `/vendor/etc/fstab.qcom`。该文件第 75 行的 `/dataext` 带有 `avb=vbmeta`；在 `verifiedbootstate=green` 与 `vbmeta.device_state=locked` 锁定态下，`libfs_avb` 会因找不到 `vbmeta_a` 而拒绝挂载并中断后续条目，致使 `persist`、`/vendor/firmware_mnt`、`/vendor/dsp`、`/vendor/bt_firmware`、`qmcs` 与 `spunvm` 全部未挂载，进而导致 ADSP/CDSP/WLAN 固件加载失败、多个 vendor HAL 反复崩溃并卡死在开机动画。

## 实现机制

### 原厂 ABL 交接透传与安全退出 UEFI

- 设备树与配置透传：`PrePi.c` 捕获原厂 ABL 传入的 FDT 物理地址，由 `BootLinux.c`（`CaptureStockAblHandoff` / `ApplyStockAblFdt`）快照原厂 FDT、kernel cmdline 与 `bootconfig`，并维护 `pakala_ramoops@f3000000` 保留内存区域以保留内核崩溃现场。
- 缓存与寄存器跳转：`ShutdownServices.c` 移除在 AArch64 下会触发 `ASSERT(FALSE)` 的全缓存维护接口，改为针对栈区执行范围清刷与指令缓存无效化；`BootLinux.c` 将 `BS_BL_END` 时间戳记录移至 `ShutdownUefiBootServices()` 之前，并以纯寄存器传递参数执行 `JumpToKernel64`，避免关闭数据缓存后访问已分配栈内存。

### 一阶段 `fstab` 与二阶段预初始化（Pre-Init + EROFS）内存 CPIO 覆写

为了在不修改磁盘只读分区的前提下维持 `green` / `locked` 状态并使二阶段 `mount_all --early` 正常挂载 `/dataext` 与全部 vendor 分区，Post-ABL Fastboot 在内存中组合一阶段 CPIO 覆写与无依赖的二阶段预初始化钩子：

- 一阶段 `fstab` 去 `avb` 与按需最小 EROFS 构建：`ShouldStripFirstStageAvb()` 命中缺失 `vbmeta` 槽位（或与 `Is_VERIFIED_BOOT_2()` 对齐，在多槽设备上 `vbmeta_a` 与 `vbmeta` 均不存在、即便 GPT 上仍存在 `vbmeta_b` 的跨槽 NO_AVB 场景）时，`LoadAddrAndDTUpdate()` 在内存中解压 `vendor_boot` ramdisk 的 LZ4 legacy 块，解析 `newc` CPIO 提取 `first_stage_ramdisk/fstab.qcom`，剔除各分区的 `avb` / `avb_keys` 参数并注释带有 `avb` 的裸 `emmc` `first_stage_mount` 占位条目，同时统计非 `first_stage_mount` 且非 `emmc` 的二阶段 `avb` 条目数（`SecondStagePatched`）：
  - 二阶段无 `avb` 条目的机型（`SecondStagePatched == 0`，如小米 HyperOS 全系机型，其 `fstab.qcom` 中所有 `avb` 条目均带 `first_stage_mount`，AOSP `fs_mgr_mount_all()` 在二阶段 `mount_all --early/--late` 中会直接跳过）：固件仅在内存 CPIO 中覆盖 `first_stage_ramdisk/fstab.<suffix>` 并按需对一阶段 `init` / `init.real` 原地应用 `OemPlatformPatchFirstStageInit()`（`s1-only(oem-init)` / `s1-only(ksu-oem)` / `s1-fstab-only`），完全不注入 `no_avb_preinit` 与 `pabl.erofs`。一阶段 `SwitchRoot("/system")` 后内存 ramdisk 自动销毁，二阶段与整个用户态（即使在未安装 `pabl_ota_bridge` 的纯无 Root 环境下）全程直接读取底层 `dm-*` 上原封不动的原厂 `/vendor/etc/fstab.qcom`，不产生任何 `loop29` 或 `/data/lb` 挂载痕迹。
  - 二阶段含 `avb` 条目的机型（`SecondStagePatched > 0`，如联想 TB522FU 存在不带 `first_stage_mount` 且带 `avb=vbmeta` 的 `/dataext`）：调用 `BuildSingleFileErofsImage()` 在内存中构造仅包含 `/fstab` 的只读 EROFS v1 镜像（`pabl.erofs`），并写入内联扩展属性 `security.selinux = u:object_r:vendor_configs_file:s0`。使用 `erofs` 而非直接绑定 `tmpfs` 文件的原因在于：Linux 6.6 内核 SELinux 对 `tmpfs` 采用 `SECURITY_FS_USE_TRANS`，在 `selinux_setup` 加载策略后会忽略策略前写入的 `security.selinux` 扩展属性并回退为 `u:object_r:tmpfs:s0`；而内核内置的 `erofs` 采用 `fs_use_xattr`，可原生保留 `u:object_r:vendor_configs_file:s0` 安全上下文。
- 一阶段 `init` 入口改写与兼容布局（仅 `SecondStagePatched > 0` 时启用二阶段串接）：`DecompressInitRamdiskCpio()` 与 `ScanCpioLastFile()` 从 `init_boot` 解压扫描现有 `init` 与 `init.real`，在 `SecondStagePatched > 0` 时由 `PatchFirstStageInitExecv()` 将二阶段入口字面量 `"/system/bin/init"` 替换为 `"/data/s2"`：
  - 原厂或 GKI 布局（`stock-or-gki`）：将原 `init` 改写后另存为 `init.pabl`，由静态编译的预初始化程序占据 `/init`。
  - KernelSU LKM 布局（`ksu-lkm`）：若 ramdisk 中同时存在 `init`（KernelSU 加载器）与 `init.real`（原厂一阶段 `init`），则保持 `init` 另存为 `init.pabl`、仅对 `init.real` 原地改写 `"/data/s2"`，保留 LKM 自身的一阶段接管逻辑。
- 两阶段预初始化助手机制：`scripts/no_avb_preinit.c` 通过 `scripts/build_pakala.sh` 以独立无库（`-nostdlib -static -fno-pie -no-pie`）方式编译为 AArch64 ELF 并嵌入 `NoAvbPreInitBlob.h`：
  - Stage 1（存在 `/init.pabl` 时作为 `/init` 执行）：在 `/data` 上挂载无 `MS_NOEXEC` 限制的 `tmpfs`（AOSP `FirstStageMain` 会主动将新 `tmpfs` 覆盖挂载到 `/mnt` 且带 `MS_NOEXEC`，而一阶段完全不挂载或触碰 `/data`，且 `system` 根目录已具备 `/data` 挂载点，可被 `SwitchRoot("/first_stage_ramdisk")` 与 `SwitchRoot("/system")` 的 `MS_MOVE` 完整保留），将 `/pabl.erofs` 复制到 `/data/fstab.erofs`（同时保留去 `avb` 后的 `/data/fstab.raw` 备份）、将自身复制到 `/data/s2`，移除 `/pabl.erofs` 并用 `/init.pabl` 替换还原 `/init` 后重新 `execve("/init")`。
  - Stage 2（以 `/data/s2 selinux_setup` 参数唤醒）：通过 `/dev/loop-control`（设备号 `10:237`）分配回环设备（优先 `loop29`，冲突时回退 `LOOP_CTL_GET_FREE`），以 `LO_FLAGS_READ_ONLY | LO_FLAGS_AUTOCLEAR` 配置并只读挂载 `/data/fstab.erofs` 到 `/data/emnt`，将 `/data/emnt/fstab` bind mount 至 `/vendor/etc/fstab.qcom`（若存在 `/vendor/etc/fstab.default` 亦同步处理；仅当 EROFS 挂载失败时回退至 `/data/fstab.raw`）。随后卸载 `/data/emnt`、删除临时文件并执行 `umount2("/data", MNT_DETACH)`，使 `/data` 在二阶段 FBE 挂载用户分区前恢复完全干净的未挂载状态，最后 `execve("/system/bin/init", ...)` 继续执行 `selinux_setup`。当二阶段 `mount_all --early` 与 `mount_all --late` 全部完成并进入 `post-fs-data`（早于 `zygote` 启动）后，`pabl_ota_bridge` 会执行 `pabld cleanup-preinit-mounts` 自动以 `MNT_DETACH` 卸载 `/vendor/etc/fstab.qcom`（及 `fstab.default`）绑定挂载并移除闲置的 `loop29` 节点，使全系统与用户态应用恢复看到底层 `dm-*` 上原封不动的原厂 `fstab.qcom`，不在 `/proc/*/mountinfo` 中留下任何 `/data/lb` 回环挂载痕迹。

### `NO_AVB` 路径下的 KeyMint、SPU 与锁定态 `bootconfig` 对齐

在 `VerifiedBoot.c` 的 `LoadImageNoAuthWrapper()` 中：

- 在调用 `LoadImageNoAuth()` 覆写 `Info->Images[0].ImageSize` 为纯内核大小之前，先保存原始启动镜像缓冲区指针与完整大小 `OrigBootBuf` / `OrigBootSize`。
- 在加载完成启动镜像后调用 `ProvisionKeyMintForNoAvb()`，优先调用 `ResolveNoAvbOemPublicKey()` 从活动槽位及另一槽位的根 `vbmeta_<slot>`（在槽位 `_a` 缺失 `vbmeta_a` 时直接读取零空洞更名分区 `xbmeta_a`）读取原厂顶层 OEM `AVB0` 公钥作为 Root of Trust 公钥，与原厂 `avb_slot_verify()` 顶层 `validate_vbmeta_public_key()` 完全一致；若顶层 `vbmeta` / `xbmeta_a` 均不可读，再依次回退到 `vbmeta_system_<slot>`、`OrigBootBuf` 尾部公钥（`boot-fallback`）与静态占位公钥（`static-fallback`）。
- 针对未携带 `com.android.build.boot.os_version` / `com.android.build.boot.security_patch` 属性、且签名密钥与 OEM 公钥不一致的第三方/GKI 内核，屏蔽其 `boot_img_hdr_v3.os_version` 对 `SystemVersion` / `SystemSecurityLevel` 的改写，优先采用经校验 AVB 2.0 链式 `boot` 或根 `vbmeta` 切片中的属性，其次沿用原厂兼容基线（`0x3C000` / `0x2996`），防止第三方内核补丁日期推高 `BOOT_PATCHLEVEL` 或造成 KeyMint 上下文漂移；同时调用 `ComputeStandardAvb2VbhForNoAvb()` 在所有 `PcdPablNoAvbSupported == TRUE` 机型上按 AOSP `libavb` 规范计算整条 VBMeta 链的 VerifiedBootHash（见下节），启动日志写入 `PkSrc`、`PkSha256`、`RotSha256` 以及 `VbhSource` / `VbhSha256`。
- 固定以 `Data.Color = GREEN` 与 `Data.IsUnlocked = FALSE` 调用 `KeyMasterSetRotAndBootState()` 与 `SetVerifiedBootHash()`，向 TEE Keymaster TA 注入 Root of Trust、BootState 与 VerifiedBootHash，并由 `KeymasterClient.c` 自动通过 `ShareKeyMintInfoWithSPU()`（`SPSSDxe_ShareKeyMintInfo()`）同步共享给 SPU 驱动。
- 紧接着调用加固版 `KeyMasterGetFRSAndUDS()`（发送 `KEYMINT_GENERATE_FRS_AND_UDS` / `0x219`，沿用并仅在 `FdrFlag` 或 `FrsSec` 实际变化时持久化回写 `devinfo` 偏移 `0xCA0..0xCC7` 中的 Factory Reset Secret 种子），使 TEE KeyMint 在 KeyMint 3.0+ 的 CBOR KDF 上下文（`km_create_kdf_context_common`）中注入与原厂 `AVB2` 一致的 32 字节 FRS，从而保证硬件 Key Wrapping Key（KWK）与原厂完全一致；并在 `KmStatus` 与 `FrsStatus` 均成功时调用 `VbIntf->VBSendMilestone()` 完成 VerifyBoot 里程碑通知。以上 OEM `vbmeta_system` Root of Trust、`GREEN/Locked` BootState、`0x219` 32 字节 FRS 与 `VBSendMilestone` 的联合对齐已在 TB522FU 真机上验证通过，可在 PABL-FB 与原厂 `GREEN/Locked/AVB2` 之间实现双向保 `/data` 解密与切换。
- `NO_AVB` 路径下的状态校验工具 `fastboot oem verify-oem-rot` 与 `fastboot getvar oem-rot-frs` 均会以严格只读方式展示当前 `devinfo` 中的 `FdrFlag` 与 `FrsSecLen` 状态（不回显任何种子字节），确保双端密钥状态可观测、无隐式回退。

#### 标准 AOSP `libavb` 整链 VerifiedBootHash 计算与双槽 `misc+0x3000` 协调

按照 AOSP `libavb`（`avb_slot_verify.c` 与 `avb_cmdline.c`）及高通 ABL `ComputeVbMetaDigest()` 规范，KeyMint `SetVerifiedBootHash()` 接收的 `verifiedBootHash` 是顶层 `vbmeta` 与所有链式分区（`AVB_DESCRIPTOR_TAG_CHAIN_PARTITION`）按描述符出现顺序拼接各 `AVB0` 切片（`256 + authentication_data_block_size + auxiliary_data_block_size`）后的 32 字节 SHA-256 摘要；而 `androidboot.vbmeta.digest` 在顶层 `algorithm_type` 为 `SHA512_RSA*` 时输出 64 字节 SHA-512 十六进制摘要，其余算法输出 32 字节 SHA-256 十六进制摘要，`androidboot.vbmeta.size` 为全部切片的精确字节总长。

PABL-FB UEFI 与 `android_ota` 现已在所有 `PcdPablNoAvbSupported == TRUE` 的机型上统一实现完整 AOSP `libavb` 链式遍历与双槽位记录协调：

- 现场 AOSP `libavb` 链式解析（`avb2-live-chain` / `avb2-live-chain(xbmeta_a)`）：UEFI 启动时直接加载活动槽顶层 `vbmeta_<slot>`（槽位 `_b` 从 GPT `vbmeta_b` 读取；槽位 `_a` 在 `vbmeta_a` 不存在时直接读取 GPT 中的 `xbmeta_a` 分区；若设备仍停留在旧版打洞分区表而无 `xbmeta_a`，UEFI 不再扫描裸盘空洞，而是回退至安全基线并由 Android 侧 `pabld` 在开机时发出迁移通知）。除非顶层标志位设置了 `VERIFICATION_DISABLED`，否则按描述符顺序遍历全部链式分区（遵循 `DO_NOT_USE_AB` 标志；`pvmfw_a`/`pvmfw_b` 不存在时自动回退读取 `qvmfw_a`/`qvmfw_b`）：名称以 `vbmeta` 开头的分区按 `libavb` 规范从偏移 `0` 读取，其余链式分区（如 `boot`、`recovery`、`vendor_boot`、`init_boot`、`dtbo`、`pvmfw`/`qvmfw`）优先解析分区末尾（以及 `boot_<slot>` 上 `PABT` `TrailingBoot` 载荷末尾）的 64 字节 `AVBf` Footer，无 Footer 时回退至偏移 `0`。每个切片均独立校验 `AVB0` 内部 SHA-256/SHA-512 哈希及链式描述符指定的公钥匹配性。只要整条现场链完整且全部链式公钥与哈希校验通过，无需任何预置静态配置或用户态捕获即可直接产出与原厂 `AVB2` 完全一致的 VerifiedBootHash。
- 双槽位 `PVH2` 动态协调记录（`avb2-misc-record`，位于 `misc+0x3000`，向后兼容自动升级旧版单槽 `PVH1`）：当某个链式分区被用户主动替换为非原厂签名镜像（例如固定了第三方 TWRP `recovery` 或第三方内核）时，Android 侧 `pabld`（通过开机 `service.sh` / `hotinstall.sh` 自动执行的 `pabld sync-vbh`、`init-baseline` 后置同步以及 OTA `MIGRATE` 切槽前捕获）会复用 `/data/adb/pabl_ota/stock/slot_<a|b>/<part>.img` 中的原厂基线切片补齐链式计算，将 A/B 双槽各自的 `VbhSha256`、`CmdlineDigest`（支持 SHA-256 与 SHA-512）、`RootDigest`（顶层 `vbmeta` SHA-256 防陈旧绑定）、`AlgorithmType`、顶层标志位、`OsVersion`/`SecurityPatch` 与切片明细写入带 CRC32 校验的 `PABL_NO_AVB_VBH_STORE`（魔数 `"PVH2"`，1588 字节，并镜像至 `/data/adb/pabl_ota/work/noavb_vbh.bin`）。UEFI 发现现场链因第三方 `recovery` 等缺失或公钥不匹配时，读取当前槽位对应的 `PVH2` 记录并核验 `RootDigest` 与现场顶层 `vbmeta` 一致后采用该原厂整链摘要。
- 可选首次安装静态兜底（`stock-avb-chain-static-first-install`）：设备配置仍可通过可选对象 `no_avb_vbh`（经 `scripts/gen_noavb_vbh_header.py` 生成 `NoAvbStockVbh.h`）提供首次安装兜底；仅当现场链不完整、`misc+0x3000` 全零（`NOAVB_VBH_REC_NONE`，绝不在记录损坏时触发）且当前 `OsVersion` 与 `SecurityPatch` 与基线精确一致时才启用。
- 解锁/自定义固件与末级回退：若现场链完整但采用非原厂链式密钥且无匹配的 `misc+0x3000` 原厂记录（如解锁态刷入自定义 ROM/GSI），使用现场整链摘要（`avb2-live-keymismatch`）；仅在顶层 `vbmeta` / `xbmeta_a` 亦不可用时退回单切片 `boot-avb0-fallback` 或 `boot-hdr-fallback`。
- 用户态诊断与手动维护命令：支持 `pabld compute-vbh [--slot active|a|b|ab] [--json]` 只读检查双槽链切片与摘要、`pabld sync-vbh [--slot active|a|b|ab]` 自动结合物理分区（含 `xbmeta_a`/`qvmfw_*`）与 `stock/slot_*` 同步 `PVH2` 记录，以及绕过 OTA 手动刷机后通过 `pabld capture-vbh --slot <active|a|b> --vbmeta <stock_vbmeta.img> --boot <stock_boot.img> [--recovery <stock_recovery.img>] [--vbmeta-system <stock_vbmeta_system.img>] [--part <name>=<path>]` 显式写入指定槽位记录（某槽捕获失败仅清理该目标槽位，不破坏另一槽位的有效记录）。

> [!CAUTION]
> **在 `ProvisionKeyMintForNoAvb()` 中绝不可将 `Data.Color` 设为非 `GREEN` 值调用 `KeyMasterSetRotAndBootState()`；在 `efuse=1` 的安全设备上，`KeymasterClient.c` 在 `BootState->Color != GREEN` 分支会调用 `SetFuse(TZ_HLOS_IMG_TAMPER_FUSE)` 与 `SetFuse(TZ_HLOS_TAMPER_NOTIFY_FUSE)`，可能触发不可逆的硬件/安全状态篡改熔丝。**

在 `BootLinux.c` 构建合并 `bootconfig` 时，当 `ShouldStripFirstStageAvb()` 成立，会优先于 `StockABL bootconfig` 写入与 AOSP `avb_append_options()` 及高通 ABL `LoadImageAndAuthVB2()` 完全对齐的属性集合（当顶层 `vbmeta` 置位 `VERIFICATION_DISABLED` 时按 `libavb` 规范省略 `vbmeta.*` 与 `veritymode*`）：

- `androidboot.verifiedbootstate=green`（真实 ORANGE 模式为 `orange`）
- `androidboot.keymaster=1`
- `androidboot.vbmeta.device=PARTUUID=<guid>`（优先取当前槽位 `vbmeta_<slot>` 的 GPT `UniquePartitionGUID` 全小写格式；槽位 `_a` 缺失 `vbmeta_a` 时优先读取 `xbmeta_a` 保留的原厂 `UniquePartitionGUID`，无 `xbmeta_a` 时再按 `avb_sub_cmdline(using_boot_for_vbmeta=true)` 规范回退取 `boot_<slot>` 的 `UniquePartitionGUID`）
- `androidboot.vbmeta.avb_version=1.2`
- `androidboot.vbmeta.device_state=locked`（真实 ORANGE 模式为 `unlocked`）
- `androidboot.vbmeta.hash_alg=sha256`（或 `sha512`，随顶层 `vbmeta` 算法自动切换）
- `androidboot.vbmeta.size` 与 `androidboot.vbmeta.digest`（由 `GetNoAvbProvisionedVbmetaInfo()` 填充整链总字节数与严格全小写 `0-9a-f` 的 64/128 位十六进制摘要，与 AOSP `avb_bin2hex()` 完全一致；同时在非 Recovery 启动时预先滤除 `vendor_boot` 与 `StockABL` 中的陈旧 `androidboot.force_normal_boot=0` 并写入 `androidboot.force_normal_boot=1`，且不再向 `bootconfig` / `cmdline` 注入任何自定义 `androidboot.pabl_fb.*` 属性）
- `androidboot.vbmeta.invalidate_on_error=yes`（当顶层未置位 `HASHTREE_DISABLED`、即解析为 `AVB_HASHTREE_ERROR_MODE_RESTART_AND_INVALIDATE` 时按 `avb_append_options()` 规范一并输出）
- `androidboot.veritymode=enforcing`（顶层置位 `HASHTREE_DISABLED` 时为 `disabled`；因一阶段及需要覆写的二阶段 `fstab` 已剥离 `avb` 挂载标志，上报 `enforcing` 不会触发 `libfs_avb` 挂载报错，同时使 `ro.boot.veritymode` 与原厂一致）
- `androidboot.veritymode.managed=yes`
- `androidboot.dp=0x0`（仅当 `StockABL` 或 `vendor_boot` 原始 `bootconfig` 已定义 `androidboot.dp` 且当前处于 `NO_AVB` `GREEN` 模式时覆写，同时对 `cmdline` 中已有的 `androidboot.dp=` 与 `msm_drm.debugpolicy=` 同步归一化为 `0x0`，消除 `apdp` 调试策略激活时透传的 `0x20` 等非零标志；未定义该键的机型不会额外注入，`AVB2` 透传与 `NO_AVB` 真实 ORANGE 模式保持原始值不变）

在真机上，二阶段 `/vendor/etc/fstab.qcom` 会通过只读 EROFS bind mount 生效，保留 `u:object_r:vendor_configs_file:s0` 标签且已剥离 `/dataext` 上的 `avb=vbmeta`，因此 `/dataext`、`/mnt/vendor/persist`、`/vendor/firmware_mnt`、`/vendor/dsp`、`/vendor/bt_firmware`、`/mnt/vendor/qmcs`、`/mnt/vendor/spunvm` 以及 `/data` FBE 分区均可正常挂载并进入完整系统。

### `metadata` / `userdata` 清零与 `fastboot -w` 说明

此前 `LinuxLoaderLib.c` 中的 `ErasePartition()` 仅调用块擦除协议（`EraseBlocks()`），在当前 UFS 固件/驱动组合下不会真正清零 `metadata` / `userdata` 的超级块与加密元数据；同时 `GetPartitionSizeViaName()` 返回值前带前导空格、`userdata` 擦除触发 `VBDeviceResetState()` 在 Post-ABL 下失败以及大稀疏镜像分块与 USB 同步问题，会导致 `fastboot -w` 或 `fastboot erase` 失效。

当前固件已修复上述问题：`ErasePartition()` 会在块擦除之后额外清零目标分区头部 4 MiB 与尾部 1 MiB，`GetPartitionSizeViaName()` 移除了前导空格，且 `FastbootErasePartition()` 将 `ResetDeviceState()` 降级为非致命日志警告。因此可直接执行 `fastboot -w` 或 `fastboot erase metadata` / `fastboot erase userdata`，令系统在下次启动时按 `formattable` 规则安全重建 FBE 密钥与文件系统（若主机侧 `make_f2fs` 直接生成稀疏镜像回刷也已修复批量填零与同步应答）。

## 当前方案的已知限制与权衡

1. 失去只读系统分区的 dm-verity 完整性保护：一阶段内存 CPIO 移除了 `system`、`system_ext`、`product`、`vendor`、`vendor_dlkm`、`system_dlkm`、`odm` 的 `avb` 参数，二阶段通过绑定覆写的 `/vendor/etc/fstab.qcom` 剥离了 `/dataext` 的 `avb=vbmeta`，因此系统启动期间不再验证这些分区的块级完整性。
2. 依赖 `init_boot` 二进制字符串特征与早期临时挂载体：`PatchFirstStageInitExecv()` 需要在一阶段 `init`（或 `ksu-lkm` 模式下的 `init.real`）内匹配 `"/system/bin/init\0"` 以串接 Stage 2；若使用高度定制且不含该路径字面量的一阶段 `init`，则会自动退化为仅覆盖一阶段 `fstab`。Stage 1/2 借用 `/data` 挂载的只读 `erofs` 绑定挂载在安装 `pabl_ota_bridge` 后会在 `post-fs-data` 阶段自动解绑并回收 `loop29`。
3. 保护虚拟机（pVM / AVF）在 Post-ABL 阶段不可用：原厂前期 UEFI/ABL 在移交控制权之前已推进 Gunyah Resource Manager 里程碑，Post-ABL EDK2 阶段不再注册 `RmVmProtocol`，且当前分区布局无 `pvmfw` 分区。
4. 硬件密钥证明（Key Attestation）仍反映底层硬件熔丝与实际锁机状态：在硬件处于真实锁定状态、内置 TEE/RKP 证书未吊销且原厂 `AVB0` 链完整的设备上，对齐上述 KeyMint/SPU 与 `bootconfig` 后可通过硬件级认证（已在小米 15 上实测通过 Play Integrity `MEETS_STRONG_INTEGRITY`）；而在硬件实际处于解锁状态（`IsUnlocked() == TRUE`）或硬件密钥已被吊销的设备上，高级别远程认证仍受底层硬件状态约束。
5. 早期旧版固件迁移仍需一次性重建加密数据：当前固件的 `vbmeta_system` OEM 公钥固定化与 FRS（`KEYMINT_GENERATE_FRS_AND_UDS` / `0x219`）对齐已打通原厂 `GREEN/Locked/AVB2` 与 `PABL-FB` 之间的双向保数据切换——在同系统版本与安全补丁级别的槽位上，无论是原厂系统直接刷入 `PABL-FB`，还是在 `PABL-FB` 下还原原厂 GPT4 + `boot` + `init_boot` 回到原厂 `AVB2`，均可直接解密既有 `/data` 而无需格式化 `userdata` 或 `metadata`。仅当现有 `/data` 是在 GKI 内核公钥、旧占位密钥或未启用 `KEYMINT_GENERATE_FRS_AND_UDS` 的旧版 `PABL-FB` 下首次初始化封装时，才需要清空重建一次 `metadata` 与 `userdata` 以迁入原厂兼容的密钥上下文；另外还原原厂 GPT4 时需注意当前活动槽位与目标槽位的 `osVersion` / `osPatchLevel` 补丁级别，避免切到较低补丁级别的槽位导致 KeyMint `check_patchlevels` 返回 `-38` 拒绝解封。

## OEM RoT 一致性验证方法

在 Post-ABL Fastboot 下可直接执行 `fastboot oem verify-oem-rot` 与 `fastboot getvar oem-rot-status` / `oem-rot-pk-sha256` / `oem-rot-digest-sha256` / `oem-rot-frs` / `oem-rot-vbh-source` / `oem-rot-vbh-sha256` / `oem-rot-vbh-size` / `oem-rot-vbh-slices` / `oem-rot-vbh-alg` 检查实际将送入 KeyMint 的公钥来源、SHA-256 指纹、RoT 摘要、`OsVer`/`SPL`、`frs_devinfo` 种子状态、标准 AOSP `libavb` 整链 VerifiedBootHash 摘要与切片数以及尾随内核公钥是否与 OEM 公钥匹配；Fastboot 菜单 Device Info 中的 `Trailing Boot -` 行也会实时展示当前活动槽位尾随内核存在性与 OEM 公钥匹配状态（匹配为绿色、缺失内核为黄色告警、公钥不匹配或异常为红色告警）。

进入 Android 系统或连接调试环境后，可运行 `python scripts/verify_oem_rot.py`（支持 `--mode fastboot`、`--mode adb`、`--mode auto` 及可选 `--stock-vbmeta <img_path>`），离线与在线校验 `ro.boot.*` 属性、`oem-rot-frs` 状态、设备侧 `vbmeta_system_<slot>` 的 `AVB0` 公钥、`logfs` 内最新 `FBLOG*.TXT` 的 `NoAVB KeyMint:`（含 `KeyMasterGetFRSAndUDS -> Success` 与 `VBSendMilestone`）注入结果，并在具备 root 权限时解码 `/metadata/vold/metadata_encryption/key/keymaster_key_blob` 的 `KMKD` 版本标签。

## AVB2 透传模式与 NO_AVB 真实 ORANGE 模式

针对已解锁（`ORANGE`）设备希望在不丢失原厂用户数据的前提下使用 PABL-FB，固件额外提供两种持久化可选模式（均保存在 `misc + 0x1000` 的 `POST_ABL_MISC_CFG` 中，默认全部关闭，切换正反方向均需设备端两步按键确认）：

### AVB2 透传模式（`avb2-passthrough`，保留 `vbmeta_a`）

- 适用条件：设备保持 `vbmeta_a` / `vbmeta` 存在（`GetAVBVersion() == AVB_2`），原厂 ABL 在移交控制权给 PABL-FB 前已完整执行 `LoadImageAndAuthVB2()` 并推进 KeyMint、SPU、FRS、`VBSendMilestone` 与 Gunyah RM 里程碑。
- 开启后行为：PABL-FB 走 `LoadImageAvb2Passthrough()`，直接通过 `LoadImageNoAuth()` 加载尾随 `boot`、`vendor_boot`、`init_boot` 与 `dtbo`，跳过 `avb_slot_verify`、KeyMint/SPU/FRS/Milestone 二次注入、`DisplayVerifiedBootScreen` 与 `pvmfw` 注册，并原样透传原厂 ABL 注入的 `bootconfig`（`verifiedbootstate=orange`、`vbmeta.*` 等）；`ShouldStripFirstStageAvb()` 在 `AVB_2` 下保持 `FALSE`，不修改 `fstab`。
- 关闭时安全护栏：处于 `AVB_2` 但 `avb2-passthrough` 为关闭状态时，PABL-FB 拒绝启动 Android 并退回菜单（不调用 `LoadImageAndAuthVB2()`，也不会将槽位标记为不可启动），防止误用原厂 `ORANGE` 状态影响基于 `GREEN / NO_AVB` 加密的用户数据。
- `DeviceInfo` 只读校正：`AVB_2` 下因原厂 ABL 已发 Milestone 导致 RPMB 不可读写，当回退为 `DEVICE_INFO_SOURCE_DEFAULTS` 且 `IsStockAblUnlockedHandoff()` 检测到 `androidboot.vbmeta.device_state=unlocked` 或 `androidboot.verifiedbootstate=orange` 时，将内存 `is_unlocked` 校正为 `TRUE` 以如实展示解锁态，同时保持 `is_unlock_critical` 为 `FALSE`。
- 实机注意事项：
  - 由于原厂 ABL 已锁定 RPMB，透传模式下 `oem clearindex`、`oem toggle-region` 与 `RPMB Operations` 写操作不可用。
  - 若原厂 `vbmeta_a` 通过链式分区引用 `boot` 且未附带 `com.android.build.boot.os_version`，原厂 ABL 会回退读取 PABL-FB 镜像头的 `os_version` / `os_patch_level`（目前设备配置默认值低于 Android 15/16/17 正式版本），以及在 `libavb` 中可能受物理 `boot` 末尾缺失 `AVBf` 影响；真机使用前需先核验 `StockABL bootconfig` 日志与目标机型的镜像头版本基线。

### 仅 AVB2 透传机型（`PcdPablNoAvbSupported = FALSE`）

对于无法移除 `vbmeta_a` 的机型（如 `sm8475/xiaomi-mayfly`），可在设备 `PcdsFixedAtBuild.dsc.inc` 中设置 `gQcomTokenSpaceGuid.PcdPablNoAvbSupported|FALSE`（对应设备 JSON 中 `oem_profile.supports_no_avb: false`）：

- `fastboot getvar noavb-supported` 返回 `no`；`IsAvb2PassthroughEnabled()` 恒返回 `TRUE`，主菜单隐藏 AVB2 透传与 NO_AVB ORANGE 切换项，`fastboot oem avb2-passthrough 0` 与 `fastboot oem noavb-orange 1` 均会被拒绝。
- `NO_AVB` 引导路径被硬阻断（返回 `EFI_SECURITY_VIOLATION`，`vb-mode` 报告 `noavb-unsupported`），`ShouldStripFirstStageAvb()` 恒返回 `FALSE`。
- 透传模式下仍会通过 `LoadImageNoAuth()` 加载无 AVB 签名的宽容内核并合并透传 `StockABL` 的 FDT、cmdline 与 `bootconfig`，可用于 DSU 测试；且 LTO 会自动裁剪未引用的 NO_AVB KeyMint 与一阶段 `avb` 剥离代码。

### NO_AVB 真实 ORANGE 模式（`noavb-orange`，缺失 `vbmeta_a` 且已解锁）

- 适用条件与双重硬门控：仅当同时满足 `GetAVBVersion() == NO_AVB`、`IsUnlocked() == TRUE` 且 `DevInfoSource` 为 `rpmb` 或 `devinfo-part` 时，主菜单和 `oem noavb-orange 1` 才允许开启。`ProvisionKeyMintForNoAvb()` 与 `BootLinux.c` 在启动注入点再次校验 `IsUnlocked()`；已锁定（`GREEN`）设备始终强制走 `GREEN / Locked` 路径，绝不传入非 `GREEN` 颜色。
- 开启后行为：
  - KeyMint 注入使用 `Data.Color = ORANGE`、`Data.IsUnlocked = TRUE`、`Data.PublicKey = NULL`、`Data.PublicKeyLength = 0`（对应 `RotDigest = SHA256(0x01)` 与全零 `BootStateDigest`），仍提取尾随 `boot` 的 `OsVer`/`SPL` 与 VBH，并继续调用 `SetVerifiedBootHash()`（联动 SPU）、`KeyMasterGetFRSAndUDS()`（`kDiceModeDebug`）与 `VBSendMilestone()`。
  - `bootconfig` 同步写入 `androidboot.verifiedbootstate=orange` 与 `androidboot.vbmeta.device_state=unlocked`（其余 `keymaster=1`、`vbmeta.*`、`digest` 保持一致）。
  - 一阶段 `fstab` 去 `avb` 与二阶段只读 EROFS `/vendor/etc/fstab.qcom` 剥离保持现有方案不变，以确保 `/dataext` 与全部 vendor 分区正常挂载。
- 关于 `SetFuse` 的说明：`KeymasterClient.c` 在 `Color != GREEN` 时调用的 `TZ_BLOW_SW_FUSE_ID`（`TZ_HLOS_IMG_TAMPER_FUSE` / `TZ_HLOS_TAMPER_NOTIFY_FUSE`）为当次启动有效的 QSEE 软件状态位，与原厂 ABL 在已解锁设备上的每次开机行为一致；锁定设备上仍严禁传入非 `GREEN` 状态。
