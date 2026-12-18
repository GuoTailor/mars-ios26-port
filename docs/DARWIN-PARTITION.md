# darwin 分区与 iOS 26 root 写入（2026-12-10）

## 1. 分区表操作（已执行）

mars 的 UFS LUN 0（`/dev/block/sda`）逻辑扇区 4096 B，GPT 使用 4 KiB LBA。
原表 64 项，最后一项 `userdata`（entry 33）占满余下空间，**无空闲空间**；
`userdata` 为 f2fs，不能在线缩小。经用户确认清空 `/data` 后：

| 分区 | LBA（4 KiB） | 大小 |
|---|---|---|
| `userdata`（sda34） | 2,785,280 .. 55,552,767 | 202 GiB |
| `darwin`（sda35，新增） | 55,552,768 .. 61,844,223 | 24 GiB |

- 新 GPT 由本机脚本重建（复制 userdata 项作为 darwin 项，type GUID 保持
  `1b81e7e6-f50d-419b-a739-2aeef8da3335`，unique GUID 新生成），
  主/备 GPT 的 header CRC 与 entry CRC 全部重算并回读校验；
- 原 GPT 备份：`E:\ios2mi\mars-gpt\gptp-orig.bin`、`gptb-orig.bin`；
- Android 侧用 `fastboot format:f2fs userdata` + `fastboot erase metadata`
  重建了 201 GiB 的新 `/data`（首次开机重新加密）。

## 2. iOS 26 OS 卷写入 darwin

- 镜像：IPSW `094-54256-108.dmg.aea` 解密后的 `094-54256-108.dmg`
  （9,565,110,272 B，APFS 容器，`NXSB` 在偏移 32）；
- 写入：`adb push` 到 `/sdcard/os-apfs.img`，`su -c dd bs=4M conv=fsync`
  写入 `/dev/block/by-name/darwin`（529 MB/s，17 s）；
- 校验：darwin 前 9122 MiB 的 md5 = 镜像 md5 = `948e07c1...`。

## 3. 启动验证

payload cmdline：`ufs=2 rootdev=disk1s1 cpus=1 fb_dcs=0 fb_dim=0 fb_flip=0 -v`
（无 ramdisk，避免 loader 自动追加 `rd=md0` 盖过 rootdev）。

结果：内核启动、`platform "V54AP"`、framebuffer/GPU stub/backlight 正常，
进入等待根设备：

```
Waiting on <dict ... BSD Name ... disk1s1 ...>
Still waiting for root device
GenericARMPE::haltRestart(7)
```

## 4. 阻塞点：U-Boot 的 UFS 驱动不可用

loader 的块服务依赖 UEFI Block I/O；U-Boot 的 UFS 驱动在 mars 上 probe 失败：

```
qcom-ufshcd ufshc@1d84000: uclass_get_device_by_ofnode failed: -19
qcom-ufshcd ufshc@1d84000: failed to initialize clocks, err:-19   (改 DTS 后已解决)
qcom-qmp-ufs phy@1d87000: phy initialization timed-out
qcom-ufs: PHY: Failed to power on phy@1d87000: -110
```

已做的 U-Boot DTS/DTS 修正（`devices/mars/u-boot/files/dts/.../sm8350-xiaomi-mars.dts`）：

1. `&ufs_mem_hc` 删除 `iommus`（U-Boot 无 SMMU 绑定）；
2. `&ufs_mem_hc` 的 clocks 去掉 RPMH `ref_clk`，加本地 fixed-clock
   `ufs_cxo`（19.2 MHz）占位；
3. `&ufs_mem_phy` 改为 `qcom,sm8250-qmp-ufs-phy`（U-Boot 无 sm8350 PHY
   条目），clocks 只留 `ref`（fixed）+ `ref_aux`（GCC）。

时钟错误已消失，现在卡在 PHY 初始化超时（-110），疑似 sm8250 PHY 表与
sm8350 PHY 不匹配，或缺少 `GCC_UFS_1_CLKREF_EN` 门控/供电。

## 5. 下一步选项

- **A. 继续 U-Boot UFS**：按 Linux `gcc-sm8350.c` / `phy-qcom-qmp-ufs`
  补 sm8350 的 CLKREF 门控与 PHY 序列表（工程量中等，收益：U-Boot 下
  块设备可用，loader 块服务直接工作，APFS root 可挂）。
- **B. 内核原生 UFS**：给 loader 的 `platform { ufs = <0x1d84000> }` 填上，
  用 `ufs_native=1`；但 star 的 devfs 分区表仍来自 loader 块服务，
  需要再实现"loader 通过控制器自读 GPT"或内核侧自读 GPT（工作量大）。
- **C. UEFI（Mu-Silicium）移植 mars**：Mu-Silicium 仓库无 mars 平台，
  需要新增设备包（最大工程，但长期最稳）。

当前保持：`fastboot boot` 不变；darwin 分区可随时重写；Android 正常。

## 6. 2026-12-10 突破：RAM 常驻 APFS root 挂载成功

成功案例（hackios-mars 的 iOS16）在 mars 上并不依赖 UFS：系统镜像经 loader
自己的 USB 通道上传到 resident 区，作为 RAM 根盘启动。本 loader 支持同一机制：

- `fastboot oem ramdisk` + `fastboot stage <apfs.img>` 把镜像放进
  `win_base + 0x08000000`（实测 64 MiB 上传 1.6 s，CRC 与主机一致）；
- payload 带 `rdres=<size>`（hex），内核侧 resident 镜像成为 `/dev/md0`
  （payload 自带 ramdisk 时为 md1）；
- cmdline `rootdev=md0`（loader 会自动补 `rd=md0`）。

实测（4 MiB 测试 APFS，mkapfs.py 生成）：

```
resident ramdisk at pa fc000000 size 400000
BSD root: md0, major 1, minor 0
star: milestone root-mounted
STOPPED AT CHECKPOINT 112
```

即星内核的 APFS 驱动成功从 RAM 镜像挂载根卷。上传的镜像断电失效，
每次冷启动需重传（主机脚本自动完成）；持久化仍以 darwin 分区为目标，
需要先修好 U-Boot UFS。

剩余工作量：把 iOS26 root 裁到 ≤6.9 GB（resident 上限 =
`win_size - 0x08000000 - 0x30000000`）。OS 卷 System 目录 11.5 GB、
SystemOS 的 dyld 共享缓存 6.27 GB，必须裁剪子缓存与资源。

## 7. iOS26 真实用户态首次 exec（2026-12-10 08:00）

4.72 GB 裁剪 root（mkapfs -z，11.7 万文件，11743 个 decmpfs 压缩文件）经
loader USB 两段上传（3.75 GiB + 664 MiB，42 MB/s），18 个 256 MiB 块 CRC
全部与主机一致。`oem run` 后内核日志：

```
resident ramdisk at pa fc000000 size 119858000
BSD root: md0
star: milestone root-mounted
star: milestone launchd
EXECDBG: loading /sbin/launchd cputype 100000c subtype 80000002 ...
star_ex97: launchd[1] ip_cs_flags=0x22000001
pac_emu: software PAuth active ...
PANIC ... initproc failed to start -- ... failed to reserve stdin descriptor: /dev/null: 2
```

原因：裁剪时排除了根目录 `/dev`，devfs 无挂载点，`/dev/null` 不存在。
已补空 `/dev`、`/tmp`、`/private/var/{tmp,run,log}` 并重建镜像（4,723,142,656 B）。

远程迭代方式（无需按键/拍照）：
- 内核 panic/返回后 loader 自动起 USB 服务（xnuloader），
  `fastboot oem log` + `fastboot get_staged` 取日志；
- 需要重来时 `fastboot reboot`（loader 的 PSCI 兜底）回 Android，
  `adb reboot bootloader` 后重新 `fastboot boot out/mars-boot-v4m.img`。

未来 UFS 持久化路线（文章记录，未实施）：UniXNU 的 XNU 原生 UFS
（`CONFIG_XNU_NATIVE_UFS`、`native-ufs-root=1`、驱动自读 GPT 与 SMMU
takeover），可作为绕开 U-Boot UFS 的正式方案。

## 8. launchd 全量启动 & restore 模式（2026-12-10 08:10）

修正 `/dev` 后重传 root2（4.72 GB，18 块 CRC 全一致），`oem run`：

- `BSD root: md0`、`milestone root-mounted/launchd`；
- `EXECDBG: loading /sbin/launchd cputype 100000c subtype 80000002`；
- launchd 3102.120.13 完整启动：libignition、XPC、boot tasks、
  `notifyd`、`cfprefsd`、`UserEventAgent`、**SpringBoard** 都起来了；
- 但日志出现 `Restore environment starting.`，随后各进程被 SIGTERM
  （xpcproxy xstat 15）、系统 `kIOMessageSystemWillRestart`、
  `GenericARMPE::haltRestart(1)` 重启。

原因：loader 在 `rd_size != 0` 时自动追加 `rd=md0`；iOS 26 的 launchd
把含 `rd=md0` 的 boot-args 当作 restore 环境，走完恢复流程后重启。

修法（已实现，loader `mars25`）：`run.c` 的 `own_root` 判定同时接受
`rootdev=`，即有 `rootdev=md0` 时不再自动追加 `rd=md0`：

```
own_root |= (starts_with(c, "rd=") || starts_with(c, "rootdev=")) && ...
```

内核仍用 rootdev=md0 挂根（`bsd_rooted_ramdisk()` 对 rootdev=md0 也成立），
而 launchd 的 boot-args 里不再有 `rd=md0`，不再进入 restore。

注意：空 token `rd=` 不可行——内核把 rd 的值当作根设备名，会
`Still waiting for root device`。

## 9. 非 restore 启动推进到 tzinit（2026-12-10 08:25）

mars25 loader（rootdev 时不再补 rd=md0）+ root2 上传后：

- 无 `Restore environment`；
- launchd boot tasks 大幅推进：fsck、mount-phase-1/2、data-protection、
  detect-installed-roots、select/commit-boot-mode、init-with-data-volume、
  fixup-mobile-tmp、MSUEarlyBootTask、MobileAssetEarlyBootTask、fips、
  keybagd、usermanagerd、dirs_cleaner、xpcroleaccountd、
  init_featureflags、auearlyboot、tzinit；
- 随后 `tzinit[18] exited ... (signal 0, exit status 2)` → kernel panic。

原因：裁剪排除了 `/usr/share`，`tzinit` 找不到 `/usr/share/zoneinfo`，
退出码 2。修复：把 `usr/share/zoneinfo` 加回树并重建镜像（root3）。

远程迭代要点（用户不在时）：
- loader 会话内可用 `fastboot stage`（≤4 GiB/次）+ `oem ramdisk append`
  分段换镜像，无需 U-Boot 重启；
- 内核 panic 会 `haltRestart` 返回 loader，USB 服务自动恢复；
- 只有换 loader/U-Boot 才需要一次 `fastboot reboot` → `adb reboot bootloader`
  → `fastboot boot out/mars-boot-v4m.img`。

## 10. tzinit 与关键进程 panic（2026-12-10 08:35）

补回 `usr/share/zoneinfo` 后 tzinit 能跑，但仍失败：

```
tzinit: Cannot parse version string .1.0, results.size() = 0: No such file or directory
tzinit: Unable to locate data; resetting to system partition
tzinit: Last resort force_system_dataset() failed
PANIC ... tzinit[18] exited ... (signal 0, exit status 2)
```

tzinit 需要 APFS 卷组（System+Data 数据集）才能定位/更新时区数据；
我们的单卷只读 RAM root 不具备。XNU 对关键进程（launchd 的 boot task）
非零退出会 `proc_handle_critical_exit` → panic（`bsd/kern/kern_exit.c`
1955-2025），tzinit 在关键名单里。

Bring-up 对策：用 `/usr/libexec/tzinit` = hello stub（arm64、退出 0）
替换真 tzinit，跳过时区初始化；后续再实现真正的卷组/数据集。

同类风险：其他 boot task 若进关键名单且失败也会 panic，用同样方式
逐个 stub 或补齐依赖。

## 11. 平台二进制要求与 ldid 签名（2026-12-10 08:40）

用未签名 hello 替换 tzinit 后，launchd 直接 userspace panic：

```
boot task is not a platform binary (tzinit, /usr/libexec/tzinit)
```

star 内核的 MiniMAC/AMFI 替身（`bsd/kern/kern_minimac.c`）规则：
只有带 ad-hoc 签名的二进制才被标为 `CS_PLATFORM_BINARY`（真机靠 trust
cache，这里靠 CS_ADHOC）。未签名程序不算平台二进制，launchd 对关键
boot task 严格检查。

对策：用 ldid 对 stub 做 ad-hoc 签名：

```sh
ldid -S /tmp/hello-signed      # Procursus ldid v2.1.5 linux x86_64
cp /tmp/hello-signed tree/usr/libexec/tzinit
```

然后重建 APFS 镜像。后续任何自建 stub（backboardd 等）都要先 ldid -S。

## 12. launchd 校验签名标识（2026-12-10 08:55）

用真实平台二进制 `/bin/df` 替换 tzinit 后，平台检查通过（df 是 arm64e、
带平台标志），但 launchd 进一步校验 **签名标识**：

```
code signing identity mismatch for a boot-task (tzinit, /usr/libexec/tzinit)
observed=com.apple.df expected=com.apple.tzinit
```

即关键 boot task 要求 CodeDirectory 的 identifier 与任务名一致。
ldid 支持 `-I<identifier>` 指定：对 df 副本重新 ad-hoc 签名并设标识：

```sh
ldid -S -Icom.apple.tzinit /tmp/tzinit-df
```

（早先对 hello 直接 `ldid -S` 仍被判非平台二进制：hello 是 arm64、
非 PIE（flags 1），未进入平台路径；stub 应选 arm64e 系统二进制。）

补充：ldid 2.1.5-procursus7 默认**不设 CS_ADHOC**（CodeDirectory flags=0），
必须显式 `-Cadhoc`：

```sh
ldid -Cadhoc -S -Icom.apple.tzinit /tmp/tzinit-df
# flags=0x2 (CS_ADHOC), identifier=com.apple.tzinit
```

只有 flags 含 CS_ADHOC 才会被 MiniMAC 标为 CS_PLATFORM_BINARY。

## 13. launchd_cache_loader 与 SpringBoard 首跑（2026-12-10 09:15）

tzinit 换成 `ldid -Cadhoc -S -Icom.apple.tzinit` 签过的 `/bin/df` 后（root8），
该 boot task 通过，launchd 的 boot tasks 一路执行到：

```
com.apple.xpc.launchd ... (launchd_cache_loader) <Notice>: Doing boot task
IOSvcDict: match IOProviderClass=AppleMobileFileIntegrity
PANIC caller ...: launchd_cache_loader[23] exited -- exit reason namespace 7 subcode 0x1 description: Unable to find AMFI
```

launchd_cache_loader 先校验 `/System/Library/xpc/launchd.plist`（.sig），再查
AMFI 的 IOKit 服务（IOServiceOpen type 0 / method 6 trust cdhash）。本内核只有
MiniMAC 的 MAC policy，没有 AppleMobileFileIntegrity IOKit 服务。

对策（LISA/Sweet 已验证）：boot-arg `launchd_unsecure_cache=1`（**数字**，
loader 用 strtoul 解析；写路径等于 0，无效）。payload-ios26f：

```
python3 hxu/arch/arm64/boot/mkpayload.py -o payload-ios26f.bin \
  kernel=/root/star26/mars-kernel/mach.release.bcm2837 --usb --rdres 0x11984f000 \
  --cmdline "rootdev=md0 launchd_unsecure_cache=1 cpus=1 fb_dcs=0 fb_dim=0 fb_flip=0 -v"
```

结果：boot tasks 全部通过，进入用户会话（user/501）：

- backboardd 启动（pid 61，存活到 logout）；
- SpringBoard exec（pid 27/104/105/107），每次 SIGTRAP：
  `StarTrapLog: brk tid 217 pc 0x1bb32a654 label 0x0`（同一 pc）；
- 第 5 次崩溃后 launchd `logout`，SIGTERM 会话内进程，
  `GenericARMPE::haltRestart(1)` 重启。

pc 分析：dyld shared cache 已滑移。用镜像表反查，`0x1bb32a654` 在
slide=0x171d0000 时落在 FrontBoardServices `__TEXT+0x8f654`；该处是一个
通用 assert 出口（`brk #0; brk #1`，函数尾），不是断言调用点本身：

```
848: pacibsp; sub sp,sp,#0x80; ...  (x19/x20 来自调用者)
8dc: adrp x3, "failure in %{public}@ of <%{public}@:%p> ..."
8f8: bl ...; 900: brk #0; 904: brk #1
```

需要调用者 LR 才能定位真实断言。为此给 CI 加诊断补丁
`patches/ci-traplog-lr.patch`：`StarTrapLog` 增加 `lr`、`x19`、`x20`。
重建内核后用 LR 在 dyld cache 里符号化。注意 backboardd 没有打开
IOMobileFramebuffer（只有 thermalmonitord 打开），显示链路仍未打通。

## 14. 用户态继续：SpringBoard 崩溃定位（2026-12-10 11:40）

- root9 = root8 + `/var -> private/var` 符号链接、`/private/var/containers/`
  （Bundle/Data/System/Shared/SystemGroup/Temp）、`/private/var/keybags/persona.kb`
  （hxu root26-darwin.sh 的空 manifest：UsePersonaManifestVersion 1 /
  UsePersonaGenerationID 1 / UserPersonaDictionary {}，binary plist）。
- run11/12/14 稳定到达 user/501，但 runningboardd 的 xpcproxy 只在
  SOURCE_ATTACH 后卡住、从不 EXECDBG 加载/usr/libexec/runningboardd；SpringBoard
  和 backboardd 会 exec（backboardd 未打开 IOMobileFramebuffer，只有
  thermalmonitord 打开过）。root9 的 persona/containers 没有解除该卡点。
- SpringBoard 每次崩在同一点：FBS assert 出口 `brk #0`。run14：
  `pc 0x1be01a654`（slide 0x19ec0000 → FrontBoardServices+0x8f654），
  caller 0x8f148，c2 SpringBoardHome+0x6a28c，c3/c4 落在
  IntelligentTrackingCore；但 c2/c3/c4 前面的指令不是 BL，说明 fp 链解出的
  “返回地址”不可直接当调用点用（或是 PAC/软件 PAuth 下的特殊帧）。
- 诊断内核插曲：v3 用 `COPYIN` 宏走 fp 链，编译结果把 `f == 0` 分支送到
  `copyin_kern(0)`，run13 在 boot 中 `_memcpy`/`far=0` 内核 data abort。
  v4 改为直接 `copyin()` + 显式 f==0/地址范围守卫，panic 消失。
- v5（CI 959e704）改为打印 fp 处 4 个 qword 与 caller-4 的指令字，
  验证设备实际栈帧/代码与 dyld cache 文件是否一致。
- 其它：`launchd_unsecure_cache=1` 确认生效；logd 仍 SIGTRAP（label 1，
  pc 0x101386f30 不在 logd 主二进制内，疑似 pac_emu/JIT 区域，待查）。
- APFS 驱动在 `apfs_vfsops.c:1231` 固定 `vfs_setflags(MNT_RDONLY|MNT_LOCAL)`，
  所以 `/private/var` 永远只读（Data 卷挂载成功但 EROFS），CrashReporter/
  launchd.log/containers 写入都失败。

## 15. SpringBoard 崩溃点定位：BSUIMappedImageCache（2026-12-10 12:40）

run15 用 v5 插桩（打印 fp 处 qword 与 caller-4 指令字）破案。关键：
设备代码与 dyld cache 文件字节一致（无 pac_patch，默认纯模拟），因此可用
"文件里同样存在该指令字"唯一确定 slide：

```
pc 0x1a5e66654  lr 0x1a5e66654  fp 0x16fdb6e10
q0 0x16fdb6e40  q1 0x1a5e66148  q2 0x16fdb7460  q3 0x1ee39e648
ins 0x94006f9f (= q1-4 处的 BL；文件同字节)  x19 0x1f4c543f8  x20 0x1011041c0
=> slide 0x1e14000（唯一）
```

在该 slide 下 pc 在 **BaseBoardUI+0xf654**（不是之前误判的
FrontBoardServices；之前按 0x8f654 算 slide 落进了另一个 brk 站点）。

调用链（run14 的合法帧在正确 slide 0x19fc8000 下）：

- BaseBoardUI+0xf0dc 是 **BSUIMappedImageCache 的 -initWithUniqueIdentifier:**
  （它经 objc_msgSend stub 被调用；该方法再经 braa stub 调到
  BaseBoardUI+0xf59c 的 fatal logger：os_log"failure in %{public}@ of
  <%{public}@:%p> (%{public}@:%i) : %{public}@"，然后 brk #0）；
- 调用者：SpringBoardFoundation+0x6e28c，传 **uniqueIdentifier="Persistent"**
  （run15 x19 指向共享缓存常量 CFString "Persistent"，其后紧邻 "Unlocked"）；
- 更深帧：libdispatch（block/callback）。

BaseBoardUI 该处的日志字符串群显示断言来自 **BSUIMappedImageCache.m**：

```
must have a registry : uniqueIdentifier='%@' cachesPath='%@' (provider=%@)
invalid cachesPath for BSUIMappedImageCache %@
BSUIMappedImageCache failed to get relative tmpDir from dirhelper for %@ :
    falling back to NSTemporaryDirectory=%@
```

结合 `/private/var` 被 APFS 驱动强制只读（MNT_RDONLY），最可能的是
cachesPath 无法创建/无效导致断言。下一步选项：
A. 预建可能的 cachesPath 目录（便宜但路径未知）；
B. 让 /private/var 可写（ramfs）：内核在 Data 挂载处替换为 ramfs，
   或启动时内核侧挂 ramfs；ramfs 在 config/MASTER 已启用。
C. 再插桩一版打印 fatal logger 的 varargs（sp+0x30 = fp-0x40），
   抓断言里的路径/对象。

## 16. /private/var 可写里程碑：ramfs 替换 Data 卷（2026-12-10 13:00）

选 B：让 `/private/var` 变成可写 ramfs，绕开 APFS 驱动强制 MNT_RDONLY。

- ramfs 驱动本已在树里（`bsd/miscfs/ramfs`），`ramfs_mount` 特判
  `f_mntonname == "/private/var"`：若 root_apfs 不是 ufs_darwin，允许
  ANNFS 加载失败（ENXIO），然后把 fstypename 伪装成 "apfs"。
- 做法：把 `/System/Library/Filesystems/apfs.fs/apfs_boot_util` 换成
  签过名的 stub（ldid `-Cadhoc -S -Icom.apple.apfs_boot_util`，ident/flags
  0x2 已用 ldid -d 核对），stub 执行
  `mount("ramfs","/private/var",0,0)` 并 mkdir/chmod/chown
  tmp(1777)、run、log、db、preferences、keybags(0700)、mobile(501)、
  containers/{Bundle,Data/System,Shared/SystemGroup,Temp} 等骨架。
- root10 重打包后 run16/17 结果：
  - MKB_INIT 的 CPROTECT flag 从 0x4005001 变 0x4001008，`/private/var`
    可写；EROFS/CPROTECT 报错全部消失，fixup-mobile-tmp 成功。
  - **BSUIMappedImageCache 的 SIGTRAP 消失** —— 之前 §15 的断言确实是
    cachesPath 不可写。
  - runningboardd 不再卡在 xpcproxy 的 SOURCE_ATTACH，能 EXECDBG 并 exec。
  - 新故障：SpringBoard 与 runningboardd 在启动后数秒 SIGABRT
    （`P28EXIT: xstat 6`），launchd 报 "rebooting due to critical process
    crashes: SpringBoard"/"runningboardd"，随后 haltRestart(1)。
- 抓不到 abort 原因：applog=1（run17）没有异常文本。原因是 launchd 只在
  job 设了 StandardOutPath/StandardErrorPath=/dev/null 时才打开 /dev/null；
  这两个 job 没设，内核的 `/dev/null -> /dev/console` 重写没有触发。
  内核侧 `user_abort_trace()` 只调 printf，而本内核把 printf 编空。
- 下一轮两路取证（2026-12-10 13:0x）：
  1. 内核 v7（commit 712f5ce，`patches/ci-abortlog.patch`）：
     user_abort_trace 改发一条 loader_log_line，含进程、共享缓存 slide、
     fp 链返回地址，上限 64 次。
  2. root11：在 launchd.plist 缓存里给
     com.apple.SpringBoard（UserName mobile）和 com.apple.runningboardd
     加 StandardOutPath/StandardErrorPath=/dev/null；cmdline 用
     applog=2，内核把这两次 /dev/null open 重写成 /dev/console，并给
     子进程注入 OS_ACTIVITY_DT_MODE / ACTIVITY_LOG_STDERR /
     CFLOG_FORCE_STDERR，uncaught NSException 的原因应直接上控制台。
- 注意：root11 的 launchd.plist 是二进制 plist 重新 plistlib.dump，
  原文件备份为 launchd.plist.orig-root10；launchd_unsecure_cache=1
  已跳过缓存校验。

## 17. SIGABRT 破案：libobjc-trampolines.dylib 缺失（2026-12-10 15:10）

run19（内核 v8 的 abort_with_payload 打点）拿到第一条真实原因：

```
abort_with_payload: runningboardd[107] ns=8 code=1 reason='couldn't dlopen
libobjc-trampolines.dylib: dlopen(/usr/lib/libobjc-trampolines.dylib, 0x0106):
tried: '/usr/lib/libobjc-trampolines.dylib' (no such file, not in dyld cache)'
```

ns=8 是 OS_REASON_OBJC，code=1。随后 `userabort:` 打出了 fp 链
（slide 0x1a8f0000）。SpringBoard 仍是 xstat 6 且没有
abort_with_payload 记录，怀疑另有 kill(pid, SIGABRT) 路径。

根因确认（objc4 源码 runtime/objc-block-trampolines.mm）：

- `imp_implementationWithBlock()` 第一次调用时 `Trampolines.Initialize()`
  会 `dlopen("/usr/lib/libobjc-trampolines.dylib", RTLD_NOW|RTLD_LOCAL|RTLD_FIRST)`；
  失败即 `_objc_fatal`。源码注释明说这个 dylib
  "for security reasons isn't in the dyld shared cache" —— 它是
  /usr/lib 下的独立文件，不是 cache 镜像。
- 我们裁剪的 iOS 26 root（来自 OS 卷 094-54256-108.dmg 的
  LuckF23F84.V54OS）的 /usr/lib 里没有它；SystemCryptex 卷
  094-54345-109.dmg 的 APFS 读取在 block 61559 遇全零块
  （sealed/snapshot 不一致，apfs.py 读不了），所以没从镜像里抠出来。
- 解决：用 objc4 公开源码本地编译同 ABI 的 dylib：
  - 源码：runtime/objc-blocktramps-arm64.s + objc-vm.h + arm64-asm.h
    + objc-config.h（Apple APSL；只在本地构建，不进仓库）。
  - 命令（WSL clang 14 + ld64.lld，无 SDK，靠 objc-vm.h 的
    fallback PAGE_MAX_SIZE=16384）：
    `clang -target arm64e-apple-ios15.0 -c -I include objc-blocktramps-arm64.s`
    `ld64.lld -arch arm64e -dylib -platform_version ios 16.0 16.0
     -install_name /usr/lib/libobjc-trampolines.dylib -o libobjc-trampolines.dylib tramps.o`
  - 布局校验：__TEXT vmsize 0x8000，__text addr 0x4000（Impl），
    导出 __objc_blockTrampolineImpl=0x4000、Start=0x4020、Last=0x7ff8，
    与 objc4 的 headerSize/slotSize 计算一致。
  - `ldid -Cadhoc -S -Icom.apple.objc-trampolines` 签名（ldid 是
    Linux ELF，必须放进 WSL 跑；Git Bash 直接执行报 Exec format error）。
- root12 = root11 + /usr/lib/libobjc-trampolines.dylib；
- 另加内核 v9（CI 24b938b，patches/ci-killabrt.patch）：kill(2) 带
  SIGABRT 时打印 sender/target 并调用 user_abort_trace，抓
  SpringBoard 的 xstat 6 来源。
- 网络注意：WSL 到 Windows 代理 127.0.0.1:7897 不通，从 GitHub 取文件
  要在 Windows 侧用 `curl -x http://127.0.0.1:7897`（proxy 间歇性
  SSL_ERROR_SYSCALL，多试几次）；git push 同样走该代理。

