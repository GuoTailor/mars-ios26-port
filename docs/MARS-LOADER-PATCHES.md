# mars 用 loader 的构建与改动

star 内核在 mars 上的引导链是：

```
ABL -> U-Boot (hakios-uefi, v3 boot.img) -> U-Boot fastboot
     -> stage(HKUB.gz) -> unzip -> hakios load -> hakios boot
     -> loader.efi (hakios-xnu-kernel) -> star 内核 -> 用户态
```

loader.efi 取自 `hakios-xnu-kernel`（`arch/arm64/boot/`），需要为 mars 增加板级
数据并做几处启动期修补。改动与文件都在本目录：

| 文件 | 作用 |
|---|---|
| `board.dts` | mars 板级：`loader { fb_base = <0xEA600000>; }` |
| `soc.dtsi` | SM8350 平台参数：GIC `0x17A00000`/`0x17A60000`、io 窗口、8 核、`core-shift=8`、`small-cores=0x0f`、PSCI=SMC |
| `loader-mars.patch` | 对 `arch/arm64/boot/{loader.c,src/*.c}` 的修补 |

## 1. 放置

```sh
cp patches/mars-loader/board.dts  <hakios-xnu-kernel>/arch/arm64/boot/dts/mars/board.dts
cp patches/mars-loader/soc.dtsi   <hakios-xnu-kernel>/arch/arm64/boot/dts/mars/soc.dtsi
cd <hakios-xnu-kernel>
git apply <repo>/patches/mars-loader/loader-mars.patch
```

## 2. 编译

Ubuntu 22.04 的 clang-14 在链接前会报 `error: fixup value out of range`，
必须用 clang-15：

```sh
LOADER_CC=clang-15 LOADER_LINK=lld-link-15 \
LOADER_IDENTITY=$PWD/arch/arm64/boot/identity-d94ap.h \
bash arch/arm64/boot/build.sh
```

当前基线使用 `identity-d94ap.h`（iPhone 16 Pro Max / `iPhone17,2` / `D94AP`，屏幕 1320×2868@3，
`island-notch-location=144`；配合 `CAEnableMedina=false` 偏好绕过 SIL，不再改 QuartzCore 缓存）；
`loader.efi` 98,304 B（md5 `c8e48a9e766bfbcfb01b3a4209ca3bb3`），打包为 102,400 B 的 HKUB 容器，
gzip 后为 `out/mars38.hkub.gz`（46,802 B，md5 `4de57ac7990899edc04fd1fcb966c73a`）；
旧 `identity-v59ap.h` / `out/mars37.hkub.gz` 保留回退。

## 3. 修补内容

1. **exception.c**：异常时不再 `reset_system`，停在屏幕上（带 `wdt_pet()`）。
   mars 上要拍照取证，复位会丢屏。
2. **watchdog.c**：`platform_mars` 不武装 Haven watchdog（`wdt_arm` 直接返回）。
   否则 30 秒无 pet 就复位，日志留不住。
3. **window.c**：low-DMA 分配上限从 `0xFFFFFFFF` 改为 `0xB7000000`。
   EFI 分配器原先给的 `0xe2600000` 落在 mars XPU 保护区内，访问即外部中止。
4. **run.c**：
   - 跳转前 `BS->stall(10000000)`（10 秒），给拍照留窗口；
   - 跳转前全内存图 `clean_dcache` 跳过 low-DMA 区间（同上，保护区）。
5. **return.c**：`reboot()` 在 `reset_system` 之后补
   `psci_call(0x84000009 /* PSCI_SYSTEM_RESET */)`，U-Boot 的 EFI 复位
   不一定真的复位。
6. **loader.c**：内核返回后不再立即 `reboot()`，改为打印日志并保持 30 秒
   （`== holding here 30 s, then reset ==`）。
7. **usb.c / commands.c**：fastboot download/upload 传输增加 `usb_data_timeout = 20` 秒；
   等待超时（以及有内核运行时的 3 秒超时）调用 `USB->abort_xfer(endpoint)` 并清 `usb_rx_queued`，
   防止主机脚本中途被终止后端点永久占用、loader USB 不可用。

## 4. 载荷与容器

```sh
python3 <hakios-xnu-kernel>/arch/arm64/boot/mkpayload.py -o payload.bin \
  kernel=<star>/mach.release.bcm2837 \
  ramdisk=prebuilt/userland/hello \
  --cmdline "cpus=1 fb_dcs=0 fb_dim=0 fb_flip=0 -v" [--checkpoint N] [--physbase HEX]

python3 <hackios-mars>/tools/mkubootimg.py -d mars \
  -l loader.efi -p payload.bin -c out/marsN.hkub
gzip -9 -c out/marsN.hkub > out/marsN.hkub.gz
```

设备侧（U-Boot fastboot）：

```
fastboot stage out/marsN.hkub.gz
fastboot oem 'run:unzip 0x352400000 0xb0000000'
fastboot oem 'run:hakios load 0xb0000000'
fastboot oem 'run:hakios boot'
```

## 5. checkpoint 调试

payload 里的 `checkpoint` 条目让内核在指定编号处停住并返回 loader，
loader 打印内核日志环。`--checkpoint 0`（缺省）表示不拦。

2026-12-09 在 mars 上实测通过的编号：10、19、21、107、111、115。
115 是最后一个（`load_init_program` 之后）；之后内核进入用户态，
launchd 退出时 panic（`GenericARMPE::haltRestart(7)` = `kPEPanicBegin`），
按设计返回 loader 打印日志。

## 6. 已知限制

- U-Boot fastboot 一个会话只能承受少量命令，`stage` 成功后要立即
  `unzip/load/boot`；失败就复位重来。
- U-Boot 的 EFI 内存图会随会话复用而碎片化。窗口可能被选到带 XPU 保护区的
  低地址（例如 `0xe0000000`，其中 `0xe8000000` 受保护），内核早期就会中止。
  **每次测试都要从 Android 冷启动到 bootloader 再 `fastboot boot`**，
  不要在同一个 U-Boot 会话里反复跑。
- `--physbase` 强制窗口在当前 U-Boot 上申请 7.75 GB 连续内存会失败
  （`EFI_OUT_OF_RESOURCES`），暂不使用。
