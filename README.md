<p align="center">
  <img alt="Platform" src="https://img.shields.io/badge/platform-XNU%20%2B%20iOS%2026-blue?style=flat-square">
  <img alt="Device" src="https://img.shields.io/badge/device-Xiaomi%2011%20Pro%20(mars)-orange?style=flat-square">
  <img alt="Boot" src="https://img.shields.io/badge/boot-RAM%20%2F%20disk%20root-green?style=flat-square">
  <a href="LICENSE"><img alt="License" src="https://img.shields.io/badge/license-MIT%20%2F%20APSL%202.0-lightgrey?style=flat-square"></a>
</p>

<h1 align="center">mars-ios26-port · 小米 11 Pro (mars)</h1>

<p align="center">
  把 Apple 开源的 <b>XNU</b> 与 <b>iOS 26 用户态</b>移植到 2021 年的小米旗舰<br>
  磁盘根启动 · 研究向移植项目
</p>

> **重要声明**
>
> 本项目是独立的开源研究项目，与 Apple、小米、高通均无关联。仓库不包含、也不分发 Apple 的 iOS/Darwin 系统文件、IPSW、App Store 内容、厂商固件、密钥或任何账号凭据。完整系统需要你使用自己合法持有的设备与固件自行准备；是否可以使用、如何合规使用，由你自行判断并承担全部责任。禁止将本项目用于商业用途、绕过 DRM、设备破解或其他违法用途。
>
> 当前实机操作均通过 `fastboot boot` 完成，未刷写、未擦除现有 Android 分区，也未覆盖已安装的 recovery。这些是截至目前的实机记录，不构成对后续启动方式的限制。系统镜像放在你自己新建的 `darwin` 分区，写入该分区需要单独确认。退出后手机回到原有 Android。请只在你自己拥有的设备上测试。

## 目录

