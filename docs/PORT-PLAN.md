# mars iOS 26 移植计划

目标设备：Xiaomi 11 Pro（`mars`，SM8350 / Snapdragon 888，12 GB，1440×3200，Adreno 660，UFS 3.1）。
目标系统：XNU 12377.121.6（iOS 26.5.2 / 23F84）内核 + iOS 26 用户态。
启动方式：`fastboot boot` RAM 启动，不写任何分区。

## 1. 路线决定

采用 **star-ios26-port 基线**，不采用 zeta 的 UEFI + DarwinBoot 路线，也不采用 hackios-mars 的 iOS 16 xnuloader 路线。

理由：

1. star-ios26-port 已经把 XNU 12377（iOS 26）适配到 SM8350，且按其文档已在小米 11 Ultra 进入桌面。mars 与 star 同 SoC、同分辨率、同 splash 帧缓冲地址，是最短路径。
2. UniXNU-zeta 的 UEFI 路线面向 Surface Duo 2，需要 uefi-zeta 固件工程；star 路线用现成的 UEFI loader + `fastboot boot`，设备侧改动最小。
3. hackios-mars 的 iOS 16 链路（xnu-8796）与 iOS 26 用户态不兼容，只作为 **mars 设备数据与驱动参数** 的来源。

## 2. 当前状态（2026-12-08）

| 项 | 状态 |
|---|---|
| 新仓库 | 已建立（本仓库） |
| mars 实机启动 iOS 26 | 未开始 |
| 构建环境 | 本机 WSL 无 star 的 Darwin 交叉工具链；改用 GitHub Actions `macos-15-intel`（本账号不支持 arm64 macOS runner） |
| 内核构建 | CI 运行中：`.github/workflows/build-xnu.yml`，产物 `mach.release.bcm2837` |
| 设备连接 | 已连接（2026-12-08，mars，Magisk su 可用） |
| mars 设备数据 | 已采集设备树（30268 项）、cmdline、分区表；ADT / identity 未生成 |
| star 基线 | 上游文档称 s217 可进桌面；s222（含 pager 修复）未真机验证 |

## 3. 里程碑

### M0 仓库脚手架（完成）

- README、硬件档案、上游清单、设备参数、脚本骨架、许可与署名。

### M1 构建环境（下一项）

按 star-ios26-port `AI_BUILD.md` 第 0/1 节准备：

- WSL Ubuntu 24.04。
- 交叉编译器：`/root/xnu26-test/bin/xnu26-clang`、`xnu26-clang++`、`iig`、`xnu26-migcc`。
- `xcrun`：`/root/star-build/xnu-deps/host/bin/xcrun`。
- SDK：`iPhoneOS16.5.xnu.sdk` + `Platforms/iPhoneOS.platform`。
- 工具：`/usr/bin/llvm-nm`、`llvm-objdump`、`flex`、`bison`、`m4`、`python3`。
- 设备基线部件（从自己持有的设备/镜像提取，不入库）：
  - `/root/star26/baseline/s221parts/{loader.efi,ramdisk,rdimage,memsize,identity}`
  - `/root/star26/baseline/s207parts/cmdline`
  - `/root/star26/p2/p2-boot.img`（reseal 基底）

验收：`bash scripts/check-prereqs.sh` 全部通过；在 WSL 内能跑通 star 仓库 `bash star-tools/ai-build.sh` 的前置检查。

### M1b GitHub Actions 构建依赖（2026-12-08 实测定稿）

`macos-15-intel` runner（本账号不支持 arm64 macOS runner）+ Xcode 26.3 / iPhoneOS 26.2 SDK 上，XNU 12377 编译需要补以下 Apple 不公开随附的内容：

