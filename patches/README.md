# mars 补丁

本目录存放 mars 相对 star-ios26-port 基线的内核与设备层补丁。

## 约定

- 命名：`mars-NNNN-<子系统>-<简述>.patch`，例如 `mars-0001-touch-ftm5-spi.patch`。
- 生成：在 star 工作树（`/root/star26/star-native`）提交后 `git format-patch -1 --stdout`，保证可 `git apply` / `git am`。
- 每个补丁只做一件事；补丁说明写清依赖的 star stage 脚本与 boot-arg。
- 与 star 基线冲突时，先更新 star 基线，再 rebase 补丁，不手工改补丁内容。

## 计划中的补丁

| 编号 | 内容 | 依赖 |
|---|---|---|
| 0001 | 触摸：FocalTech FTM5 / SPI，mars 的 SE、GPIO、供电与面板判别 | star `annibale_goodix.c` 的 FTS 路径；hackios-mars `drivers/input/hakios.focaltech.c` |
| 0002 | 设备参数：mars ADT / identity / cmdline 的机型分支 | M3 采集数据 |
| 0003 | 存储：mars UFS 节点参数（厂商 ID、ICE、时钟） | M3 采集数据 |
| 0004 | 电池：ADSP battmgr 在 mars 上的参数 | hackios-mars 设备层 |

补丁未生成前不放入占位文件。
