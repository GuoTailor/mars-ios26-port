# iOS 26 资产准备（本机，不入库）

目标 build：**iOS 26.5.2 / 23F84**。以下文件都在本机磁盘，仓库只记录来源与尺寸，不含 Apple 数据。

## IPSW

| 项 | 值 |
|---|---|
| 文件 | `E:\ios2mi\ipsw\iPhone18,2_26.5.2_23F84_Restore.ipsw` |
| 机型 | iPhone18,2（V54，iPhone 17 Pro Max） |
| 大小 | 11,304,504,248 B |
| 来源 | Apple CDN `updates.cdn-apple.com/2026SpringFCS/fullrestores/140-26432/` |
| 备注 | 与 IOS-LISA 的 BUILDING.md 同款机型；其 ADT 生成器硬编码 iPhone18,2 (V54) 身份 |

## 已提取/解密（WSL `/root/star26/ios26/`）

| 文件 | 大小 | 说明 |
|---|---|---|
| `meta/BuildManifest.plist` | 815,472 B | 组件映射 |
| `meta/Restore.plist` | 1,092 B | — |
| `meta/DeviceTree.v54ap.im4p` | 67,344 B | iPhone18,2 设备树 |
| `raw/094-54256-108.dmg` | 9.0 GB | OS 卷（APFS，卷名 `LuckF23F84.V54OS`，215,554 文件 / 231,292 目录） |
| `raw/094-54345-109.dmg` | 4.9 GB | SystemOS cryptex（已解密） |
| `raw/094-54871-112.dmg` | 14 MB | App cryptex |
| `raw/094-54872-112.dmg` | 223 MB | RestoreRamDisk |
| `raw/*.dmg.aea` | 7.7+1.9 GB | 原始 AEA，解密后可删（占 ~9.6 GB） |

BuildManifest 组件映射：

- `OS` → `094-54256-108.dmg.aea`
- `Cryptex1,SystemOS` → `094-54345-109.dmg.aea`
- `Cryptex1,AppOS` → `094-54871-112.dmg`
- `RestoreRamDisk` → `094-54872-112.dmg`
- `DeviceTree` → `Firmware/all_flash/DeviceTree.v54ap.im4p`
- `KernelCache` → `kernelcache.release.v54`

## 工具（WSL，不入库）

| 工具 | 位置 | 用途 |
|---|---|---|
| `ipsw` CLI v3.1.760 (linux x86_64) | `/root/star26/tools/ipsw` | AEA 解密（`ipsw fw aea -o DIR FILE`） |
| `7zz` 26.06 | `/root/star26/tools/7zz` | 读 APFS（WSL 自带 p7zip 16.02 不支持） |
| `lzfse` | `/root/star26/hackios-mars/xnu-deps/host/bin/lzfse` | DeviceTree im4p 解码 |

## identity

`/root/star26/hackios-mars/xnuloader/identity.h` 已由 `DeviceTree.v54ap.im4p` 生成
（`xnuloader/mkidentity.sh`，356,944 B 设备树解码后取 7 项属性）。

## 仍未就绪

- mars 的 ADT：需把 IOS-LISA `make-lisa-adt.py` 的板级参数（GIC/CPU/DRAM/board 字符串）
  换成 mars 实机值；identity 保持 iPhone18,2/V54。
- iOS 26 用户态 root 镜像：IOS-LISA 的 `build-lisa-root.py` 流程依赖 macOS/QEMU/APFS
  重写工具链，本机尚未搭建；star 的 `s221parts` 不可下载。
- `memsize`、`p2-boot.img`：mars 走 v3 打包流程，不需要 star 的 reseal 基底。
