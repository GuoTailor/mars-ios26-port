# mars 启动链与打包

目标：`fastboot boot` 一个 Android boot 镜像，内含 BootShim + UEFI 固件 + XNUP 载荷；载荷里是 XNU 内核与用户态部件。不写分区。

## 两条上游链

### star（iOS 26 基线）

`star-tools/scripts/_s222_pack.sh`：

1. 基线部件（作者环境，不在仓库）：`loader.efi`、`ramdisk`、`rdimage`、`memsize`、`identity`、`p2-boot.img`。
2. 新内核替换 `kernel`。
3. `mkpayload.py` 组装 XNUP：`loader.efi`、`kernel`、`ramdisk`、`rdimage`，附 `--cmdline`、`--memsize`、`--identity`。
4. `reseal-loader-img.py` 以 `p2-boot.img` 为参照，重封 XNUP 到 boot 镜像。

`reseal-loader-img.py` 的说明：参照镜像的 kernel 是 `gzip(BootShim + UEFI FD + XNUP)`，后接合并 DTB；除 XNUP 外逐字节复用。

### HakiOS / mars（iOS 16.5，实机验证）

- `xnuloader/loader.c`：UEFI 应用，读取内存中的 XNUP 载荷。
- `xnuloader/mkpayload.py`：XNUP 容器（kernel / ramdisk / rdimage / cmdline / memsize / identity 等条目）。
- `xnuloader/build.sh`：用 clang `--target=aarch64-unknown-windows` + `lld-link` 生成 `loader.efi`，链接基址 `0xA1000000`。
- `make esp`（`tools/mkesp.py`）与 `mkxnuimg.py`：生成可 `fastboot boot` 的镜像。
- identity 来自 IPSW 设备树（`mkidentity.sh`），仓库不保存。

## mars 采用的组合

| 部件 | 来源 | 状态 |
|---|---|---|
| kernel | GitHub Actions 构建 star 快照（`mach.release.bcm2837`） | CI 中 |
| loader.efi | 本地构建 hackios-mars `xnuloader`（mars 已实机验证的 loader） | 已构建（placeholder identity） |
| boot 镜像外壳 | hackios-mars 的 U-Boot 路线：`make u-boot` + `tools/mkubootimg.py`（mars DTS 在 `devices/mars/u-boot/`） | 待做 |
| identity | 自己的 iOS 26 IPSW 设备树（`mkidentity.sh`） | 需要 IPSW |
| ramdisk | iOS 26 IPSW 或最小 ramdisk | 待定 |
| rdimage | 改写后的 iOS 26 用户态根（arm64 + 4 KiB 页） | 未开始 |
| cmdline | star 基线公式 + mars 参数 | 待定 |

U-Boot 路线优先于 Silicium 路线：Silicium 的 `mkxnuimg.py` 需要厂商 UEFI 驱动（要从手机提取，仓库不含），U-Boot 全部开源且 mars 的 DTS/配置在 hackios-mars 中。

U-Boot 链路：ABL `fastboot boot` → U-Boot（RAM）→ `hakios load` 把 payload 放到 `0xF0000000` → `bootefi` 启动 `loader.efi` → XNU。boot 镜像由 `tools/mkubootimg.py` 生成：kernel = `gzip(u-boot.bin)` + 手机 DTB；ramdisk = `HKUB` 容器（loader + payload）。

U-Boot 覆盖层来自独立仓库 [oosexgang/hakios-uefi](https://github.com/oosexgang/hakios-uefi)，`devices/manifest.conf` 固定 revision `1c6522893266157506c767e2ca427053ed3634a8`。构建：

```sh
tools/hakios-device.py sync          # 或把 hakios-uefi 放到 uefi/
uefi/u-boot/apply.sh mars            # 拉 U-Boot v2026.07 + hakios.patch + devices/mars/u-boot/files
uefi/u-boot/build.sh mars            # 需要 aarch64-linux-gnu-gcc，产出 u-boot/build-mars/u-boot.bin
tools/mkubootimg.py -d mars -p payload.bin -l xnuloader/loader.efi -o hakios-mars.img
```

`mkubootimg.py` 需要 `devices/mars/prebuilt/device-tree.dtb`（手机 live FDT，已从 `/sys/firmware/fdt` 采集）与 `devices/mars/prebuilt/mkbootimg.py`。

本地构建记录（2026-12-08）：

- `source.denx.de` 克隆在部分网络下报 HTTP/2 `RPC failed`；改用 GitHub 官方镜像 `https://github.com/u-boot/u-boot.git`（tag `v2026.07`）。
- `git -C u-boot apply` 的相对补丁路径会相对 `u-boot/` 解析；必须传绝对路径。
- 构建需要 `aarch64-linux-gnu-gcc`（Ubuntu: `gcc-aarch64-linux-gnu`）。
- 打包入口：`scripts/pack-mars-boot.sh KERNEL [RAMDISK] [CMDLINE]`。

## 本地构建 loader 的已知问题（2026-12-08）

在 WSL Ubuntu 22.04 上构建 `hackios-mars/xnuloader`：

1. `tools/mk-logo.py` 从 `tools/` 找 `coldreset-logo.png`，实际文件在 `xnuloader/art/`。需复制过去。
2. `tools/mk-font.py` / `mk-cjk.py` 硬编码 `C:/Windows/Fonts/...`。在 WSL 下需在构建目录提供同名路径，或改脚本用 Linux 字体。
3. 生成的 `logo.h` / `font.h` / `cjk.h` 落在 `tools/`，`loader.c` 从 `xnuloader/` 包含。需复制到 `xnuloader/`。
4. clang/lld 14 链接报 `error: fixup value out of range`；换 LLVM 15（`/usr/lib/llvm-15/bin` 进 PATH）后成功，产出 `loader.efi` 156160 字节。

这些是本地构建适配问题，不修改上游仓库内容。

## 未决问题

- star 的 `loader.efi` 与 HakiOS loader 是否同一份（star 的 XNUP 含 `loader.efi` 条目，HakiOS loader 不读取该条目）。mars 先用 HakiOS loader 链路，不依赖该条目。
- `rdimage` 的生成流程（iOS 26 用户态改写）是最大未完成项，参考 UniXNU-zeta 的 `rewrite-zeta-userland.py` 与 IOS-LISA 的 `rewrite-userland.sh`。
- 首次启动可先只带 kernel + ramdisk，确认内核初始化与日志输出，再补 root。
