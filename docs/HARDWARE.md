# mars 硬件档案

Xiaomi 11 Pro（`mars`）。数据来源：hackios-mars 设备层（iOS 16.5 实机验证）、star-ios26-port 平台常量、本地参考克隆，以及 2026-12-08 实机只读采集（`scripts/dump-mars-info.sh`，序列号不入库）。

实机信息（2026-12-08）：`ro.product.device=mars`，型号 `M2102K1AC`，MIUI 14 / Android 13（`V14.0.13.0.TKACNXM`），当前 slot `_b`，bootloader 已解锁（`verifiedbootstate=orange`），Magisk `su` 可用；`adb root` 不可用（user 构建）。

## 总表

| 项目 | 参数 |
|---|---|
| 设备代号 | `mars` |
| SoC | Qualcomm SM8350 "lahaina" / Snapdragon 888 |
| CPU | 1× Cortex-X1 + 3× Cortex-A78 + 4× Cortex-A55 |
| 内存 | 12 GB |
| 屏幕 | 1440×3200 AMOLED，120 Hz |
| GPU | Adreno 660 |
| 存储 | UFS 3.1 |
| 触摸 | FocalTech FTM5，SPI（`qupv3_se11_spi`） |
| Wi-Fi | QCA6490（PCIe） |
| 音频 | CS35L41 双 I2C 功放 + TERT_MI2S |
| 电池管理 | ADSP battmgr（`PMIC_RTR_ADSP_APPS`） |

## 帧缓冲 / 显示

mars 的 splash 内存与 star 相同（2026-12-08 设备树实采确认）：

- `reserved-memory/splash_region`：基址 `0xEA600000`，大小 `0x2300000`（`reg = <0x0 0xea600000 0x0 0x2300000>`）。
- 面板：1440 × 3200，`androidboot.oled_panel_id=K2_0A_MP`，DT 节点 `qcom,mdss_dsi_k2_38_08_0a_mp_dsc_cmd`。
- 命令模式下发：`qcom,mdss_dsi_k2_38_08_0a_mp_dsc_cmd`（cmdline `msm_drm.dsi_display0`）。
- star 基线常量：`STAR_SPLASH_PHYS 0xEA600000`、`STAR_PANEL_WIDTH 1440`、`STAR_PANEL_HEIGHT 3200`（`star-ios26-port/bsd/dev/star/star_display_handoff.c`）。
- 单缓冲，无 A/B；`fb_dcs/fb_dim/fb_flip` 显式置 0。
- DPU：`qcom,mdss_mdp@ae00000`（reg `0xAE00000` + `0x84000`）；DSI ctrl0 `0xAE94000`。

## 触摸

设备树实采（2026-12-08）：

- SPI 控制器：`soc/spi@a8c000`，compatible `qcom,spi-geni`，reg `0xA8C000` + `0x400000`（即 `qupv3_se11_spi`）。
- 触摸节点：`soc/spi@a8c000/fts@0`，compatible `st,spi`，reg `<0>`（CS0）。
- 中断：`interrupts = <0x17 0x2008>`（GIC SPI 23）。
- `spi-max-frequency = 7000000`（7 MHz）。
- 坐标范围：`fts,x-max = 1440`，`fts,y-max = 3200`。
- 供电：`avdd-supply`、`vdd-supply`；pinctrl：`pmx_ts_active` / `pmx_ts_suspend`；GPIO 名：`fts_irq`、`fts_rst`。
- hackios-mars 称其为 FocalTech FTM5 / ST FingerTip（`CONFIG_HAKIOS_FOCALTECH`，`drivers/input/hakios.focaltech.c`），iOS 16.5 上点按/拖动/Home 手势已验证（粗糙）。

star 基线：`bsd/dev/star/annibale_goodix.c` 同时支持 Goodix GT9916 与 FocalTech FT3680（FTS 5.x SPI 协议：`0xC1` 读、`0xC0` 写、CRC-16/Kermit），但串口引擎与 GPIO 按 star 写死：

- star：SE13，AVDD GPIO132，VDD GPIO154，SPI 功能号 1（qup11）。

移植要点：mars 的 SE 为 11（`0xA8C000`）、CS0、IRQ 23、7 MHz；GPIO/供电按 `fts_irq`/`fts_rst` 与 `avdd-supply`/`vdd-supply` 解析（实采数据在 `dumps/`，不入库）。协议层复用 star 的 FTS 路径，先用 boot-arg 分流，不破坏 star 参数。

## UFS

设备树实采（2026-12-08）：