## 18. trampolines 修复生效：runningboardd/SpringBoard 存活，watchdogd 接管崩溃（2026-12-10 15:35）

run20 = payload o（v8 内核）+ root12（含自建 libobjc-trampolines.dylib）
+ `applog=2` 冷启动 4.7 GB root。结果：

- **runningboardd 不再 abort**：它持续跑了几分钟，正常管理 chronod 等
  job；`abort_with_payload ... couldn't dlopen libobjc-trampolines.dylib`
  不再出现。objc4 汇编按预期工作。
- **SpringBoard 不再崩**：没有 SpringBoard 的 P28EXIT/critical 记录。
  SpringBoard[27] 一路到 `FBSystemShell activate`、拿
  FBSystemShell/PreventIdleSleep 断言、连 backboardd/system-app-server。
- backboardd[62] 启动并初始化 CoreAccessories/HID 服务；
  ReportCrash 也能生成部分事件。
- 显示：`IOMFB_FDR_Loader` 枚举到 1 个 display，`IOMobileFramebufferOpen:
  success`（打开 disp0/AppleM2CLCD），随后报
  `can't read property 'NormalModeEnable'` 并 exit(1)。backboardd 尚未
  打开 IOMFB。
- 新阻塞：约 3.5 分钟后 **watchdogd SIGTRAP**，内核因该 job 的
  PanicOnCrash 直接 panic（`watchdogd[150] exited -- exit reason
  namespace 2 subcode 0x5`），haltRestart(7)。
  - StarTrapLog: `pc 0x100492fc0 lr 0x100492fc0 label 0x1`（brk #1）。
  - 定位：watchdogd 是 PIE + slide；用 brk #1 字 (0xd4200020) 在文件里
    枚举偏移，再用 q1/c2 处必须是 BL 返回地址做约束，唯一得到
    slide 0x484000：pc = watchdogd+0xefc0，q1=+0x5b98，c2=+0xa8fc。
    崩溃点在 `connect_to_kext()` 的 fatal 路径，串为
    "connect_to_kext() unexpectedly failed - unable to lookup watchdog
    KEXT service"；watchdogd 找 IOService "IOWatchdog"，MiniIOKit 没有。
  - hackios-mars 的 mkjobs.py 直接 DENY 'watchdog'，即已知做法是不跑
    watchdogd。
- 对策（不需 IOWatchdog 实现）：
  - boot-arg `panic_on_crash_disabled=1`（kern_exit.c 的 TUNABLE）让
    watchdogd 崩溃不再 panic，launchd 会节流重启；
  - 但内核活着时 loader USB 不工作，取不到日志。新增内核 v10
    （CI 17f07ab，patches/ci-panic-after.patch）：boot-arg
    `panic_after=SECONDS`，第一个进程退出时挂一个一次性 timeout，
    到点 panic；0 默认关闭。这样可让系统跑固定时长后自动回 loader
    交日志。
- run21 计划 cmdline：
  `rootdev=md0 launchd_unsecure_cache=1 applog=2 cpus=1 fb_dcs=0
  fb_dim=0 fb_flip=0 panic_on_crash_disabled=1 panic_after=600 -v`，
  payload = v10 内核 + root12（rdres 0x1198AF000）。

## 19. 十分钟存活 + CoreFoundation 空指针（2026-12-10 17:20）

run21（v10 + root13，去掉 launchd 的 watchdogd job，
`panic_on_crash_disabled=1 panic_after=600`）：

- `panic_after` 生效（"panic_after: 600 seconds elapsed
  @kern_exit.c:1670"），系统完整活了 10 分钟才回 loader；无 launchd
  critical reboot，SpringBoard 全程未崩，backboardd/ReportCrash 在跑。
- launchd 不启动 watchdogd 后不再 panic（hackios-mkjobs 的 DENY
  做法有效）。
- backboardd 的 window server 卡在 containermanagerd 的 container
  lookup（"XPC connection to containermanagerd interrupted. Retry
  attempt N of 6"），所以一直没打开 IOMobileFramebuffer。
- containermanagerd / containermanagerd_system 反复 SIGSEGV（xstat 11），
  内核 `P28FAULT: addr 8 pc ... esr 92000005`；lockdownd 另因
  `/usr/lib/libramrod.dylib` 缺失（cryptex 文件，dyld cache 里没有）
  以 ns=6 abort。
- run22（v11 内核 + `usertrap=1`）拿到完整 CF 调用链：
  - 崩溃指令 CF+0xF8CC `ldar x9,[x0+8]`，x0=NULL；
  - 帧：CF+0xF8CC ← CF+0x60F74 ← CF+0xEB940 ← Foundation+0x163080;
  - 用自写的 dyld cache 导出表 + LC_FUNCTION_STARTS 解析（ipsw 需要
    我们裁掉的 .symbols）符号化：CF+0xEB940 在
    _CFDateFormatterCreateISO8601Formatter，CF+0x60F74 在
    _CFDateFormatterSetFormat（CF+0x60F3C 起）；反汇编验证
    0xEB93C `bl 0x60F3C`，0x60F70 `bl 0xF8C8`（CFGetTypeID/
    __CFGenericValidateType 路径）。
  - 即 CFDateFormatterCreate 返回了 NULL，随后 SetFormat(NULL, ...)
    里校验类型时空指针崩溃。chronod、biomed、CloudKeychainProxy、
    nsurlsessiond 等都在同一路径崩溃（第一次 CFLog 时间戳格式化）。
  - 疑因系统时区/zoneinfo 缺失：root 镜像里 /usr/share/zoneinfo 是
    指向 /var/db/timezone/zoneinfo 的符号链接，而 data 侧数据库本来
    应在 Data 卷；我们的 ramfs `/private/var` 完全为空。OS 卷
    /usr/share/zoneinfo.default 有完整库（624 项，844 KB），原裁剪
    时被 /usr/share/ 规则跳过。
- 已做（等待验证）：把 zoneinfo.default 从 108 卷抽进
  tree-build/usr/share/; CI（355d719）把 ramfs 桩改成
  mkdir /private/var/db/timezone + symlink
  zoneinfo→/usr/share/zoneinfo.default、localtime→.../US/Pacific。
  新 ramfs_var_stub 签名后重建 root14 验证 CFDateFormatter 是否恢复。

## 20. ICU 数据修复：containermanagerd 复活、backboardd 开始合成（2026-12-10 18:10）

run23（root14，zoneinfo 生效）仍崩同一 CF 点，说明不是时区。日志时间戳
变成 -0800（zoneinfo 解析正常），排除时区后继续查
_CFDateFormatterCreateISO8601Formatter：它在 CFDateFormatterCreate
返回 NULL 后调用 SetFormat(NULL,...)，而 CF 的
__ResetUDateFormat 只在 __cficu_udat_open 失败时返回 NULL。

根因：libicucore.A.dylib 在 cache 里只有 ~3 MB，iOS 的 ICU 数据是
**独立文件 `/usr/share/icu/icudt78l.dat`（35 MB）**（cache 字符串里有
/usr/share/icu 和 icudt78l）。root 裁剪时按 `/usr/share/` 整目录跳过，
导致 udat_open 拿不到 locale/tz 数据而失败，所有第一次走
CFLog/NSDateFormatter 格式化的进程都在这里 SIGSEGV。
从 108 卷抽出 `/usr/share/icu/` 进 tree-build，重建 root15。

run24（v11 + root15）：

- **containermanagerd/chronod 不再崩**，container lookup 恢复。
- **backboardd 打开 IOMobileFramebuffer**：
  ```
  MiniIOSurface: backboardd[61] created surface 3: 1125x2436 'BGRA', 4608 bytes per row
  MiniIOMobileFramebuffer: swap 2 layer 0: surface 3 ... 1125x2436 -> 1125x2436
  MiniIOMobileFramebuffer: 3 frames in 10110 ms ... 1066 panel rows drawn a frame
  ```
  SpringBoard 同时打开 AppleKeyStore/IOPMrootDomain，和 backboardd 交互。
- 新问题：mobileactivation[116] brk #1（NSError "Migration failed"，
  FunctionName=main），但不影响渲染；scheduler 对 backboardd/SpringBoard
  报 "fail-safe by spinning 1s"（PAC 模拟慢，非致命）。
- 远端看屏：loader 支持 `oem screenshot`（stage 原始 framebuffer）。
  run24 panic 返回后截图是 1440x3200 BGRA（18,432,000 B），内容是内核
  文本控制台——console 一直在往同一 framebuffer 画字，把 UI 盖掉。
  （loader 优先用 kernel_live->screen 的 window surface，但那只在
  othercore 模式有效，且 star 的 loader_live 结构还是旧布局，没有
  screen 字段，所以退回到 SCREEN.base。）
- 解决看屏：内核 v13（CI 458573a，patches/ci-vcquiet.patch）加
  boot-arg `vc_quiet=1`，vcputc_options 直接返回，内核不再画字；
  panic 返回后 framebuffer 保留 backboardd 最后合成的帧。
  run25 用 root15 + vc_quiet=1，并在 loader 回来后**先** `oem
  screenshot`/`get_staged`（再取 log），把 UI 原始帧抓回本地转 PNG。
  等待逻辑改为轮询 `getvar product` 是否响应，不再 grep 设备序列号
  （USB 异常时显示 `????????????`，旧脚本会白等满 10 分钟）。

## 21. 第一次看到 iOS 用户态画面（2026-12-10 18:40）

run25（v13 + root15 + vc_quiet=1）panic_after 到点后，loader 里
`oem screenshot` 取回 1440x3200 BGRA 原始帧。转 PNG 后可见：
**黑底 Apple logo + 启动进度条**（底部只有 loader 的 `[ooxsg] host:
oem screenshot` 几行命令回显）。这说明：

- vc_quiet 生效，内核不再把日志画在 framebuffer 上；
- 画面是用户态（backboardd/CoreDisplay 的 boot UI）留在
  0xEA600000 的帧；backboardd 的 swap 日志也显示进度条所在
  行（source rows 1385–1396）在变。
- 进度条几乎没走：SpringBoard 还停在早期。

run26 用内核 ustacks（boot-arg `ustacks=SpringBoard ustacks_at=150
ustacks_ms=60000 ustacks_count=3 ustacks_tname=*`，会把线程栈写进
loader log）拿到 SpringBoard 的线程栈（slide 0xe818000）：

- 主线程：`mach_msg2_trap` ← libdispatch ← libxpc
  `_xpc_connection_send_message_with_reply_sync` ← Foundation 静态函数
  ← CoreServices 静态函数 —— 卡在同步 XPC 等回复；
- 另一个线程卡在 BoardServices/ChronoServices 的同步 XPC（widget
  扩展），一个卡在 ulock。
- SpringBoard 日志里明写：
  `Database was seeding; client will retry and block.`，同时
  `lsd[102]` 在跑 `MILaunchServicesDatabaseGatherer` 首次建
  LaunchServices 数据库。即 SpringBoard 主线程在等 lsd 建库完成，
  不是死锁；上一轮 300s 窗口太短。
- hackios-mars 的经验：他们最终用注入 dylib 替换
  SBLockdownManager `_setupActivationState`、拒绝 Setup Assistant
  等（userland/src/inject_sb.c）；激活链依赖 Secure Enclave，本项目
  的 MiniAppleKeyStore 也没有 UIK。

下一步：run27 把窗口放到 15 分钟（`panic_after=900`，
ustacks 在 240/360/480/600/720s 各打一次），看 lsd 建库完成后
SpringBoard 是否继续、进度条是否前进。CI artifact 已改为本地脚本
`fetch_ci.py` 自动等待+下载+解压（按 SHA），不再需要人工下载。

## 22. SpringBoard 解阻、Setup Assistant 启动（2026-12-10 19:20）

run27（root15 + v13 内核 7ca762…，panic_after=900，15 分钟）：

- 结论先说：**SpringBoard 确实在 lsd 建库完成后解阻了**。日志尾部
  02:57:37 datamigrator 与 02:58:24 `budd`（
  /System/Library/PrivateFrameworks/SetupAssistant.framework/budd）
  被 exec，budd 在 02:58:25 打 "budd running" 并注册
  com.apple.purplebuddy.* 活动。屏幕（`oem screenshot`，ui27.raw）
  只剩 Apple logo，进度条已消失 —— PUIProgressWindow 收掉了，
  正处在切到 Setup Assistant 的过渡。
- **内核常驻日志环形缓冲会吃掉中段**：loader 返回的 log 由
  head 256KiB + ring 1MiB 组成（LOADER_LOG_SIZE 1.5MiB）；这次
  applog=2 的输出 15 分钟把 ring 写满，日志时间戳只剩
  02:43–02:45 和 02:56–02:58 两段，02:46–02:55 被覆盖。
  run27 设置的 ustacks（240/360/480/600/720s）全落在被覆盖的
  中段，所以一条也没留下 —— 不是 ustacks 没跑。
- lsd 在 02:57:48 还在做 LSAppRestrictionsManager（restriction
  state），02:58:24 SpringBoard 线程 491 再次分配
  frontboard.systemappservices；SB 已越过同步 XPC 阻塞。
- lockdownd 仍反复以 ns=6 "Library not loaded:
  /usr/lib/libramrod.dylib" abort（"Corpse failure, too many 6"）。
  OS cryptex 的 .aea 卷没有解密钥匙，抠不出来。它只 import
  3 个 C 符号（llvm-nm -u）：
  `_ramrod_device_has_baseband_legacy`、
  `_ramrod_update_copy_ap_parameters_generating_nonces`、
  `_ramrod_update_copy_deviceinfo`。
  已做 root16：本地编一个 arm64e stub dylib
  /usr/lib/libramrod.dylib（三个符号，bool→0、copy→NULL；
  ld64.lld-14 后手工改 cpusubtype=0x80000002，ldid -Cadhoc 签名）。
  root16 与 root15 同为 1,156,781 块（0x11A6AD000），payload 可复用。

下一轮 run28：root16 + payload-ios26x（panic_after=1500，
ustacks=SpringBoard ustacks_at=900 ustacks_ms=60000
ustacks_count=9 tname=*；晚段采样保证落在 ring 保留区），
目标是看到 budd/激活状态：若 lockdownd 正常起来，观察
Setup Assistant 是否渲染，或卡在 mobileactivationd
（仍 brk "Migration failed."）。

## 23. run28：libramrod stub 生效但 dyld 内崩（2026-12-10 20:05）

run28（root16 + payload-ios26x，panic_after=1500）：budd 又被
launchd/UserEventAgent 拉起（03:40:46 purplebuddy activities，
03:41:19 budd pendingFollowUpItems），但 lsd 建库到 03:41 还在
跑（clipserviced/passd/fitcored 都在 "Database was seeding"），
SpringBoard 线程 0xd7 在晚段采样里仍停在
mach_msg2_trap ← libdispatch ← libxpc 同步 reply ←
CoreServices（与 run26 相同）。本轮窗口里 seeding 比 run27 慢
（1 CPU + applog=2 的日志开销），没等到完成。

lockdownd 变化：不再 dlopen abort，launch 后直接
`P28FAULT: pid 450 addr 0x1005df300 pc 0x1865d879c lr 0x1865d85d8
esr 92000006`，usertrap exc 1 code 1，xstat 11。fault 地址在
lockdownd 自己的低 4GB 映射附近，pc 按 cache slide 算落在
0x18014479c（dyld 区域，但 dyld 的 slide 与 cache 不同，
符号化不可靠）。fp 链全在 0x1865d… 段。stub dylib 本身无外部
引用（3 个纯函数，LC_DYLD_INFO_ONLY），它的 export 被 dyld 采用
后才可能继续崩；也可能是 dyld 继续加载别的依赖时的问题。

内核侧新增（CI 5b1657d，patches/ci-sbinject.patch）：
star 内核本来就有 `kern.exec_inject` + `exec_inject_env()`
（按程序名把库塞进 DYLD_INSERT_LIBRARIES），但本移植里没人填
exec_inject_conf。补丁加 boot-arg `sb_inject=PATH`：SpringBoard
启动时 env += PATH；并顺手把闲置的 star_sbmetal 路径默认值
1→0（否则它会去插不存在的 /annibale/lib 库）。
本地建了 root17 = root16 + /usr/lib/libhakmars-sb.dylib
（arm64e、ld64.lld-14、手改 cpusubtype、ldid adhoc）：构造函数里
按名字取 SBLockdownManager/SBSetupManager，枚举 ivar/方法写
/dev/console，然后 swizzle `_setupActivationState`（按 ivar 名找
activationState 偏移，写 2）和 `_setSetupRequiredReason:`（强制 0）；
用 _dyld_register_func_for_add_image 兜底重试。root17 因多 2 块，
rdres 变为 0x11A6AF000。
payload-ios26y = 新内核 4f040c88（含 sb_inject）+ 该 cmdline。
run29 正在跑，目标：确认注入是否被 dyld 接受（日志出现
"hakmars-sb:" 行）以及激活/SetupAssistant 门是否被绕过。

下一批候选改动（视 run29）：
- loader_log 环形缓冲从 1MiB 加大（LOADER_LOG_SIZE 1.5MiB→4MiB），
  长跑保留全部 ustacks；
- cpus=4 试 SMP，加速 lsd 首次建库（当前 1 CPU 下 20+ 分钟）；
- 若注入的库在 launch 时同 lockdownd 一样在 dyld 内崩，
  则问题在 ld64.lld 产物/arm64e 处理，需要换构建方式或
  改走内核路径（清 CS_RESTRICT / 直接 patch 方法）。

## 24. LC_LOAD_DYLIB 内联成功；run40/41 与 lsd 建库瓶颈（2026-12-11 01:30）

- run30–34：DYLD_INSERT_LIBRARIES、amfi_get_out_of_my_way、objc
  trampolines 三个通道都静默失效（内核 env 行出现但 dyld 不载），放弃。
- 决定性通道：直接改 SpringBoard Mach-O 加 LC_LOAD_DYLIB。头部仅剩
  16B，做法是把 __TEXT 内 __text/__auth_stubs/__unwind_info 三个
  section 在其 14KB 填充区里右移 56B，LC_LOAD_DYLIB 写 0x558，
  所有 segment fileoff 保持页对齐。关键坑：LC_MAIN.entryoff 是
  __TEXT 内文件偏移，必须一起 +56（0x568→0x5A0），否则 dyld 从原
  偏移执行注入的路径字符串（run39：usertrap pc=base+0x568，
  x8="/libhakmars-sb.dylib"）。同时随机化 LC_UUID、LC 版本清零，
  用原 entitlements `ldid -S ... -Cadhoc` 重签。工具：
  Temp/add_load_dylib_intext.py（备份 SpringBoard.orig-ios26）。
- shim 必须由 Apple ld64 生成（arm64e + LC_DYLD_CHAINED_FIXUPS）；
  lld 的 classic fixups 被 dyld 按 arm64e 解析会跳字符串。
  CI build-shim.yml 用 `xcrun --sdk iphoneos clang
  -target arm64e-apple-ios16.0 -dynamiclib -Wl,-undefined,dynamic_lookup
  -Wl,-not_for_dyld_shared_cache` 构建并 adhoc 签名。
- run40（root27 + payload-ios26ag，panic_after=300）：SpringBoard
  真正进入 main，全程无 usertrap、无 pid 29 P28EXIT；hakmars-sb
  构造函数执行并 swizzle `-[SBLockdownManager _setupActivationState]`
  与 `-[SBSetupManager _setSetupRequiredReason:]`，但 5 分钟内这两个
  方法都没有被调用。FBSystemShellInitialize 连 runningboard 后静默；
  lsd 仍在登记 appex，panic_after 到期。截图仍只有 Apple logo。
- run41（payload-ios26ah，panic_after=1200，ustacks at
  600/750/900/1050）：1200s 时 lsd 仍在注册 `.appex`（最后一条
  com.apple.iCloudQuotaUI.RemoteiCloudQuotaUI），budd 未启动，
  激活 swizzle 仍未调用。loader log 环形缓冲把 ustacks 和
  SpringBoard 中段日志全部覆盖，样本没留下。
- 结论：当前首启瓶颈是 lsd 对 470 个 .appex + 82 个 .app 的首次
  登记。计划 root28：`cp -al tree-build tree-trim` 后删全部 .appex
  与 /private/var/staged_system_apps，再 mkapfs。root28 构建因宿主
  内存低被后台管理终止，尚未完成（tree-trim 已生成，tree-build 未动）。

## 25. 路线修正：持久化 /private/var（2026-12-11 08:20）

- 裁剪 appex 只是诊断/绕过，长期目标是持久化数据卷，让 lsd 库只
  建一次；完整 app/appex 必须保留。root28 裁剪实验暂停。
- 硬件基础：GPT 逻辑块 4096 B；darwin 分区 LBA 55552768..61844223
  （24 GiB，type `1b81e7e6-f50d-419b-a739-2aeef8da3335`，unique
  `069c4332-a917-466b-80a1-1d0a87e20294`）。APFS 系统镜像占前
  2,335,232 块（约 9.1 GB，实测 9,565,110,272 B）。
- loader 侧：mars board.dts 增加 `storage { }`，`write-first =
  3145728`（12 GiB）；用 clang-15 重编 loader.efi（clang-14 的
  integrated assembler 报 `fixup value out of range`），打包为
  `out/mars26.hkub.gz`。boot-arg `ufs_write=1` 时 loader 只允许写
  darwin 的 `>= write-first` 块。
- 内核侧（CI a807fdb）：没有 GPT `darwin_var` 分区时，若 loader 的
  `write_part_plus_one == darwin+1` 且 `write_first <= 3145728`，
  annibale_ufs.c 把 darwin 尾部第 3145728 块起当作数据卷：
  `annibale_ufs_var_info/var_io` 返回 12 GiB 区域并把 offset 加
  12 GiB 基址；ramfs 自动以它作为 `/private/var` 的磁盘后端，
  `ramfs_disk_flush_all()` 在返回 loader 前落盘。
- 同时生效的 CI 修改：loader log ring 4 MiB（HEAD 256K +
  RING 3840K）；`desiredvnodes` 下限 65536（BCM2837 的
  CONFIG_VNODES=1024 导致 vnode 表满、memorystatus 杀进程）。
- 下一步：冷启动链加载 mars26.hkub，cmdline 加 `ufs=2 ufs_write=1`，
  先跑 root27 一次长窗口让 `/private/var` 落盘；重启后确认 lsd 库
  保留、SpringBoard 不再等首次建库。

## 26. U-Boot UFS 调试与 GPU/触摸现状（2026-12-11 09:40）

- U-Boot 重编的 boot 镜像必须用 **raw v3**：`kernel = u-boot.bin +
  device-tree.dtb`（未压缩），ramdisk 一个零页。mkubootimg.py 的
  `--no-ramdisk` 路径会 gzip kernel，ABL 不解压，U-Boot 从未执行
  （表现为 fastboot boot OKAY 后直接回 ABL）。v4m 即 raw v3。
- U-Boot UFS：源码已有 sm8350 PHY 表（sm8350_ufsphy_*），但 match
  表缺 `qcom,sm8350-qmp-ufs-phy`；mars DTS 原先借用 sm8250 表导致
  PHY 超时。已加 sm8350 cfg（v5 regs）、DTS 改 compatible、补
  `GCC_UFS_1_CLKREF_EN` 门控（0x8c000 bit0）与 qref 时钟
  （v4t 镜像）。真机验证因设备离线暂停。
- GPU/触摸路线确定：hackios-mars（iOS16）的 mars 状态显示 GPU
  （Adreno 660，21 步，Mesa freedreno）与触摸（FocalTech FTM5 /
  st_fts_k2）都已在 mars 上工作。star（iOS26）树的
  `annibale_goodix.c` 已含 STM FTS K2（"st,spi"）协议路径，且默认
  SE 0xa8c000、GPIO 48-51/22/23、ldoc2、AVDD GPIO132 都与 mars
  一致；唯一差异是 star 会驱动 VDD GPIO154。已加 boot-arg
  `touch_vdd_gpio=N`（CI 4113456），mars 用 `touch_vdd_gpio=0`。
  GPU 可参考 hackios `drivers/gpu/hakios.adreno.c` 与 star 的
  `annibale_adreno.c`（redwood 版）对照移植。
- 存储：hackios-mars 在 mars 上也是 "var_store / UFS writes not
  enabled"；本项目的 darwin-tail 持久化是新路线。

## 27. run45–48：裁剪 root 与日志容量（2026-12-11 21:00）

- U-Boot 实验代价：v4u（带 sm8350 PHY 改动）真机硬挂，需人工复位。
  重编“原始源码”raw v3（v4w）与 v4m 文件尺寸完全一致（1,496,088 B），
  说明重编路径本身没问题；v4u 差异仅 +376B 的 PHY/时钟/DTS 改动。
  已做 v4x：运行时 env `ufs_phy=skip|sm8350|默认(sm8250)`，可在一次
  U-Boot 会话内切换 PHY 模式。U-Boot UFS 暂缓，避免反复硬挂。
- run45/46（v4m + payload-am 4113456 + 裁剪 root28，900s）：
  run45 内核跑满 900s 后 panic，但 loader 返回时 USB 未枚举，日志丢；
  run46 内核约 35 秒即复位。二者都带 touchscreen=1。
- run47（30 秒探针，无 touch）：panic 后 loader 45 秒内返回，
  证明 panic→loader→USB 取日志链路正常；短窗口可靠。
- run48（900s，无 touch，ustacks_at=420）：loader 916 秒返回，
  日志 2MB 取回。系统确实起来了：SpringBoard pid 29 从 16:06:56
  运行到约 16:18:10，随后重启为 pid 433（budd 同时活跃）。
  但日志中段 16:07–16:18 被环形缓冲吃掉：4MiB ring 只够约 2.5 分钟
  applog=2 输出，且 loader 的 staged 缓冲只有 2MiB 会截断。
  pid29 退出原因与 ustacks 样本都在丢失段内。
- 修复：内核 ring 提到 64MiB（CI 345d60a），loader out_buf 提到
  64MiB（本地重编 loader.efi，打包 out/mars27.hkub.gz）。
  下一步 run49：v4m → mars27 → payload（64MiB 内核，900s，
  ustacks_at=420）→ root28，拿完整生命周期日志。

## 28. run49–50：64MiB 内核与 SpringBoard 退出的真正原因（2026-12-11 23:00）

- 64MiB ring（345d60a）首次启动被 loader 拒绝：
  `kernel and ramdisk overlap the resident image`。原因：内核
  `loader_log[64MiB]` + `loader_log_scratch[63.75MiB]` 让 BSS 增长
  ~128MiB，内核 PA 越过 resident 基址 0xfc000000。改 16MiB ring
  （c24fa04）：内核 PA f7004000..fad4c000，resident 0xfc000000，
  余量约 18MiB。
- run49 脚本 bug：`oem run` 后 loader 尚未跳转，3 秒轮询第一拍就
  误判“loader 返回”，取到空日志；run50 改为先等 loader 消失再等
  返回。
- run50（16MiB 环，900s，无 touch，root28）：完整日志 14.8 万行。
  16MiB 环覆盖约 9 分钟（16:23:04–16:32:14），head 256KiB 覆盖
  16:02–16:18:34，中段 4.5 分钟仍丢。
- **SpringBoard 退出原因**（决定性）：
  `SpringBoard[29] [SystemShell] checkin started` →
  `checkIn(first): (waits for migration:YES)` →
  backboardd[146] `[DataMigrationCheckIn] unknown system shell` →
  `checkIn(first): exiting due to XPC error` → pid 29 退出（xstat 0）。
  判定函数（zword 反编译）：
  `-[BKSystemShellSentinel auditTokenRepresentsSystemApp:]` 只查
  `_lock_pidToClient`——进程必须先连上
  `com.apple.backboard.system-app-server` 完成
  “System shell connected” 注册，DataMigrationCheckIn 才认。
- 为什么没注册：backboardd 第一次实例 pid 61 在 16:18:30 连
  runningboardd 后停在同步 handshake（日志最后一行
  `Creating connection to com.apple.runningboard`），runningboardd
  直到 16:23:22 才处理第一个 handshake——被 lsd 建库阻塞约 4.5 分钟。
  backboardd 61 随后被重启为 pid 146（16:23:07 起日志），
  SpringBoard 29 的注册随旧实例丢失。
