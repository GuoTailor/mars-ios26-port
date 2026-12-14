# NOTICE

本仓库是独立研究项目，与 Apple、小米、Qualcomm 均无关联。仓库不包含、不分发 Apple 的 iOS / Darwin 系统文件、IPSW、App Store 内容、厂商固件、密钥或账号凭据。

## 上游与署名

本仓库的路线、脚本骨架与文档基于以下公开项目的研究成果。内核派生文件仍受 Apple Public Source License 2.0（`LICENSE.APSL`）约束，上游通知保留在原文件中。

| 项目 | 作者 / 维护者 | 用途 |
|---|---|---|
| [apple-oss-distributions/xnu](https://github.com/apple-oss-distributions/xnu) | Apple Inc. | XNU 内核基线（APSL 2.0） |
| [apple-oss-distributions](https://github.com/apple-oss-distributions) 的 AvailabilityVersions / libdispatch / libpthread / objc4 | Apple Inc. | 内核构建依赖与 objc trampolines（各自许可） |
| [u-boot/u-boot](https://github.com/u-boot/u-boot) | U-Boot authors | mars 的 U-Boot 基线（GPL-2.0+） |
| [g11930/star-ios26-port](https://github.com/g11930/star-ios26-port) | g11930 | iOS 26 / SM8350 内核基线与构建流水线 |
| [coldreset/hackios-mars](https://github.com/coldreset/hackios-mars) | coldreset (Yunlong Zheng) | mars 设备层、驱动参数与实机验证记录（MIT / APSL 2.0） |
| [oosexgang/hakios-xnu-kernel](https://github.com/oosexgang/hakios-xnu-kernel) | HakiOS authors | loader.efi、xnuloader 与通用驱动补丁 |
| [oosexgang/hakios-uefi](https://github.com/oosexgang/hakios-uefi) | HakiOS authors | U-Boot 覆盖层与 mars 设备包 |
| [iola1999/hackios-xnu-userland](https://github.com/iola1999/hackios-xnu-userland) | iola1999 | K90 annibale Metal 用户态（`k90-port`） |
| [iola1999/hackios-xnu-kernel](https://github.com/iola1999/hackios-xnu-kernel) | iola1999 | `tools/userland-driver/` 的 annibalemetal / annibaledrawable（`k90-port`） |
| [Mesa 26.2.5](https://archive.mesa3d.org/) | Mesa3D | freedreno 的 `libannibaleair` 与 rebase-26 补丁集（MIT 等） |
| [ProcursusTeam/ldid](https://github.com/ProcursusTeam/ldid) | Procursus | ad-hoc 签名 |

## 许可划分

- 本仓库自有的脚本、配置与文档：MIT（见 `LICENSE`）。
- 基于 Apple XNU 的补丁与派生源码：APSL 2.0（`LICENSE.APSL`）。
- 从上游复制的文件保留其原始许可与版权声明。
