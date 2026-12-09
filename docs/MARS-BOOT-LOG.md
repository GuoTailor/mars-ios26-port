# mars 实机启动日志与结论（2026-12-09）

本文件记录 Xiaomi 11 Pro（mars，SM8350）上把 star 内核送进 RAM 的实机过程与
关键结论。所有操作只用 `fastboot boot`，未刷写任何分区。

## 1. ABL 只执行 header v3 的 boot 镜像

- header v1 镜像（mkbootimg `--header_version 1`）：`fastboot boot` 返回 OKAY，
  但 ABL 不跳转，设备停在 fastboot（黑屏）。
- v1 镜像在多次尝试后可能返回 `Failed to load/authenticate boot image: Load Error`。
- header v3 镜像：ABL 正常跳转（设备从 fastboot 消失，U-Boot 在屏幕上出现）。
- 结论：mars 的 MIUI14/Android13 ABL 只执行 v3 镜像。打包必须用
  `--header_version 3`；kernel 是未压缩的 U-Boot 镜像（u-boot.bin 原样）。

## 2. ABL 的 Load Error 与 slot 状态

- 连续多次 `fastboot boot` 失败后 ABL 会间歇性返回 `Load Error`，与镜像无关；
  `fastboot reboot bootloader` 重置 ABL 后恢复。
- 多次失败可能把 **两个 slot 都标成 `unbootable: yes`**，Android 无法启动。
  用 `fastboot set_active b` 可恢复（只写 slot 元数据，不擦数据）。
- `fastboot getvar` 的 product：ABL 为 `mars`，U-Boot 为 `xiaomi-mars`，
  可用来判断当前是谁在服务 fastboot。

## 3. U-Boot（hakios-uefi, v2026.07）在 mars 上的现状

- 已确认可显示屏幕（U-Boot 菜单/日志可见），video/framebuffer `0xEA600000` 正常。
- 音量键不可用：`button_gpio gpio-keys: pinctrl_select_state_full ... err=-19`，
  菜单无法用按键操作；只能长按电源复位。
- **串口 ACM gadget 可用**（`18d1:4ee0 MI_00`，Windows 自动装 usbser，COMx），
  可在菜单选择 “Enable serial console gadget” 后拿到 `=>` 控制台；但一旦再
  `run fastboot`，`g_dnl_register` 失败（-22），ACM 端口随后不可打开。
- fastboot gadget 自报 `18d1:4ee0`；为复用 Windows 已绑定的 ABL 驱动，可把
  `CONFIG_USB_GADGET_PRODUCT_NUM` 改成 `0xd00d`（与 ABL 相同），
  `fastboot` 即可与 U-Boot 通信。
- **稳定性**：U-Boot fastboot 一个会话里跑若干条命令后会挂死（getvar 不再响应），
  需要复位。1 MB 级别的 `fastboot stage` 可成功；12 MB 单次 stage 会挂。
- `fastboot_addr_r` 由板级代码在运行期设为 `0x352400000`（env 里的值被覆盖），
  `stage` 的数据确实落在这里（CRC32 与主机一致）。`fastboot -l` 用该值。
- UFS 探测失败：`dev_iommu_enable: Failed to find IOMMU device for 'ufshc@1d84000'`，
  U-Boot 的 mars DTS 有 `iommus` 但 SMMU 驱动未就绪。把 iommu-uclass 的失败
  改为警告后行为未最终验证（FastBoot 起不来的原因未定，可能与此无关）。

## 4. ABL 传给 U-Boot 的 ramdisk 不是我们的

- `hakios info` 显示 ABL 的 initrd：`14207536 bytes at 0xaf272000`。
  这是从 UFS 加载的 stock vendor_ramdisk，不是 boot.img 里的 HKUB。
- 对 bank0（0x80000000-0xb7500000）逐 4 KiB 扫描未找到 `HKUB`/`XNUP` 魔数，
  即 v3 的 `fastboot boot` 没有把 boot.img 的 ramdisk 放进 /chosen 可达的内存。
- 结论：`hakios load`（默认读 ABL ramdisk）在 mars 上不可用。

## 5. 已验证可用的传输路径

- `fastboot stage` 4.6 MB 的 `gzip(HKUB)` 到 U-Boot（`fastboot_addr_r`）成功。
- `fastboot oem 'run:unzip 0x352400000 0xb0000000'` 成功：
  `Uncompressed size: 163840 = 0x28000`（loader-only HKUB）。
- `fastboot oem 'run:hakios load 0xb0000000'` 成功：
  `loader of 156160 bytes at 0x36ed50000`。