| 依赖 | 来源 | 放置位置 |
|---|---|---|
| `availability.pl` | `apple-oss-distributions/AvailabilityVersions` tag `AvailabilityVersions-157.2`，`make install` | `$SDK/usr/local/libexec/availability.pl` |
| `CoreEntitlements/V2/{API,Kernel}.h` | HakiOS 兼容层（`third_party/apple-headers/`） | star 树 `EXTERNAL_HEADERS/CoreEntitlements/V2/` |
| `TrustCache/*.h` | HakiOS（`third_party/apple-headers/`） | star 树 `EXTERNAL_HEADERS/TrustCache/` |
| `CodeSignature/Entitlements.h` | HakiOS 替代头（`third_party/apple-headers/`） | star 树 `EXTERNAL_HEADERS/CodeSignature/` |
| `os/firehose_buffer_private.h` | `libdispatch-1542.100.32` 的 `os/firehose_buffer_private.h` 经 `unifdef -DOS_FIREHOSE_SPI=1 -DKERNEL=1` | `$SDK/usr/local/include/kernel/os/` |
| `firehose_types.defs` | 同上 `src/firehose/` | 同上 |
| `libfirehose_kernel.a` | 编译 `libdispatch/src/firehose/firehose_buffer.c`（内核头由 `make exporthdrs` 导出） | `$SDK/usr/local/lib/kernel/` |
| `libpthread_kext.a` | `libpthread` commit `c0e60fb5...` 的 `kern/{kern_init,kern_support,kern_synch}.c` | 同上 |

流程：导出头 → 编两个静态库 → 全量编译 → stage-8 kalloc 回填 → 重编 → `--check` 闸门。workflow 见 `.github/workflows/build-xnu.yml`。

Xcode 26.3 的 clang 把隐式函数声明当错误（star 的 xnu26-clang 只告警），因此 CI 用 `patches/ci-xcode26-implicit-decls.patch` 补齐已知声明/包含，并给内核 make 传 `CFLAGS_EXTRA=-Wno-implicit-function-declaration`，与 star 工具链的告警级行为一致。此外 star 为无 iig 环境改写的 `iokit/IOKit/IOExtensiblePaniclog.h` 会在真 iig 下冲突，CI 用上游原文覆盖（sha256 校验）。

### M2 复现 star 构建并在 mars 上启动

2026-12-09 实机进展（细节见 `docs/MARS-BOOT-LOG.md`）：

- star 内核已由 CI 构建通过（stage-8 闸门、符号闸门），产物已落地。
- mars ABL 只执行 **boot image header v3**；v1 镜像不会跳转。
- hakios-uefi 的 U-Boot 可在 mars 上显示屏幕与菜单；fastboot gadget 可用但一个会话只能承受少量命令；串口 ACM 控制台在菜单状态下可用。
- ABL 的 `/chosen` initrd 指向 stock vendor_ramdisk（`0xaf272000`），v3 下 boot.img 的 ramdisk 不进入可发现内存，`hakios load` 默认路径不可用。
- 已验证：`fastboot stage gzip(HKUB)` → U-Boot `unzip` → `hakios load` → `hakios boot` 能启动 loader；loader-only 容器无 payload 时会卡住设备。
- 内嵌容器扫描方案已放弃：读保留区触发 XPU 同步中止。只走 U-Boot fastboot 手动链。
- **2026-12-09 夜：star 内核在 mars 上完整启动到用户态**（详见 `docs/MARS-BOOT-LOG.md` 第 7 节与 `docs/MARS-LOADER-PATCHES.md`）：
  - loader 用 `hakios-xnu-kernel` 的 `loader.efi`，加 mars 板级（`platform_mars`）；
  - low-DMA 移到 bank0 并在跳转前 cache flush 中跳过（XPU 保护区问题）；
  - checkpoint 10/19/21/107/111/115 全部通过；
  - 无 checkpoint 时：`BSD root: md0`、`StarDisk` 发布 UFS 2.5 TB 与 APFS 卷
    `disk1s1`(System)/`disk1s2`(Data)/`disk1s3`(Preboot)、`/sbin/launchd`
    加载并进入用户态，launchd 退出后 `kPEPanicBegin` 按设计返回 loader。