- 自愈：launchd 重启 SpringBoard 为 pid 431（16:26:38），它与
  backboardd 146 完成 `System shell connected: SpringBoard.431`，
  checkIn 通过；migrationpluginwrapper 运行，16:26:53
  `setSystemAppMigrationComplete`；Control Center 模块开始加载。
  panic 时（16:32）SpringBoard 431 仍在启动，截图仍是 Apple logo。
- 结论：启动慢的根链是 lsd 建库 → runningboardd 阻塞 →
  backboardd/SpringBoard 握手失败与重启（约 8 分钟），而不是 CPU
  数量。持久化 `/private/var`（lsd 库只建一次）仍是主解。
- run51（进行中）：panic_after=1800，无 touch，看 SpringBoard 431
  能否走完启动到锁屏。

## 29. 2026-12-13 非内存启动：内核自带 UFS 控制器（决定性）

U-Boot 的 UFS 路线（v4x 谱系）在 mars 上硬挂两次后放弃（见 §26）；loader
的 UFS 探测（`platform.ufs = <0x1d84000>`，`out/mars28.hkub.gz`，run126）
证明它只做 MMIO 观测（`HCE 0, HCS 8`），块服务仍不可用（"block service
is off"）。改在内核里做 UFSHCD：PHY、控制器、链路、UTRl、设备初始化、GPT
全部由 star 内核（`bsd/dev/star/annibale_ufshc.c` 等）完成，补丁为
`patches/ci-ufsphy.patch`（累积到 94ec1c4）。

### 29.1 UFS PHY（0x1d87000，QMP v5）

寄存器：PCS 基址 0xC00，PHY_START 0x0、POWER_DOWN_CONTROL 0x4、
SW_RESET 0x8、PCS_READY_STATUS 0x180（READY=bit0）；serdes/tx/rx 基址
0/0x400/0x600。表 = mainline sm8350 base + G4 overlay（取自 LineageOS
`phy-qcom-ufs-qmp-v4-lahaina.c`，与 U-Boot 表同源）。

正确的上电序列（run130，内核 8e7285d）：

1. GCC 门控 AXI/AHB/TX_SYMBOL_0/RX_SYMBOL_0/UNIPRO/AUX 使能 +
   `GCC_UFS_CLKREF`（0x8c000 bit0）；
2. GDSC `GCC_UFS_PHY_GDSC`（0x77004/0x77008，ABL 已开，确认即可）；
3. PHY aux RCG：CFG 0x770a4=1（CXO div1），CMD 0x770a0 bit0；
4. BCR 脉冲（0x77000 assert→release）；
5. `PWR` 清 SW_PWRDN；主机 PHY 软复位 `REG_UFS_CFG1`（0xdc）bit1
   在整个写表窗口保持 assert；
6. PCS `SW_RESET` 置位后写 serdes/tx/rx/pcs 表（base + G4 overlay）；
7. 清 PCS SW_RESET，释放主机软复位 + 1ms，`SERDES_START`；
8. 轮询 PCS READY。

结果：`READY after 10 ms: READY d`（bit0 置位），此前长期停在 0x40。
已排除：GDSC/aux/qref/PLL（0x178=1，锁相）/软复位——它们早已正常，
缺的是 vendor 序列本身（BCR 脉冲、写表期间保持复位、G4 overlay）。

### 29.2 控制器、链路、UTRl 与设备初始化

- HCE（0x34）置 1，等 HCS（0x30）`UTRLRDY|UTMRLRDY`（0x2|0x4）；
- UIC 命令 0x90-0x9c，完成位 IS 0x400；DME_GET
  `PA_CONNECTEDRXDATALANES` 0x1581 为 0 时发 `DME_LINK_STARTUP` 0x16；
  之后 HCS=0xf，connected lanes 2、active lanes 1（PWM-G1）、
  max HS gear 4（G4）；
- 单槽 UTRl 全部在内核内存（`kmem_alloc_contig`）：UTRd 列表页、UCD
  （PRDT 1024 + response 512）、256 KiB 数据缓冲；写 UTRLBA/UTRLBAU、
  `UTRLRSR=1`；doorbell 后 `IOSleep(1)` 轮询 10 s 上限，DMA 前后
  `FlushPoC`（clean+invalidate），复用 `hc_make_read/hc_place`；
- 设备初始化（READ 的前置条件）：NOP OUT → QUERY SET_FLAG
  `fDeviceInit`（type 0x16、func 0x81、opcode 0x06、idn 0x01）→
  READ_FLAG 轮询（opcode 0x05、func 0x01，响应 UPIU byte23 bit0）→
  TEST UNIT READY；run136 `fDeviceInit cleared after 9 reads` 后
  READ(10) LBA1 读出 "EFI PART"。

内核侧 GPT 解析（LBA1 头 + entries 一页，64×128 B）：35 个分区，
darwin = LBA 55552768..61844223（24 GiB），首块 APFS 对象头 checksum +
偏移 32 处 NXSB，与本地 root45-1.bin 字节一致。

### 29.3 接入 annibale_ufs：`ufs_standalone=1`

- `ufs_standalone_setup()`：经 `ufshc_read` 读 GPT，在 kalloc 的
  `loader_block` 里填分区（block_size 4096、unit 0、unit0 项），
  `bdevsw/cdevsw`，`ufs_lun[i]=0`、`ufs_lun_offset=start_lba*4096`，
  `StarDiskStart(total_blocks*4096)`，只读（`ufs_write` 一律 EROFS），
  report 走 IOLog；
- `/dev` 节点：`ufs_NAME`/`rufs_NAME` + `annibale_create_disk_nodes`；
  StarDisk 发布 disk0/disk1 系列并带 **BSD Major/Minor** 属性
  （`annibale_ufs_minor_for`：disk1s1/s3→darwin 项、disk1s2→var 项），
  根挂载的 dev_t 从这两个属性取；
- 时机：`annibale_ufs_early()` 放在 `bsd_autoconf()` 末尾、
  `IOKitBSDInit()` 之前（`bsd_init.c:870`）——根设备等待就在
  IOKitBSDInit 里；早先挂在 `vfs_mountroot` 前无效（run138）；
- `root_unsealed=1` 清除 `require_rootauth`（`bsd_init.c:1016`），
  非 Apple 内核不再因 FSIOC_KERNEL_ROOTAUTH panic（run139）。

结果（run139/run140，payload cl23/cl24，本地 Mac 内核 a892d67 /
94ec1c4）：

```
BSD root: disk1s1, major 1, minor 34
star: milestone root-mounted
```

随后 launchd exec、libignition 读 rootfs flags/preboot。**非内存启动机制
全部打通**；run140 的 launchd abort 是卷内容问题：
`Library not loaded: /usr/lib/libSystem.b.dylib (no such file, no dyld
cache)` —— darwin 里还是 2026-12-10 写的原始 IPSW 卷（dyld cache 在
cryptex 里，不在该卷），而 RAM 启动一直用 root45（tree-build 合成卷，
cache 已合并，4,557,029,376 B = 0x10F9EC000）。

## 30. 2026-12-13 darwin 重写与本地 Mac 构建

### 30.1 把 root45 写回 darwin

分区已获授权可重写（§2 同法，2026-12-10）。脚本
`write_root_darwin.sh`（Windows Temp）：

- Android（Lineage）侧 `su -c dd`：part1（0xF0000000）写块 0，
  part2（530,497,536 B）`bs=4M seek=960`，均 `conv=fsync`；
- 写前校验：by-name → `/dev/block/sda35`；**sysfs start/size 单位是
  512 B 扇区**（444422144 / 50331648 = LBA 55552768 / 6291456 ×8），
  且读取需 root（shell 被 SELinux 拒绝）；
- 写后 md5 回读：darwin 前 960×4 MiB 与 part1、960..1086 块与
  part2 前 126×4 MiB 逐段与主机 md5 对比，不一致则不启动。

2026-12-13 17:46 执行：part1 30.8 MB/s push、564 MB/s dd（6.8 s），
part2 483 MB/s（1.0 s）；回读 md5 part1 `93dda90d417f93bbb6659f11b16635cf`、
part2 前 126 块 `609fe247dd3f51d29938f310a0825dc7`，与主机一致。
darwin 现在保存的就是当前 root45（4,557,029,376 B）。

### 30.2 本地 Mac 构建（主构建线，CI 作备份）

- `ssh mac@192.168.0.110`（macOS 26.7.3 / Xcode 26.5，无 Homebrew），
  `~/mars26/star` = star 00d0a22 + 18 个 `patches/ci-*.patch`；
  `~/mars26/build-xnu-local.sh` 冷构建 13m18s、增量 1-2 min，产物
  `BUILD/obj/RELEASE_ARM64_BCM2837/mach.release.bcm2837` 约 12.2 MB；
- `~/mars26/sync_star.sh`：解包 star.tar.gz → 顺序 apply 18 补丁 →
  覆盖改动的 8 个文件（保留 BUILD 目录，增量编译）；
- Mac 代理 `socks5h://127.0.0.1:7897`；Windows 侧 push/下载用
  `http://127.0.0.1:7897`，代理间歇失败需重试。

### 30.3 GPU 与触摸（RAM 启动线，已工作）

- GPU：840 MHz 在空闲数秒后的下一次提交必死（与命令流无关），
  778 MHz 正常 → `GPU_SPEED_DEFAULT 10→9`；带 GPU 的长窗口一律
  `adreno_speed=9 adreno_speed_floor=9` 钉频（run124 下 loader USB
  全程存活、触摸+GPU 同时工作）；
- 触摸：内核 STM FTM5/FT3680 驱动（`touch_diag=0` 必须——diagnose
  的扫频 block 会挂死 SoC）+ 用户态 `libannibale-touch.dylib`
  （backboardd 内 IOHIDVirtualServiceClient 虚拟内置触摸屏，
  `annibale_touch=1` 默认注入，`annibale_touch_replay=1` 可无手指
  自测）；端到端见 "[TouchEvents] contact 1 presence: touching"。

### 30.4 下一轮

无 ramdisk，cmdline：

```
rootdev=disk1s1 ufs_standalone=1 root_unsealed=1
loader_return_after=600 hv_wdt_pet=1
```

链路：`fastboot boot out/mars-boot-v4m.img` → `stage out/mars28.hkub.gz`
→ `oem run:unzip 0x352400000 0xb0000000` → `oem run:hakios load
0xb0000000` → `oem run:hakios boot` → loader 里 `stage
payload-ios26cl24.bin`（无 `oem ramdisk`）→ `oem run`。期望 launchd
从 root45 找到 dyld cache 并进入用户态；若仍 abort，下一步在内核日志
里定位 launchd 的 dyld 加载点。

注意：darwin 重写后，Android 的 by-name 链接不变；GPT 未动，userdata
未动。

## 31. 2026-12-13 非内存启动到完整用户态（决定性）

### 31.1 run141：磁盘根第一次到 launchd，fips SIGBUS

payload cl24（内核 94ec1c4，`rootdev=disk1s1 ufs_standalone=1
root_unsealed=1`，无 ramdisk）：根挂载、launchd 起来、boot tasks
exec 到 fips 后 `cc_fips_test`（pid 11）在 dyld 里数据 abort
（`P28FAULT addr 0x2c6d7ea68 pc 0x18b04554c esr 92000007`；
同一时刻 `MobileAssetEarly` pid 10 也一样），launchd 判
"Boot task failed: fips - exited due to SIGBUS"，
`userspace panic` 3 秒后停机。同一 root45 在 RAM 启动线可跑，说明
不是镜像内容。

判断：standalone 控制器只有一个 UTRl 槽和一个数据缓冲，
文件系统可从多线程并发调用 `ufs_read()`，两个请求会互相改写
UTRD/数据 → 偶发读到错页 → dyld 拿到坏指针。

### 31.2 修复：standalone 读全程持 hc_lock（851245e）

`annibale_ufshc.c` 的 `annibale_ufshc_standalone_read()` 在入口校验后
`lck_mtx_lock(&hc_lock)`，循环内所有错误路径改为记录 `error` 后
`break`，循环结束解锁；与 loader 列表路径用的同一把锁。

### 31.3 run142：boot tasks 全过，完整用户态从磁盘起来

payload cl25（内核 local-851245e）+ darwin 的 root45：

- root 挂载、`/private/var` 的 ramfs 桩这次挂载成功
  （fixup-mobile-tmp "already exists"、MKB_INIT 0x4001008）；
- fips/cc_fips_test 正常通过；keybag、usermanagerd、dirs_cleaner、
  tzinit、finish-restore、sysstatuscheck、launchd_cache_loader
  （unsecure cache）全部完成；
- `16:13:27 Early boot complete. Continuing system boot.`；
- 之后 SpringBoard、IOMFB_FDR_Loader、backboardd、runningboardd
  exec，CommCenter/tccd/passd/identityservicesd/assistantd/ReportCrash
  等 daemon 陆续起来；lockdownd 仍在 dyld 里 fault（RAM 启动线同样
  存在、非致命）；
- 约 982 s 内核把日志交回 loader，全程无 kernel panic。
- `oem screenshot` 此时看到的是 U-Boot fastboot 控制台文本（loader
  在 fastboot 里会往同一帧缓冲画字），不能用来判断 UI。

结论：**非内存启动（内核自带 UFS，根来自 darwin 分区）已经能走完
boot tasks 并拉起完整用户态**。剩余：UI（lsd 首次建库 + SpringBoard
渲染，/private/var 仍是易失 ramfs，每次启动重建）、以及 GPU 在线时
的稳定性（778 MHz 钉频）。

## 32. 2026-12-14 磁盘根的读延迟：测量、HS-G4 与多槽尝试

### 32.1 测量（cl35–cl41）

- `IOSleep(1)` 在本内核实测 **1131 µs**（standalone 初始化时测一次）。
- 单命令服务时间拆开：`place 8 µs / poll 139935 µs / post 3 µs`
  （4096 次调用、3482 条命令的平均）。140 ms 全在等 doorbell 完成，
  与下发、收尾、flush 无关。
- 同一镜像 RAM 启动无此延迟；UniXNU 的 ShengUfs（同 Qualcomm UFSHCI）
  README 记录 **一条命令约 100 µs**，并采用“先自旋 200 µs，再等中断”
  的等待方式——说明 140 ms 是我们这条链路的配置问题，不是硬件极限。
- 已加的缓解：256 KB 对齐窗口预读（命中为 memcpy，未命中一条
  256 KB 命令）、doorbell 先自旋 ~1 ms 再睡、`VM_WIMG_IO` 映射
  （UFS 寄存器此前用 `VM_WIMG_DEFAULT`，改正后延迟不变）。

### 32.2 HS-G4 尝试（cl42–cl47，已回退）

按 U-Boot `ufshcd_change_power_mode` 的顺序（先 `PA_RXGEAR`/
`PA_ACTIVERXDATALANES`/`PA_RXTERMINATION`、`PA_TXGEAR`/
`PA_ACTIVETXDATALANES`/`PA_TXTERMINATION`、`PA_HSSERIES`，再
`DME_SET PA_PWRMODE`，值放 **ARG3**、ARG2 为 local selector）：

- `DME_SET` 返回 0，`UPMCRS` = 1（PWR_LOCAL，2 ms），回读
  `power mode 0x11`、`RX/TX gear 4`——UniPro 侧全部接受；
- 但之后**所有 UTP 命令超时**：`nop out: not done in 10 s
  (doorbell 1, IS 4)`；停/重启 UTRLRSR、清 IS/UTRLDBR、
  再发 `DME_LINK_STARTUP` 都无效；
- 在设备初始化之前切换也一样；把顺序改成 U-Boot 的
  “初始化后再切”仍一样。

结论：UniPro 属性切换成功，但 M-PHY 没有真正进入 HS 速率
（QMP PHY 需要按速率重配 serdes/PCS，或需要在 link startup 前
确定速率）；在搞清楚 PHY rate change 之前保持 PWM-G1。代码已回退
（`a099d8c` 起补丁与 PWM 版本一致，只保留窗口、统计、长自旋）。

补充验证（U-Boot `ufs-qcom.c` 的线索）：

- 该文件注明 **v4 控制器切 HS-G4 一直失败**，默认只用 **HS-G3**；
  我们按此试 G3：属性写入 result 0，但 `DME_SET PA_PWRMODE`
  返回 **result 2**（链路保持 PWM，后续启动不受影响）。
- 再试 G4 + `PA_TXHSADAPTTYPE(0x15D4)=PA_INITIAL_ADAPT(1)`（U-Boot
  对 gear>G3 的补充）：PM 返回 0、`UPMCRS=1`、gear 回读 4，但
  `nop out` 仍超时（IS=4），与不带 adapt 时相同。

即：只改 UniPro 属性/adapt 不够，M-PHY 侧必须做真正的 rate A/B
配置（PHY PCS/SERDES 速率表或 PHY set_mode）才能让 UTP 在 HS 下
工作。HS 实验块已从补丁移除（`8b5bbf3`）。

### 32.3 多槽并发尝试（cl49–cl51，已回退）

目标：用 4 个 UTRL 槽一次发 4×256 KB（1 MB 组），摊薄每条命令的
固定延迟。实测：

- 4 个 UTRD（32 B 步长）+ 4 个 UCD（2 KB 步长）、一次写
  `UTRLDBR=0xF`：slot 0 成功，slot 1–3 全部 `OCS 6, type 00`；
- 给每个槽补 UTRD/UCD 的 PoC flush：无变化；
- 试 64 B UTRD 步长 + 4 KB UCD 步长：手机直接复位回 Android
  （无 loader USB），说明该布局更糟。

结论：这条控制器/列表配置下多槽不工作（可能 UTRL 表项布局或
门铃语义与 UFSHCI 标准有差异）。已回退到单槽 256 KB 窗口；继续提速
需要 UFSHCI/控制器文档或按 ShengUfs 的多槽实现逐项对照。

### 32.4 现状

- 非内存启动：内核自带 UFS（PWM-G1、单槽、256 KB 窗口、读只读），
  根 `disk1s1` 挂载、boot tasks 全过、完整用户态 daemon 起来；
  SpringBoard 在 30 分钟窗口内仍停在初始化（读延迟所致）。
- 待定路线：M-PHY HS 速率切换（大）、多槽对照 ShengUfs（中）、
  或先做 `/private/var` 持久化减少每轮 lsd 重建（中，但需内核写支持）。

### 33. ShengUfs 对照：多槽的 task tag 规则（cl56–cl57）

ShengUfs 的 `NativeUfs.cpp` / `RootTransportLayout.h` 给出了多槽失败
的直接原因：**UPIU task tag 必须是该槽的 request list entry**，且
（列表在 cacheable 内存时）槽 s 用偶数 entry 2s、UTRD 间隔 64 B，
使两个 32 B UTRD 不共用 64 B cache line。

- cl49–cl51 的 4 槽全用 tag 0，所以 slot 0 成功、slot 1–3
  `OCS 6, type 00`。改为 entry 2i / tag 2i / 门铃 `0x55` 后成立。
- cl57 在 LBA 16 GiB 做自检：一次 4 槽组读，逐槽与单槽同 LBA 读
  比较，4 槽全部一致（`group selftest ok (base 4194304)`）。
- 但实测一组 4×256 KB 要 **1307764 us**（约 1.31 s），单槽 256 KB
  是 ~140 ms；组读每字节反而更慢，且 run174/run175 在 ignition
  阶段停滞（组读路径下 root mount 后无进一步日志）。
- 结论：4 槽机制本身正确，但在这块控制器/链路上不划算。默认关闭，
  `ufs_group=1` 才启用（自检通过后走组读），默认回到单槽 256 KB
  窗口。

### 34. HS 速率：UniPro 切换成功，但 UTP 数据路径死亡（cl58–cl59）

U-Boot `ufs-uclass.c` 的 `ufshcd_change_power_mode` 揭示此前的错：
`PA_PWRMODE` 的值是 **RX 模式在高半字节、TX 模式在低半字节**
（0x11 = FAST/FAST），gear 不在这个值里，而由 `PA_RXGEAR`/
`PA_TXGEAR` 先写入；之前写的 0x41/0xC1 等都不对。

按 U-Boot 顺序（RXGEAR、ACTIVERXDATALANES、RXTERMINATION、TXGEAR、
ACTIVETXDATALANES、TXTERMINATION、HSSERIES=1、PWRMODE=0x11，
轮询 `HCS.UPMCRS`）：

- 全部 DME_SET 返回 0；`UPMCRS=1`（PWR_LOCAL，1 ms 内）；
  回读 `PA_RXGEAR=3`、`PA_TXGEAR=3`、`PA_PWRMODE=0x11`。
- 但随后的 TUR 超时（rc=60），UTP 数据路径不工作——与此前 G4
  实验的症状一致。链接在 UniPro 层是 FAST 的，坏在 host 侧。

下一步（cl59）：U-Boot 在每次 link startup 前还会
`PA_LOCAL_TX_LCC_ENABLE=0` 并配置 `DME_VS_CORE_CLK_CTRL` 的
1us cycles；LCC 的关闭要经 link startup 才能传到 device 侧。
cl59 按同样顺序：SET LCC=0、保留 cycles 字段并清 `CORE_CLK_DIV_EN`、
重新 link startup、重做 device init、再切 HS-G3，最后 TUR。
若仍失败，下一个嫌疑是 unipro core clock 频率需要随 gear 提升
（Linux 的 `ufs_qcom_clk_scale_notify` 会在 gear 变化时升频）。

### 35. HS-G3 链路成功，系统壳起来（cl60 / run178）

cl59 的日志暴露了三件事：固件留下的 `PA_PWRMODE=0x55`（FAST_AUTO）、
`PA_LOCAL_TX_LCC_ENABLE` 本来已是 0、`DME_VS_CORE_CLK_CTRL=0x012c0000`
（vendor 控制器用 V4 布局：bits 27:16 = 0x12c = 300 MHz，所以核心时钟
本来就是 300 MHz）。真正的缺口是 U-Boot 在 max power mode 里用的
**2 条 lane（PA_CONNECTEDRXDATALANES）和 rate B（PA_HSSERIES=2）**：
之前一直用 1 lane + rate A。

cl60（40ns cycles 回读本来就是 12、写入为无变化；2 lanes；rate B；
gear 3）结果：

- 全部 DME_SET 返回 0，`UPMCRS=1`；
- **切换后的 TUR 返回 0** —— UTP 数据路径在 HS-G3 下工作；
- run178 启动：root mount 后 launchd 约 17 s 完成 boot tasks
  （`Early boot complete`），SpringBoard（pid 29）exec，
  `FBSystemShellInitialize` 断言获取；
- backboardd（pid 61）初始化 CAWindowServer、Display 1 上电；
  `[SystemShell] System shell connected: SpringBoard.29`、
  `Now monitoring "com.apple.springboard"` —— PWM 时代 27 分钟都
  到不了的位置现在约 30 s 内到达；
- `Failed to initialize Metal or OpenGLES contexts!`：本 payload
  `gpu=0`（GPU stub），WindowServer 无 Metal 上下文。下一步用
  `gpu=1 touchscreen=1` 的 payload 在同一 HS 内核上验证 UI。

结论：非内存启动的 I/O 瓶颈已经解决（HS-G3 rate B 2 lanes），
后续工作回到 GPU/触摸/UI。

### 36. run180：HS-G3 上 GPU 固件 + Metal + 触摸 + 首帧

非内存启动（`rootdev=disk1s1`）要同时拿到 GPU 固件，需要一个小镜像：
Adreno 驱动用 `annibale_image_file()` 在 `/dev/md0`/`md1` 的 APFS 里找
`fw/a660_*`。ram-only 启动时有 staged 小镜像，磁盘根启动没有。做法
（run180，与 run100 相同顺序）：payload 之后 `oem ramdisk` → stage
`root35-1.bin` → `oem ramdisk append` → stage `root35-2.bin`，再
`oem run`；root 仍是 `disk1s1`，md0 只提供固件。

结果（cl60 内核 + `gpu=1 touchscreen=1 adreno_speed=9` + `ufs_hs=3`）：

- `adreno: speed bin 0: an Adreno 642L`；
- `the GMU's counter counts at 19199909 Hz: the 19.2 MHz crystal:
  THE GPU BLOCK IS ALIVE`；
- `fw/a660_gmu.bin: 55256 bytes in the image of /dev/md0`（其余
  sqe/zap 同）；
- `THE GPU STAYS ON for the system to draw with: the service AnnibaleGPU`；
- backboardd/SpringBoard 里 `annibalemetal[...] targetDeviceInfo answers
  Adreno7c+Gen3(chip0x60600ff,Annibale)`，`Metal failed to load binary
  archive → AIR pipelines compiled at runtime`，
  `Render pipeline warmup took 0.27s`，命令缓冲状态可见；
- `[SystemShell] System shell connected: SpringBoard.29`、
  `Now monitoring "com.apple.springboard"`；
- `milestone: first_frame at ... (swap 1)`，随后
  `MiniIOMobileFramebuffer: swap 2 ... surface 1125x2436 'BGRA'`，
  连续换帧；
- `goodix: stm touch screen ready; the interrupt line is looked at
  every 4000 us`（触摸就绪，等待实际触摸事件）。

即：非内存启动下 GPU、显示、系统壳与触摸输入链路都已就位，
`sufs_hs=3` 是其中的关键开关。

### 37. HS-G3 设为默认；run181 无参数复验

`ufs_hs` 的默认值改为 3（`ufs_hs=0` 可回 PWM），提交 5c8036d。run181
用**不含 `ufs_hs` 的 payload**（cl62）复验：

- `ufsphy: hs: trying HS-G3 rate B, 2 lanes`，全部 DME_SET=0、
  `UPMCRS=1`、TUR=0；
- GPU：`THE GPU BLOCK IS ALIVE`、`THE GPU STAYS ON`；
- backboardd `[Metal] Render pipeline warmup took 0.27s`；
- `[SystemShell] System shell connected: SpringBoard.29`；
- `milestone: first_frame`，MiniIOMobileFramebuffer 连续 swap
  （1125×2436 BGRA）；
- `goodix: stm touch screen ready`；无 kernel panic。

非内存启动的完整链路（HS-G3 UFS → APFS 磁盘根 → launchd →
SpringBoard/backboardd/WindowServer → GPU/Metal → 首帧 → 触摸就绪）
在默认参数下成立；触摸的实际事件需要手指，留给实机验证。

### 38. 基准测试内核与截图通道；run182 被 loader USB 卡死

- 提交 `0b71f98`：`star_bench=1` 在 UFS 初始化（HS 之后）跑一组
  内核侧基准：单核/四核整数 ops（依赖链）、16 MB 内存写/读/拷贝
  带宽、UFS 顺序 4 MB 与随机 4K（IOPS、单命令时间）。注意：内核
  不用 FP/SIMD（属于被中断线程），也没有 GPU 负载（Adreno 由
  用户态 Metal 插件驱动），所以没有 float/GPU 分数；数字是原始
  ops/s、MB/s、IOPS，不是 Geekbench 分数。
- loader 自带截图通道：`fastboot getvar screen`（width height
  bytes-per-row）、`fastboot oem screenshot`（把帧缓冲
  `SCREEN.base` 原始 BGRA 放进 staged 缓冲区）、
  `fastboot get_staged fb.raw`；仓库里有一个纯标准库的
  `fb2png.py` 转换脚本（BGRA→RGB PNG）。
- run182（cl63、`star_bench=1`）没有跑起来：此前停止 run181 时
  `oem stop` 连续失败，随后 `fastboot stage` 报
  `AdbWriteEndpointSync failed`（loader USB 端点已卡死）；主机侧
  PnP 复位（Disable/Enable）后设备从 USB 总线上消失
  （`fastboot devices`/`adb devices` 均为空），需要按手机电源键
  重启或物理重插 USB 才能恢复。恢复后要重新走
  `mars-boot-v4m → mars28 → hakios → loader` 链，再跑 bench 和
  截图。

### 39. run183：内核侧基准（star_bench=1）与首张截图

链路 HS-G3（rate B、2 lanes、默认）下，`star_bench=1` 在 UFS 初始化
完成后测得的原始数字（cl63 内核，单核 X1 大核跑）：

| 项目 | 结果 |
| --- | --- |
| CPU 整数 1 线程 | 64000000 次依赖链迭代 / 843808 us = **606 Mops/s**（8 ops/iter） |
| CPU 整数 4 线程 | 4 × 64000000 / 843763 us = **2427 Mops/s**（4.0× 扩展） |
| 内存写 16 MB | 1231 us = **13628 MB/s** |
| 内存读 16 MB | 1369 us = **12255 MB/s** |
| 内存拷贝 16 MB | 1833 us = **9152 MB/s** |
| UFS 顺序 4 MB | 4158 us = **1008 MB/s**，每 256 KB 命令 259 us |
| UFS 随机 4K ×64 | 1362 us = **46989 IOPS**，每命令 21 us |

