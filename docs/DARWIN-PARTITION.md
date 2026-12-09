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