- [项目简介](#项目简介)
- [本项目与上游](#本项目与上游)
- [当前进度](#当前进度)
- [硬件平台](#硬件平台)
- [系统架构](#系统架构)
- [快速开始](#快速开始)
- [构建与启动](#构建与启动)
- [项目结构](#项目结构)
- [已知问题与路线图](#已知问题与路线图)
- [参与贡献](#参与贡献)
- [法律与许可](#法律与许可)
- [致谢](#致谢)
- [交流与反馈](#交流与反馈)

## 项目简介

mars-ios26-port 是 Xiaomi 11 Pro（`mars`，Qualcomm SM8350 / Snapdragon 888）的 **iOS 26 / XNU 移植工作区**。目标是在不刷写现有 Android 分区的前提下，把 XNU 内核（xnu-12377.121.6，对应 iOS 26.5.2 / 23F84）和 iOS 26 用户态送进手机，直到 SpringBoard、backboardd、WindowServer 与 Metal 渲染链路在实机上工作。

当前状态（2026-12-18）：**磁盘根启动到达锁屏并解锁到 iOS 26 主屏，电量与充电状态即时显示**。内核自带 UFS 控制器（QMP v5 PHY → UniPro → UTRL → SCSI 设备初始化 → GPT），从 `darwin` 分区挂根；`ufs_hs=3` 把链路切到 **HS-G3 rate B、双 lane**。root mount 后约 17 s 完成 boot tasks，SpringBoard / backboardd / WindowServer / SystemShell 全部起来，`milestone: first_frame`，随后进入锁屏（`lockScreenVisible: 1`，见 `docs/shots/ios26-lock-screen-375x812.png`）；触摸回放（`annibale_touch_replay=2`）底部上滑 9 次，`unlockedEnvironmentMode: home-screen`，到达主屏（dock + Search，见 `docs/shots/ios26-home-screen-375x812.png`，run200 确认无 Misconfigured Device 对话框）。用户态走离线 PAC 消除（UniXNU-zeta 改写工具：2242 个树镜像 + dyld 缓存 + 补齐 13 个本地/未在 trust cache 的镜像，lskdP7d 也已离线降级；内核 `pac_emu` 补齐 RCPC2/FJCVTZS/SB，与 hackios a64emu 同集）；run201 PAC trap 由 run200 的 1074 万次降为 **0**。QuartzCore 的 SILManager 失败路径已还原为原版缓存指令与 HMAC，不再依赖缓存补丁；按 K90 在持久 `/private/var` 写入 `CAEnableMedina=false` 偏好绕过 SIL。loader identity 为 iPhone 16 Pro Max（`iPhone17,2`/`D94AP`，`out/mars38.hkub.gz`），画布 1320×2868@3（440×956 点）；root53 补 D94 EventTimingProfiles 并保留 `/usr/share/langid/langid.inv`（旧 V59 `mars37`、iPhone12,1 `mars30` 保留回退）。换身份后需清一次持久 MobileGestalt 缓存再冷启动，新缓存重建为 440×956@3 4 列主屏。GPU 固件从 staged ramdisk 的 APFS（`/dev/md0`）加载，AnnibaleMetal 完成 Metal 管线预热；触摸驱动 `touch screen ready`。主机控制通道已打通（run203）：loader 邮箱 `oem sh` + 内核 `kern.annibale.cmd/agent` + `/usr/libexec/annagent` + `tools/iosctl.py`，可在内核运行中执行 guest 命令（`sh`）、实时截图（`shot`，内核影子帧缓冲，无 U-Boot 覆盖层）并通过 `/dev/annibale-touch` 注入触摸/按键（`tap`/`swipe`/`button`），见 `docs/shots/ios26-live-home-screen-1440x3200.png`。随后（run204–206）打通 standalone UFS 写与主机 inbox 上传（`iosctl.py push`），`/private/var` 经 ANNFS001 持久化到 darwin 尾部跨重启保留；root 镜像恢复 `/Applications`（260 个系统 app）并加入 Procursus rootless `/jb`、Sileo、TrollStore，离线验证 dpkg 安装、`/Applications` 直启与 TrollStore IPA 安装/启动（见 `docs/shots/ios26-live-home-trollstore-1440x3200.png`、`ios26-trollstore-installed-sileotest-1440x3200.png`）；新 loader `out/mars34.hkub.gz`（identity-v59ap + `oem push`）。ADSP battery manager 接入后状态栏/锁屏实时显示电量与充电（`IOPMPowerSource`），电脑 USB-A 口（SDP 500 mA）在锁屏/熄屏可净充电（亮屏主屏约 +55 mA，受 500 mA 输入限制）；动态 EPSS 调频与阻塞睡眠显著降低空闲功耗。Wi-Fi（QCA6490 PCIe，ath11k + lx）已接通：Settings 可扫描/连接 WPA2 网络（`cl100` 修复 `kev_post_msg` 大事件 `EMSGSIZE` 丢包后，新网络输入密码点确认可正常加入），DHCP、状态栏 Wi-Fi 图标与 Safari 网页渲染均通过实机验证（见 [`docs/WIFI.md`](docs/WIFI.md) 与 `docs/shots/ios26-wifi-safari-example-1440x3200.png`）。iPhone 16 Pro Max 身份主屏见 `docs/shots/ios26-iphone16pm-home-1440x3200.png`。GPU 显示链路随后完成 Adreno 660 硬件合成（arm64 AIR 库、DontCare 恢复跳过、GMEM 1.5 MiB）、DPU apps_smmu 零拷贝上屏（root57/cl142）、K90 GPU 缓冲池回移与 294 个 appex 恢复（root61）；`root62` 通过关闭 fbfetch 批次的硬件 binning 修复控制中心编辑模式玻璃卡片闪烁；`cl145` 起 `adreno_speed_floor` 在热控降档下仍为硬下限（最低 676 MHz），并补齐 `ci-kernel-sync.patch` 使全部补丁可从 star 基线逐文件复现。逐日记录见 [`docs/DARWIN-PARTITION.md`](docs/DARWIN-PARTITION.md) §29–62。

**它不是**：不是刷机包，不是越狱工具，不是 iOS 模拟器，也不提供任何 Apple 版权文件。它是一张研究用的试验台。

## 本项目与上游

mars 与小米 11 Ultra（`star`）硬件几乎同板：SM8350、Adreno 660、UFS 3.1、1440×3200 AMOLED，splash 帧缓冲地址同为 `0xEA600000`（见 [`docs/HARDWARE.md`](docs/HARDWARE.md)）。因此不从头移植，而是合并现有成果：

| 来源 | 提供 | 在本项目中的角色 |
|---|---|---|
| [g11930/star-ios26-port](https://github.com/g11930/star-ios26-port) | iOS 26 内核基线：XNU 12377.121.6、4 KiB 内核页、arm64 内核 + arm64e 用户态（软件模拟 PAC，`osfmk/arm64/sleh.c`）、4K shared-region-slide pager 补丁、UFSHCI 存储栈、显示 ABI、构建/打包流水线 | 内核基线 |
| [coldreset/hackios-mars](https://github.com/coldreset/hackios-mars) | mars 设备层（iOS 16.5 实机验证）：U-Boot/DTS、`soc.args`、loader 链、显示与触摸参数 | 设备参数与启动链 |
| [oosexgang/hakios-xnu-kernel](https://github.com/oosexgang/hakios-xnu-kernel) | `prebuilt/loader.efi`、`xnuloader` 与通用驱动补丁 | loader |
| [oosexgang/hakios-uefi](https://github.com/oosexgang/hakios-uefi) | U-Boot 覆盖层与 mars 设备包（`devices/mars/u-boot/`） | U-Boot |
| [iola1999/hackios-xnu-userland](https://github.com/iola1999/hackios-xnu-userland) | K90 移植的 annibale Metal 用户态（分支 `k90-port`） | GPU / Metal 用户态 |
| [iola1999/hackios-xnu-kernel](https://github.com/iola1999/hackios-xnu-kernel) | `tools/userland-driver/` 的 annibalemetal / annibaledrawable（分支 `k90-port`） | GPU / Metal 内核接口 |
| [Mesa 26.2.5](https://archive.mesa3d.org/) | freedreno 的 `libannibaleair` 与 K90 rebase-26 补丁集 | GPU 用户态 |

> 本表只列本移植实际使用的上游。未使用的项目不在此列；完整署名见 [`NOTICE.md`](NOTICE.md)。

### mars 与 star 的差异

| 部件 | star（11 Ultra） | mars（11 Pro） | 处理 |
|---|---|---|---|
| 显示 | 1440×3200，splash `0xEA600000` | 相同 | 直接复用 star 基线常量 |
| UFS / CPU / GPU | UFS 3.1，8 核，Adreno 660 | 相同 SoC | 直接复用；UFS 参数由设备树与实测核对 |
| 触摸 | FocalTech FT3680，star 驱动 `bsd/dev/star/annibale_goodix.c` 含 FTS SPI 路径 | FocalTech FTM5 / STM FTS K2，`qupv3_se11_spi` | 复用 FTS 协议，按 mars 的引脚/供电参数改 |

## 当前进度

> 状态以实机日志为准；细节见 [`docs/DARWIN-PARTITION.md`](docs/DARWIN-PARTITION.md) 与 [`docs/MARS-BOOT-LOG.md`](docs/MARS-BOOT-LOG.md)。

| 模块 | 状态 | 说明 |
|---|---|---|
| 启动链 | 已实机验证 | ABL 只执行 header v3 镜像；`fastboot boot` → U-Boot → HKUB → loader USB 手动链；截至当前未写现有分区 |
| 内核 | 已实机验证 | XNU 12377.121.6，4 KiB 内核页，arm64 内核 + arm64e 用户态（`osfmk/arm64/sleh.c` 软件模拟 PAC）；本机 Mac 为主构建线，GitHub Actions 为手动备份，stage-8 kalloc 闸门通过 |
| UFS（内核自带） | 已实机验证（读写） | QMP v5 PHY（`0x1d87000`）→ UniPro → UTRL → SCSI 设备初始化 → GPT；根为 darwin 的 `disk1s1`；`ufs_hs=3` 默认 HS-G3 rate B / 2 lanes，读约 0.4 ms/命令；写路径 `annibale_ufshc_standalone_write`（单槽同步、256 KiB 块），run204 实测 89,088 次写 / 1.7 GB / 91 µs 均耗时 / 0 错误；`ufs_write=1` 时 darwin 尾部 12 GiB..24 GiB 作为 `/private/var` 的 ANNFS 后端 |
| 显示 | 已实机验证 | MiniIOMobileFramebuffer，面板 1440×3200；D94AP 画布 1320×2868 BGRA（`fbwidth=1320 fbheight=2868 fbpitch=460`，440×956 点）由内核缩放到面板；`milestone: first_frame` 后持续换帧 |
| 系统壳 | 已实机验证 | root mount 后约 17 s 完成 boot tasks，约 30 s 内 SpringBoard / backboardd / WindowServer / SystemShell 就位；随后进入锁屏并解锁到主屏（run194–201） |
| 电池 / 充电 | 已实机验证 | SM8350 ADSP battery manager（GLINK `PMIC_RTR_ADSP_APPS`）每 1 s 读取电量/电压/电流/温度/充电状态与 USB 状态，`AnnibaleBattery`（`IOPMPowerSource`）即时发布到状态栏/锁屏（百分比、闪电、充电中）；电脑 USB-A SDP 500 mA 下限流，锁屏/熄屏在动态 EPSS 降频与低 GPU 档下净充电（亮屏主屏约 +55 mA），见 `docs/DARWIN-PARTITION.md` §54 |
| GPU | 已实机验证 | Adreno 660（驱动日志报 speed bin 0 为 `an Adreno 642L`）；固件从 staged APFS 的 `/dev/md0` 载入，GMU 计数 19.2 MHz，AnnibaleMetal 由 backboardd/SpringBoard 载入，Metal 管线预热 0.27 s；实机合成 + DPU SMMU 零拷贝上屏，`libannibaleair` 为 arm64 库（root62 `8956cb81…`，fbfetch 批次软件 binning）；热控降档到 608 MHz 及以下会挂死，cl145 起 `adreno_speed_floor` 为硬下限，`adreno_speed=10 adreno_speed_floor=7 gpu_pdc=0`（840 MHz，热控最低 676 MHz），192 s 满载压力稳定 |
| 触摸 | 已实机验证（回放） | FocalTech FTM5 / STM FTS K2（SPI）；内核 `goodix: stm touch screen ready`，用户态 `libannibale-touch` 注入虚拟内置触摸屏；磁盘根线用 `/dev/annibale-touch` 回放 9 次底部上滑完成解锁到主屏（run199–201），手指实触待验证 |
| `/private/var` | 已实机验证（持久化） | ramfs + ANNFS001 后端落盘到 darwin 尾部（`ufs_write=1`）；首次挂载自动写 generation 1 检查点并每 1.5 s 同步元数据；第二次启动 `var_disk_loaded=1`：dpkg 包、TrollStore 容器、`/private/var/jb`、iconservices 缓存全部保留（run204–205） |
| 主机文件上传 | 已实机验证 | loader `oem push` + fastboot `stage` 写入内核 16 MiB inbox，内核 `kern.annibale.inbox` + annagent `pull PATH` 落盘，`tools/iosctl.py push LOCAL REMOTE`；3.8 MB 用时 1.7 s，guest md5 一致 |
| 软件安装 | 已实机验证（离线） | ① TrollStore（iOS 26 k90-port 改写 + ad-hoc 签名）：`register-system`/`install`/`open`，IPA 由主机 push，root46 加 `watch` LaunchDaemon 自动装 `/private/var/tmp/ipa/*.ipa`；② Sileo + Procursus rootless：`/var/jb` 持久化，`dpkg -i` 离线安装推送的 `.deb`，Sileo GUI 正常；③ 直接 `/Applications`：恢复 260 个系统 app，home 屏可见，Sileo / App Store 可启动；④ App Store：`AppStore.app` 可启动、`appstored` 运行，但当时无网络驱动与 SEP/FairPlay，登录/安装不可行（替代：主机 ipatool 下载 IPA → push → TrollStore）。见 `docs/DARWIN-PARTITION.md` §47 |
| Wi-Fi | 已实机验证 | QCA6490（PCIe）：Linux 7.0.14 ath11k（QCA6490 profile，`tools/mk-ath11k.sh` 构建后经 `HAKIOS_OBJECTS` 链入内核）+ `wifi/lx` 的 LinuxKPI/mac80211/WPA2 层；Settings 扫描并加入 WPA2 网络（含新网络输入密码确认）、DHCP IPv4/默认路由、状态栏 Wi-Fi 图标；Safari 通过根镜像 `root53`（承继 `root52`）中完整的 `/System/Library/ExtensionKit`（62 个 ExtensionPoints + 261 个 appex）登记并启动 `com.apple.WebKit.{WebContent,Networking,GPU}` 扩展进程，渲染 `https://example.com/`；详见 [`docs/WIFI.md`](docs/WIFI.md) |
| 音频 | 未开始 | CS35L41 双 I2C 功放 + TERT_MI2S；无驱动，未在 mars 上验证 |
| 相机 | 未开始 | mars 的 GN2 / OV13B10 / OV08A10 与 star 树里的 POCO X5 Pro sensor 零重叠；`fw-camera/` 未提供 |
| 传感器 / GPS / NFC | 未开始 | 无对应驱动 |
| 蜂窝 | 未开始 | 无基带 / IMS 驱动；hackios-mars 已通移动数据、VoLTE 卡在 IMS 注册时序，本移植尚未接入 |
| 基准测试 | 未验证 | `star_bench=1` 已编进内核（单核/四核整数依赖链、16 MB 内存带宽、UFS 顺序 4 MB 与随机 4K）；run182 被 loader USB 卡死，数字未取到 |
| 截图 / 日志通道 | 已实机验证 | `fastboot oem log` + `get_staged`；UI 帧用内核录屏（`rec_secs/rec_ring/rec_step/rec_mb`，loader 返回后 `oem recording` + `get_staged`，hackios-mars `tools/recording.py --frames`）；`oem screenshot` 只返回 U-Boot 控制台画面，不用于 UI 截图 |

## 硬件平台

| 项目 | 规格 |
|---|---|
| 设备 | Xiaomi 11 Pro（`mars`，`M2102K1AC`） |
| SoC | Qualcomm SM8350 "lahaina" / Snapdragon 888 |
| CPU | 1× Cortex-X1 + 3× Cortex-A78 + 4× Cortex-A55 |
| 内存 | 12 GB（设备树为 3 段，不是单一连续区间） |
| 屏幕 | 1440×3200 AMOLED，120 Hz；splash `0xEA600000`，单缓冲 |
| GPU | Adreno 660 |
| 存储 | UFS 3.1，GPT 逻辑块 4096 B |
| 触摸 | FocalTech FTM5 / STM FTS K2，SPI（`qupv3_se11_spi`），IRQ 23，7 MHz |
| Wi-Fi | QCA6490（PCIe） |
| 音频 | CS35L41 双 I2C 功放 + TERT_MI2S |
| 相机 | GN2 / OV13B10 / OV08A10（未适配） |
| 传感器 / GPS / NFC | 未适配 |
| 蜂窝 | 5G 基带（SoC 集成，未适配） |

## 系统架构

```mermaid
graph TD
    A[ABL: fastboot boot v3] --> B[U-Boot v2026.07<br/>hakios-uefi mars]
    B --> C[xnuloader / loader.efi<br/>USB 手动链]
    C --> D[XNU 12377.121.6]
    D --> E[内核 UFS（annibale_ufshc）<br/>PHY → UniPro → UTRL → GPT]
    E --> F[darwin 分区<br/>APFS disk1s1]
    D --> G[iOS 26 / Darwin 用户态<br/>由你自行准备]
    G --> H[launchd / SpringBoard<br/>backboardd / WindowServer]
    D --> I[显示 / GPU / 触摸]
    I --> H
```

> 图中“iOS 26 用户态”不在本仓库中；你需要使用自己合法持有的 IPSW，在本机解包生成系统镜像。仓库只提供内核补丁、loader/U-Boot 配置、打包脚本与文档。

运行方式：

- 当前实测走 `fastboot boot`：系统在内存中运行，或从 `darwin` 分区的根启动；启动方式不锁定，后续可以换成别的加载路径；
- 截至目前的实机操作未写 boot/dtbo/vbmeta/userdata；长按电源键退出并回到 Android；
- 对 `darwin` 的写入只在显式确认后执行，GPT 与 userdata 不动。

## 快速开始

> 完整步骤、参数与踩坑记录见 [`docs/PORT-PLAN.md`](docs/PORT-PLAN.md)、[`docs/BOOT-CHAIN.md`](docs/BOOT-CHAIN.md) 与 [`docs/DARWIN-PARTITION.md`](docs/DARWIN-PARTITION.md)。

### 环境

- Linux / WSL：loader 与 U-Boot 构建、镜像打包
- macOS + Xcode 26.x：内核构建；CI 使用 `macos-15-intel`（仅 `workflow_dispatch` 手动触发，作备份）
- `adb`、`fastboot`、Python 3、clang/lld
- 一台已解锁 Bootloader 的小米 11 Pro（mars）
- 你自己的 iOS 26 IPSW 与手机固件（仓库不提供）

### 获取源码

```sh
git clone https://github.com/GuoTailor/mars-ios26-port.git
cd mars-ios26-port
```

### 构建

```sh
bash scripts/check-prereqs.sh      # 检查 adb/fastboot/工具链/上游克隆
bash scripts/fetch-upstreams.sh    # 缺失的上游克隆到 upstream/（已 gitignore）

# 内核：本机 Mac 构建（参照 .github/workflows/build-xnu.yml），
# 或在 Actions 页手动触发 build-xnu（workflow_dispatch，备份）；
# 产物为 mach.release.bcm2837。

# boot 镜像（WSL，需要 hackios-mars/hakios-uefi 的 u-boot.bin 与 loader.efi）
bash scripts/pack-mars-boot.sh <mach.release.bcm2837> [ramdisk] [cmdline]
```

> `SYSTEM`/`GPU` 等开关以当前 payload 打包参数为准；`pack-mars-boot.sh` 只生成 RAM 启动外壳，磁盘根链路的 `mars28.hkub.gz` 与 payload 另行打包。

## 构建与启动

```sh
adb reboot bootloader
fastboot boot out/mars-boot-v4m.img

# U-Boot fastboot
fastboot stage out/mars28.hkub.gz
fastboot oem 'run:unzip 0x352400000 0xb0000000'
fastboot oem 'run:hakios load 0xb0000000'
fastboot oem 'run:hakios boot'

# loader 的 USB 服务枚举后（payload 名以你构建的为准，如 payload-ios26cl61.bin）
fastboot stage out/payload-ios26clNN.bin
# 磁盘根 + GPU 固件：再上传 staged 小镜像，作为 /dev/md0
fastboot oem ramdisk
fastboot stage out/root35-1.bin
fastboot oem ramdisk append
fastboot stage out/root35-2.bin
fastboot oem run
```

取日志与画面：

```sh
fastboot oem log
fastboot get_staged log

# 截图：先问几何（width height bytes-per-row），再取原始 BGRA
fastboot getvar screen
fastboot oem screenshot
fastboot get_staged fb.raw
python3 tools/fb2png.py fb.raw ui.png <width> <height> <stride>
# 例：python3 tools/fb2png.py fb.raw ui.png 1440 3200 5760
```

> 测试结束后长按电源键约 15 秒返回 Android，再确认：

```sh
adb shell getprop sys.boot_completed   # 应为 1
```

> loader 的 USB 端点可能卡死（见下方已知问题）；此时 `fastboot stage` 报 `AdbWriteEndpointSync failed`，需要按手机电源键重启或物理重插 USB。

## 项目结构

| 目录 | 内容 |
|---|---|
| `docs/` | 移植计划、硬件档案、启动链、darwin 分区与逐日实机记录 |
| `patches/` | mars 相对 star 基线的内核补丁（`ci-*.patch`）、loader 与 U-Boot 补丁 |
| `configs/` | mars 设备参数（`mars.conf`） |
| `scripts/` | 环境检查、上游拉取、APFS 提取、RAM 根镜像与 boot 打包 |
| `userland/` | 注入库：`libannibale-touch.c`、`libhakmars-sb.c` |
| `tools/` | `fb2png.py`（帧缓冲 BGRA → PNG） |
| `.github/workflows/` | `build-xnu.yml`、`build-userland.yml`、`build-shim.yml` |
| `out/` `work/` `upstream/` `dumps/` | 本地产物与设备采集，均已 gitignore |

## 已知问题与路线图

- **loader USB 卡死（run182）**：停止 run181 时 `oem stop` 连续失败，随后 `fastboot stage` 报 `AdbWriteEndpointSync failed`；主机侧 PnP 复位后设备从 USB 总线消失（`fastboot devices`/`adb devices` 均空），需要按电源键重启或物理重插。因此 `star_bench` 基准与截图复验（run183）还没跑；恢复后要重走 `mars-boot-v4m → mars28 → hakios → loader` 全链。
- **`/private/var` 持久化**（已完成，run204–205）：standalone UFS 写 + darwin 尾部 ANNFS 数据卷，重启后 lsd 库、dpkg 包、TrollStore 容器与图标缓存保留。
- **App Store 登录/安装**：`AppStore.app` 与 `appstored` 可运行，但本移植已有 Wi-Fi/网络驱动，仍没有 SEP/FairPlay，原生购买/安装不可行；离线安装走主机下载 IPA + TrollStore。
- **PosterBoard / `libobjc-trampolines.dylib`**：该 dylib 目前是 arm64（zeta 改写）版，arm64e 的 dyld cache 进程（PosterBoard）加载时 arch 不匹配退出；可改做 arm64+arm64e fat。
- **触摸**：内核 `touch screen ready`、用户态注入库已通过 `/dev/annibale-touch` 回放 9 次上滑在磁盘根线解锁到主屏（run199–201）；实际手指点按、拖动与 Home/多任务手势仍待验证。
- **GPU 频率**：从高档降到 608 MHz 及以下会把 3D 核心卡死（§48.2、§62）；`star_gpu_speed_tick()` 的热控上限原先可突破 floor，cl145 已改为 floor 硬下限，生产 cmdline `adreno_speed=10 adreno_speed_floor=7 gpu_pdc=0` 把热控最低档限制在 676 MHz，192 s 满载压力（24,000+ 次提交）无卡死；更低的 608/540 MHz 仍不可用，根因（GMU 低 OPP 切换）待查。
- **首帧之后**：首个画面、锁屏、主屏（回放上滑解锁）与 Metal 管线已就位；Setup Assistant、真实手指交互与更完整的系统功能尚未验证。
- **UFS 组读**：4 槽组读按 ShengUfs 的 task tag 规则（entry 2i / tag 2i / 门铃 `0x55`）自检通过，但一组 4×256 KiB 实测约 1.31 s，比单槽慢，默认关闭（`ufs_group=1` 才启用）。
- **音频（未开始）**：CS35L41 双 I2C 功放 + TERT_MI2S，本移植还没有驱动。
- **相机（未开始）**：GN2 / OV13B10 / OV08A10 与 star 树驱动里的 POCO X5 Pro sensor 零重叠，`fw-camera/` 也未提供；需要按 mars sensor 重写 CCI / PMIC / CSIPHY / CSID / IFE。
- **传感器 / GPS / NFC（未开始）**：无对应驱动。
- **蜂窝（未开始）**：基带与 IMS 未接入；参考 hackios-mars，移动数据已通、VoLTE 卡在 IMS 注册时序。

## 参与贡献

欢迎提交 Issue / PR。请遵守：

1. 只提交你自己有权发布的代码与文档；
2. 不提交 Apple 系统文件、厂商固件、密钥、设备序列号或任何账号凭据；
3. 一次 PR 只做一件事，并在描述中写清实机验证结果；
4. 保持现有默认启动路径（`fastboot boot` / RAM 与磁盘根）可用；改变启动或写入行为需在 PR 中单独说明并附验证；
5. 新增驱动请附上来源与许可证说明。

## 法律与许可

- **本项目原创代码**（`scripts/`、`tools/`、`userland/`、`configs/`、`docs/` 等）：MIT，见 [LICENSE](LICENSE)。
- **XNU 修改与派生文件**（`patches/ci-*.patch` 及 `patches/mars-loader/` 中的内核部分）：Apple Public Source License 2.0，见 [LICENSE.APSL](LICENSE.APSL)。
- **第三方组件**：见 [NOTICE.md](NOTICE.md)；从上游复制的文件保留其原始许可与版权声明。
- **不分发**：Apple 的 Darwin/iOS 文件、IPSW、App Store 内容、厂商固件、密钥、证书、激活数据。

> 本项目与 Apple Inc. 无任何关联；Apple、iPhone、Darwin、XNU 等商标归其各自所有者。若你认为仓库中的某个文件侵犯了你的权利，请开 Issue，我们会处理。

## 致谢

- [Apple XNU](https://github.com/apple-oss-distributions/xnu)（APSL 2.0）及 `libdispatch`、`libpthread`、`AvailabilityVersions`、`objc4` 等开源部件
- [U-Boot](https://www.denx.de/wiki/U-Boot)（GPL-2.0+）
- [g11930/star-ios26-port](https://github.com/g11930/star-ios26-port)（iOS 26 / SM8350 基线）
- [coldreset/hackios-mars](https://github.com/coldreset/hackios-mars)（mars 设备层与实机记录）
- [oosexgang/hakios-xnu-kernel](https://github.com/oosexgang/hakios-xnu-kernel) 与 [hakios-uefi](https://github.com/oosexgang/hakios-uefi)（loader 与 U-Boot）
- [iola1999/hackios-xnu-userland](https://github.com/iola1999/hackios-xnu-userland)、[iola1999/hackios-xnu-kernel](https://github.com/iola1999/hackios-xnu-kernel)（K90 annibale Metal 移植）
- [Mesa / freedreno](https://www.mesa3d.org/)（MIT 等）
- [Procursus ldid](https://github.com/ProcursusTeam/ldid)（ad-hoc 签名）

## 交流与反馈

- Bug / 功能建议：[Issues](https://github.com/GuoTailor/mars-ios26-port/issues)
- 移植记录与参数：[`docs/`](docs/)

---

<p align="center">如果这个项目对你有帮助，欢迎 Star / Fork / 提交 Issue。</p>