对比与说明：

- 这些不是 Geekbench 分数：内核里不能跑 Geekbench 的工作负载，
  整数链与 GB 的加密/压缩/JSON 等负载不同；内核也不用 FP/SIMD
  （属于被中断线程），没有浮点分；GPU 由用户态 Metal 插件驱动，
  内核侧没有 GPU 负载。
- CPU：与 PWM 时代对比，同样这段依赖链在 cl55（PWM）下没测过，
  但 UFS 命令延迟从 140 ms 降到 21 us（随机 4K）说明 I/O 不再是
  瓶颈；606 Mops/s 单线程是 X1 大核在该整数链上的正常量级。
- UFS：HS-G3 rate B 双 lane 理论 1450 MB/s，实测顺序 1008 MB/s
  （约 70% 效率）；随机 4K 46989 IOPS（depth 1）。Android 上
  Mi 11 Pro 的 UFS 3.1 顺序读约 1700–1800 MB/s、4K 随机约
  50–70k IOPS（多队列），即顺序约为 Android 的 ~56–59%，随机
  （单命令、无队列）已接近。
- 内存：单线程 12–14 GB/s，与 Android 单线程 memcpy 同量级；
  SD888 的 LPDDR5 理论峰值约 44 GB/s，单线程达不到峰值是正常的。
- 截图：loader 的 `oem screenshot` 在运行时即可取帧（同一
  framebuffer）。首张 `docs/shots/ios26-boot-apple-logo-1440x3200.png`
  是白苹果 logo（first_frame 后）；loader 的状态行仍叠画在上下
  边缘。`tools/fb2png.py` 把原始 BGRA 转 PNG。

### 40. root45 补字体与 CoreEmoji；SpringBoard 不再 abort；内核录屏通道

- 症状：run183 里 SpringBoard 7 分钟后 `userabort`，符号化调用栈是
  `_abort`(libsystem_c) ← CoreEmoji ← libdispatch ← TextInput。
  原因：`/root/star26/ios26/tree-build`（root45 的来源树）里
  `/System/Library/Fonts` 是空的（0 个文件），
  `CoreEmoji.framework` 目录也缺失。源 APFS 镜像
  `os-apfs.img`（卷 "LuckF23F84.V54OS"，23F84）里两样都有。
- 修复：apfs-fuse 挂载源镜像（需 `user_allow_other`），把
  `/System/Library/Fonts`（266 个文件，382 MB）和
  `CoreEmoji.framework` 拷进 tree-build；用 `rsync --ignore-existing`
  把 PrivateFrameworks（+9814 文件）、Frameworks（+442）、
  usr/libexec（+199）、CoreServices（+12）缺失项补齐；重建
  root45（4.98 GB），从 Android adb 写回 darwin（md5 校验通过）。
- 结果（run184）：SpringBoard **不再 abort**（无 userabort /
  P28EXIT SpringBoard），GPU、SystemShell、first_frame 均正常。
  新问题：`pkd` 缺 `PlugInKitDaemon.framework/PlugInKitDaemon`
  （磁盘上没有该二进制，dyld 缓存里也没有——见下），pkd 每轮
  abort 后被 launchd 重启，不影响 SpringBoard 存活。
- dyld 缓存版本问题：root 里的
  `/System/Library/Caches/com.apple.dyld` 来自 **23F81**（主缓存
  strings 可见），而 root 用户态文件是 **23F84**；缓存里没有
  PlugInKitDaemon 映像，磁盘 framework 目录只有 Info.plist +
  _CodeSignature（系统 framework 二进制本应在缓存里）。源
  System 卷不含 dyld 缓存（iOS 26 把缓存移出根卷），暂时无
  23F84 缓存可换。pkd 的 abort 属此不一致，暂不阻塞。
- 内核录屏通道（截图正路）：star 树的 MiniIOMobileFramebuffer 支持
  `rec_secs/rec_start/rec_mb/rec_ring/rec_step`；录制经
  `loader_recording` 交给 loader，`oem stop` 让内核返回后
  `oem recording` + `get_staged` 取回（kernel 运行时该命令被拒）。
  hackios-mars 的 `tools/recording.py --frames` 解出每帧 PPM。
  run185 取回 375×812、2 帧，画面是干净的白苹果（无 loader 覆盖）：
  `docs/shots/ios26-boot-apple-logo-kernel-recording.png`。
- pac_patch A/B（run186，`pac_patch=3`）：首帧 1229 s、trap 2.6 亿，
  与基线持平——`pac_patch` 默认 `pac_patch_delay=900`（等 fips 与
  桌面后才改写，见 sleh.c 注释：启动期改写曾把 10 分钟启动拖到
  19 分钟）。启动期提速不能靠它。

### 41. 离线 PAC 消除（zeta 工具）与首次启动

采用 UniXNU-zeta 的离线改写路线（LISA 同款）：

1. 从 IPSW 的 SystemCryptex（`094-54345-109.dmg.aea`，已解密）
   取 23F84 的 dyld 共享缓存（86 个文件，与 root 用户态版本一致，
   替换掉原来的 23F81 缓存）；从 IPSW 取两个 IM4P trust cache。
2. `rewrite-zeta-userland-tree.py`：树内 2242 个 thin arm64e 镜像，
   790 万条 PAC 指令降级为普通 ARM64，重签为 arm64；
   14 个本地构建的库因不在 Apple trust cache 里被拒绝（保留原样）。
3. `prove-zeta-dyld-cache.py` + `rewrite-zeta-dyld-cache.py`
   （`--page-shift 12`，4 KiB 代码签名页）：46 个缓存文件、
   2958 万条指令降级，FIPS HMAC 重新封装。
4. 重建 root45（7.64 GB）写回 darwin。

结果：

- run187：launchd exec 失败 errno 13——改写工具输出文件默认 0644，
  丢了执行位。按 `tree.json` 报告恢复 2242 个镜像的 mode/uid/gid 后，
  run188 launchd exec 成功（`LIP_RET /sbin/launchd a=0x0`）。
- **PAC trap 从 2.5 亿降到 26 万**（`pac: traps=262144`），
  启动明显变快：189 秒内所有 daemon 起完。
- 新阻塞：backboardd 在 `[Indicators] CoreAnimation: Failed to create
  SILManager, aborting...` 处 abort（SIL 资产在
  `/private/preboot/Cryptexes/ExclaveOS/...`，来自 AEA 加密的
  `094-54539-112.dmg.aea` ExclaveOS cryptex，本地无密钥）；launchd
  视 backboardd 为关键进程，连续崩溃后
  `rebooting due to critical process crashes: backboardd`。
  该 abort 在改写前（run184/186）也出现过，是间歇性的（run180/185
  未触发）。
- 绕法测试：给 `com.apple.backboardd.plist` 加 `ThrottleInterval=120`，
  拉开重启间隔，避免触发整机重启（run186 里它崩 4 次后仍成功出首帧）。

## 42. 2026-12-15 SIL abort 绕过、identity 切换与锁屏到达（run189–195）

### 42.1 SIL abort 的精确位置与修法

- ThrottleInterval=120 无效：run189 仍约 10 s 崩一次，191 s 整机重启。
- 用 zword 反编译 23F84 缓存（`rewrite/cache`，23F84 已从
  SystemCryptex 094-54345-109 替换 23F81）定位：
  `QuartzCore` 函数 `0x1840f11a4` 打日志串
  `CoreAnimation: Failed to create SILManager, aborting...`（xref 站点
  `0x1840f16f8`，`__os_log_error_impl` 调用在 `0x1840f170c`），紧接着
  `0x1840f1710: bl 0x186bd7040`。`0x186bd7040` 是 subcache `.02`
  的 stub island，跳 `libsystem_c.dylib!_abort`（0x18f099c04）。
- run190：只把 `0x1840f1710` 改成 `nop`。日志仍出现，但 abort 变成
  `objc[304]: autorelease pool page 0x11e1d6000 corrupted`：nop 后落入
  编译器当“不可达”的清理代码（x19 已被复用为日志对象），
  `objc_autoreleasePoolPop(x19)` 崩溃。
- cache5（`patch_cache5.py`）：把 `0x1840f1710` 改成
  `0x17FFFEBB`（`b 0x1840f11fc`，函数 epilogue；该路径 x21==0，
  即返回 NULL），重签（cdhash `05a0b7c0…`）。run191：backboardd
  不再 abort，`first_frame at 171.459 s`。

### 42.2 缺 `langid.inv`

- run191 里 SpringBoard 在 `liblangid.dylib`（cache 内，image index
  3409，base 0x2a3779000）的 `LanguageIdentifier.c:630` 断言
  `stat(path, &stat_data) == 0` 失败后 abort；路径来自
  `_langid_env_create` 的 `/usr/share/langid/langid.inv`（或
  `$APPLE_FRAMEWORKS_ROOT/usr/share/langid/langid.inv`）。
- 源 os-apfs.img（`/tmp/apfsroot/root/usr/share/langid/langid.inv`，
  9,152,288 B）有，tree-build 被 `/usr/share` 裁剪规则漏掉；已补。
  root45 变为 7,645,569,024 B（0x1c7b62000，part2 3,619,037,184 B）；
  `write_root_darwin3.sh` 按 part2 实际大小动态算 4 MiB 块数/尾部
  md5（旧脚本的 862×4 MiB + 45056 常量只对旧尺寸有效）。
- run192：langid 断言消失；SpringBoard 走到
  `unlockedEnvironmentMode: home-screen`，但抛
  `CASecureIndicatorLayerInvalidName` `'Invalid indicator name Camera'`
  （ExclaveOS SIL 资产缺失，HakiOS `Documentation/darwin26-boot.md`
  记录同款）。

### 42.3 identity 切换（HakiOS 同款解法）

- 只把 loader identity 的 `has-exclaves` / `exclaves-enabled` 两个
  bool 改 0（mars29.hkub.gz）不够，SpringBoard 仍抛同一异常。
- 取 iPhone12,1（n104ap，无 exclaves）的 DeviceTree：
  `fetch_im4p.py` 对 Apple CDN 的
  `iPhone12,1_26.5.2_23F84_Restore.ipsw`（9,750,283,647 B）用 HTTP
  Range 只读 zip 中央目录与 `Firmware/all_flash/DeviceTree.n104ap.im4p`
  （45,155 B）→ `im4p.py` 解出 LZFSE → `hackios-mars/xnu-deps/host/bin/lzfse`
  解码成 234,364 B 设备树 → hxu `mkidentity.py` 生成
  `identity-n104ap.h`。
- hxu loader 重编：
  `LOADER_IDENTITY=…/identity-n104ap.h LOADER_CC=clang-15 LOADER_LINK=lld-link-15 bash arch/arm64/boot/build.sh`
  （95,744 B），用 `mkubootimg.container([('loader',efi)])` 封
  `out/mars30.hkub.gz`（45,666 B，chain30.sh）。
- run194（mars30 + cache5 + langid.inv + payload cl64）：
  - 无任何 backboardd/SpringBoard abort，无 critical reboot；
  - `first_frame at 170.445 s`、SystemShell connected、checkIn 完成、
    `lockScreenVisible: 1`；
  - 跑满 900 s，`loader_return_after expired` 正常返回 loader。

### 42.4 截图通道注意

- 内核返回后 `oem screenshot` 只拿到 U-Boot 控制台文本（framebuffer
  被 U-Boot 重画）；run195 在内核运行中（snap 80/100/120/150/180）
  调用 `oem screenshot` 拿到的仍是 U-Boot 控制台画面（backboardd
  合成输出不在该 CPU 可见 buffer）。UI 帧走内核录屏（rec_* cmdline，
  payload cl65，`oem recording` + `recording.py --frames`）。
- run196（mars30 + cache5 + langid.inv + payload cl65，带
  `rec_secs=900 rec_start=0 rec_ring=1 rec_step=3 rec_mb=256`）：
  录屏 261 帧（170.65–203.95 s kernel time，375x812），
  170.65 s 白苹果 logo，~191 s 起锁屏淡入，201 s 帧为完整锁屏
  （Wed 31 Dec 4:03、状态栏、Swipe up to open、home indicator）。
  已存 `docs/shots/ios26-lock-screen-375x812.png`。
  `oem recording` 在 run196 结束后（loader 返回、设备仍在 xnuloader）
  正常返回 238,425,620 B（RWREC003，261 帧）。

## 43. 2026-12-15 触摸回放上滑解锁到主屏（run197–199）

### 43.1 本地 Mac 内核缺 touch 注入（run197）

- run197 用 cl67（`annibale_touch_replay=2`，内核 local-0b71f98）：
  日志里 backboardd 没有 `libannibale-touch.dylib` 的连接
  （`still waiting for a main screen digitizer`），因为本地 Mac 的
  `sync_star.sh` 只回拷 8 个 ufshc/ufs 文件，`bsd/kern/kern_exec.c`
  从未回拷 → `ci-touch-inject.patch` 的注入代码没进本地内核。
- 修正 `sync_star.sh`：按 18 个 patch 的 `+++ b/` 列表回拷全部 24 个
  文件（含 `kern_exec.c`、`sleh.c`、`kern_cs.c` 等）。重编
  local-b816159，`strings` 确认含 `libannibale-touch.dylib` 注入串。

### 43.2 run198：触摸链路通，但回放太早

- payload cl68（local-b816159，`annibale_touch_replay=2`，录屏 1800 s）。
  触摸全链路日志：`/dev/annibale-touch is open` → HID client type 4 →
  `virtual create returned` → `touch screen service` →
  `[TouchEvents] digitizer attached` → `BKDirectTouchState ... touchScreen; builtin`。
- 单次上滑 2 s 后（16:03:02.98）投递：backboardd 收到
  `contact 1 presence: touching` → `none`，但每条事件都报
  `[HID] no client connection for port 0x3B03` —— SpringBoard 尚未接上。
  时间线：HID 连接 16:03:11.8、EventDelivery 规则 16:03:12.5、
  touch stream 16:03:13.9、锁屏 present 16:03:16.7、
  `IdleTimer` 息屏 16:03:26.4。窗口约 13–26 s（相对 service ready）。

### 43.3 回放改独立线程 + 多次上滑（run199 解锁成功）

- `userland/libannibale-touch.c`：replay 从 `input_thread` 拆出
  `replay_thread`（让读线程同时跑、事件实时到达）；mode 2 改为
  service ready 后 13 s 起每 1.5 s 一次底部上滑、共 9 次（覆盖窗口）。
- Mac `xcrun iphoneos clang -target arm64e-apple-ios16.0` 重编
  `shim-touch2/libannibale-touch.dylib`（87,504 B），重建 root45 →
  split → 写 darwin（此时 Android 是 MIUI user 构建，`adb root` 不可用；
  Magisk `su` 不在 PATH，需 `/debug_ramdisk/su`；`write_root_darwin3.sh`
  已加该路径探测）→ chain30 → run199（cl68）。
- run199 录屏（rec199.bin，114 帧，185.69–265.16 s）：
  - 185.69 s 白苹果；204.7–206.5 s 同图重复；214.65–214.74 s 渐暗；
  - **217.56 s 主屏出现**（dock、Search 胶囊、黑色壁纸）；
  - 236.72–238.24 s 弹出 UIKit 对话框 *Misconfigured Device*：
    `Default Event Timing Profile is missing (/System/Library/EventTimingProfiles/N104.Default.plist)`；
  - 265.15 s 息屏。
- 即触摸回放成功把锁屏上滑解锁到主屏（锁屏在 214.7 s 前一闪即被
  上滑消掉，录屏只保留了 logo→黑→主屏）；对话框是因为 identity 换成
  iPhone12,1（N104），root 里只有 V54 的 profile。
- 已在 tree-build 的 `System/Library/EventTimingProfiles/` 复制
  `V54.Default.plist`→`N104.Default.plist`、`V54.Touch.plist`→
  `N104.Touch.plist`（UIKit 提示可先建空文件），重建 root45 后
  写 darwin 再跑 run200 验证无对话框主屏。
- 帧已存：`docs/shots/ios26-home-screen-375x812.png`（217.58 s）、
  `docs/shots/ios26-misconfigured-dialog-375x812.png`（236.72 s）。

## 44. 2026-12-15 N104 profile 修复、解锁验证与 PAC 追平（run200–201）

### 44.1 run200：N104 profiles 消除 Misconfigured Device

- tree-build 的 `/System/Library/EventTimingProfiles/` 补齐
  `N104.Default.plist`、`N104.Touch.plist`（由 V54 复制），重建 root45
  （7,645,569,024 B）写回 darwin；payload cl68（local-b816159）。
- 日志验证：
  - 触摸链路：`/dev/annibale-touch is open` → HID client type 4 →
    `touch screen service 0x101891180, buttons 0x101891680`；
  - replay 9 轮全部投递（round 0–8，累计 126 written，0 failed）；
  - `lockScreenVisible: 1`（16:03:13.1）→
    `unlockedEnvironmentMode: home-screen`（16:03:18.3）；
    `Event Timing Profile for Touch: ok`（`N104.Touch.plist`）；
    日志中没有 `Misconfigured Device` / `N104.Default.plist` 缺失。
- 录屏 rec200.bin（RWREC003，105 帧，95,918,372 B；header began=171.192558854 s）：
  帧 94–104 依次为白苹果、黑屏、主屏（dock + Search，状态栏，
  无对话框）。与 run199 的主屏截图一致，Misconfigured Device 对话框消失。

### 44.2 PAC 追平（内核 cl69 + 离线改写补齐）

对照 hackios 的 pacstrip + a64emu.c，补齐两处缺口：

1. 内核运行时兜底（`patches/ci-pac-emu.patch`，已加入
   `sync_star.sh` 与 `build-xnu.yml`）：`sleh.c` 的 `pac_emu_instruction`
   新增
   - LDAPUR / LDAPURS* / STLUR*（RCPC2，mask 0x3f200c00）：
     4/8 字节且对齐时走 `copyin_atomic32/64`、`copyout_atomic32/64`，
     2 字节对齐读 atomic32 的字；store 前 `dmb ish`，load 后 `dmb ishld`，
     LDAPURS* 符号扩展，opc=3 截为 32 位；
   - FJCVTZS（`context->ns.ns_64.v.q[rn]` 的低 64 位，`js_int32`，
     NZCV 的 Z=exact）；
   - SB（0xd50330ff，跳过）。
   运行时覆盖与 hackios a64emu.c 相同（PAC/AUT/XPAC、PACGA、BRAA/BLRAA、
   RETAA/RETAB、LDRAA/LDRAB、RCPC2、FJCVTZS、SB）；另外保留
   `pac_patch` 自愈（默认关）。
2. 离线改写补齐：
   - 树改写失败的 14 个镜像里，13 个只是 trust cache 查表失败
     （改写本身成功）：直接调 zeta `rewriter.rewrite()`、不查
     Apple trust cache（ad-hoc 重签，platform 26），全部改写成功：
     SpringBoard 1、apfs_boot_util 10、datamigrator 870、
     AnnibaleMetal 1009、libannibale-sbmetal-experiment 82、
     libannibale-touch 64、libannibaleair 15018、libannibalemetal 1009、
     libhakmars-probe 0、libhakmars-sb 29、libobjc-trampolines 0、
     libramrod 0、tzinit 46（共 18,138 条指令）。
     本地 Mac codesign 生成的 16 KiB code-signature 页（page=14）也已支持
     （touch dylib；页哈希逐个校验通过）。
   - lskdP7d 的 proof 失败是 __text 里 100 个 PAC 形状字（90 braa、
     5 blraaz、4 blraa、1 retab，均为真实函数的尾调用）不在 unwind/
     函数起点覆盖内；用同样 1:1 降级规则一起改写（34,346 条，其中
     unproven 100）并重签；启动日志中该进程未运行。
   - 所有改写镜像（含内核）页哈希校验通过。
3. run201（cl69 = local-b9bf3b3，sha256 b9bf3b32…；root45 含上述 13 个
   改写镜像）：`milestone: first_frame at 169.963 s`，触摸 service 与
   replay 正常，`unlockedEnvironmentMode: home-screen`；
   **`pac_emu` 一次都没有触发（没有任何 `pac_emu` / `pac: traps=` 行），
   PAC trap 从 run200 的 10,747,904 次（最后一次计数）降为 0**。至此静态改写覆盖率与
   hackios pacstrip 一致（实际启动的 arm64e 镜像全部为普通 arm64），
   运行时兜底指令集与 hackios a64emu 一致。
   run201 跑满 1800 s，`loader_return_after expired` 正常返回，取回
   rec201.bin（RWREC003，267,657,876 B，293 帧），帧中主屏（dock +
   Search，无对话框）确认；run201 全部快照（snap 1–799）无任何
   `pac_emu` / `pac: traps=` 行。

## 45. 2026-12-15 loader identity 换 iPhone 16e（iPhone17,5 / V59AP）

- iPhone 16e 是 iOS 26.5.2 支持的最新无 Exclaves 机型：
  `iPhone17,5`，board `V59AP`，platform `t8140`（A18）。
- 取 `iPhone17,5_26.5.2_23F84_Restore.ipsw`
  （`140-26559/1BB7BFFB-0CF4-4884-8CC5-9379EAE49F35`）的
  `Firmware/all_flash/DeviceTree.v59ap.im4p`（61,571 B，Range 只读）→
  `im4p.py` + `lzfse -decode` 得 321,968 B 设备树 → `mkidentity.py` 生成
  `identity-v59ap.h`：
  - `IDENTITY_PLATFORM_NAME "t8140"`，屏幕 1170×2532@3；
  - `has-exclaves = 0`、`exclaves-enabled = 0`；
  - 属性较 n104 多 `oled-display`、`usb-c-smc-pwr`、`carplay-2`、
    `collision-sos`、`external-hdr`、`high-bandwidth-radio`、
    `hme-in-arkit`、`hme-refresh-rate`、`ringer-button-location`、
    `supports-burnin-mitigation`、`supports-lotx`、
    `supports-personal-translator`、`supports-recoveryos` 等，
    少 `disablemigration`、`supports-on-device-siri`。
- 重编 hxu loader：
  `LOADER_IDENTITY=…/identity-v59ap.h LOADER_CC=clang-15 LOADER_LINK=lld-link-15 bash arch/arm64/boot/build.sh`
  → loader.efi 96,256 B → `out/mars31.hkub.gz`（45,932 B）；
  `out/mars30.hkub.gz`（iPhone12,1 / N104AP）保留为回退。
- tree-build 的 `EventTimingProfiles` 增加 `V59.Default.plist`、
  `V59.Touch.plist`（复制 N104）；此时 tree-build 也含 `lskdP7d`
  改写版（全部 14 个原失败镜像均离线改写），重建 root45 写回 darwin。
- run202（chain31 + payload cl70，`loader_return_after=120` 短测，
  `annibale_touch_replay=2`）：
  - `GenericARMPE: platform "V59AP"`、`libignition hardware target: v59ap`；
  - `milestone: first_frame at 171.300 s`；StartWindowServer
    `initial main screen size:{1125, 2436} scale:3`（与旧 identity 相同）；
  - 触摸 replay 9 轮（126 written，0 failed）→
    `unlockedEnvironmentMode: home-screen`；
  - `Event Timing Profile for Touch: ok`（`V59.Touch.plist`；
    `V59.Pencil.plist` not found 同旧 identity 的 Pencil 提示）；
  - 无 Misconfigured Device、无 `Invalid indicator name`、无 SILManager
    abort、无 `pac_emu`（PAC trap 0）；sbmetal 注册
    `MetalPluginName=AnnibaleMetal` 正常。
- run202 结束后取回 rec202.bin（RWREC003，204,625,824 B，224 帧，
  began=171.300290000 s）：帧 94–109（约 200.5–202.0 s）白苹果→黑→主屏，
  帧 223（261.1 s）仍为主屏（dock + Search，无对话框）。
- 结论：以 `mars31.hkub.gz`（iPhone 16e）为新默认 loader identity，
  `mars30.hkub.gz`（iPhone12,1）保留回退。

## 46. 2026-12-15 主机控制通道：实时截图、guest 命令、触摸注入（run203）

目标：iOS 跑起来后主机（Claude/PC）在不重启 kernel 的情况下持续与
guest 通讯——实时截图、在 guest 里执行命令/看输出，并能操作 UI。

- **loader 邮箱（WSL hxu）**：`othercore.c` 的 `struct kernel_live`
  在 `screen_geometry` 后增加 `magic5 / cmd_seq / cmd[120]` 与
  `magic6 / inbox / inbox_size / inbox_len / inbox_seq`（magic5 =
  `0x354556494c554e58`，magic6 = `0x364556494c554e58`），与内核
  `osfmk/arm64/loader_return.c` 的 `struct loader_live` 布局一致。
  `commands.c` 新增 `oem sh TEXT`：写入 `live->cmd` 并递增 `cmd_seq`；
  kernel 侧 `loader_live_command()` 读回 `seq\nTEXT`。
  `oem screenshot` 先按 `live->screen/screen_geometry` 校验并
  `dc civac` 失效源行，再复制到 `out_buf + 32 MiB` 后作为 staged
  数据（避免 get_staged 上传期间 U-Boot 再改写源缓冲）。
- **U-Boot 状态行问题与影子帧缓冲**：U-Boot 的 `[oosexgang] host: …`
  / `sending …` / `28%` 状态行直接画在面板内存（0xEA600000）上，
  任何 host fastboot 命令都会弄脏 live 截图。内核
  `MiniIOMobileFramebuffer` 在 `start()` 分配
  `fRowBytes * fPanelHeight = 18,432,000 B` 物理连续缓冲
  （`fShotBuffer/fShotBase/fShotPhys`），
  `loader_live_screen()` 发布其物理地址；`drawRows()` 每画一行
  （unscaled 写 `px0..px0+sw`，scaled 写 `cx0..cx1`）同步复制到影子，
  bottom layer 被清空（锁屏休眠）时同步清零；`oem screenshot` 因此始终
  读到干净的 1440×3200 面板内容（与 kernel recording 的
  `ios26-home-screen-375x812.png` 一致）。
- **内核 sysctl**（`bsd/dev/star/star_platform_stubs.c`）：
  - `kern.annibale.cmd`（只读字符串）：`loader_live_command()` 返回
    `"<seq>\n<text>"`；
  - `kern.annibale.agent`（可写字符串）：把内容经 `IOLog("AGENT %s\n")`
    写入内核日志环，host 用 `oem log`/`get_staged` 取回。
- **guest 守护进程 `annagent`**（`userland/annagent.c`，镜像内
  `/usr/libexec/annagent`，69,888 B，Mac `clang -target
  arm64e-apple-ios16.0 -O2` 编译 + ad-hoc codesign + zeta 离线改写
  platform 26，46 edits，cdhash `393138fc…`）；根镜像
  `/System/Library/xpc/launchd.plist` 的 `LaunchDaemons` 字典加入
  `/System/Library/LaunchDaemons/com.hakios.annagent.plist`
  （`Label com.hakios.annagent`，`RunAtLoad/KeepAlive`；
  同时安装同名 plist 文件）。旧的 plist 文件本身不足以启动，必须进
  launchd 缓存字典。
  每 200 ms 轮询 `kern.annibale.cmd`，以
  `AGENT <seq> S start` / `O <line>` / `E rc=N` 帧回传输出（启动时
  `AGENT 0 R annagent ready`）。内置命令：`ls [-l]`、`cat`、
  `hexdump`、`echo`、`id`、`uname`、`stat`、`sysctl`、`ps`、`df`、
  `exec PROGRAM ARGS…`，以及触摸/按键注入
  `tap X Y [ms]`、`swipe X1 Y1 X2 Y2 [steps] [step-ms]`、
  `button 1|2|3|4 [ms]`（1 侧键/电源、2 音量+、3 音量−、4 Home）、
  `down/move/up X Y`；坐标是逻辑显示 1125×2436 像素，写
  `/dev/annibale-touch` 结构体 `struct annibale_touch`。
