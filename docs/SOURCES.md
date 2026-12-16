# 上游清单与固定版本

本仓库不复制上游源码；`scripts/fetch-upstreams.sh` 把缺失的上游克隆到 `upstream/`（已 gitignore）。若 `../<名字>` 已有本地克隆，脚本直接复用。

| 名称 | URL | 版本 / 说明 | 本地克隆（2026-12-08） | 许可 |
|---|---|---|---|---|
| xnu | https://github.com/apple-oss-distributions/xnu | tag `xnu-12377.121.6`（commit 前缀 `ac9718f`） | 无 | APSL 2.0 |
| star-ios26-port | https://github.com/g11930/star-ios26-port | HEAD `00d0a22`；基线快照 `92fbb2e` + 后续修改 | `../star-ios26-port` | APSL 2.0（内核）/ 仓库脚本见上游 |
| hackios-mars | https://github.com/coldreset/hackios-mars | HEAD `b295121`；设备层 iOS 16.5 | `../hackios-mars` | APSL 2.0（内核）/ MIT（工具与设备层） |
| hakios-xnu-kernel | https://github.com/oosexgang/hakios-xnu-kernel | HakiOS 上游 | `../hakios-xnu-kernel` | 见上游 |
| venus-xnu-build | https://github.com/xhf0713/venus-xnu-build | 小米 11（venus）iOS 16，224 个补丁 | `../venus-xnu-build` | 见上游 |
| UniXNU-zeta | https://github.com/none24smu/UniXNU-zeta | iOS 26 / SM8350 参考；分支 `ios26` | `../UniXNU-zeta` | 见上游 |
| IOS-LISA | https://github.com/ETCHDEV/IOS-LISA | iOS 26 在 SM7325 的 bring-up | `../IOS-LISA` | 见上游 |
| Mu-Silicium | https://github.com/Project-Silicium/Mu-Silicium | ARM64 UEFI，可选启动链 | `../Mu-Silicium` | 见上游 |
| Linux ath11k | https://cdn.kernel.org/pub/linux/kernel/v7.x/linux-7.0.14.tar.xz | Linux 7.0.14 `drivers/net/wireless/ath/ath11k`（+ `spectral_common.h`）；`tools/mk-ath11k.sh` 下载并校验 | 不入库（构建目录） | BSD-3-Clause-Clear（含一处 ISC） |
| FreeBSD LinuxKPI | https://download.freebsd.org/releases/amd64/15.1-RELEASE/src.txz | FreeBSD 15.1-RELEASE 的 `sys/compat/linuxkpi` 等头文件；`tools/mk-ath11k.sh` 下载并应用 `wifi/lx/patches` | 不入库（构建目录） | BSD-2-Clause |

## 上游关键文件

star 基线（构建入口）：

- `star-tools/ai-build.sh` — 一键流水线
- `AI_BUILD.md` — 前置条件、闸门、禁忌
- `star-tools/ai-build/native-4k-shared-region-slide.patch` — 4K pager 修复
- `star-tools/ai-build/_s222_plainauth_fix.py` — arm64e authenticated rebase 的 plain pointer 写回
- `star-tools/scripts/build-star-native-tree.py`、`stage1-storage.py`、`stage2-display-probe.py`、`stage7-display-abi.py`、`stage7b-display-compat.py`、`stage8-kalloc-backfill.py`、`_s222_pack.sh`

mars 设备层：

- `devices/mars/device.conf` — 部件状态（实机）
- `devices/mars/soc.args` — SoC 地址
- `devices/mars/u-boot/files/dts/upstream/src/arm64/qcom/sm8350-xiaomi-mars.dts` — splash 地址与内存保留
- `drivers/input/hakios.focaltech.c` — FTM5 触摸（SPI）
- `docs/devices/mars.md` — 部件状态说明
- `docs/wifi-board-limit.md` — QCA6490 board data 限制（历史；本移植已打通，见 `docs/WIFI.md`）

iOS 26 用户态 / ADT：

- UniXNU-zeta `scripts/make-zeta-adt.py`、`scripts/rewrite-zeta-userland.py`、`scripts/rewrite-zeta-dyld-cache.py`
- IOS-LISA `lisa-tools/ios26/lisa/make-lisa-adt.py`、`build-kernel.sh`、`build-apfs.sh`

## 版本固定建议

- 内核基线必须与 star 构建脚本预期一致（`xnu-12377.121.6`）；换 tag 会使 stage 脚本与 kalloc 常量失配。
- 上游仓库以本表 HEAD 为参考；更新上游后重跑 `scripts/check-prereqs.sh` 与构建闸门。
- IPSW / 固件 / 基线部件不入库，由使用者从自己的设备提取。