- 结论：M2 的“内核不 panic、屏幕有输出、UFS/APFS 可用”判据在 mars 上成立。
  下一步是用户态 root（star 的 `rdimage`/launchd 不可得，需走 M3 的 iOS 26
  用户态镜像流程）与驱动（触摸、按键等）。


1. 在 star 仓库按 `AI_BUILD.md` 构建 `s222-boot.img`（建树 → 补丁 → 编译 → kalloc 闸门 → 打包）。
2. 在 mars 上 `fastboot boot s222-boot.img`。

验收：

- 内核不 panic，日志出现 `StarDisk: published` 等现线格式串（用 `oem log` / `get_staged` 取）。
- 屏幕有输出（Apple logo 或 UI）。
- 若进桌面：显示、UFS 读、APFS 容器在 mars 上直接可用（同板假设成立）。

失败分支：若 mars 上显示或 UFS 地址不同，进入 M3，先修设备参数。

### M3 mars 设备数据与 ADT / cmdline

1. 用 `scripts/dump-mars-info.sh` 采集：设备树、`/proc/cmdline`、分区表、SoC 信息。
   - 2026-12-08 已完成：设备树 30268 项、cmdline、分区表。关键值已记入 `docs/HARDWARE.md`。
2. 与 star 基线对比：内存图、UFS 节点、DPU / splash、GPIO、触摸。
   - 已确认：splash `0xEA600000` + `0x2300000`；UFS `1d84000.ufshc`；触摸 SE11（`0xA8C000`，CS0，IRQ 23，7 MHz，1440×3200）；内存 3 段。
3. 生成 mars 的 ADT 与 identity（参考 UniXNU-zeta `scripts/make-zeta-adt.py`、IOS-LISA `make-lisa-adt.py`；identity 从自己的 iOS 26 IPSW 设备树提取）。
4. cmdline 以 star 公式为基线，显式 `fb_dcs=0 fb_dim=0 fb_flip=0`；正文 ≤ 1024 字节；禁止 `fb_diff=1`。

验收：单变量打包（只换内核或只换 ADT）能在 mars 上复现 M2 结果；`llvm-nm` 符号闸门通过。

### M4 触摸（FocalTech FTM5）

mars 触摸为 FocalTech FTM5，SPI（`qupv3_se11_spi`）。两条参考：

- star 基线：`bsd/dev/star/annibale_goodix.c` 已含 FocalTech FTS 5.x SPI 协议（`0xC1` 读 / `0xC0` 写，CRC-16/Kermit），但串口引擎、GPIO、供电按 star（SE13，AVDD GPIO132，VDD GPIO154）写死。
- mars 参数：hackios-mars `drivers/input/hakios.focaltech.c` 与 `devices/mars/README.md`（iOS 16.5 实机验证的引脚、供电、中断线）。

工作：

1. 以 `annibale_goodix.c` 的 FTS 路径为骨架，新增 mars 参数（SE 编号、GPIO、LDO、面板判别）。
2. 用 boot-arg 选择 mars 参数，不破坏 star 路径。
3. 触摸事件接入 backboardd。

验收：点按落点正确；拖动可用；Home / 多任务手势可用（允许粗糙）。

### M5 存储与持久化

star 基线：UFSHCI 读、APFS 容器挂载已验证（按上游文档）。mars 同 UFS 3.1，先只读。

工作：核对 mars UFS 节点（厂商 ID、ICE、时钟）；Data 持久化（`var_store` / UFS 写入）作为后续项，默认保持 RAM。

验收：APFS 卷在 mars 上挂载；重启后系统仍可启动。

### M6 外设

按价值排序：

1. 电池：ADSP battmgr（hackios-mars 已在 mars 验证）。
2. 按键：电源/音量。
3. Wi-Fi：QCA6490 PCIe。hackios-mars 卡在 board data 超过 radio 消息上限（`docs/wifi-board-limit.md`），先不阻塞主线。
4. 音频：CS35L41 + TERT_MI2S，hackios-mars 状态为 PCM 有效但无声，暂停。

