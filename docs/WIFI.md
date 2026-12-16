# Wi-Fi（QCA6490 / ath11k）与 Safari 网页

2026-12-16 实机结果：mars（Xiaomi 11 Pro，SM8350）的 iOS 26 磁盘根线已经能扫描、连接、上网：

- `Settings` 的 Wi-Fi 页可扫描、输入密码并点确认加入 WPA2 网络（CCMP）；`cl100` 修复了 iOS 26 大内核事件 `EMSGSIZE` 丢包后，新网络加入不再卡在 `Joining...`；
- `apple80211` 报告 join 完成、link up，DHCP 取得 IPv4 与默认路由；
- 状态栏显示已连接 Wi-Fi 图标；
- Safari 启动 WebKit 的 `Networking` / `WebContent` / `GPU` 三个扩展进程，打开并渲染 `https://example.com/`（见 `docs/shots/ios26-wifi-safari-example-1440x3200.png`）。

测试网络凭据只存在于设备持久化 `/private/var/db/wifi.standing`（guest 分区，不进仓库）。

## 1. 组成

| 层 | 位置 / 补丁 | 作用 |
|---|---|---|
| Linux ath11k | `tools/mk-ath11k.sh`、`tools/hakios-ath11k-profile.py` | 取 Linux 7.0.14 的 `drivers/net/wireless/ath/ath11k`（原样），生成 QCA6490（lemonade）profile：`core.c/h`、`ce.c/h`、`hw.c`、`qmi.c`（两个 QMI 固件 DDR 窗口改由内核已有的保留窗口提供，避免耗尽 ring 区） |
| LinuxKPI / mac80211 层 | `wifi/lx/` | FreeBSD 15.1 LinuxKPI 头文件（带 `wifi/lx/patches`）及我们自己的实现：`lx_base.c`（+ `lx_base_mem.inc`：锁、睡眠、工作队列、DMA/内存、skb、固件读取）、`lx_80211.c`（+ `lx_80211_station.inc`：注册 radio、监管域、扫描、station、WPA2 四次握手入口）、`lx_bus.c`、`lx_wpa.c` |
| 内核 shim（`ci-wifi.patch`） | `bsd/dev/star/hakios.wifi_pcie.c`（+ `hakios.wifi_pcie_{setup,dma,mhi,ipcr,driver,power,qmi,qrtr}.inc`，按职责拆开、同一编译单元顺序包含）、`hakios.radio_pcie.c`、`hakios.lx_pcie.c`、`hakios.qmi.c`、`hakios.sta.c`、`hakios.apple80211.c`、`hakios.net.c`、`hakios.wifi_glue.c`、`iokit/Kernel/hakios.wlan.cpp`；`bsd/kern/kern_event.c`（`kev_post_msg_internal()` 大事件改用 `m_getcl` 簇 mbuf） | PCIe root/QMP、SMMU 私有地址空间、BHI/MHI 固件下载、IPCR/QRTR/QMI、board/cal 文件、Apple80211 ioctl、BSD `en0` 与 `IO80211`/`IO80211Controller` 节点 |
| 沙箱扩展（`ci-sandbox.patch`） | `bsd/kern/kern_minisandbox_extension.inc`、`kern_minimac.c`、`libkern/amfi/miniamfi_entitlements.cpp` | `com.apple.sandbox.container` 等 entitlement 与 sandbox extension issue/consume/release；MobileSafari 与 WebKit 扩展进程启动所需 |

`makedefs/MakeInc.def` 增加 `LD_KERNEL_ARCHIVES += $(HAKIOS_OBJECTS)`；本机 Mac 与 CI 都把 `tools/mk-ath11k.sh` 的产物 `ath11k-build/out/ath11k.o` 通过 `HAKIOS_OBJECTS` 链进内核。CI 的 `build-xnu.yml` 增加 `ci-sandbox.patch`、`ci-wifi.patch` 应用步骤与 ath11k 构建步骤。

## 2. 启动参数与网络

生产 payload 使用 `docs/DARWIN-PARTITION.md` §54 的 cmdline 加 Wi-Fi 项：

```
hakiospcie_wifi=24 hakiospcie_runtime=1 hakiospcie_dma_verified=1
wifi_board_cap=0 wifi_mem_real=1 wifi_board_elf=1 wifi_grant=1
```

启动日志关键行：

```
wifi-pcie: wifi: loaded standing network "<SSID>" from /private/var/db/wifi.standing
wifi-pcie: lx: THE NETWORK IS JOINED: frames can pass
apple80211: the station says: a join is over, 0
apple80211: the station says: the link, 1
```

此前 hackios-mars 的 stage 22 阻塞点（board data 58 KB 超过每次启动 4 条 6,144 字节限制）已由 `hakios.wifi_pcie.c` 的 QMI 文件服务、BDF ELF/分片处理与重新下载路径打通；`haltRestart(7)` 的 QMI 初始化竞态（见 §4）也在本线修复。