- **host 工具 `tools/iosctl.py`**：
  - `iosctl.py sh "CMD"`：校验 ≤118 B，`oem sh CMD` 通过邮箱下发，
    轮询 `oem log` 解析最后一个 `AGENT 0 R annagent ready` 之后的
    AGENT 帧，打印 `O` 行并返回 guest rc（`set -e` 可用）；
  - `iosctl.py shot out.png`：`oem screenshot` + `getvar screen` +
    `get_staged` + `tools/fb2png.py`；若拿到全零帧
    （屏幕休眠）自动执行 `button 1` + 底部上滑解锁后重拍；
  - `iosctl.py log [pattern]`、`iosctl.py stop`。
- **run203（chain33 = `out/mars33.hkub.gz` 46,046 B，payload
  `payload-ios26cl72.bin` 12,340,640 B，内核本地 Mac
  `local-9f16058`，sha256 `9f16058c4470ee35…`，root45 7,645,552,640 B，
  part1 md5 `a0c3b2c4…`，part2 md5 `7f793a5d…`）**：
  - 13:31:38 `oem run`，`milestone: first_frame at 175.188 s`；
    `EXECDBG: loading /usr/libexec/annagent … ncmds 19`，
    `AGENT 0 R annagent ready`；
  - 实测 `sh "id"` → `uid=0 euid=0 gid=0 egid=0 pid=83`；
    `ps`（289 进程）、`df`、`ls /`、`cat`、`stat`、
    `sysctl hw.memsize` → `8320450560 (0x1eff00000)`、
    `exec /usr/bin/vm_stat` 正常返回 rc=0，错误命令返回 `(rc=1)`；
  - live 截图：`button 1` 后 `shot` 得 1440×3200 锁屏
    （`docs/shots/ios26-live-lock-screen-1440x3200.png`，75,867 B），
    上滑解锁后 `shot` 得主屏
    （`docs/shots/ios26-live-home-screen-1440x3200.png`，45,639 B），
    无 `[oosexgang]` 文本，画面与 kernel recording 主屏一致；
  - UI 操作：`swipe 562 2350 562 600 12 8` 解锁；
    `tap 562 2064`（Search）触发加载 spinner，
    证明 `/dev/annibale-touch` 注入到达 SpringBoard；
    锁屏约 10 s 休眠、主屏约 60 s 自动休眠，`iosctl.py shot` 自动
    休眠唤醒复测通过（全零帧 → button 1 + swipe → 主屏）；
  - `kern.annibale.cmd` 序号每次 loader 重启从 1 开始，而 loader 日志
    环保留旧 run 的 AGENT 行，`iosctl.py` 通过只解析最后一次
    `AGENT 0 R annagent ready` 之后的内容隔离旧 run。
- 代码变更（mars-ios26-port）：新增 `patches/ci-agent.patch`
  （loader_return.c、MiniIOMobileFramebuffer.cpp、
  MiniFramebufferRows.inc、star_platform_stubs.c）、
  `.github/workflows/build-xnu.yml` 应用该 patch、
  `userland/annagent.c`、`tools/iosctl.py`；Mac `sync_star.sh` 的
  copy 列表加入 `iokit/Kernel/MiniFramebufferRows.inc`。
- 未做/后续：`oem sh` 邮箱目前 cmd[120]，每次命令需串行；
  网络通道（USB/网络双向）与文件上传尚未加；SpringBoard 自动锁屏
  可在 guest 偏好里关闭以免 host 每次唤醒。

## 47. 2026-12-15 持久化 /private/var、主机文件上传与四种安装方式（run204–206）

目标：把「安装软件」的四条路做进本移植——TrollStore IPA、Sileo +
Procursus rootless、直接放 `/Applications`、App Store（sapd +
FairPlay/StoreKit 注入）——并让 `/private/var` 跨重启保留。

### 47.1 内核：standalone UFS 写与 darwin 尾部数据卷（`patches/ci-varwrite.patch`）

- `bsd/dev/star/annibale_ufshc.c` 新增
  `annibale_ufshc_standalone_write(lun, offset, src, len)`：走本内核自带的
  控制器单槽（`hc_standalone_slot`），按 256 KiB 块（`per = 256 KiB / 4 KiB`）
  循环，`hc_make_write` 填 UPIU（WRITE(10)，tag = slot number）→
  `memcpy(s->data, src)` → 清读缓存窗口（`hc_standalone_cache_blocks = 0`）
  → `ufsphy_slot_run(..., "standalone write")`；全程持有 `hc_lock`；只接受
  4 KiB 对齐的 offset/len，lun 仅 0。
- `annibale_ufshc_rw.inc` 的 `ufshc_write()` 开头：
  `if (hc_standalone_active) return annibale_ufshc_standalone_write(...)`；
  `annibale_ufshc.h` 加声明。
- `annibale_ufs_rw.inc` 的 `ufs_write()` 去掉 standalone 的 `EROFS`
  早退；`annibale_ufs.c` 的 `ufs_standalone_setup()` 解析 boot-arg
  `ufs_write=1`：当存在 `darwin` 分区且容量 > 12 GiB 时把 `darwin` 尾部
  第 3145728 块（12 GiB）起当作数据卷：
  `page->write_part_plus_one = darwin+1`、`page->write_first = 3145728`、
  `ufs_var_in_darwin = true`、`ufs_var_base_bytes = 12 GiB`、
  `ufs_var_bytes = ufs_darwin_bytes - 12 GiB`、`ufs_darwin_var_bytes =
  ufs_var_bytes`（`kern.annibale.darwin_var_bytes = 12884901888`）。
  读仍走 `ufs_read_native → ufshc_read → annibale_ufshc_standalone_read`，
  写走 `ufs_write → ufshc_write → standalone_write`。
- `ramfs` 的 `annibale_ufs_var_io(true, ...)` 因此直接落盘；
  `ramfs_disk_mount` 在 `/private/var` 挂载时自动发现 `annibale_ufs_var_info`。

### 47.2 内核：inbox 与启动自愈（`patches/ci-inbox.patch`、`patches/ci-varfix.patch`）

- `ci-inbox.patch`：
  - `osfmk/arm64/loader_return.c` 的 `loader_live_inbox()` 在读取
    `loader_live.inbox_len/inbox_seq` 前 `dc civac` 这两行、读到长度后
    `dc civac` 整个 16 MiB `loader_inbox` 区间：loader 在另一个核上写
    inbox，本核缓存行可能是旧的。
  - `bsd/dev/star/star_platform_stubs.c` 新增 `kern.annibale.inbox`
    （`CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_ANYBODY`）：输出
    `"SEQ LEN\n"` + LEN 字节。
- `ci-varfix.patch`：
  - `bsd/miscfs/ramfs/ramfs_disk_mount.inc`：空元数据首次挂载时
    `rm_seed_done = true`、`ramfs_var_seed_done = 1`，并立即调用
    `ramfs_disk_sync(rm)` 写入 generation 1 检查点（两个槽）。原逻辑要求
    用户态先「unpack seed」再置 `kern.annibale.var_seed_done=1`，否则
    1.5 s 周期元数据同步永不启动、重启后数据卷仍是空的（cl76 首启就因此
    丢失了正在拷贝的 `/private/var/jb`）。
  - `bsd/dev/star/annibale_ufshc.c`：`ufsphy_slot_run()` 在 `IOSleep(1)`
    之前先做与 `hc_standalone_fetch` 相同的 100000 次紧自旋（原实现每次
    命令至少睡 1 ms）；`annibale_ufshc_standalone_write()` 增加
    `hc_standalone_writes/bytes/us/errors` 统计，每 1024 次写一行
    `ufsphy: standalone writes: N, KiB, us each, ... errors E`，出错打
    `ufsphy: standalone write: error ...`。

### 47.3 loader：`oem push` + mars34（iPhone 16e identity）

- WSL `/root/star26/hxu/arch/arm64/boot/src`：
  - `usb.c` 新增 `download_to_inbox`；
  - `commands.c`：`oem push`（无内核运行/无 inbox 时 FAIL，否则置位、
    清 ramdisk/patch 目标）；busy 时 `(!download_to_inbox &&
    starts_with(cmd, "download:"))` 才拒绝；`getvar:max-download-size`
    在 inbox 模式返回 `running_live->inbox_size`（16 MiB）；`download:`
    目标为 `running_live->inbox + running_slide`（物理地址，偏移来自
    loader 侧 `kernel_live` 结构）；收完后按顺序
    `clean_dcache(data)` → `inbox_len` → `dmb ish` → `clean_dcache(len)` →
    `inbox_seq++` → `dmb ish` → `clean_dcache(seq)` → `OKAY`。
  - loader 必须用 clang-15 编译：`LOADER_CC=clang-15`（clang-14 的
    integrated assembler 报 `fixup value out of range`）。
  - **identity 陷阱**：`build.sh` 默认用 `identity.h`，它是 iPhone18,2
    占位头；直接 `bash build.sh` 生成的 loader 会让 SpringBoard 在锁屏后
    以未捕获异常 `CASecureIndicatorLayerInvalidName: Invalid indicator
    name Camera` 反复 SIGABRT，launchd 报 `rebooting due to critical
    process crashes: SpringBoard` 并 `haltRestart(1)` 返回 loader（cl76
    首启即如此）。必须
    `LOADER_CC=clang-15 LOADER_IDENTITY=$PWD/identity-v59ap.h bash build.sh`
    → loader.efi 97,792 B，`iPhone17,5`/`V59AP` 在镜像内；输出
    `out/mars34.hkub.gz`（46,317 B）。正确 identity 下日志
    `GenericARMPE: platform "V59AP"`，无该异常。

### 47.4 annagent、iosctl 与 root 镜像

- `userland/annagent.c`（Mac `clang -target arm64e-apple-ios16.0 -O2`
  + `codesign -f -s -` + zeta `rewrite_one.py`，87,056 B，66 edits，
  cdhash `655815b2…`）：
  - `main()` 设置 `PATH=/var/jb/bin:/var/jb/usr/bin:/var/jb/usr/sbin:
    /var/jb/sbin:/bin:/usr/bin:/sbin:/usr/sbin`，`send "R annagent ready"`
    后 fork 子进程执行 `jb_prepare()`；
  - `jb_prepare()`：`/private/var/tmp/ipa`；若
    `/private/var/jb/.annprep` 不存在则把 `/jb`（130 MB，6926 项）完整
    复制到 `/private/var/jb` 并写 marker；创建
    `var/mobile/Library/{Caches,Preferences}`、`Documents`、
    `var/lib/apt/sileolists{,/partial}`；`jb_own_tree()` 把
    `var/mobile` 与 `sileolists` 递归 `lchown(501,501)`（Sileo 的
    SQLite/cache 需要）；`jb_run_prep()` fork 执行
    `/var/jb/bin/sh /var/jb/prep.sh`，输出以 `AGENT 0 L prep: ...`
    行写入内核日志；
  - 新内置命令 `pull PATH`：`sysctlbyname("kern.annibale.inbox")`
    读 `SEQ LEN\n` + 数据，校验长度后写到 PATH，返回
    `pulled N bytes (seq S) to PATH`。
- `tools/iosctl.py` 新命令 `push LOCAL REMOTE`：检查 1..16 MiB 与 118 字节
  邮箱上限 → `fastboot oem push` → `fastboot stage LOCAL` →
  `oem sh "pull REMOTE"`。实测 3,803,635 B 用时 1.7 s，guest md5 与主机
  一致。Git Bash 下绝对路径 REMOTE 会被 MSYS 路径转换改写，需
  `MSYS_NO_PATHCONV=1`。
- root45 重建（7,961,620,480 B；split part1 md5
  `2578887f01744861df528c9cd5c2394a`，part2 md5
  `81601622f5487e0071ef5594e0a59f21`，tail md5 `7582a154…`，写入 darwin
  校验 OK）：
  - `/Applications` 恢复 260 个系统 app（`/mnt/osimg/root/Applications`
    排除 `*.appex` + `staged_system_apps/*` 移入），无 appex；
  - `/jb` = Procursus rootless（130 MB）；`/Applications/Sileo.app`；
  - `/annibale/Applications/TrollStore.app`（重写后的 `TrollStore`
    289,072 B + `trollstorehelper` 163,920 B）、`/annibale/bin/`
    与 `/bin/trollstorehelper`；
  - `/bin` 符号链接：`sh chmod cp mkdir mv rm ln ls cat dpkg dpkg-query
    apt apt-get uicache uiopen → /var/jb/usr/bin/*`（保留 `df`、setuid
    `ps`）；
  - `/System/Library/LaunchDaemons/com.hakios.annagent.plist` 以及
    launchd 缓存 `/System/Library/xpc/launchd.plist` 中的
    `LaunchDaemons` 条目（annagent + 后来的 TrollStore watch）。
- root46（7,961,989,120 B）在 launchd.plist 缓存、LaunchDaemons 目录新增
  `com.annibale.trollstore`: `/annibale/bin/trollstorehelper watch`
  （RunAtLoad/KeepAlive）。

### 47.5 run204：cl77 首启（空 ANNFS 元数据 → 建卷 + 写穿）

- loader mars34（identity-v59ap），payload `payload-ios26cl77.bin`
  （local-varfix 内核，`ufs_write=1 ufs_standalone=1 root_unsealed=1
  loader_return_after=1200 hv_wdt_pet=1 annibale_touch_replay=2`），
  root35 ramdisk（GPU 固件）。
- 日志要点：`GenericARMPE: platform "V59AP"`；
  `ufs: standalone: darwin tail (blocks 3145728..) is the data volume`；
  `ufsphy: standalone writes` 每 1024 次一行——启动 + jb 拷贝共 89,088
  次写、1,735,000 KiB（约 1.7 GB）、平均 91 µs/次、等待 35 µs、
  **errors 0**（含 3.8 MB ×2 IPA 上传后更晚）；
  `AGENT 0 L jb: copying /jb to /private/var/jb` → `jb: copied` →
  `prep done rc=0`；`milestone: first_frame at 177.125 s`；
  `lockScreenVisible: 1` → `unlockedEnvironmentMode: home-screen`；
  无 `Invalid indicator name` / CASecureIndicatorLayerInvalidName /
  SpringBoard 重启。
- 主机上传与离线 dpkg：`push test-hello.deb /private/var/tmp/test-hello.deb`
  → `sh "sh dpkg -i /private/var/tmp/test-hello.deb"` → 安装
  `com.annibale.hello 1.0`，`cat /var/jb/usr/share/annibale-test/hello.txt`
  → `hello from a pushed deb`，`dpkg-query -W` 返回 1.0（dpkg 对预装包
  打印 files-list 警告，不影响安装）。
- TrollStore：
  - `exec /bin/trollstorehelper register-system` → 创建
    `/private/var/containers/Bundle/Application/10E4644C-…/TrollStore.app`
    + `_TrollStore` marker + `.annibale-source-sha256`；
  - 原版 Sileo IPA（bundle id `org.coolstar.SileoStore`）被拒
    `179`：`/Applications/Sileo.app` 已作为系统 app 注册，TrollStore 的
    immutable 列表包含它；改用改 id 的 `test2.ipa`
    (`com.annibale.sileotest`) → `trollstorehelper install` 成功，装入
    `/private/var/containers/Bundle/Application/E2847E61-…/Sileo.app`；
    `trollstorehelper list` 列出 `com.opa334.TrollStore` 与
    `com.annibale.sileotest`；`open` 在锁屏时报
    `FBSOpenApplicationErrorDomain code 7 ("Locked")`，解锁后成功启动
    SileoTest（截图 `docs/shots/ios26-trollstore-installed-sileotest-1440x3200.png`、
    `ios26-sileo-featured-1440x3200.png`）。
- 直装 `/Applications`：`trollstorehelper open org.coolstar.SileoStore`
  （走 LSApplicationWorkspace 打开 `/Applications/Sileo.app`）弹出系统
  Sileo 通知授权框并进入 Featured 界面；点 home 屏 App Store 图标后
  `com.apple.AppStore`（pid 2281）为 `running-active-Visible`、
  `appstored` (2287) 打开 AppleKeyStore，界面为白屏（无网络驱动，无法
  登录/下载）。

### 47.6 run205：第二次启动验证持久化

- `iosctl.py stop` 返回 loader，重新 stage cl77 + root35 后 `oem run`。
- 日志/状态：`kern.annibale.var_disk_loaded = 1`、
  `kern.annibale.var_seed_done = 1`；annagent 22 s 内就绪；
  `dpkg-query -W com.annibale.hello` → `1.0`；
  `cat .../hello.txt` → `hello from a pushed deb`；
  `/private/var/tmp/ipa/{test-Sileo.ipa,test2.ipa}` 仍在；
  `/private/var/containers/Bundle/Application/` 中两个容器仍在；
  `/private/var/jb/.annprep` inode 仍为 22375（未重新拷贝）；
  主屏真实图标从持久化的 iconservices 缓存渲染
  （`docs/shots/ios26-home-persisted-var-1440x3200.png`）。

### 47.6b run206：root46 与 TrollStore watch 守护进程

- root46（7,961,989,120 B，part1 md5 `0a31d4656ffdafd539ce3c2f42861dbc`，
  part2 md5 `329f957b05a66188a5fc6f02348313f3`，tail md5
  `f24a985c228a808b969090cac03c606e`，写入 darwin 校验 OK）在 launchd
  缓存中加入 `com.annibale.trollstore`（`/annibale/bin/trollstorehelper
  watch`）。写入只覆盖前 7.96 GB，12 GiB 起的 ANNFS 数据卷不受影响。
- 重启（chain34 + cl77 + root35）：`var_disk_loaded=1`、`var_seed_done=1`；
  `ps` 中 pid 83 `/annibale/bin/trollstorehelper watch`、pid 84
  `/usr/libexec/annagent`；旧的 dpkg 包、TrollStore 容器仍在。
- 主机 `iosctl.py push test3.ipa /private/var/tmp/ipa/test3.ipa`
  （`com.annibale.watchtest`）：watch 在 2 s 轮询内自动签名安装到
  `/private/var/containers/Bundle/Application/8ED59788-…/Sileo.app` 并删除
  IPA；随后 test2.ipa 被同名更新并删除；原版 Sileo IPA
  （`org.coolstar.SileoStore`，immutable）安装失败留在目录中（预期）。

### 47.7 四种安装方式现状

| 方式 | 状态 | 说明 |
|---|---|---|
| 1. TrollStore IPA | 已实机验证（离线） | `trollstorehelper install/open/list/register-system` 可用；IPA 由主机 `iosctl.py push` 经 inbox 送达（≤16 MiB）；root46 的 `watch` 守护进程可自动安装 `/private/var/tmp/ipa/*.ipa` |
| 2. Sileo + Procursus rootless | 已实机验证（离线） | `/var/jb` 持久化，`dpkg -i` 安装推送的 `.deb`；Sileo GUI 正常；无 Wi-Fi/网络驱动，在线源无法刷新 |
| 3. 直接 `/Applications` | 已实机验证 | 恢复 Apple 系统 app，LS 登记并在 home 屏显示，Sileo/App Store 可直接启动 |
| 4. App Store（sapd / FairPlay） | 部分 | `AppStore.app` 可启动、`appstored` 运行；原生登录/购买/安装依赖网络 + SEP/FairPlay（本移植均无），不可行；替代路线是主机端用 ipatool（需主机网络）下载解密 IPA，再走方式 1 |

- 备注：`libobjc-trampolines.dylib` 是 zeta 改写的 arm64 版，arm64e 的
  cache 进程（PosterBoard）加载它会报
  `incompatible architecture (have 'arm64', need 'arm64e')` 并退出（不影响
  SpringBoard 主流程）；后续可做 arm64+arm64e fat 版或原 arm64e 版。
- USB 在多次大帧 `get_staged` 后偶发 wedge（error 31）；用 PowerShell
  `Get-PnpDevice ... 'VID_18D1' | Disable-PnpDevice/Enable-PnpDevice`
  复位后即可恢复，loader 与内核都继续运行。

## 48. 2026-12-15 8 核 CPU 与 840 MHz 失败定位（run207–run214）

### 48.1 8 核 CPU

- loader 的 `oem run` 在 payload cmdline 带 `cpus=8 bootcpu=7` 时把 7 个核交给
  内核（loader 自己占着 core 0）：`GenericARMPE: 7 of 7 processors are running`，
  `sysctl hw.ncpu` = 7；8 个物理核中 kernel 可用 7 个，当前 loader 下 7 是上限。
- payload `cl78`（local-varfix 内核，`cpus=8 bootcpu=7`，GPU 钉 778）：
  锁屏渲染正常，触摸滑动解锁到主屏，7/7 进程活跃，无 panic/crash。
- star 参考实现的 `small_cores_after=28` 延迟在本移植是死代码：
  `l2_access_penalty` 未从 loader 设备树 `small-core` 属性填充，7 个核同时启动。

### 48.2 840 MHz 失败定位

结论：不是 11 Pro 过热烧硬件/PMIC 损坏，也不是 840 这一档本身；是**动态降频**
（`star_gpu_speed_tick()` 在空闲 500 ms 后下一次提交前发 HFI_GX_BW_PERF_VOTE）
在磁盘根（`rootdev=disk1s1`）用户态负载下切到低 OPP 时，GMU 回复 ACK 后 GPU
core 卡死（competing core 停止，RBBM_STATUS 变、cp fault 0、SMMU 正常），
不是热积累。

实测（均 local-varfix 内核，8 核，磁盘根，除注明外 `gpu_pdc` 默认 1）：

| 配置 | 结果 |
|---|---|
| 钉 840（`adreno_speed=10 adreno_speed_floor=10`） | 稳定，420+ 提交 |
| 钉 540（`speed=5 floor=5`） | 稳定，提交 242 done（t61） |
| 840→778 / 738 / 676 | 正常（各 1 次换频，长跑） |
| 840→608（floor=6） | 挂：submission 23 OUTSTANDING `status 0xef95e7` |
| 840→608 + `gpu_pdc=0` | 正常：`speed is now 608 MHz`，提交 51 done，t49+（90 s 窗口） |
| 840→540（floor=5） | 挂：submission 6 OUTSTANDING `status 0xc10de5` |
| 840→540 + `gpu_pdc=0` | 仍挂：同样 submission 6 `0xc10de5` |
| 778→540（floor=5） | 挂：submission 6 `0xd70505` |
| 540→315（floor=1） | 挂：submission 22/24/27 OUTSTANDING；投票后 5 ms 延迟无效 |
| 840→315（无 floor） | t12 左右整机回 Android |

对照实验（定位变量）：

- 同一 local-varfix 内核 + 旧 cmdline/root35（`rootdev=md0`，v4m 旧 root 镜像）：
  540→315 正常（旧 91b06d2 payload `cd` 与当前内核 `cl79y` 都跑到 t155，
  submission 7 done；315 下 Q6 13783 words 重帧也完成）。
- 同一磁盘根 + `cpus=4`：仍挂（submission 24），排除 CPU 核数。
- 当前 cmdline 用 `rootdev=md0` 配旧 root35：正常（含 touch/ufs/8 核参数）。
- 钉 315（`speed=1 floor=1`）磁盘根启动：step 17 初始速度投票 GMU 不回复
  （`fw_init_result 0x100` 即 GMU_STARTED，不是失败位）；GPU 未起，系统继续软件渲染。
- `gpu_acd=1`（HFI ACD 表 + feature ctrl 在 CORE_FW_START 之前）：表/特性被
  GMU 接受，但随后 speed vote 不回复，同 fw_init_result 0x100，不可用。

PDC 说明：步骤 16 原本写 `PDC_GPU_SEQ_START_ADDR=0`、`PDC_GPU_ENABLE=0x80000001`；
bootloader 已留下 `seq_start=0x21`、`enable=0x80000001`。`gpu_pdc=0` 跳过写，
保留 bootloader 的 0x21；它修好了 840→608，但不修 840→540，故 PDC 序列不是唯一
原因。当前建议：840 若启用动态，只下到 floor=6（608）并加 `gpu_pdc=0`；仓库默认
仍保持钉 778（`adreno_speed=9 adreno_speed_floor=9`）。

后续线索：挂死依赖根文件系统/用户态（磁盘根 vs 旧 root35 的负载或命令提交时序），
下一步对比磁盘根用户态 GPU 驱动/提交序列与旧 root35 的差异，并查 GMU 切低 OPP
（SVS_L1 及以下）与 AOSS/PDC、ACD 的交互。

## 49. 2026-12-15 修复设置/组件打不开与卡顿：libobjc-trampolines fat（root47）

- 现象：主屏卡顿，Settings 点开即退出，天气/日历小组件一直 "Waiting..."。
- 原因：磁盘 root 的 `/usr/lib/libobjc-trampolines.dylib` 被 zeta 静态降级成只有
  arm64 slice；arm64e 的 `Preferences`、`Spotlight`、`WidgetRenderer_Default`、
  `PosterBoard` 等进程在 `dlopen` 时报
  `incompatible architecture (have 'arm64', need 'arm64e')` 后 SIGABRT
  （domain objc code 1 / exit 128）。SpringBoard 每秒重试 Spotlight 和
  widget 启动，导致卡顿。Sileo（arm64）不受影响。
- 修复：构造 arm64+arm64e fat dylib（arm64 slice 用 tree-build 现有降级版，
  arm64e slice 用 Dec 10 签名的原版；代码均为无 PAC 的普通 arm64 指令）。
  把 fat 文件放进 WSL `tree-build/usr/lib/libobjc-trampolines.dylib`，用
  `mkapfs_lowmem.py` 生成 root47（7,962,001,408 B），split 成
  `root47-1.bin`（4,026,531,840 B，md5 `66beb5bcd90c92aecc8d0ab47a7c620f`）
  与 `root47-2.bin`（3,935,469,568 B），从 Android `su -c dd` 写 darwin
  （part1 + part2 seek=960），回读 md5 OK。
- 验证（chain34 + cl78 + root35）：guest
  `/usr/lib/libobjc-trampolines.dylib` = 99,168 B；`launch failed` 0 条、
  `Library not loaded` 0 条；`Preferences`（Settings）、`PosterBoard`、
  `WidgetRenderer_Default`、`Spotlight` 均正常运行，Settings 主界面显示
  正常（设置项图标部分仍缺图标服务渲染，但可打开）。

## 50. 2026-12-15 动画卡顿/残影/割裂定位：CPU 844 MHz、写合并内存读回（ci-cpufreq / ci-fbperf / ci-gpuwait）

用户反馈主屏动画卡顿、残影、割裂。逐项实测：

1. **CPU 没有调频驱动，卡在 bootloader 留下的 844 MHz**。`annibale_input_init`
   里没有任何 cpufreq 代码；guest 里编译 `cpubench2`（8 个依赖 add 链）实测
   单线程 842 Mops/s；同一二进制在提频后 2684 Mops/s（X1 2.84 GHz）。
   修复（`patches/ci-cpufreq.patch`）：`annibale_input.c` 增加
   `annibale_cpufreq_raise()`，按 `lahaina.dtsi` `qcom,cpufreq-hw-epss`
   （0x18591000/0x18592000/0x18593000，表 0x100 每行 4 字节，状态 0x320）
   把三个域都写到频率表顶行，默认开（`cpufreq=0` 关闭）。实测日志：
   `cpufreq: domain 0 ... row 12 -> 15 (1804 MHz)`（首次）、
   `domain 1 ... 15 (2419 MHz)`、`domain 2 ... 18 (2841 MHz)`，读回一致。
2. **帧缓冲写回时从 write-combined 面板内存读回**。`MiniFramebufferRows.inc`
   的 `drawRows` 先把缩放行写进 `to`（`ml_io_map_unmappable` 的 VM_WIMG_WCOMB
   映射），再 `memcpy(fShotBase, to, ...)` 读回整帧（10 MB/帧 uncached 读）；
   P34 探针（`gProbe=1` 常开）也读面板内存并每帧打两行 IOLog。
   修复（`patches/ci-fbperf.patch`）：有 `fShotBase` 时先缩放/写入
   `fShotBase`（cacheable），再 `memcpy` 到面板内存；`unscaled` 路径同样从
   源行直接写两处；`gProbe = 0`。全屏滑动时 driver 时间由 23–55 ms/帧降到
   ~2–5 ms/帧。
3. **GPU 完成中断从不触发**：`annibale_gpu_irq` 已 attach 但统计一直是
   `0 completion interrupts`，`annibale_gpu_pause` 每轮睡满 2000 µs 才看一次
   fence。修复（`patches/ci-gpuwait.patch`）：`GPU_ASK_LONGEST_US` 2000→300。
   空闲等待 2.35 ms→0.25 ms。

