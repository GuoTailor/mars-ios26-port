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