### M7 GPU / Metal

star 的 iOS 26 基线当前是 **GPU ABI + 直接写帧缓冲**（`stage7b-display-compat.py`：IOSurface / IOMobileFramebuffer / GPU ABI，硬件侧 stub，帧直写 `0xEA600000`），不是硬件加速。

加速路径参考：

- venus：Adreno 660 + Mesa freedreno + CoreAnimation GL 桥（iOS 16 时代，需前移）。
- zeta：NativeMetal → metal2vulkan → Turnip（iOS 26 时代，arm64）。
- IOS-LISA：iOS 26 下 CPU 帧缓冲回退与 display 里程碑经验。

验收：先保证 UI 可交互；再逐项替换为 GPU 呈现。

## 4. 构建流水线（star 基线）

工作树：`/root/star26/star-native`，基线 `apple-oss-distributions/xnu` tag `xnu-12377.121.6`（commit 前缀 `ac9718f`）。

```sh
python3 star-tools/scripts/build-star-native-tree.py --reset
python3 star-tools/scripts/stage1-storage.py
python3 star-tools/scripts/stage2-display-probe.py
python3 star-tools/scripts/stage7-display-abi.py
python3 star-tools/scripts/stage7b-display-compat.py
cd "$TREE" && git apply ../star-ios26-port/star-tools/ai-build/native-4k-shared-region-slide.patch
python3 ../star-ios26-port/star-tools/ai-build/_s222_plainauth_fix.py

bash star-tools/scripts/build-star-native.sh          # build #1
python3 star-tools/scripts/stage8-kalloc-backfill.py  # kalloc 常量回填
bash star-tools/scripts/build-star-native.sh          # build #2
python3 star-tools/scripts/stage8-kalloc-backfill.py --check   # 必须 PASS

bash star-tools/scripts/_s222_pack.sh                 # 单变量打包
```

mars 补丁放在本仓库 `patches/`，在上述流水线的确定位置叠加，并用 `git format-patch` 生成、可回退。

## 5. 风险与禁忌

1. **禁止写分区**：只 `fastboot boot`。失败回滚 = 重启回 Android。
2. `fb_diff=1` 禁止加入 cmdline（逐像素读，单帧 ~686 ms）。
3. 内核诊断必须 `IOLog()`；`printf()` 在 `CONFIG_NO_PRINTF_STRINGS` 下为空宏。
4. 必须 arm64 内核 + arm64e 用户态；SM8350 无 `FEAT_PAuth`，依赖 `sleh.c` 软件模拟。不能退回 arm64 用户态。
5. 改内核后必须重跑 stage-8 kalloc 回填并过 `--check`，否则 `_kalloc_type_view_copy` 写只读段 panic。
6. 符号验证只用 `llvm-nm` / `llvm-objdump`，不用 `strings` / GNU `nm`。
7. star 是单缓冲 framebuffer `0xEA600000`；不要照搬其他平台的 `0xfc800000` 双缓冲。
8. cmdline 上限：loader 1024 字节；打包载荷上限 `PAYLOAD_CAP=0x03700000`（55 MiB）。
9. 4 KiB 内核页与 16 KiB 设计的 pager 不兼容，`native-4k-shared-region-slide.patch` 必须应用；arm64e cache 的 authenticated rebase 需要 plain pointer 写回修复。

## 6. 未知项（需要 mars 实机数据确认）

- mars 的 splash / DPU 寄存器布局是否与 star 完全一致（地址一致，偏移待验）。
- mars UFS 节点的厂商/ICE 参数。
- mars 触摸的 SE 编号、GPIO、供电与面板判别（hackios-mars 已有 iOS 16 数据，需与 iOS 26 基线合并）。
- mars 的 ADT 内存图与 reserved regions。
- star 的 loader.efi 是否直接识别 mars（同 SoC，但 UFS/面板探测可能按机型分支）。