- `fastboot oem 'run:hakios boot'` 后 USB 消失 —— bootefi 启动了 loader。
- **已知限制**（hackios-uefi 文档）：经 U-Boot 自己的 fastboot 交接到 loader 时，
  loader 的 USB 不会枚举。loader-only 容器没有 payload，loader 找不到内核，
  随后设备不可达。

## 6. 内嵌容器方案：放弃

- v3 镜像的 kernel = `u-boot.bin` + 4 KiB 对齐 + `mars.hkub` 的尝试没有成功：
  ABL 不把 boot.img 的 ramdisk/尾部放进 `hakios` 能安全扫描的内存。
- `scan_embedded` 读取保留区（bank1、carve-out）会触发 U-Boot 同步中止
  （`esr 0x96000010`，XPU 保护），设备卡死。该扫描已禁用。
- 结论：只走 **U-Boot fastboot 手动链**（第 5 节），bootcmd 直接
  `run hakios_fastboot`，不再做任何 RAM 扫描。

## 7. 2026-12-09 夜：star 内核在 mars 上跑到用户态

关键进展与结论：

1. **payload 里的内核确认是 star 的**（含 `StarDisk: published`、
   `annibale_ufs` 等字符串），`kernel.ver=2.1.13-hakios-darwin22.5` 是
   打包工具从本地 hackios 树读出的过期元数据，不代表内核版本。
2. **loader 必须用 `hakios-xnu-kernel` 的 `prebuilt/loader.efi`**，
   不能用 `hackios-mars/xnuloader/loader.efi`（后者是 iOS 16 的菜单/等主机
   loader）。改动与构建见 `docs/MARS-LOADER-PATCHES.md`。
3. **loader 需要 mars 板级**：`platform_mars`（fb `0xEA600000`、GIC
   `0x17A00000`/`0x17A60000`、8 核、`core-shift=8`、PSCI=SMC）。
   没有它，`PLAT` 落到 QEMU virt，boot args 与设备树参数错误。
4. **low-DMA 必须避开 XPU 保护区**：EFI 分配器给的 `0xe2600000` 一访问就
   外部中止；改到 bank0（`<=0xB7000000`），并在跳转前的全内存图
   `clean_dcache` 中跳过该区间。
5. **每次测试用全新 U-Boot 会话**：复用会话会让 EFI 内存图碎片化，
   窗口可能被选到 `0xe0000000`（160 MB，含保护区 `0xe8000000`），
   内核早期中止。冷启动 Android → bootloader → `fastboot boot` 最稳。
6. **checkpoint 调试可用**：payload 带 `checkpoint=N` 时内核在指定点停住，
   返回 loader 打印日志环。mars 上已通过 10、19、21、107、111、115。
7. **完整启动结果**（无 checkpoint，`cpus=1`）：
   - `genericARM: platform "V54AP"`、`genericARMCPU: cpu 0 registered`；
   - `MiniIOMobileFramebuffer`：面板 1440×3200，显示 1125×2436；
   - `IOAcceleratorES` 发布 `AnnibaleMetal`/`sgx`（GPU stub）；
   - `MiniAppleARMBacklight` 亮度表注册；
   - `BSD root: md0`；
   - `StarDisk: published 'disk0' on star / SM8350`（2.5 TB UFS）；
     `AppleAPFSContainer 'disk1'`；卷 `disk1s1`(System)、`disk1s2`(Data)、
     `disk1s3`(Preboot)；
   - `/sbin/launchd`（md0 里的 hello，cputype arm64）加载、进入用户态；
   - launchd 退出触发 `GenericARMPE::haltRestart(7)`（`kPEPanicBegin`），
     按设计返回 loader，完整内核日志得以打印。

## 8. 镜像与产物（本机，不提交）

- `out/mars-boot-v4i.img`：当前使用的 v3 启动镜像（kernel=u-boot.bin，
  bootcmd 直接进 fastboot，ramdisk 4 KiB 零）。
- `out/marsN.hkub(.gz)`：N=3..17，不同 loader/payload/checkpoint 组合；
  当前有效组合是 `mars17`（无 checkpoint）与 `mars16`（checkpoint 115）。
- U-Boot 构建：`/root/star26/hackios-mars/u-boot/build-mars/`，改动在
  `board/qualcomm/hakios-mars.env`（`bootcmd=run hakios_fastboot`）与
  `cmd/hakios.c`（`scan_embedded` 禁用）。
- loader 构建树：`/root/star26/hxu`（`hakios-xnu-kernel` 的副本 + mars 板级
  + `patches/mars-loader/`）。
