# iOS 26 用户态进入路线（mars，2026-12-09）

## 已具备的能力

- star XNU 12377 内核在 mars 上启动到用户态（见 `docs/MARS-BOOT-LOG.md` 第 7 节）。
- loader（`hakios-xnu-kernel`）带 mars 板级，USB 通道可用：
  - U-Boot 在 `bootefi` 前 `g_dnl_unregister()`，把控制器交给 loader；
  - loader 自己的 fastboot 协议在 Windows 上直接可见（`fastboot devices` → `xnuloader`）；
  - `fastboot oem ramdisk` + `fastboot stage <img>` 把大镜像传到 RAM 的 resident 区
    （`win_base + 0x08000000`），`fastboot oem ramdisk crc` 校验；
  - 实测 64 MiB 上传 1.6 s（约 40 MB/s），CRC 与主机一致；
  - `fastboot oem log` + `fastboot get_staged FILE` 取回 loader/内核日志；
  - `fastboot oem run` 用 resident 镜像启动内核。
- resident 区上限：`win_size - 0x08000000 - 0x30000000`，窗口最大 7.75 GB，
  即可用约 **6.9 GB**。内核 bootstrap 页表按 8 GB 设计，不能超过。

## star 的原始 root 模型（`bsd/dev/star/star_switch_root.c`）

1. 内核先以 RAM 镜像（md0，mockfs）为根启动；镜像里是 init/hello，
   mockfs 把它当作 `/sbin/launchd`。
2. 该 init 挂载真正的 iOS root 卷（`/dev/disk1s1`，即 UFS 上的 `darwin`
   分区），准备 `/private/preboot` 等 bind mount。
3. init 调 `sysctlbyname("kern.annibale_switch_root", ...)`，内核
   `vfs_switch_root()` 切到 APFS 卷。

star 自己的 root 在手机的 `darwin` 分区上（他们的镜像写进去的）。
本项目约束是**只 `fastboot boot`、不写任何分区**，所以不能走这条。

## 两条可选路线

### A. 全 RAM：APFS root 上传到 md1，自建 stage-0 init 切根（推荐）

- 把 iOS 26 的 System 卷做成 APFS 镜像（裁剪到 ≤6 GB），经 loader USB
  上传到 resident 区，作为第二 RAM 盘（md1）挂载。
- 自建 stage-0 init（运行在 md0 上）负责：
  - 挂载 md1 上的 APFS 容器（只读）；
  - 建 `/private/preboot` 等目录与 bind mount；
  - 调 `kern.annibale_switch_root` 切根；
  - exec 真正的 launchd。
- 需要的工作：
  1. 从 IPSW 的 OS dmg 提取 System 卷（`7zz` 已可用，卷名
     `LuckF23F84.V54OS`，约 9 GB，需要裁剪）；
  2. 用 `hackios-mars/tools/apfs/mkapfs.py` 在 Linux 上生成 APFS 镜像
     （或改写 IOS-LISA `build-lisa-root.py` 的包装逻辑，它是纯 Python）；
  3. 用 iOS 26 SDK 编译 stage-0 init（arm64e），或改造
     `hackios-mars/userland/src/init.c`；
  4. 上传 → `oem run` → 迭代。
- 风险：iOS 26 的 dyld shared cache 很大（约 2 GB），加上框架/字体，
  裁剪后能否压进 6.9 GB 需要实测；APFS 镜像的 sealed/system 卷校验可能
  需要 star 内核的 patch（他们已处理）。

### B. UFS 上的 `darwin` 分区（star 原方案，需要写存储）

- 在 mars 的 UFS 上新建一个 GPT 分区并写入 root 镜像；内核用
  `rdfile=darwin:...` 读它。
- 与当前约束（不写分区、保留 Lineage recovery）冲突，**未采用**；
  除非明确放开该约束。

## 下一步（按顺序）

1. 提取 OS dmg 的 System 卷文件清单与大小，做裁剪预算
   （`7zz l` / `7zz x`，输出到 `E:\ios2mi\ios26-root\`）。
2. 试跑 `IOS-LISA/lisa-tools/ios26/lisa/build-lisa-root.py` 的包装逻辑
   （纯 Python）看能否直接产出可挂载的 APFS 镜像。
3. 用 `mkapfs.py` 生成最小可挂载 APFS（先放几个文件），
   经 loader 上传后用 `oem run` 验证内核对 md1 APFS 的挂载。
4. 再逐步加入 launchd/backboardd/SpringBoard 与 dyld cache。

## 复现今晚的 loader USB 环境

```sh
# U-Boot: v4j（gadget 在 bootefi 前释放）
fastboot boot out/mars-boot-v4j.img
fastboot stage out/mars18.hkub.gz
fastboot oem 'run:unzip 0x352400000 0xb0000000'
fastboot oem 'run:hakios load 0xb0000000'
fastboot oem 'run:hakios boot'
# 之后 fastboot devices 应显示 xnuloader
fastboot oem ramdisk
fastboot stage big-root.img
fastboot oem ramdisk crc     # 与主机 CRC 对比
fastboot oem run             # 用 resident 镜像启动
fastboot oem log && fastboot get_staged log.txt
```