- `soc/ufshc@1d84000`，compatible `qcom,ufshc`，cmdline `androidboot.bootdevice=1d84000.ufshc`。
- reg：`0x1D84000` + `0x3000`，`0x1D88000` + `0x8000`，`0x1D90000` + `0x9000`。
- PHY：`soc/ufsphy_mem@1d87000`。
- 其他属性：`dma-coherent`、`qcom,ufs-bus-bw`、`lanes-per-direction`、ICE（`qcom,ice`）由设备树给出。

star 基线：UFSHCI 存储栈已验证 APFS 容器挂载（同 SoC）。mars 需要核对 vendor/device ID、ICE 与时钟表；hackios-mars `devices/mars/soc.args` 提供 SoC 级地址。默认只读 / RAM；写入需显式开启且自建分区。

## 内存图（设备树实采）

`memory/reg`（#address-cells=2，#size-cells=2）共 3 段：

| 基址 | 大小 |
|---|---|
| `0x0_80000000` | `0x0_37500000` |
| `0x2_00000000` | `0x1_80000000` |
| `0x0_C0000000` | `0x1_40000000` |

合计约 12 GB。ADT 生成必须按这三段描述，不能写成单一连续区间。

保留区包括：`splash_region`（`0xEA600000` + `0x2300000`）、`disp_rdump_region@e1000000`、`modem_region@8f000000`（256 MB）、`pil_*`、`qseecom_*`、`hyp_region@80000000` 等；完整列表见实采 `dumps/*/devicetree/reserved-memory/`。

## SoC 地址（来自 mars 设备树，hackios-mars `devices/mars/soc.args`）

| 名称 | 地址 |
|---|---|
| `soc_ipa_base` | `0x1e40000` |
| `soc_gsi_base` | `0x1e04000` |
| `soc_ipcc` | `0x408000` |
| `soc_aoss` | `0xc300000` |
| `soc_rsc` | `0x18220000` |
| `soc_apps_smmu` | `0x15000000` |
| `soc_smem` | `0x80900000` |
| `soc_imem` | `0x14600000` |
| `soc_mpss_mem` | `0x8f000000`（256 MB modem region） |
| `ufshc` | `0x1d84000`（reg 含 `0x1d88000`、`0x1d90000`） |
| `ufsphy_mem` | `0x1d87000` |
| `spi@a8c000`（qupv3_se11） | `0xa8c000` |
| `mdss_mdp` | `0xae00000` |
| `mdss_dsi_ctrl0` | `0xae94000` |

## Wi-Fi

QCA6490（PCIe；`17cb:1103`，SM8350 PCIe root complex 0）。2026-12-16 已在 mars iOS 26 磁盘根线实机打通：内核 shim（`ci-wifi.patch`）提供 PCIe/QMP/SMMU、BHI/MHI 固件下载、IPCR/QRTR/QMI、Apple80211、BSD `en0` 与 `IO80211` 节点；Linux 7.0.14 的 ath11k 经 `tools/mk-ath11k.sh` 打 QCA6490 profile 后由 `HAKIOS_OBJECTS` 链入内核；`wifi/lx` 提供 LinuxKPI/mac80211/WPA2 层。Settings 可扫描并连接 WPA2 网络、DHCP 与状态栏图标正常，Safari 可加载网页。架构与根镜像（`root52` 的 ExtensionKit/ExtensionPoints/Cryptex）要求见 [`WIFI.md`](WIFI.md)。

## 启动链

- 采用 star 路线：UEFI `loader.efi` + payload + `p2-boot.img` reseal，`fastboot boot`。
- 不使用 hackios-mars 的 xnuloader（iOS 16 链路）。
- Mu-Silicium UEFI 仅作可选备选，默认不引入。

## 设备身份（identity）

- 从使用者自己持有的 iOS 26 IPSW 设备树提取（参考 UniXNU-zeta `scripts/make-zeta-adt.py`、IOS-LISA `make-lisa-adt.py`）。
- 当前基线为 iPhone 16 Pro Max（`iPhone17,2` / `D94AP`，`identity-d94ap.h`，屏幕 1320×2868@3），对应 1440×3200 面板比例最接近的大屏机型；`CAEnableMedina=false` 偏好绕过 SIL。更换 identity 后须删除持久 `/private/var` 中的 `com.apple.MobileGestalt.plist` 缓存并冷启动一次，让 MobileGestalt 按新设备树重建。
- identity 影响 UI 形态（如 `thin-bezel`、`oled-display`、`artwork-device-idiom`；缺省会被识别为带 Home 键的旧机型，手势行为错误）。
- 仓库不包含 IPSW 或提取产物。