## 3. 根镜像：ExtensionKit、Cryptex 与 LaunchServices

Safari 网页渲染依赖三个 WebKit ExtensionKit 扩展（`com.apple.WebKit.WebContent/Networking/GPU`）。只把它们放进 `/private/preboot/Cryptexes/OS` 时，LaunchServices 重建后 Safari 仍然对三者报 `-10814`（`Unable to find this application extension record in the LaunchServices database`）。根因与修复：

1. **ExtensionKit extension point 缺失**：`lsd` 启动日志出现
   `Failed to read extension point cache at URL file:///System/Library/ExtensionKit/ExtensionPoints/`
   与 `Registering extension com.apple.WebKit.* but haven't yet registered extension point`。
   基础 OS 镜像（`094-54256-108.dmg`）本来带完整的 `/System/Library/ExtensionKit`：
   `ExtensionPoints/` 62 个 `.appexpt`（含 `com.apple.BrowserEngine.appexpt`，定义
   `com.apple.web-browser-engine.webcontent/rendering/networking`）和 `Extensions/` 261 个 appex
   （其中 5 个 WebKit 扩展在原生根里是指向 `../../../../System/Cryptexes/OS/...` 的符号链接）。
   本移植早期 tree-build 丢掉了整个 `ExtensionKit`，从 `tree-os2` 恢复后重建根镜像 `root52.apfs`
   （8,096,309,248 B，`mkapfs_lowmem.py -z -o root52.apfs ROOT=tree-build`；按 `dd bs=4M count=960` /
   `skip=960` 拆成 `root52-1.bin`/`root52-2.bin`，在 Android 下用 `su -c dd` 写入 `sda35` 并做首尾 MD5 回读）。
   当前基线 `root53` 在 `root52` 基础上只还原原版 dyld 共享缓存并加入 D94 EventTimingProfiles，
   上述 `ExtensionKit` 与 Cryptex 内容不变（见 `DARWIN-PARTITION.md` §56）。

2. **SystemCryptex / AppCryptex 内容**：`094-54345-109.dmg`（SystemCryptex）与
   `094-54871-112.dmg`（AppCryptex）是两个 sealed APFS 卷（`bt_flags=0x1c2`：HASHED+NOHEADER，
   节点对象头为 0，子节点值是 8 字节相对偏移 + 32 字节 SHA-256，通过 omap 解析；文件 extent 在卷超级块
   `+0x408` 指向的物理 `fext_tree`）。SystemCryptex 共 2015 个文件、846 个目录、104,935,157 B，
   decmpfs 类型 14（LZBITMAP resource fork，1595 个）与类型 9（220 个）；用 K90 的 `libzbitmap`
   解码后写入 `tree-build/private/preboot/Cryptexes/OS`（跳过 4.9 GB 的 `com.apple.dyld` 缓存），
   AppCryptex 写入 `.../Cryptexes/App`。`/System/Cryptexes/OS -> ../../private/preboot/Cryptexes/OS`、
   `/System/Cryptexes/App -> ../../private/preboot/Cryptexes/App` 链接随之解析。

3. **LaunchServices 数据库重建**：删除
   `/private/var/mobile/Containers/Data/InternalDaemon/*/Library/Caches/*LaunchServices-*.csstore`
   并 `killall lsd`。root52 上 lsd 日志显示 `registering app extension` 261 次，WebKit 扩展不再提示
   `haven't yet registered extension point`；csstore 中出现 `com.apple.WebKit.WebContent` /
   `ExtensionPoints` 记录，`containermanagerd` 为三个 WebKit 扩展建立容器。Safari 日志从
   `LaunchServices error ... -10814` 变为
   `WebContentProcess: Found matching appex record`，随后启动 `com.apple.WebKit.Networking`（pid 476）等进程。

   注意：删 LaunchServices 缓存后要等 lsd 重建完成（约 30–40 秒）再打开 Safari；重建前的旧库没有扩展记录。

## 4. 调试中修复的内核问题

- **iOS 26 大内核事件被 `EMSGSIZE` 丢弃（新网络加入卡在 `Joining...`）**：iOS 26 的
  `EVENT_ASSOC_DONE` 载荷 460 B（加上 `en0` 16 B 与 `kern_event_msg` 头共 500 B）、
  `EVENT_LQM_CHANGED` 载荷 472 B（总 512 B），而 `kev_post_msg_internal()` 只允许放进单个
  mbuf（`total_size > MLEN` 就返回 `EMSGSIZE` = 40）。日志表现为
  `apple80211: kev_post_msg(code 9, 460 bytes) error 40` 与 `code 39, 472 bytes error 40`；
  wifid 收不到加入完成事件，Settings 输入密码后一直显示 `Joining...`、右上角确认变灰。
  修复与 K90 的 `83-bsd%kern%kern_event.c.patch` 相同：`total_size > MLEN && <= MCLBYTES` 时
  用 `m_getcl(wait, MT_DATA, 0)` 分配簇 mbuf，否则 `m_get`。`patches/ci-wifi.patch` 现包含
  `bsd/kern/kern_event.c`（共 34 个文件）。