效果（cl80i/cl80j，磁盘根 root47，7 核）：解锁等动画窗口出现 60 fps
（`from one frame to the next: 82 under 18 ms, half under 17 ms`）；
`fb_filter=2 fb_threads=4` 时全屏滑动明显好转。仍存在：
- 单缓冲（`fb_flip=0`）导致撕裂；`fb_flip=2` 的 DPU 代码是 SM8750 的
  偏移，未在 SM8350 验证，不启用。
- 全屏滑动时仍有约 60 ms 级 commit：`rwa_flush` 等 GPU fence，
  `the GPU worked 6–8 ms`/提交、每提交约 2 次 `gpuWait`（6–10 ms 级）。
- Settings 冷启动偶发被 FrontBoard watchdog 杀（`watchdog provision violated`）。

当前 payload `cl80j` = `local-cpufreq3` 内核 + cmdline 追加
`fb_filter=2 fb_threads=4`。


## 51. 2026-12-15 电源键不亮屏：面板亮度停在 bootloader 值（ci-dcs）

- 现象：锁屏休眠后按电源键，iOS 正常唤醒（backboardd `Off->ActiveOn`，WindowServer
  恢复 swap，截图/阴影帧有主屏画面），但实体屏幕看起来全黑不亮。
- 定位：让 loader 截图直接读面板物理内存 `0xEA600000`（临时 `fb_live_phys=1`），
  唤醒期间读到的就是锁屏/主屏内容，说明内核帧确实在面板内存里、DPU 也在扫描
  （INTF1 帧计数 +6/100ms，60Hz）。再用只读 DCS（`fb_dcs=2`）读面板：
  - DSI0 `HW_VERSION=0x20050000`（SM8350 DSI v2.5），ctrl `0x1f5`（command mode on），
    寄存器偏移与 `dsi_ctrl_hw_cmn` 一致；
  - DCS 0x0A（RDDPM）返回 `0x9c`，面板处于 display on / sleep out；
  - DCS 0x52（brightness）返回 `0x00e1`（225）：bootloader 留下的亮度很低（约 11%），
    而 cmdline `fb_dcs=0 fb_dim=0` 下内核从不改面板硬件亮度；`MiniAppleARMBacklight`
    只更新软件亮度并打日志（`not darkened`），所以休眠后/亮屏时面板一直停在 225，
    看起来不亮。
- DCS 写测试（`fb_dcs=3` 探针）：写 `0x7ff` / `0xfff` / `0x1a5e` / `0x35a` 后读 0x52
  全部原值返回（面板 DBV 寄存器 ≥13 bit，写后读回一致）。
- 修复（`patches/ci-dcs.patch`）：
  - `MiniFramebufferDCS.inc`：接受 DSI v2.5（0x2005，SM8350）与 v2.9（0x2009）；
    `fb_dcs` 只读 INTF1 帧计数时不再调用 `flip_clocks()`（SM8750 dispcc 偏移在
    SM8350 不安全；loader 已把显示时钟开着）；K2 面板正常上限用
    `DCS_PANEL_MAX=0x7ff`（`qcom,mdss-dsi-bl-max-level`，对应 `kBLValueMax`），
    DCS 限速按 60Hz（16667 µs）。
  - `MiniAppleARMBacklight.cpp`：`kBLValueMax` 0x1a5e → 0x7ff（mars K2）。
  - `MiniFramebufferFlip.inc`：`flip_start` 只在 fb_flip/fb_dim 时碰 dispcc 时钟。
  - payload cmdline：`fb_dcs=4`（同时保留 `fb_filter=2 fb_threads=4`）。
- 验证（cl80p = local-dcsprod 内核 + root35/root47 + 8 核 + GPU 778）：
  - 启动：`dcs: DSI0 version 20050000 ...`、`read 52 -> 2047`、`brightness goes to the panel`；
    iOS 取 NVRAM 亮度 140 nits → `dcs: write #2 51 02 be`，
    `check 1 of 8: panel reads 702 ... (same)`。
  - 亮度变化/休眠：backboardd 亮度 274→…→5 nits 一路写 DCS，读回 same。
  - `button 1` 休眠后再次 `button 1` 唤醒：`Off->ActiveOn`、swap 恢复 layer 0x1、
    亮度 25→99→119 nits，`dcs: write ...` 读回 same（`check 5..8`）；唤醒后截图主屏正常。
  - `fb_dcs=4` 后 `IOMFBBrightnessLevel` 由面板 DCS 0x51 直接执行，mixer 保持全亮
    （日志 `not darkened`）；休眠时 iOS 请求 0 nits，驱动跳过写 0，屏幕由空白 swap 清零为黑。


## 52. 2026-12-16 撕裂与卡顿：SM8350 DPU 双缓冲（ci-flip）

参考 `hackios-redmi-k90-annibale`（SM8750，DPU 12.0，120 Hz）的结论：撕裂用
`fb_flip=2` 双缓冲（splash 区第二块缓冲轮流显示），卡顿用 `fb_beat=0`（GPU
完成立即显示）、GPU 满频、`fb_threads` 与 120 Hz 节拍。移植到 mars（SM8350，
DPU 7.0，面板由 loader 以 60 Hz 驱动）：

- **DPU 7.0 偏移核对**（mainline `dpu_7_0_sm8350.h`）：ctl_0 0x15000、VIG0-3
  0x4000..0xa000、DMA0-3 0x24000..0x2a000（只有 8 条 pipe，没有 dma4/5）、
  LM 0x44000、INTF_1 0x35000（DSI0）、SSPP 寄存器偏移与 flush 位都与 star 代码一致。
  `fb_flip=1 fb_noclk=1` 只读探查（`cl80u`）得到 loader 的配置：
  - ctl0：`intf 0x2`（INTF_1=DSI0）、`fetch 0x30000`（VIG0+VIG1 在取数），
    `layers 01000005 01000028`（VIG0 在 LM0、VIG1 在 LM1，各 720x3200 并排）；
  - vig0：`src 0c8002d0 at 00000000 out 0c8002d0 at 00000000 addr ea600000
    stride 00001680 format 000237ff op 80000000`；
  - vig1：同尺寸，`src_xy x=0x2d0`（右半屏），`addr ea600000`；
  - intf1：`frames 41369 -> 41381` / 200 ms（60 Hz），TE 驱动 command mode。
  以前 `fb_flip=1` 崩溃是因为遍历了 SM8750 的 10 条 pipe（读 dma4/dma5）；
  现在 pipe 是否存在由 `CTL_FETCH_PIPE_ACTIVE` 位决定（fetch_tbl：VIG0-3 位 16-19，
  DMA0-5 位 0-5），不再读未开时钟的 pipe。
- **第二块缓冲 B 的位置**：splash 区 `0xEA600000` 只有 `0x2300000`（35 MiB =
  36,700,160 B），两块 1440x3200x4（18,432,000 B）共需 36,864,000 B，差 163,840 B。
  B 放在 `0xEB794000`（4 KiB 对齐，不再 1 MiB 取整），到 `0xEC928000`，末尾
  163,840 B 落在紧随其后的 `dfps_data_region`（`0xEC900000`..`0xECA00000`）里。
  `flip_start` 在首次写 B 前保存这段 dfps 数据（`dfpsSave`），quiesce/poweroff 时
  写回。显示走 apps_smmu（DT `iommus = <&apps_smmu 0x820 0x402>`，fault 配置
  `non-fatal`）；实测切到 B 后 DPU flush 正常清零、INTF 帧计数继续走（见下）。
- **时钟**：`flip_clocks()` 的 dispcc/GCC 偏移是 SM8750 的，SM8350 不安全；loader
  让显示常开、时钟已开，所以 `fb_noclk` 默认改为 1，mars 不再写 dispcc。
- **节拍与缩放**：
  - `fb_beat=0`：GPU 完成后立即显示，不再等驱动节拍（实测每帧省 ~8-9 ms）。
  - `fb_filter=2` + `FAST_FRAMES=0`：任何到来的帧都用最近邻画（mars 实测 ~8-9 ms），
    只有停帧 40 ms 后的 settle 才双线性重画（清晰静态）。原 `FAST_FRAMES=2`
    让停顿后的前两帧（手势第一帧、或渲染慢于 40 ms 时的每一帧）都走双线性，
    mars 上单帧 16-30 ms，是滑动卡顿的直接来源。
  - `fb_pri=92`（presenter/helper 线程优先级）、`adreno_speed=10
    adreno_speed_floor=10`（GPU 840 MHz，speed 10/10，稳定）。
- **验证**（`cl81a`/`cl81d`/`cl81e`/`cl82a`，fast restart 复用 ramdisk）：
  - `cl80v`（fb_flip=2 fb_noclk=1）起：`ctl0, pipes 0x3 (flush 0x20003); frames
    flip between 0xea600000 and 0xeb794000`，`163840 bytes of the dfps data ...
    saved`；连续翻页后 `flip: 257/513 frames flipped, 0 flips not taken within
    40 ms`（CTL flush 全部在 40 ms 内被刷新取走，B 扫描未卡死管线）。
  - 控制中心下拉 trace（`touch_lat=1`，`tl: s/v`）：
    - `fb_filter=2`（FAST_FRAMES=2，`cl81a`）：绘制帧 `done-ready` 16-31 ms，
      帧间 50-90 ms；
    - `fb_filter=0`（`cl81d`）：`done-ready` 8-9 ms，连续段 `ready` 间隔 16.2 ms
      （约 60 fps）；
    - `fb_filter=2` + FAST_FRAMES=0（`cl82a`）：`done-ready` 8-9 ms，连续段
      `ready` 间隔 17-22 ms（约 45-60 fps）。
  - 仍存在的瓶颈：backboardd 用户态 Metal（Mesa/freedreno）每次 commit
    `tl: mt ... encode ~32 ms/帧, refresh ~32 ms/帧`（`buffer_textures_refresh`
    拷贝），是手势帧率的主要剩余限制；120 Hz 面板需 DSI 时序切换（见
    `hackios-mars/devices/mars/panel.md`，DCS 0x60=0x08 序列 + DSI/DPU timing
    寄存器），未做；Settings 冷启动 watchdog 仍在。
- **产物**：`patches/ci-flip.patch`（MiniFramebufferFlip.inc + Pacing.inc）。
  最终 payload `cl82b` = `local-flip5`（md5 `68e9daa953aeb818c84cf07c77a8928e`）
  + root35/root47 + cmdline 追加
  `fb_flip=2 fb_noclk=1 fb_beat=0 fb_filter=2 fb_pri=92 adreno_speed=10
  adreno_speed_floor=10`（另保留 `fb_threads=4 fb_dcs=4`）。


## 53. 2026-12-16 物理按键：PMIC 按键驱动（ci-buttons）

- 现象：按电源键无反应。此前也没有任何驱动读 PMIC 按键。
- 实现（`patches/ci-buttons.patch`）：`bsd/dev/star/annibale_buttons.c`，
  内核线程每 16 ms 经 SPMI PMIC arbiter（core `0x0c440000`、cnfg `0x0c40a000`、
  observer `0x0e600000`，ARB_SYSTEM=0，每通道 0x80）只读两个状态寄存器：
  - PMK8350 PON（slave 0，peripheral 0x13，mars channel 83，type 0x01 subtype 0x09，
    reg 0x10 RT_STATUS：KPDPWR bit7 电源键、RESIN bit6 音量减）；
  - PM7325 GPIO6（slave 1，peripheral 0x8d，mars channel 117，type 0x10 subtype 0x11，
    reg 0x10 LEVEL bit0=1 松开/0 按下，音量加）。
  两帧一致去抖、上电时按住的键要先看到松开；边沿通过
  `annibale_touch_post(ANNIBALE_BUTTON_DOWN/UP, ANNIBALE_BUTTON_LOCK/VOLUME_UP/
  VOLUME_DOWN, 0, 0)` 发给 libannibale-touch，由 backboardd 转成 HID 事件。
  `buttons=0` 可关；`annibale_input_init()` 里调用 `annibale_buttons_init()`。
- 验证：`buttons: PMIC arbiter version 50020000, 512 channels`、两路 identify 与
  初始状态日志；按键日志 `buttons: power PRESSED` / `released after N ms`。
- 同时发现并修复：`loader_return_after=1200` 会让内核 20 分钟后把控制权交回
  loader（xnuloader），之后按电源键看起来无反应；交互启动 cmdline 改为
  `loader_return_after=0`。


## 54. 2026-12-16 电量与充电状态即时显示、USB-A 充电与待机降耗（ci-battery）

- 需求：iOS 里看不到电量/充电状态；连电脑 USB-A 口要能显示充电并真正充进电。
- ADSP 电量/充电管理（`patches/ci-battery.patch`，新文件 `bsd/dev/star/annibale_adsp.c`、
  `annibale_adsp_platform.inc`、`annibale_adsp_link.inc`、`annibale_battery.c`、
  `annibale_sleep.c`、`bsd/sys/annibale_battery.h`、`iokit/Kernel/AnnibaleBattery.cpp`）：
  - SM8350 的电量计和充电由音频 DSP（LPASS ADSP）上的 battery manager 管理。内核按
    hakios-mars 的步骤把 DSP 拉起来：`fw/adsp.mdt` 与 `adsp.bNN`（从 staged ramdisk 的
    APFS `/dev/md0` 读取）经 TrustZone 认证/复位/写入 DSP 内存（`0x86100000`），建立
    SMEM（`0x80900000`）分区和 SMP2P item（429/443/423）、IPCC 门铃（`0x00408000`）、
    AOP mailbox（`0x0c300000`）与 RPMh `lcx.lvl`/`lmx.lvl` 电源请求，再通过 GLINK 打开
    `IPCRTR`、`apr_audio_svc`、`PMIC_RTR_ADSP_APPS` 通道。返回 loader 时
    `loader_return.c` 调用 `annibale_adsp_stop()`/`annibale_adsp_quiesce()` 停掉 DSP。
  - 电池管理器协议：owner `32778`，request/response opcode `0x30` 电池 GET、`0x31` 电池
    SET、`0x32` USB GET、`0x33` USB SET、`0x50` XM GET、`0x51` XM SET；每轮读取
    capacity/status/present/voltage/current/temp/charge/full/design/cycles 以及 USB
    online/type/adap_type/voltage/current/ICL/FCC，默认 1 s 一轮、250 ms 看一次插拔/充电状态
    变化，数据交给 `annibale_battery.c`（sysctl `kern.annibale.battery_*`）和
    `AnnibaleBattery.cpp`。
  - `AnnibaleBattery` 是 `IOPMPowerSource`：启动时先注册空 `BatteryData`/`ChargerData`
    占位，第一份读数到达后发布 CurrentCapacity/MaxCapacity/ExternalConnected/IsCharging/
    Voltage/Amperage（DSP 原始电流负为充电，Apple Amperage 取反）/Temperature/CycleCount/
    AdapterDetails（Watts/Amperage/Voltage/FamilyCode）并 `updateStatus()`。powerd、
    SpringBoard 立刻更新状态栏、锁屏百分比、充电闪电和电池小组件。
- 功耗与调频：
  - 轮询线程原来用 `delay_for_interval()` 忙等（按键 16 ms、触摸 4 ms、ADSP 链路 1 ms），
    4 个核一直空转。新增 `annibale_sleep.c` 用 `assert_wait_timeout()`+`thread_block()`
    阻塞睡眠，按键/触摸/ADSP/电池线程改为真正休眠（`annibale_buttons.c`、
    `annibale_goodix.c`、`annibale_adsp.c`）。
  - `annibale_input.c` 的 EPSS 调频从“开机后永远钉顶行”改为动态：启动前
    `cpufreq_boot_ms=90000` 保持顶行；之后无活动 120 ms 降到低行（domain0/1/2 分别
    300/710/844 MHz，顶行 1804/2419/2841 MHz），触摸立即升顶并延长 120 ms；GPU 连续
    3 次间隔小于 `cpufreq_burst_ms=45` 的提交（约 60 fps 动画）才升顶——主屏 10 fps
    时钟图标每帧一次提交会被此条件排除；负载平均值高于 `cpufreq_load=2500/1000` 时
    保持/升顶，低于 `cpufreq_load_low=2000/1000` 后才降回低行（主屏低行约 1.5~1.8、顶行约
    1.2~1.8，早期 1500/1300 阈值会在主屏每 100 ms 低/顶振荡，实测 cl83x trace 确认）。
    `cpufreq=0` 关闭，`cpufreq_trace=1` 打印每次切换和读回行号。
  - GPU 钉 540 MHz（`adreno_speed=5 adreno_speed_floor=5 gpu_pdc=0`），840/778 MHz
    空闲后降档会挂死，540 MHz 稳定。
  - 删除残留 `/private/var/tmp/ipa/test-Sileo.ipa`：TrollStore `watch` 守护进程此前
    反复安装该 IPA，占 38% 核；删除后空闲 CPU 降到 0.06 s。图标缓存目录每次开机仍被
    iconservicesagent 清空重建（约 75 s、两核满载；K90 记录的保留条件是
    `__cache_info__` 版本匹配、属主 `_iconservices`、目录无 ACL，mars 尚未处理）。
- USB-A 充电结论：
  - mars 的 USB 是 USB 2.0 high-speed（`a600000.dwc3 high-speed`），电脑 USB-A 口按
    BC1.2 SDP 只给 500 mA；实测 Android 上写 `/sys/class/qcom-battery/mtbf_current=900`
    后 DSP 读回 ICL=900000、FCC=900000，但 `usb/current_now` 仍 500000，关屏电池电流
    -445 mA（系统约 55 mA，输入约 500 mA）。iOS 侧发送 `XM_PROP_MTBF_CURRENT`（XM prop
    69）同样返回 `accepted, result 0`，读回 ICL/FCC=900000，实际输入仍是 500000；固件
    字符串中的 `USB3.0 Detected, ICL for SDP set by HLOS` 与 `i_sdp`/`MtbfVoterClient`
    投票也表明 SDP 的 500 mA 硬件限流不会被该属性抬高。因此 USB-A 口充电的关键是
    把系统自身功耗压到 500 mA 以内。
  - 电池管理器读回：`capacity 700, status 1, present 1, 3698000 uV, -7000 uA, temp 2700,
    charge 275870, USB online 1 (type 1/1 real 0x1, 4898000 uV, 500000 uA, ICL 900000,
    FCC 900000)`（7%，充电中）。
  - 修复 GPU burst（连续 3 次快速提交才升顶）与 `cpufreq_load_low=2000` 后，主屏/锁屏静态时
    CPU 停在低行（`rows read back 0/0/0 (low)`），不再每 100 ms 振荡；但 500 mA 输入下
    亮屏功耗仍由 OLED 白色区域决定：锁屏（黑底）和熄屏时净充电，主屏（黑色壁纸 + 两张白色
    `Waiting...` 小组件 + 图标，约 76 nits）约 560 mA，比输入多 55~66 mA。把 GPU 从
    540 MHz 降到 491 MHz、触摸轮询 4 ms→8 ms（cl83y2）只把白色 Siri 引导页从 +55~66 mA
    降到 +37~74 mA，改善有限且 8 ms 触摸解锁不稳，因此保持 540 MHz / 4 ms。
- 验证（磁盘根 root47 + fwimg；cl83y/cl83y2 带 `cpufreq_trace=1`，cl83z 为最终生产载荷）：
  - 日志 `adsp: THE AUDIO DSP IS UP AND LINKED, 3547 ms after the kernel began on it`；
    `adsp: battmgr: SDP input current limit 900 mA (type 1): accepted, result 0`；
    `AnnibaleBattery: the battery's power source is up: 8%, charging`。
  - cl83y（`cpufreq_load=2500 load_low=1800 boost=120ms boot=90s`）：启动 90 s 内顶行，
    图标缓存构建后降到低行（`cpufreq: cores at low rows (idle), load 1783/1000`、
    `rows read back 0/0/0 (low)`）；熄屏/锁屏电池电流 -7 ~ -74 mA（净充电）；锁屏点亮
    （黑底）低行仍净充电（cl83y 约 -22 ~ -48 mA，cl83y2 约 -40 ~ -85 mA），截图见
    `docs/shots/ios26-battery-charging-lock-1440x3200.png`（`7% Charged` + 闪电）。
  - cl83x（旧阈值 1500/1300）trace 显示主屏低行 load ~1.5、顶行 ~1.2，会在 100 ms 级
    低/顶振荡；cl83y 新阈值下主屏低行 load 1783~1799 保持低行，亮屏主屏 +55 ~ +66 mA
    （白底小组件/图标）；`cl83u` 修复前主屏因 10 fps 时钟图标两次提交误触发 frames 升顶，
    观察 +125 ~ +232 mA（cl83s 为 +250 ~ +430 mA）放电。
  - cl83z（最终生产载荷，无 trace）：`adsp: THE AUDIO DSP IS UP AND LINKED, 5138 ms after
    the kernel began on it`、`AnnibaleBattery: the battery's power source is up: 5%, charging`；
    熄屏锁屏显示 `4% Charged` + 闪电，电池电流 -40 ~ -66 mA（净充电）；截图见
    `docs/shots/ios26-battery-lock-final-1440x3200.png`。
- 产物：`patches/ci-battery.patch`（14 个文件：新 ADSP 驱动/电池发布器/睡眠封装，修改
  `bsd/conf/files`、`iokit/conf/files`、`annibale_input.c`、`annibale_adreno.c`、
  `annibale_buttons.c`、`annibale_goodix.c`、`loader_return.c`）。最终生产载荷
  `payload-ios26cl83z.bin` = `local-batt19`（md5 `40e21d68352161adf811108d6150e49d`）+
  root47/fwimg + cmdline 追加 `adsp=1 battmgr=1 cpufreq=1`（去掉 `cpufreq_trace`）。

## 55. 2026-12-16 Wi-Fi（QCA6490）与 Safari 网页

- 内核 Wi-Fi 栈：`patches/ci-wifi.patch`（34 个文件，源码按职责拆成 `hakios.wifi_pcie.c` + 8 个
  `hakios.wifi_pcie_*.inc` 与其余 `hakios.*` 模块）、`patches/ci-sandbox.patch`（MobileSafari / WebKit
  扩展需要的 sandbox extension）、`tools/mk-ath11k.sh` + `tools/hakios-ath11k-profile.py` +
   `bsd/kern/kern_event.c`（`kev_post_msg_internal()` 对 `total_size > MLEN && <= MCLBYTES` 改用 `m_getcl` 簇 mbuf）+
  `wifi/lx/`（Linux 7.0.14 ath11k 的 QCA6490 profile 与 LinuxKPI/mac80211/WPA2 层）。`makedefs/MakeInc.def`
  用 `HAKIOS_OBJECTS` 链入 `ath11k-build/out/ath11k.o`，CI 的 `build-xnu.yml` 同步增加 patch 与 ath11k 构建步骤。
- 实机结果：Settings 的 Wi-Fi 页可扫描并加入 WPA2 网络；日志出现
  `wifi-pcie: lx: THE NETWORK IS JOINED: frames can pass`、`apple80211: the station says: a join is over, 0`、
  `apple80211: the station says: the link, 1`；状态栏显示 Wi-Fi 图标。Safari 启动
  `com.apple.WebKit.WebContent/Networking/GPU` 扩展进程，渲染 `https://example.com/`，见
  `docs/shots/ios26-wifi-safari-example-1440x3200.png`、`docs/WIFI.md`。
- 根镜像 `root52`（8,096,309,248 B）：SystemCryptex（`094-54345-109.dmg`，sealed APFS HASHED/NOHEADER
  Btree + 物理 fext tree，decmpfs type 14 LZBITMAP）解到 `/private/preboot/Cryptexes/OS`，AppCryptex
  （`094-54871-112.dmg`）解到 `.../App`；并恢复完整基础 `/System/Library/ExtensionKit`（62 个
  `.appexpt` 含 `com.apple.BrowserEngine.appexpt`，261 个 appex，其中 5 个 WebKit 扩展为指向
  `/System/Cryptexes/OS/...` 的符号链接）。此前只补 5 个 appex 时 `lsd` 日志报
  `Failed to read extension point cache at URL file:///System/Library/ExtensionKit/ExtensionPoints/`，
  Safari 查 WebKit 扩展记录得 `-10814`；恢复 ExtensionKit 后删 LaunchServices csstore 并重启 `lsd`，
  lsd 登记 261 个 appex，Safari 日志变为 `Found matching appex record`。
- 修复：`lx_os_lock` 懒初始化锁竞态（cl95+root50 的 `Mutex ... not owned by thread @lock_mtx.c:148` panic）
  改为静态 `LCK_MTX_DECLARE(pcie_lock, ...)` + `lck_mtx_sleep_deadline`；`loader-mars.patch` 增加
  fastboot download/upload 20 秒超时与 `USB->abort_xfer` 防端点卡死，重打包 `out/mars37.hkub.gz`
  （loader.efi 97,792 B，HKUB 102,400 B，gzip 46,658 B）。
- 新网络加入卡确认（cl100）：iOS 26 的 `EVENT_ASSOC_DONE` 总长 500 B、`EVENT_LQM_CHANGED` 总长 512 B，
  `kev_post_msg_internal()` 原先只允许单 mbuf（`total_size > MLEN`）返回 `EMSGSIZE`（日志
  `apple80211: kev_post_msg(code 9, 460 bytes) error 40`），wifid 收不到加入完成事件，Settings 输入密码后
  停在 `Joining...`、确认按钮灰。`ci-wifi.patch` 现包含 `bsd/kern/kern_event.c`，cl100 实机在 Settings
  Wi-Fi 页输入密码并点确认成功加入 `TP-LINK_5G_F25A`（无 `kev_post_msg` 错误，对勾与状态栏 Wi-Fi 图标
  显示），Safari 打开 `https://example.com/` 正常；截图 `docs/shots/ios26-wifi-connected-settings-1440x3200.png`。

## 56. 2026-12-17 还原 QuartzCore 缓存、CAEnableMedina 绕过 SIL、iPhone 16 Pro Max 身份与 1320×2868 画布

- 目标：撤销此前在 `dyld_shared_cache_arm64e.01` 把 QuartzCore `SILManager` 失败路径改成返回 NULL
  的缓存补丁；按 `hackios-redmi-k90-annibale` 的 `CAEnableMedina=false` 偏好绕过 SIL；把机型身份
  换成与小米 11 Pro 1440×3200 面板比例最接近的 iPhone 16 Pro Max（`iPhone17,2` / `D94AP`），并
  评估显示效果。
- QuartzCore 缓存还原：
  - 原补丁位于 QuartzCore `__TEXT` `0x1840f1710`：原版 `bl 0x186bd7040`（指令字 `0x94ab964c`，
    走到 abort），旧 cache5 改成 `b 0x1840f11fc`（`0x17fffebb`，返回 NULL），并重签了 FIPS HMAC。
  - 从未打过补丁的 `zword-eval/dsc84/dyld_shared_cache_arm64e.01`（md5
    `36e878188e039b028bb645e0c3ba0cb6`）复制回原版 4 字节指令（文件偏移 `0x405d710`）和 32 字节
    HMAC（`0x6b9cc82`）；tree-build 内缓存的 `.01` 整文件 md5 现与原版一致，QuartzCore 指令与签名
    均为原版，不再依赖缓存改写。
- SIL 绕过偏好：
  - 在 tree-build 的 `/private/var/mobile/Library/Preferences/com.apple.coreanimation.plist` 与
    持久 ANNFS `/private/var/mobile/Library/Preferences/com.apple.coreanimation.plist` 各写入同一份
    62 B 二进制 plist `{"CAEnableMedina": false}`（mode `644`，uid/gid `501:501`），与 K90
    `userland/build.sh` 的写法一致；guest 侧 base64/十六进制检查与宿主 `plistlib` 解析均确认。
