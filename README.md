# mars-ios26-port

Xiaomi 11 Pro（`mars`，Qualcomm SM8350 / Snapdragon 888）的 **iOS 26 / XNU** 移植工作区。

- 目标：Apple 开源的 XNU 内核（xnu-12377.121.6，对应 iOS 26.5.2 / 23F84）+ iOS 用户态，在 mars 上以 `fastboot boot` 方式 RAM 启动。
- 原则：不刷写、不擦除任何手机分区；不覆盖已安装的 recovery。
- 状态（2026-12-14）：**非内存启动到达系统壳与首帧**。内核自带 UFS 控制器（PHY → UniPro → UTRL → 设备初始化 → GPT），从 darwin 分区挂根；`ufs_hs=3` 把链路按 U-Boot 的顺序切到 **HS-G3 rate B、双 lane**，单条命令从 ~140 ms 降到毫秒级——root mount 后约 17 s 完成 boot tasks，SpringBoard/backboardd/WindowServer/SystemShell 全部起来，`milestone: first_frame`，MiniIOMobileFramebuffer 持续换帧（1125×2436 BGRA）。同一 payload（`gpu=1 touchscreen=1`）里 GPU 固件从 staged ramdisk 的 APFS（`/dev/md0`）加载：Adreno 642L、GMU 计数 19.2 MHz、`THE GPU STAYS ON`，AnnibaleMetal 驱动被 backboardd/SpringBoard 载入并完成 Metal 管线预热；Goodix STM 触摸 `touch screen ready`。细节见 `docs/DARWIN-PARTITION.md` §31–36。

## 路线

mars 与小米 11 Ultra（`star`）硬件几乎同板：SM8350、Adreno 660、UFS 3.1、1440×3200 AMOLED，splash 帧缓冲地址同为 `0xEA600000`（见 `docs/HARDWARE.md`）。因此不从头移植，而是合并现有成果：

| 来源 | 提供 |
|---|---|
| [g11930/star-ios26-port](https://github.com/g11930/star-ios26-port) | iOS 26 内核基线：XNU 12377.121.6、4 KiB 内核页、arm64 内核 + arm64e 用户态（软件模拟 PAC，`osfmk/arm64/sleh.c`）、4K shared-region-slide pager 补丁、UFSHCI 存储栈、构建/打包流水线 |
| [coldreset/hackios-mars](https://github.com/coldreset/hackios-mars) | mars 设备层（iOS 16.5 实机验证）：显示、FocalTech FTM5 触摸、8 核、Adreno 660、电池、QCA6490 Wi-Fi（部分）、`soc.args`、mars 设备树 |
| [xhf0713/venus-xnu-build](https://github.com/xhf0713/venus-xnu-build) | 同 SM8350 外设参考：224 个 XNU 补丁、WCN6855 Wi-Fi、120 Hz 显示、CoreAnimation GL 桥 |
| [none24smu/UniXNU-zeta](https://github.com/none24smu/UniXNU-zeta) | iOS 26 用户态方案：arm64e→arm64 改写、APFS、4 KiB 页适配、ADT 生成脚本 |
| [ETCHDEV/IOS-LISA](https://github.com/ETCHDEV/IOS-LISA) | iOS 26 在 SM7325 上的 bring-up 经验：launchd/SpringBoard、CPU 帧缓冲回退、kalloc 回填闸门 |
| [oosexgang/hakios-xnu-kernel](https://github.com/oosexgang/hakios-xnu-kernel) | HakiOS 上游内核与通用驱动 |
| [Project-Silicium/Mu-Silicium](https://github.com/Project-Silicium/Mu-Silicium) | 可选 UEFI 启动链（本路线默认不用） |

## mars 与 star 的差异

| 部件 | star（11 Ultra） | mars（11 Pro） | 处理 |
|---|---|---|---|
| 显示 | 1440×3200，splash `0xEA600000` | 相同 | 直接复用 star 基线常量 |
| UFS / CPU / GPU | UFS 3.1，8 核，Adreno 660 | 相同 SoC | 直接复用；UFS 参数待设备树核对 |
| 触摸 | FocalTech FT3680，star 驱动 `bsd/dev/star/annibale_goodix.c` 含 FTS SPI 路径 | FocalTech FTM5，`qupv3_se11_spi` | 复用 FTS 协议，按 hackios-mars 的引脚/供电参数改 mars |
| Wi-Fi | 未完成 | QCA6490 PCIe；board data 超出 radio 消息上限（hackios-mars `docs/wifi-board-limit.md`） | 沿用 hackios-mars 状态，非首阶段目标 |
| 音频 | 未完成 | CS35L41 + TERT_MI2S，PCM 有效但无声 | 暂停 |
| 相机 / 传感器 / NFC | 未开始 | 无驱动 | 不在路线内 |

## 仓库结构

```
docs/       移植计划（PORT-PLAN.md）、硬件档案（HARDWARE.md）、上游清单（SOURCES.md）
configs/    mars 设备参数（mars.conf）
patches/    mars 相对 star 基线的补丁（命名与生成方式见 patches/README.md）
scripts/    环境检查、上游拉取、mars 信息采集
```

## 快速开始

```sh
bash scripts/check-prereqs.sh      # 检查 adb/fastboot/WSL/工具链/上游克隆
bash scripts/fetch-upstreams.sh    # 缺失的上游克隆到 upstream/（已 gitignore）
bash scripts/dump-mars-info.sh     # 设备已 root 时采集 mars 设备树/分区/cmdline（只读）
```

完整构建依赖 WSL Ubuntu 24.04、XNU 交叉工具链与设备基线部件，步骤见 `docs/PORT-PLAN.md`。

## 规则

- 只用 `fastboot boot`；不 `fastboot flash`、不 `erase`、不写 dtbo/vbmeta/userdata。
- 内核诊断只用 `IOLog()`；符号检查只用 `llvm-nm`；改内核后必须重跑 stage-8 kalloc 闸门。
- 仓库不包含 Apple 二进制、IPSW、厂商固件、密钥；这些由使用者从自己的设备与固件准备。

## 许可

本仓库自有的脚本与文档：MIT（见 `LICENSE`）。基于 Apple XNU 的补丁与派生文件：APSL 2.0（`LICENSE.APSL`）。上游成果与署名见 `NOTICE.md`。