- **LX 全局锁竞态**：初版 `lx_os_lock` 用 `pcie_lock_once` 懒初始化锁，Wi-Fi 初始化多线程同时进入时会覆盖锁对象，日志出现
  `panic: Mutex 0xfffffff9405c8910 is unexpectedly not owned by thread ... @lock_mtx.c:148`
  （`GenericARMPE::haltRestart(7)`）。改为静态 `LCK_GRP_DECLARE(pcie_lck_grp, "wifi-pcie")` +
  `LCK_MTX_DECLARE(pcie_lock, &pcie_lck_grp)`，`lx_os_sleep` 使用
  `lck_mtx_sleep_deadline(&pcie_lock, ...)`；`cl97` 起启动不再 panic。
- **MobileSafari 崩溃**：`SafariCore`/`SafariServices` 框架目录原本是指向 `/System/Cryptexes/OS` 的悬空符号链接，
  补齐 Cryptex 后不再触发 `safari_safariInjectedBundleURL` 断言。
- **ExtensionKit 缺失**：见 §3。只拷贝 5 个 appex 到根卷、不恢复 `ExtensionPoints` 时，LaunchServices 会登记扩展但查不到 extension point，Safari依旧 `-10814`。

## 5. Loader 的 USB 防卡死

`patches/mars-loader/loader-mars.patch` 新增：
- `usb_data_timeout`：loader 的 fastboot download/upload 传输在 20 s 无进展时调用
  `USB->abort_xfer(endpoint)` 并退出传输，防止主机脚本被终止（例如 `oem log`/`get_staged` 超时）后端点永久占用；
- 运行态（有 kernel）的 3 s 超时同样 `abort_xfer`；
- `out/mars37.hkub.gz` 用更新后的 `loader.efi`（97,792 B，identity V59AP）重打包为 102,400 B HKUB / 46,658 B gzip；2026-12-16 cl99+root52 启动经该 loader 验证。
- `out/mars38.hkub.gz`（46,802 B，identity D94AP / iPhone 16 Pro Max，`loader.efi` 98,304 B）与 `cl101` + `root53` 于 2026-12-17 启动正常，日志仍有 `THE NETWORK IS JOINED` 与 link 事件。

## 6. 实机验证记录（2026-12-16）

| 轮次 | 内核 / 根镜像 | 结果 |
|---|---|---|
| cl95 / root49 | 旧内核 + cryptex OS/App + 5 appex | Safari UI 打开，MobileSafari 不崩，但 WebKit appex `-10814` |
| cl95 / root50 | 同上 | QMI 初始化 `Mutex ... not owned` panic |
| cl97 / root50 | LX 锁修复 + cryptex appex | 启动正常、Wi-Fi join/link up；WebKit 仍 `-10814` |
| cl98 / root51 | 加重建 LS 后 | lsd 登记 5 appex，但缺 `ExtensionPoints`，Safari 仍 `-10814` |
| cl98 / root52 | 恢复完整 `ExtensionKit`（62 points + 261 appex） | lsd 登记 261 扩展；Safari 打开 `https://example.com/` 正常渲染，截图 `docs/shots/ios26-wifi-safari-example-1440x3200.png` |
| cl99 / root52 | 拆分 Wi-Fi 源码后的干净内核（无 applog）+ 新 `out/mars37.hkub.gz` | 启动正常；Wi-Fi join/link up，Safari 渲染 `https://example.com/`，状态栏 Wi-Fi 图标正常；无 `-10814`；截图路径 `docs/shots/ios26-wifi-safari-example-1440x3200.png`（后由 cl100 截图更新） |
| cl100 / root52 | 加 `kern_event.c` 大事件簇 mbuf 修复的内核（`kernel-cl100.bin`，md5 `a5d1076c220e6bc0b20b75d17e744055`） | 启动正常，自动连接日志不再有 `kev_post_msg` error 40；在 Settings Wi-Fi 页选中 `TP-LINK_5G_F25A`，输入密码后点确认（蓝色对勾）成功加入：`THE NETWORK IS JOINED`、`the station says: a join is over, 0`、`the station says: the link, 1`，Wi-Fi 页显示对勾与状态栏 Wi-Fi 图标，Safari 打开 `https://example.com/` 渲染正常；截图 `docs/shots/ios26-wifi-connected-settings-1440x3200.png`、`docs/shots/ios26-wifi-safari-example-1440x3200.png` |

结论材料保存在本批 `wifi-port/`（不进仓库）：`cl100-wifi-connected.png`、`cl100-safari-example.png`、`cl100-home.png`；较早的原始串口流（`cl98-r52-lsdlog.txt`、`cl99-r52-final-log.txt`、`cl100-*-log.txt`）在结论摘录进本文后已清理。