- iPhone 16 Pro Max / D94AP 身份与画布：
  - 身份源为 iPhone17,2 26.5.2 23F84 IPSW 的 `DeviceTree.d94ap.im4p`（65,111 B），经
    `mkidentity.py` 生成 `identity-d94ap.h`：platform `t8140`、target-type `D94`、目标子类型
    `D94AP`、model `iPhone17,2`、屏幕 1320×2868@3、`artwork-device-subtype=2868`、
    `island-notch-location=144`、`display-corner-radius` `3e00000001000000`、`has-exclaves=1`、
    `product-name`/`description` `iPhone 16 Pro Max`。
  - 用 `LOADER_IDENTITY=$PWD/arch/arm64/boot/identity-d94ap.h` 重建 `loader.efi`（98,304 B，md5
    `c8e48a9e766bfbcfb01b3a4209ca3bb3`），打包 HKUB 102,400 B 后 gzip 为
    `out/mars38.hkub.gz`（46,802 B，md5 `4de57ac7990899edc04fd1fcb966c73a`）。
  - tree-build 新增 `System/Library/EventTimingProfiles/D94.Default.plist`、
    `D94.Touch.plist`（由 V54 同名文件复制），避免新身份缺 Event Timing Profile 弹
    `Misconfigured Device`。
  - 重建 `root53.apfs`（8,096,309,248 B，md5 `3bdb463d6ce34ee6a3e544c3a524c8bb`；139,818 文件、
    120,526 目录、1,949 符号链接），拆为 `root53-1.bin`（4,026,531,840 B，md5
    `1c470102a74951a4b62aaa9d6dc0d8b4`）与 `root53-2.bin`（4,069,777,408 B），沿用
    `write_root53.sh` 的 Android 侧 `dd` 保护写入 `sda35`（start 444422144、size 50331648）并回读
    核验 `OK: darwin holds the current root image`；darwin 12 GiB 起的 ANNFS 数据保持不变。
  - 新画布 `payload-ios26cl101.bin`（12,957,824 B，md5 `1e5b3800bc3fbfa0454c7e0f149dc7d9`）：
    `kernel-cl100.bin`（md5 `a5d1076c220e6bc0b20b75d17e744055`）不变，cmdline 在 cl92 基础上追加
    `fbwidth=1320 fbheight=2868 fbpitch=460`（`cmdline-cl101.txt` 661 B）。
- 换身份后 MobileGestalt 缓存根因：
  - 首次以 D94AP 启动无 SIL abort，但 SpringBoard 显示 2 列巨大图标；确认持久 ANNFS 里仍是 V59
    时期生成的旧 `com.apple.MobileGestalt.plist`（10,219 B），UIScreen 读到旧屏幕参数（缩放率异常）。
  - 删除 guest 的 `/private/var/containers/Shared/SystemGroup/systemgroup.com.apple.mobilegestaltcache/Library/Caches/com.apple.MobileGestalt.plist`
    和 `/private/var/mobile/Library/Caches/com.apple.MobileGestalt.plist` 后冷重启，MobileGestalt
    按新 DeviceTree 重建缓存（10,209 B，`CacheVersion 23F84`），UIScreen 恢复 440×956@3、4 列布局。
    K90 在 `userland/src/boot/init_mount.inc` 每次启动都 unlink 该缓存以让 loader 设备树属性生效；
    mars 目前没有对应 init 钩子，更换 identity/画布时需先清一次该缓存再冷启动。第三轮启动确认新缓存
    与 root53/CA 偏好均可跨重启保留。
- 实机验证（2026-12-17，mars38 + root53 + cl101，三轮启动；当前留机在 iOS 主屏）：
  - 日志 `GenericARMPE: platform "D94AP"`、`libignition: 1: hardware target : d94ap`、
    `MiniIOMobileFramebuffer: display 1320x2868 on a panel of 1440x3200 (5760 bytes per row)`、
    `milestone: first_frame at 460.867 s (swap 1)`；guest `hw.model=D94AP`、`hw.machine=iPhone17,2`；
    `ioreg` `/chosen` 的 `display-scale=3`、`display-size=1320x2868`，`/product` 的
    `artwork-scale-factor=3`、`artwork-device-subtype=2868`、`product-name=iPhone 16 Pro Max`。
  - 全日志检索 `Failed to create SILManager` / `Invalid indicator name` /
    `CASecureIndicatorLayerInvalidName` / `Misconfigured Device` 均为 0 次；CA 偏好与 MG 缓存校验通过。
  - 主屏为 440×956 点的 iPhone 16 Pro Max 布局（4 列图标、搜索胶囊、dock），充电电池图标位于右上；
    新截图 `docs/shots/ios26-iphone16pm-home-1440x3200.png`（1440×3200，md5
    `2977d7057542cc6be2e3af0e52c7c91b`）。
  - 面板比例：mars 1440×3200 为 20:9（H/W 2.2222）；D94 1320×2868 为 2.1727，差 2.23%。
    内核把 1320×2868 缩放到 1440×3200（横向 ×1.0909、纵向 ×1.1158，约 2.3% 各向异性），像素数
    3,785,760 比旧 V59 1125×2436 的 2,740,500 多 38%，物理尺寸 6.9 英寸也最接近 6.81 英寸面板；
    严格最接近比例的 1206×2622 机型仅近 0.07 个百分点但分辨率低 16%、对角线 6.3 英寸，因此
    16 Pro Max 是实际最佳折中，但 20:9 面板上仍非逐像素原生。
  - 既有问题：主屏左上状态栏时钟仍未绘制（旧 V59 截图 `ios26-battery-home-1440x3200.png` 同样缺），
    与本次身份/画布切换无关，本次未处理。


## 57. 2026-12-17 Adreno 660 硬件合成：arm64 AIR 库、DontCare 恢复跳过与 GMEM 1.5 MiB（root57 / cl135）

目标：用 k90auto 的无人值守测量方法（`ui-fps.py` 桌面左右滑）核对 A660 直接翻译 Metal
（AIR→NIR→ir3→Mesa freedreno→`/dev/annibale-gpu`）的 120 Hz 桌面路线。结论：

- **直接翻译 Metal 是当前唯一可行的路线。** iOS 26 的 CoreAnimation/UIKit 只通过 Metal 提交
  整屏合成；`softpipe` 软件渲染 3.78 M 像素的整屏 pass 远超 8.33 ms 预算；在用户态重写
  CoreAnimation 合成器或绕过 Metal 不现实；MoltenVK/GLES 等其它 API 仍需落到 freedreno，
  额外多一层翻译。K90 已证明 AIR→NIR→ir3 这条链可用，mars 的证据是 home/桌面 UI 能完整
  由 GPU 绘制（截图正常），CPU 编码在 13-14 us/draw（arm64 库），单帧整屏 pass 分解到
  3.9 ms；真正的差距在 A660 的像素/带宽和 CPU 拷贝/主线程起手，而不是翻译路线。
- **SM8350 没有 FEAT_PAuth，`libannibaleair.dylib` 必须是普通 arm64。** 部署基线
  `deployed arm64`（SDK 18.5，md5 `235172c33136601a65d34b7a65c285e5`，13,806,864 B）的
  draw encode 13-14 us、`tl: mt` flush ~170 us；用 Xcode 26.5 clang 构建的 arm64e 库同一
  绘制 74-77 us、flush ~950 us（约 6 倍慢），内核 `pac: traps=60293120`，PAC 指令在
  SM8350 上走异常模拟。改为 `-arch arm64` 后 CPU 编码恢复快速。仓库
  `.github/workflows/build-userland.yml` 已改 cross.ini 为 arm64，并在覆盖 K90 `air/` 后
  应用 `patches/air-dontcare-restore-skip.patch`。
- **DontCare 颜色附件恢复跳过（`patches/air-dontcare-restore-skip.patch`，v2）。**
  `air_metal_render_draw.inc` 对 pass 第一个 draw 的 `MTLLoadActionDontCare`（attachment≥1，
  且非 framebuffer fetch）调用 `fd_resource_contents_undefined`；freedreno 侧用资源上的
  `load_undefined` 标记与 batch 级 `batch->load_undefined[]` 记录，在
  `batch_draw_tracking_for_dirty_bits` 里跳过整批的 GMEM restore。保持 `rsc->valid` 不变
  （K90 0009 把 valid 置 false 会让 `emit_resolve_blit` 跳过上一批的 resolve，破坏多 pass
  离屏 widget 合成）。整屏 pass 的 tile_loads 由 14 us/bin 降到 10 us/bin（旧 98 bins），
  每 pass 4.6 ms→4.2 ms；root57 桌面滑动 93.3 fps / post 111.3 fps（旧基线 84-87）。
  尝试过的 v3（按 `color_write_masks`/fbfetch 逐 draw 丢掉尾部 RGBA16Float 附件）追查后
  放弃：CA 同一个 pass 内的 draw 既有无写 mask 的，也有只写 color1（writeMask 0xf0）或
  framebuffer fetch color1（fbfetch 0x2/0x3）的，逐 draw 改 framebuffer 宽度会令 freedreno
  flush batch，把单个 pass 拆成 1 rt（40 bins）与 2 rt（98 bins）两个 pass，实测滑动
  81 fps（更低），已回退；负结果记录于此。
- **GMEM 大小根因：内核 `MSM_PARAM_GMEM_SIZE` 曾返回 512 KiB，A660 实际 1.5 MiB
  （`patches/ci-gmem-size.patch`）。** Linux `a6xx_catalog.c` 对 revn 660
  （chip id 0x06060001）`.gmem = SZ_1M + SZ_512K`；`adreno_gpu.c` 的
  `MSM_PARAM_GMEM_SIZE` 返回 `adreno_gpu->gmem`。mars 内核
  `bsd/dev/star/annibale_adreno.c` 的 `annibale_gpu_parameter` case 0x02 原写
  `512 * 1024`，freedreno `layout_gmem()` 因此把 1320×2868、2 rt（12 B/px）算成
  **98 bins**；改为 `0x180000` 后变成 **40 bins**（1 rt 时为 10 bins）。每 pass 时间
  4502→3901 us（-13%）：draw_ib 26→51 us/bin、tile_loads 10→24 us/bin、tile_stores
  6→18 us/bin，bin 变小导致固定开销占比下降但单位面积像素/带宽不变，因此 bins 减少
  并不等比例提速。内核 cl135（`mach.release.bcm2837` 12,973,840 B，md5
  `10a160b52beea170e575f2e0bdc6e899`，stage-8 kalloc gate PASS）与 payload
  `payload-ios26cl135.bin`（12,974,752 B，md5 `eb76658e11f8b2939073e260bdf16256`，
  cmdline 同 cl133 `fb_threads=3`）。
- **当前测量（root57 = 干净 v2 库 arm64 `43dab38affe725af0f8e7467eb80c86f`，root57-1
  md5 `98846ad91399807c564c4b346763bd37`；kernel cl135）：**
  - 桌面滑动（5 轮，`tools/ui-fps.py --scenes desktop --swipe-rounds 5`）：moving 89.2 fps
    （1b 82.8%、p50/p95 8.33/25.00 ms）、post 113.1 fps（1b 96.4%、p50/p95 8.33/8.33 ms）。
    `fb_threads=4` 一轮 moving 87.1 / post 108.7，copy p50/p90 1.86/7.52 ms 与 3 线程
    1.80/7.46 ms 基本相同（线程数不是拷贝尾延迟的原因）。
  - 逐 swap 时间线（`touch_lat=1`）：`s→ready`（GPU 完成）p50 4.62 / p90 5.61 ms；
    `ready→done`（CPU 拷贝）p50 1.80 / p90 7.46 ms；`s→done` p50 6.75 / p90 12.52 ms；
    `s→s` p50 8.32 / p90 10.98 / p99 100.37 ms，49% 的间隔超过 8.33 ms。高拷贝帧
    （337/931，copy 中位 6.45 ms）的下一帧 swap 在拷贝完成前已到达（`done→next s` 中位
    -4~-5 ms），GPU 渲染下一帧与 CPU 拷贝重叠争用内存，拷贝从 1.8 涨到 6 ms。
  - SpringBoard 主线程：`tl: t` 采样 21 次 >25 ms（最大 46 ms），栈含 IconServices、
    PosterLegibilityKit、UIKitCore、QuartzCore；`tl: a` 超过 10 ms 的 run-loop turn 65 次
    （最大 53.7 ms）。`first latch` 波动 2-107 ms；post_release 1b 96.4% 说明不起手时已接近
    120 Hz 节拍，继续逼近 120 需要压缩 GPU/拷贝的尾延迟（结构性方向是 K90 架构评审 §5.2
    的 DPU 零拷贝上屏：把 IOSurface/GPU 页表交给 DPU 或连续物理内存，去掉 15 MB CPU
    拷贝；以及减少 CA pass 的带宽/绘制层数）。
  - 注意电池：iOS 运行态下整屏 120 Hz + GPU 840 MHz 负载约 1.1-1.2 A，PC USB 500 mA
    供电时实数分钟掉 1-2%，测试前需充电到 Android ≥20-22%（iOS 表显与 Android 差约 1%）。
- 仓库改动：`patches/air-dontcare-restore-skip.patch`、`patches/ci-gmem-size.patch`、
  `.github/workflows/build-userland.yml`（arm64 + 应用 AIR/freedreno 补丁）、
  `.github/workflows/build-xnu.yml`（追加 ci-gmem-size）、`tools/ui-fps.py`、
  `tools/uistats.py`（日志时间线/拷贝/停滞汇总）、`userland/sbdlink2.c`（SBDLINK 诊断：
  dlmax/stall/rates，K90 inject_sb26_rate 同法，仅诊断与显示链接率；cfg 在
  `/private/var/tmp/sbdlink.cfg`）。
- 回退核验：root60 用无调试打印的干净 v3 库（md5 `6777474175eaaf9634abc1c56eab0e63`）+ cl135
  实测 moving 81.0 / post 101.4 fps，`s→ready` p50 6.01 / p90 9.02 ms、GPU 提交 498/5 s
  （拆分后 4.2 ms each），确认逐 draw 改 framebuffer 宽度导致 pass 拆分在 1.5 MiB GMEM 下仍更慢；
  darwin 已写回最终 root57(v2)。v2 暖重启后 90.6/110.4 fps；解锁后静置 15 s 再测 86.9/110.1 fps
  （起手 `first latch` p50 44-45 ms 仍受 SpringBoard 主线程 IconServices/PosterLegibilityKit 影响）。
- 本轮收尾：darwin 已恢复最终 root57(v2) 镜像；设备先回 Android 待机充电（iOS 整屏 120 Hz
  负载在 PC 500 mA 下净放电，避免低电量无人值守）。


## 58. 2026-12-17 DPU apps_smmu 零拷贝上屏（cl140/cl141）

目标：去掉 presenter 每帧把 CA 1320×2868 BGRA8 IOSurface（bytesPerRow 5376，alloc 15,433,728 B）
CPU 复制 15 MB 到低 DMA A/B 扫描缓冲的结构性开销，让 DPU VIG0/VIG1 直接扫描 CA 的 IOSurface。
结论：apps_smmu Stage-1 零拷贝上屏已打通并稳定运行，0 CPU 拷贝、0 回退、0 Stage-1 fault、
quiesce 后 CB4 恢复启动态；但桌面滑动帧率只从 cl135 的 89.2/113.1 fps 变为 cl141 的
90.3/107.7 fps（cl140 为 94.3/111.6），剩余差距在 GPU pass 尾延迟与 CA/SpringBoard 主线程，
不在显示拷贝路径。

- **apps_smmu 探测（cl136）。** DT `qcom,smmu_sde_unsec_cb` 的 iommus 为 SID 0x820 mask 0x402。
  probe 读出 `SCR 0x250406 IDR0 0x4c017e59 IDR1 0x6000004b matches 89 contexts 75 s2 0
  page 0x1000 pages 128`；启动 SMR[4] `0x84020820 stream 0x820 mask 0x402 S2CR 0x4 type 0 cb 4`；
  CB4 `CBAR 0x1f000 CBA2R 1 SCTLR 0xe0 TCR 0 TTBR0 0 MAIR0 0 FSR 0x400`。bootloader 未启用
  translation（SCTLR.M=0，physical bypass）。
- **内核实现（`iokit/Kernel/MiniFramebufferSmmu.inc`，689 行，新增）。** 复用启动 SMR[4]/S2CR/CBAR，
  只编程 CB4 Stage-1：CB4 偏移 `(128+4)*0x1000=0x84000`；TCR2 `0x00038011`、TCR `0x00803519`、
  TTBR0 `root_pa|(cb<<48)`、MAIR0 `0xf404ff44`、FSR `0xc00001fe`、TLBIASID/TLBSYNC、
  SCTLR 写 `0x1127` 读回 `0x127`（bit12 被 hypervisor 屏蔽）。4 KB SMMU 粒度（内核 PAGE_SIZE
  为 16 KB）；kmem_alloc 96 页页表（实际用 48 页），L1 根 + 按需 L2（最多 4）+ L3（最多 64）。
  IOVA 两个 2 MB 对齐槽：slot0 `0x30000000`、slot1 `0x31200000`，槽大小 align_up(flip.bytes,2MB)
  = 18 MiB；物理扫描/兜底/quiesce 需要的 `flip.pa[0]=0xaf400000`、`flip.pa[1]=0xeb794000`、
  `flip.bootPa=0xea600000` 恒等映射 NC。Surface 映射 WB shareable 到槽内；同 surface/phys/size/
  offset/stride 命中缓存，0 次 TLB sync；`SRC0_ADDR = slot_iova + info.offset + flip.offset[p]`。
  启动日志 `MFSMMU: zero-copy ready: CB 4 SCTLR 0x127 ...`。
- **物理连续与 padded stride。** 零拷贝要求 surface 物理连续：`MiniIOSurface::surfaceMemory()`
  对 ≥4 MiB 的分配先试 `kIOMemoryPhysicallyContiguous|kIOMemoryHostPhysicallyContiguous`，失败记录
  一次并回退普通页；非连续或部分区域更新走原 CPU 拷贝并记 fallback。CA 的 bytesPerRow=5376
  （64 B 行对齐）而 packed 宽度×4=5280；整屏零拷贝的 QSEED3LITE `YSTRIDE0` 改为 5376
  （`flip_config_scale(..., bytesPerRow, ...)`），`dpu_smmu_prepare` 要求 stride==bytesPerRow、
  stride>=sw*4、4 字节对齐且 sw/sh 为整张 surface；回退时恢复 copyStride=5280。
- **生命周期竞态与最终方案。** zero-copy 后 DPU 直接扫描 CA 的两张全屏 surface（sid1/sid2），
  CA/GPU 不能覆盖正在扫描或已指向但未 latch 的 surface：
  - cl138 不设门控：出现半帧/字形覆盖，确认竞态。
  - cl139 在 `present()/show()` 等自己的 latch：画面稳定但 CPU/GPU/vblank 串行化，
    滑动降到 56.9 / post 77.3 fps，否决。
  - cl140/cl141 最终方案：保留异步 swap 流水线，显示侧跟踪扫描状态。`flip_point` 在
    `flip.shown=which` 后调用 `dpu_smmu_pointed(which)` 置 `pending`；presenter 在 `show()` 后
    `flip_wait_latch()`，latch 成功调用 `dpu_smmu_latched()` 将 `pending` 转为 `scanning` 并
    `wakeup`。`AnnibaleGPUUserClient::submit` 在 cache maintenance 前扫描提交命名的 `bos`
    对应的 surface：若 `annibale_display_surface_busy(s)`，先 retain surface，**释放 gGPULock**，
    调 `annibale_display_wait_surface(s)` 等 `scanning/pending` 不再是该 surface，再释放、重锁、
    重查 GPU ready。等待带 40 ms 绝对截止，避免同 surface 原地更新死锁（计入 wait_timeouts）。
    这样 CA CPU/swap 可继续跑在前，GPU 执行等到面板切走目标 surface，实测正常交替
    0 same / 0 timeout。
- **GPU 一致性与回退。** surface 在 apps_smmu 中 WB shareable，GPU 用 `gpu_coherent=1`
  （Adreno IOCOHERENT），无需 CPU cache maintenance；截屏走 `loader_live_screen` 直接用连续
  物理 surface（`oem screenshot` 读线性物理内存）。`flip_restore_boot_scale` 调
  `dpu_smmu_stop_zero_copy()`；`flip_dpu_scale_restore` 的源使用
  `dpu_smmu_restore_source(shown, flip.va[shown])`；`Quiesce/PowerOff` 在 `flip_taken` 后调
  `dpu_smmu_quiesce()` 恢复 boot CB 寄存器并清 scanning/enabled，日志
  `MFSMMU: quiesced: ... CB 4 back to SCTLR 0xe0`。
- **测量（root57 不变，三线程，5 轮滑动 `tools/ui-fps.py --scenes desktop --swipe-rounds 5`）。**
  - cl135 基线：moving 89.2 / post 113.1 fps，copy p50/p90 1.8/7.46 ms。
  - cl139 latch 门控：moving 56.9 / post 77.3 fps（否决）。
  - cl140：moving 94.3 fps（1b 85.7%、2b 7.6%、p50/p95 8.33/25.00 ms），post 111.6 fps
    （1b 96.5%、p50/p95 8.33/8.33 ms）；2101 帧，4 maps / 2097 hits / 0 fallbacks / 0 fault
    samples；驱动约 186-197 us/帧。
  - cl141（清理日志后的最终版）：moving 90.3 fps（1b 81.9%、2b 10.9%、p50/p95 8.33/25.00 ms），
    post 107.7 fps（1b 93.2%、p50/p95 8.33/16.67 ms）；1025 帧，6 maps / 1019 hits / 0 fallbacks，
    746 waits 共 2,496,832 us，0 same / 0 timeout；驱动约 188 us/帧，第一个 latch p50 7.85 ms；
    quiesce 时 1515 帧（6 maps / 1509 hits / 0 fallbacks / 0 fault samples），CB4 恢复 SCTLR 0xe0。
  - 零拷贝已消除 CPU 15 MB 拷贝，但滑动帧率与基线基本持平（cl140/cl141 波动约 ±4 fps），
    说明当前瓶颈是 GPU 整屏 pass（约 4-5 ms）尾延迟与 SpringBoard/CA 主线程停顿；GPU 等待面板
    latch 平均约 3.3 ms，swap 流水线仍受 vblank 与 GPU 执行时长约束，尚未稳定达到 120 fps。
  - 验证截图：cl140 桌面 `docs/shots/ios26-root57-cl140-home.png`（1320×2868，md5
    `94dcfe76d1be35b209ee0100bcb9eb19`；画面完整无撕裂）。
- **代码与仓库改动。**
  - 新增 `patches/ci-dpu-zero-copy.patch`（1027 行，md5 `ea4e423184a4bd44ad367def141ae5cc`），
    涵盖下列文件；`.github/workflows/build-xnu.yml` 在 ci-gmem-size 后追加应用该补丁。
  - `iokit/Kernel/MiniFramebufferSmmu.inc` 新增；`MiniFramebufferFlip.inc`（`flip_point`/`flip_start`/
    `flip_wait_latch`/Quiesce/PowerOff）、`MiniFramebufferDpuScale.inc`（restore source、停止零拷贝）、
    `MiniFramebufferRows.inc`（`drawDpuScaled` 整屏 padded stride 走 SMMU，否则回退）、
    `MiniFramebufferPacing.inc`（`present()` 迁入，presenter 在 `show()` 后等 latch 并上报
    `dpu_smmu_latched`）、`MiniIOMobileFramebuffer.cpp`（移除旧 present/show 门控，1155 行）、
    `MiniIOSurface.cpp`（≥4 MiB 优先连续物理内存）、`MiniIOSurface.h`（导出 surface busy/wait）、
    `AnnibaleGPUSubmit.inc`（submit 前 surface 扫描等待，释放 gGPULock）。
  - 新增文件与改动后代码文件均 ≤1200 行（Smmu.inc 689、Flip 625、DpuScale 463、Rows 474、
    Pacing 251、MiniIOMobileFramebuffer.cpp 1155、MiniIOSurface.cpp 1086、AnnibaleGPUSubmit.inc 338）。
  - 固件产物：`kernel-cl141.bin`（12,974,024 B，md5 `23015395db7fb00fa8a3e57a09a54792`，
    stage-8 kalloc gate PASS）、`payload-ios26cl141.bin`（12,974,960 B，md5
    `512be203d9ba31936e0f67c65fa14e0d`，cmdline 默认 `fb_dpu_zerocopy=1`）；中间验证核
    cl140 `kernel-cl140.bin` md5 `d904613b95290d1a5493d87d47f622f2` /
    `payload-ios26cl140.bin` md5 `ffecb19e705c54a3de9d3e7acbd9c153`（文档记录后不再保留）。
- **回退与收尾。** `fb_dpu_zerocopy=0` 或 `fb_queue>1` 可关闭零拷贝回全 CPU 拷贝；物理不连续、
  非整屏/裁剪更新、几何不满足时自动回退并计数。darwin 保持 root57（干净 v2 arm64 库）；设备
  已停止 iOS、重启回 Android 充电（adb `fe59b3e9`，电量 24% charging）。本轮已清理 cl136-cl140
  中间核/载荷、构建日志、原始串口/运行日志、临时工作副本与旧截图（保留 cl135 基线、cl141 最终产物、
  本截图及结论材料）。
## 59. 2026-12-17 K90 GPU 缓冲/锁优化回移与剩余帧率归因（cl142）

目标：§58 的 DPU 零拷贝已消除每帧 15 MB CPU 拷贝，但桌面滑动仍约 90 fps（post 约 112 fps）。
上一轮 `tl: t` 主线程栈里出现 `IOConnectCallStructMethod ← libannibaleair` 10–43 ms 的缓冲分配等待；
参考 K90 后续提交回移其 GPU 内存/锁优化，再据此定位剩余缺口。

- **K90 依据与回移内容。** 参考 K90 提交 `c89bca3`（batch8：锁外 `gemInfo`、ioctl 可用性预检无锁、
  小缓冲按 2 的幂分桶、保留池扩大）、`7b45625`（1.25× 尺寸内复用）、`40848ac`（24 字节
  `GEM_NEW` 回复直接带 IOVA）、`eeea3ec`（池/大小统计）、`15beb15`（512 项分尺寸配额）、
  `0da878a`（锁外垃圾回收、`reap` 有界、仅保留 `gemNew` 缓冲）、`56ec3da`（256 MiB 池、
  大块优先保护）。在 mars 单上下文、无 refusal API 的接口上适配，保留 stub/恢复、DPU 零拷贝门控：
  - `AnnibaleGPUMemory.inc`：`GPU_KEPT` 512（320/128/48/16 配额），256 MiB / 60 s，
    `<256 KB` 按 2 的幂分桶，匹配 `size <= k->size <= 1.25*size`（取最小、再取最新），
    `GPU_KEEP` 仅收 `pooled` 的 `gemNew` 缓冲（surface 与 `memoryBuffer` 不保留）；
    `fKept` 改为 `IONewZero` 512 项并在 `start`/`free` 分配释放；`gpu_buffer`/`gpu_left`
    增加 `pooled`；`gemInfo` 改成无锁 acquire 读取，所有槽位填充最后以 release 发布
    `b->memory`，`freeBuffer` 以 release 清空；`freeBuffer`/`reap`/`dropKept` 把
    descriptor/surface 放入 `gpu_garbage`（上限 32，预算 16）在 `gGPULock` 外释放；
    `reap` 不再每次都等待整块内存；`gemClose`/`clientClose` 在锁外 flush。
  - `AnnibaleGPU.cpp`：`struct annibale_gem_new { struct msm_gem_new request; uint64_t iova; }`
    （`static_assert` 24 字节），`externalMethod` 联合体与 `gemNew(&request, iova)` 适配
    16/24 字节调用；无锁预检 `gGPULock == NULL || __atomic_load_n(&gGPUReported) ||
    !annibale_gpu_ready()`（mars 的 `annibale_gpu_ready()` 本身就是无锁读 `gpu_kept`，
    无需新增 `annibale_gpu_accepting`，`annibale_adreno.c` 未改）；`kDrmGemClose` 走
    `gemClose`；统计增加池命中/未命中/淘汰/过期计数。
  - `AnnibaleGPUSubmit.inc`：保留 §58 的 DPU surface 等待逻辑；`reap(&garbage, 16)` 并在
    解锁后 `gpuGarbageFlush`；五秒统计行补充按尺寸命中、miss、evict、expire。
  - 改动后行数：`AnnibaleGPU.cpp` 924、`AnnibaleGPUMemory.inc` 802、
    `AnnibaleGPUSubmit.inc` 343（均 ≤1200，亦符合新 3000 行约定）。

- **构建与产物。** `kernel-cl142.bin` 12,974,192 B，md5 `755b0fb63afb5ecd9a8cd7ca9a407b64`，
  stage-8 kalloc gate PASS；`payload-ios26cl142.bin` 12,975,120 B，md5
  `edf6c0620564e3e218c3a9dc6a41f518`（与 cl141 同 cmdline，`rdres=1b76000`、`--usb`、
  `--no-version`）。新增 `patches/ci-gpu-memory.patch`（874 行，md5
  `9b17901c562c35219bc3299e644ccb63`），`.github/workflows/build-xnu.yml` 在
  ci-dpu-zero-copy 后追加应用。验证截图：`docs/shots/ios26-root57-cl142-home.png`
  （1320×2868，md5 `983f9a35b08f07a01422780bd4d03ca3`，主屏无撕裂）。

- **测量（root57 不变，5 轮桌面滑动，同一 cmdline）。**
  - cl141 基线（同轮）：moving 88.9 fps（1b 83.7%、2b 7.8%、3b+ 8.4%，p50/p95 8.33/25.00 ms，
    25+ 28 次、50+ 7 次），post 111.8 fps，all 102.0 fps；2–9 s 基准尾里 `tl: t` ≥25 ms
    20 次（最大 59 ms），`tl: a` >10 ms 61 次（最大 65.1 ms）；GPU 缓冲每 5 s 仍新建
    27 个（188 us/个）与 10 个（94 us/个），保留 152 MB。
  - cl142 同轮：moving 92.5 fps（1b 86.1%、2b 6.0%、3b+ 7.9%，p50/p95 8.33/25.00 ms，
    25+ 25 次、50+ 2 次），post 112.3 fps（1b 95.9%，25+ 6 次、50+ 1 次），all 104.3 fps；
    `tl: t` ≥25 ms 12 次（最大 44 ms），`tl: a` >10 ms 62 次（最大 50.5 ms）；基准期间
    每 5 s 仅新建 4/5/0/1 个缓冲、保留池命中 22/14/5/4 个（0/17/5/0 等尺寸分布），
    保留池 246 MB、按字节上限淘汰 25 个；`s→ready` p50/p90/p99 4.06/5.31/5.59 ms。
    第二遍 cl142（加 10 ms 栈采样）moving 89.3 / post 110.9 / all 101.6 fps，说明 FPS
    轮间仍有 ±4 fps 波动；稳定结论是**缓冲分配路径的病态停顿消失**（≥25 ms 栈中不再出现
    `IOConnectCallStructMethod`/`libannibaleair`，稳态新建量降一个数量级），而非单独把
    FPS 拉到 120。

- **剩余缺口定位（临时 10 ms `stall` 栈采样，不保留补丁）。** 93 条 >10 ms 主线程栈里，
  最大项已从 IOKit 缓冲分配转为 CPU 侧：
  - 手势起手延迟：每个滑动按下后约 86–116 ms 才出现首帧新 latch（期间 SpringBoard
    `tl: a` 有 11.5 ms、34.5 ms 等长 turn，随后才提交其自身 4–5 次 GPU 提交），
    对应栈 `_UIGestureRecognizerRegisterInContainer`、SpringBoardHome/UIKit 更新、
    `IconServices`/`SBHIconServices` 约 42 ms、CA commit `QuartzCore+0x9a61c`。
  - 高频同步 XPC：多条 10–33 ms 栈经 `dispatch_mach_send_with_result_and_wait_for_reply`
    等回复，外层含 `CoreServices+0x520cc`/`+0x52494` 与 `Foundation+0x2984c`/`+0x29920`；
    同轮另一组 CoreServices 栈符号化到 `-[LSApplicationIdentity
    findApplicationRecordFetchingPlaceholder:error:]` / `-[LSApplicationRecord
    initWithBundleIdentifier:fetchingPlaceholder:error:]` / `-[FSNode
    initWithFileSystemRepresentation:flags:error:]`。这是 SpringBoard 主线程对
    LaunchServices/lsd 的同步查询延迟，受 SM8350 CPU 与 lsd 响应影响，非 GPU/锁竞争。
  - GPU 侧：提交在 kernel 内仍约 2.6–2.9 ms（含 DPU surface 等 latch 的 `tl: f` 等待），
    GPU 实际工作约 3.4–3.5 ms/提交、约 440–470 次/5 s；稳态 8.33 ms 拍占比 post 95.9%，
    滑动阶段的长间隔主要是起手与主线程停顿，而非 GPU pass 尾延迟单独造成。

- **hackios-mars 参考评估。**
  - `dl_max`：mars `sbdlink2.c` 已实现（`UIViewInProcessAnimationManager` /
    `UIKit.InProcessAnimationManager` 按面板速率）。
  - `anim_max`：按 hackios-mars `inject_sb.c` 机制临时实现 CALayer `addAnimation:forKey:`
    钩子（对 requested range 非 80..120 的动画复制并设 `{80,120,120}`）。日志显示原有
    动画多为 `30..120, 120`；实测 moving 94.7 / post 111.2 / all 104.4 fps，无显著收益，
    未纳入仓库。
  - `ax_rt`（Reduce Transparency）：用临时独立工具调用 libAccessibility
    `_AXSSetEnhanceBackgroundContrastEnabled(1)` 测试，moving 88.6 / post 105.5 /
    all 99.0 fps，无收益，已恢复为 0；最终未采用（保持原生外观）。
  - `ax_rm`（Reduce Motion）：会改变滑动转场行为，未作为性能方案采用。
  - hackios-mars 的 122 fps 是其自有渲染路径/简单桌面，不能直接套到 mars 的原生
    UIKit/CA/Liquid Glass 桌面栈；其可复用的帧率钩子已评估。

- **结论与下一步。** 本轮把 K90 的 GPU 缓冲/锁问题在 mars 上闭合：稳态缓冲池命中率接近
  100%，主线程缓冲分配停顿消除，FPS 小幅改善（约 +3–4 fps，波动内），但仍未稳定 120 fps。
  剩余缺口是 **SM8350 CPU 上 SpringBoard 主线程的起手工作与 LaunchServices 同步 XPC 延迟**；
  下一步应针对 lsd/CoreServices 查询路径（为何每次滑动触发多次同步查询、能否加速 lsd 响应
  或减少 SpringBoard 起手视图/图标工作）及主线程 CPU 调度/预热做优化，而非继续加 GPU
  内存池或降低 UI 效果。

- **回退与收尾。** 临时 `sbdlink2` 诊断库与 `sbdlink.cfg`（`dlmax,anim,stall,rates`）仅用于本轮
  诊断，已把 `/private/var/tmp/sbdlink2.dylib` 恢复为原始 71,360 B 版本、`sbdlink.cfg` 恢复为
  `dlmax,stall,rates`，并删除临时 `axset`；AX `rt=0/rm=0` 验证通过。darwin 保持 root57；
  设备已停止 iOS、重启回 Android 充电（adb 电量 28% charging）。本轮清理 cl141 及更早
  cl99–cl126 中间核/载荷、临时诊断库/配置、构建日志与原始运行日志（保留 cl135 基线、
  cl142 最终产物、本结论与截图）。


## 60. 2026-12-18 Control Center 空白控件与右上黑块：恢复 294 个 appex 与 LaunchServices 重建（root61）

- 现象：控制中心打开后 Calculator/Camera/BarcodeScanner 等圆钮图标空白，顶栏右上出现纯黑块。
- 图标根因（静态+实机探针）：
  - `/private/var/mobile/Library/ControlCenter/ControlsIconState.plist` 的控件元素是 iOS 26
    WidgetKit control 扩展：`com.apple.calculator.CalculatorWidget.control`（appex
    `CalculatorWidget.appex`，extension `com.apple.calculator.CalculatorWidget`）、
    `com.apple.camera.deeplink.button`（`LauncherControlExtension.appex`，extension
    `com.apple.camera.LauncherControlExtension`）、`com.apple.BarcodeScanner.button`
    （`BarcodeScannerWidgetExtension.appex`，extension
    `com.apple.BarcodeScanner.BarcodeScannerWidgetExtension`）；其余为旧版 CCUI 模块。
  - root45 起的 tree-build 丢掉了 `/Applications/**/PlugIns|Extensions` 下全部 `.appex`
    （PlugIns 为空）；旧 `CCUIAppLauncherModule` 资源与 `Assets.car` 并非这些控件的来源
    （`iconGlyph`/`init` 钩子在控制中心打开时未命中，root59/root60 只补 33 个 Assets.car 仍空白）。
  - 从 `os-apfs.img`（`/mnt/osimg/root/Applications` 与
    `/private/var/staged_system_apps`）恢复全部 294 个 `.appex` 到 tree-build（87 个 app、
    3,206 个文件、365,673,048 B），含上述 3 个控制扩展及 Weather/Calendar 小组件扩展；
    `CalculatorWidget` md5 `cc858aa02e15b023b60dd3772dfdc7cd`、`LauncherControlExtension`
    `62090f45e6be653919cd7bc0f7769e49`、`BarcodeScannerWidgetExtension`
    `ec3220dd622990bd40d1fd0ce36c1f92`。root60 已恢复的 33 个
    `System/Library/ControlCenter/Bundles/*/Assets.car` 保留。
- root61 构建与写入：`mkapfs_lowmem.py -z` 生成 `root61.apfs` 8,297,316,352 B（2,025,712 个
  4 KiB 块、256 空闲；143,057 文件、135,792 目录、1,949 符号链接、1,981,964 数据块），拆为
  `root61-1.bin`（4,026,531,840 B，md5 `cb3ea0f29d6f4cbef61bd707aea9716f`）与
  `root61-2.bin`（4,270,784,512 B，前 126×4 MiB md5 `df4b1ad1971b0f756daaa7e6c96c0cb5`）。
  Android 电量 21% 时用 `write_root61.sh` 写入 `sda35`（start 444422144、size 50331648），
  `/data/local/tmp` 余量 189,824,600 KB，回读 MD5 一致（`OK: darwin holds root61`），并删除手机端
  临时 part 文件。
- LaunchServices 重建：持久 `/private/var` 中 root60 的 csstore 未包含新 appex（冷启动后
  Weather/Calendar 小组件仍显示 `Waiting...`）。删除
  `/private/var/mobile/Containers/Data/InternalDaemon/C1D53975-DF17-4549-AA6C-D60DFCD29882/Library/Caches`
  下 4 个文件（`com.apple.LaunchServices-20971544-v2.csstore` 7,780,752 B、SystemDataOnly 版、
  SettingsStore.sql、AppProtectionStore.plist）并终止 `lsd`；`lsd` 重启后约 50 s 重建
  `com.apple.LaunchServices-20971544-v2.csstore` 9,355,264 B 与 SystemDataOnly 9,031,896 B
  （lsd CPU 约 51 s）。重启 SpringBoard 后主屏 Weather/Calendar 小组件开始渲染占位骨架/标签，
  控制中心 Calculator/Camera/QRCode 圆钮显示对应图标（截图
  `docs/shots/ios26-root61-controlcenter-1320x2868.png`、`docs/shots/ios26-root61-home-widgets-1320x2868.png`）。
- 右上黑块：
  - root58/root59/root60 的首次控制中心截图在像素 x=1152..1319、y=192..367（384..440 ×
    64..122.67 pt）出现纯黑 (1,1,1) 矩形（root60-cc2 约 84 s 后只剩 x=1152..1279、y=320..367 的
    底部残块及右缘小块；画面其余区域逐像素不变，黑块随背景材质重绘逐渐消退）。
  - 用注入 `regionprobe.dylib` 在 CCUIHeaderPocketView/CCUIStatusBar `layoutSubviews` 时扫描
    `SBControlCenterWindow` 全部视图与 CALayer：该区域没有任何对应 UIView/CALayer；CC 背景是
    全屏 `MTMaterialLayer`（`MTMaterialView`，filters `gaussianBlur`+`colorMatrix`），另有
    SBHomeScreenWindow 的 MTMaterialLayer 滤镜与 SBStatusBarWindow 的 luma tracking backdrop。
    黑块不是独立图层，而是背景材质/合成缓存残留。
  - root61 恢复 appex 并重建 LaunchServices 后，SpringBoard 重启首开 CC 与冷启动（原版
    sbdlink2.dylib）首开 CC 的同一区域均无黑块（像素 y192/250/300/367、x1200 为随背景渐变的
    9..79 灰）；此前 root58-60 的 widget 扩展处于 `Waiting...` 缺失状态，恢复后未再复现。
- 内核/用户态改动（cl144 载荷）：
  - 新增 `patches/ci-sbmetal-targets.patch`（`build-xnu.yml` 在 ci-gpu-memory 后应用）：Metal
    注入目标扩展为 SpringBoard、backboardd、iconservicesagent（name len 17），`star_sbmetal=1`
    或存在 `sb_inject` 时清理这些进程的 CS_RESTRICT|CS_HARD；MercuryPosterExtension 仍是未改
    的 arm64e 二进制，不能载入 plain arm64 AIR 库，故不列入。生产载荷
    `payload-ios26cl144.bin` 12,975,120 B，md5 `56c237a79de3df404e9f6eabd14e1d95`，内核 md5
    `1ee3e42c1b7e70f6ce5ec7ca932f2df6`；tree-build `libannibaleair.dylib` md5
    `18d3b25a30a8ddfc8be32d06e496b137`，`libannibalemetal.dylib`
    `9ae0576a97742fc2e7caccb94b510c11`，`libannibale-sbmetal-experiment.dylib`
    `f4e92e7c4bfc57cb60fbf8b83371fdba`。
  - `.github/workflows/build-userland.yml` 更新 K90 用户态/内核 pin 为
    `3b33f37545ece83102a58a774d26643a8dde10ba` / `c8102945b3dde58a0210a275eac86b1642b3060b`，
    移除 softpipe `RWA_SOFTWARE` 回退；`patches/air-dontcare-restore-skip.patch` 的 hunk 行号随
    新用户态源移到 `@@ -522,8 +522,15 @@`，保留 DontCare 颜色附件（i>=1 且非 framebuffer fetch）
    跳过 GMEM restore 的逻辑，避免多 pass 小组件输出丢失。
- 收尾与清理：设备最终留在 root61 + cl144 的 iOS 桌面（已关闭控制中心）；guest
  `/private/var/tmp/sbdlink2.dylib` 恢复原始 71,360 B 版本，删除本轮临时探针/日志
  （imgprobe、lstest、icontest、lsprobe、bundleprobe、ccsprobe、plistprobe、sbkill、
  iconprobe.log、viewprobe.log、lsreset、regionprobe.log 等），保留 anntouch、libt.dylib、
  sbdlink2.dylib。宿主删除 root58/root59/root60 中间镜像及分片（E: 24,289,042,432 B，WSL
  23 GiB）、本批临时目录 1.4 GB、`tools/__pycache__` 与 cl143 中间核/载荷（26 MB）；保留 root61
  （apfs 与分片）、root57 基线分片及 tree-build。


## 61. 2026-12-18 Control Center 编辑模式 plusL 玻璃卡片闪烁：fbfetch 批次停用硬件 binning（root62）

- **现象与复现。** iOS 26 控制中心进入编辑模式后，plusL 玻璃卡片（铃铛、亮度、音量、复制、
  计算器、相机等）出现纯黑或纯紫矩形块并逐帧变化（闪烁）；主屏、普通控制中心与其余界面正常。
  复现：下拉控制中心，点左上角编辑，连续截屏 3 帧，故障块随帧变化。
- **根因定位（诊断库 v15–v17 系列，`/private/var/tmp/fbfc.cfg` 运行时开关）。**
  - 1320×2868 整屏 pass 带 2 个附件（c0 BGRA8 TILE6_2、c1 RGBA16F），GMEM 1.5 MiB 切
    40 bins（288×368，S 顺序蛇形，`tpp_x=2`）；plusL 玻璃卡片由 framebuffer fetch（AIR
    `[[color(n)]]` → NIR `load_output` → `txf_ms_fb` → bindless fb-read 描述符读 GMEM）绘制。
  - 故障矩形恒等于「元素 bbox ∩ 该 draw 在 S 顺序中最早可见的 bin」：铃铛 (576,798,69,243)
    = bbox∩bin(2,2)，亮度 (864,798,54,306)=bin(3,2)，音量 (1152,798,39,306)=bin(4,2)，
    计算器 (402,1344,174,128)=bin(1,3)，相机 (675,1344,189,128)=bin(2,3)，复制卡片
    (948,1344,204,128)=bin(3,3) 纯紫 (168,50,168)，媒体右上角 (1152,252,39,116)=bin(4,0)；
    同一 bin 内可有多个独立元素（如 bin(4,3) 的两个小图标）同时出错，而每个元素在后续 bin
    正常。图标本体由后续 draw 正确绘制，出错的是玻璃卡片底色整块为常量色，证明是该 fbfetch
    draw 在 visibility stream 跳过后的首次执行异常，而非被整 draw 跳过。
  - 开关矩阵（同一会话，glitchcheck 统计纯黑/纯紫矩形）：`nobin=1`（所有批次关闭硬件
    binning）干净；`noviscull=1`（保留硬件 binning pass，但所有 draw 设 `IGNORE_VISIBILITY`）
    干净；`nofb_bin=1`（仅对 `batch->gmem_reason & FD_GMEM_FB_READ` 的批次关闭硬件 binning）
    干净。不修复项：`fbar`/`fbar2`/`qbar`（fbfetch 前 CCU flush/UCHE invalidate/WFM）、
    `blitbar`/`blitcache`/`clrbar`（tile restore / 每 bin 前清缓存与等待）、`uncond`（无条件
    restore/clear IB）、`leakdesc`（描述符 BO 不释放）、`spupd`/`sporder`（SP_UPDATE_CNTL
    与描述符顺序）、`prim=1`（`FLUSH_PER_OVERLAP_AND_OVERWRITE`）、`dirty=1`
    （`CP_SET_DRAW_STATE` dirty）。挂死/冻结项：`novis=1`、`fbignore=1`（仅 fbfetch draw
    IGNORE 造成混合 visibility 模式）、`nopatch=1`（fb-read 描述符清零）、`statewait=1`
    均导致 GPU 提交 OUTSTANDING 挂死；`dirty=1` 冻结 UI。
  - **根因：Adreno 660 上 GMEM framebuffer fetch 与硬件 binning 的 VSD visibility-stream
    draw skip 交互异常**；只有该 draw 首次真正执行的那个 bin 输出错误。
- **修复。** 新增 `patches/fd6-fbfetch-no-hw-binning.patch`（md5
  `ed9da24665bc6d08d429e7f3111307f5`）：`fd6_gmem.cc` 的 `use_hw_binning()` 对
  `batch->gmem_reason & FD_GMEM_FB_READ` 返回 false，让含 framebuffer fetch 的 GMEM 批次走
  软件 binning（每个 bin 在 bin scissor 内执行全部 draw，无 visibility stream），其余批次保留
  硬件 binning。`.github/workflows/build-userland.yml` 在
  `air-dontcare-restore-skip.patch` 之后应用该补丁。改动只涉及渲染路径选择，无 UI 交换、
  无硬编码着色器回退。
- **构建与写入（CI 配方）。** Mesa 26.2.5 + K90 pin `3b33f375` 的 `ul/tools/mesa` 补丁与
  `air` 拷贝 + `patches/air-dontcare-restore-skip.patch` + `patches/fd6-fbfetch-no-hw-binning.patch`，
  Mac 本地构建 `libannibaleair.dylib` 13,677,344 B，md5
  `8956cb8176286b12c267890b2506841a`（strip -x / install_name_tool / codesign）。
  `tree-build/annibale/lib/libannibaleair.dylib` 由 root61 的
  `18d3b25a30a8ddfc8be32d06e496b137` 更新为 `8956cb81…`；`mkapfs_lowmem.py -z` 生成
  `root62.apfs` 8,297,316,352 B（2,025,712 块、256 空闲，md5
  `02c43dfc0d0502abc9dc99a9df3bc3e7`），拆为 `root62-1.bin`（4,026,531,840 B，md5
  `45d3ebb65ef24cbd1d670c3dc903ef77`）与 `root62-2.bin`（4,270,784,512 B，前 126×4 MiB md5
  `df4b1ad1971b0f756daaa7e6c96c0cb5`）。Android 电量 22–23% 时用 `write_root62.sh` 写入
  `sda35`（start 444422144、size 50331648），回读 part1/part2 头 MD5 一致
  （`OK: darwin holds the current root image`）。
- **实机验证。** 诊断内核 + 注入 lib（无 AIR dontcare 版 `b1a0d6222c09bd80cfdd6910ae63f848`
  与含 AIR dontcare 版 `c0f4be8dadcbf1316bc3173341a56e10`）各 1–3 轮×4 帧编辑模式全部干净；
  生产 `payload-ios26cl144.bin` + root62 冷启动：guest `/annibale/lib/libannibaleair.dylib`
  md5 `8956cb81…`，不注入测试库、无 `fbfc.cfg`，两轮进入编辑模式共 8 帧全部无纯黑/纯紫
  矩形，普通控制中心与主屏正常；日志 `FD660` 进程为 SpringBoard/backboardd/iconservicesagent，
  无 `GPU is not ready`/`refused`/`made no screen`，无 `No system apps remain`。截图：
  `docs/shots/ios26-root62-cc-edit-1320x2868.png`（md5
  `645e49fa4c7e1bb418834c40fca9c57e`）、`docs/shots/ios26-root62-home-1320x2868.png`
  （md5 `aabade11fa3d69d878eddee55bfb5c07`）。设备最终留在 root62 + cl144 的 iOS 主屏。
- **清理。** guest 恢复原始 `/private/var/tmp/sbdlink2.dylib`（71,360 B，md5
  `6aec6eff328e54c36465ca3e436a893c`），删除 `libannibaleair-test.dylib`、`fbfc.cfg`、
  `ablate.log`、`env_*.txt`、`cpubench*`、`gest*`、`mgtest`、`mark`、`noop*`、`rkill`、`t1`、
  `test-hello.deb` 等探针；SpringBoard 持久偏好删除诊断用 `SBAutoLockTime=-1`（恢复
  mobile:mobile 600）。宿主删除临时目录 `ios26-gpu`（9.4 GB、1,097 文件，含 root62 暂存镜像、
  测试库与原始日志）及 `write_root62.sh`；保留 `root62-1/2.bin`、root61/root57 基线分片。
  Mac `out-new` 清除 23 个 lib 变体（`libannibaleair-v*.dylib`/`-nodc`），
  `out-new/libannibaleair.dylib` 更新为 `8956cb81…`，删除 `/tmp` 的 v15–v18 诊断补丁/备份
  与 `star/bsd/kern/kern_exec.c.orig`（内核 cl144 md5 `1ee3e42c1b7e70f6ce5ec7ca932f2df6`
  复核一致）；WSL 删除 `root58-libs`，保留 `root62.apfs`、`root61.apfs`、`tree-build`。

## 62. 2026-12-18 补丁链可复现性修复、热控降档硬下限（cl145）与 root62 复验

- **背景与更正。** §61 结尾把 `root62` 生产态出现的 GPU 卡死（`adreno: gpu: no answer:
  submission 1678 is the last, the core has done 1675`）归为 `fd6-fbfetch-no-hw-binning.patch`
  的回归。复查 `log_now.txt`（root62 + cl144，cmdline `adreno_speed=10
  adreno_speed_floor=10 gpu_pdc=0`）：卡死前 star 基线的热控调频连续降档
  `840→778→738→676→608 MHz`（`the GPU's speed is now 608 MHz (speed 6 of 10), 1931
  permille load`），紧接着 Q1675 完成、Q1676-1678 提交后 submission 1678 永不回 fence，
  ring 停在 3191/8192 words。§48.2 已证明该机型从高档降到 608 MHz 及以下会把 GPU 核心
  卡死；根因是 `star_gpu_speed_tick()` 的钳位顺序为
  `want < floor ? floor : (want > limit ? limit : want)`：热控上限 `star_speed_limit`
  在 floor 之后生效，可以突破 `adreno_speed_floor`。因此 `floor=10` 并非真正钉频，
  持续满载升温到 70 °C 后仍会被热控降到 608/540 等不稳定档。root62 的改动只是让
  fbfetch 批次走软件 binning，提高 GPU 负载和温度，触发已知的降档卡死，不是独立的
  Mesa 回归。
- **修复（`patches/ci-gpu-floor.patch`）。** `bsd/dev/star/annibale_adreno.c` 的
  `star_gpu_speed_tick()` 先应用热控上限再应用 floor：floor 成为硬下限（`adreno_speed_floor`
  钉频时热控只能降到 floor，不能继续下探）。生产 cmdline 在 cl144 基础上改为
  `adreno_speed=10 adreno_speed_floor=7 gpu_pdc=0`（热控/负载最低停在 676 MHz，已实测
  稳定；608 MHz 及以下不可用）。
- **补丁链同步修复（`patches/ci-kernel-sync.patch`）。** 从 `star.tar.gz` + 补丁链重建时
  在 `ci-dpu-zero-copy.patch` 处失败：Mac 构建树相对补丁链有 17 个已修改源码文件与 3 个
  新文件（`bsd/dev/star/annibale_gpu_ring.inc`、`iokit/Kernel/MiniFramebufferDpuScale.inc`、
  `iokit/Kernel/MiniFramebufferSmmu.inc`）未导出；旧 `ci-dpu-zero-copy.patch` /
  `ci-gpu-memory.patch` / `ci-sbmetal-targets.patch` 内容不完整（缺 `gpu_coherent`、
  `annibale_touch_lib`、`ownScreen` 低 DMA 扫描缓冲、DpuScale/Smmu 整文件等，且新文件
  无 `new file mode` 头）。以 `star.tar.gz + ci-xcode…ci-gmem-size` 为基线与 Mac 构建树
  逐文件比对，生成 `ci-kernel-sync.patch`（17 文件，含 3 个新文件，3291 行，覆盖 DPU
  零拷贝、GPU 缓冲池与 sbmetal 目标等全部尾部改动；`osfmk/kern/kalloc.c` 与
  `IOExtensiblePaniclog.h` 为构建期回填/上游恢复，不入补丁）。验证：全新解包 + workflow
  全序补丁（`ci-kernel-sync.patch` + `ci-gpu-floor.patch`）应用后，与 Mac 构建树全部
  `bsd/iokit/osfmk/libkern/pexpert/san/makedefs/security` 源文件比对差异数为 0。
  `.github/workflows/build-xnu.yml` 已改为在 `ci-gmem-size.patch` 后应用
  `ci-kernel-sync.patch` 与 `ci-gpu-floor.patch`；旧三个补丁文件保留作历史记录，不再
  直接应用。
- **构建与产物。** 本地 Mac 增量构建通过（`stage-8 kalloc gate PASS`）：
  `kernel-cl145.bin` 12,974,192 B，md5 `03143fa76564bfee2df6b09e55e7e749`；
  `payload-ios26cl145.bin` 12,975,120 B，md5 `5bfe67bac9a7c06fe802f774095c1882`，
  cmdline = cl144 仅改 `adreno_speed_floor=7`。
- **实机验证（root62 + cl145 + mars38，冷启动）。**
  - `root62-1.bin`（md5 `45d3ebb65ef24cbd1d670c3dc903ef77`）与 `root62-2.bin` 经 Android
    `su dd` 写入 `darwin`（回读 head MD5 `df4b1ad1971b0f756daaa7e6c96c0cb5` 一致）；
    loader 链 `mars-boot-v4m → mars38.hkub.gz → payload-ios26cl145 + fwimg.bin`。
  - `milestone: first_frame at 45.064 s (swap 1)`；guest
    `/annibale/lib/libannibaleair.dylib` md5 `8956cb8176286b12c267890b2506841a`（root62）。
  - 控制中心：编辑模式冷启动后 3 帧、热控后 3 帧，普通控制中心 2 张，plusL 玻璃
    卡片全部正常，无纯黑/纯紫矩形；截图 `docs/shots/ios26-root62-cl145-cc-edit-1320x2868.png`、
    `ios26-root62-cl145-cc-1320x2868.png`、`ios26-root62-cl145-home-1320x2868.png`。
  - 热控压力：192 s 连续滑动 + 控制中心开合（90 轮，约 24,000+ 次 GPU 提交）。速度日志
    显示热控上限生效（负载 2192 permille 时只升到 778、1990 时 738、1787 时停在 676）；
    全程最低 676 MHz，无 `608/540` 投票；`no answer: submission` 0 次、swap 超时 0 次，
    结束后 app switcher（Calendar）与编辑模式渲染均正常。设备最终留在 iOS 主屏，
    电量 28% 充电中。
- **清理。** 临时目录 `Temp/cc145` 里的原始帧/日志在截图入库后删除；保留 root61/root62
  分片（root61 回退基线、root62 当前）、cl144/cl145 载荷与内核、Mac 构建日志。
