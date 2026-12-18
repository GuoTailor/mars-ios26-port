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

## 2026-12-18 补丁链同步

- `ci-kernel-sync.patch`：在 `ci-xcode26-implicit-decls.patch` … `ci-gmem-size.patch` 之后应用，
  把 Mac 构建树相对补丁链缺失的 17 个源码文件改动（含 `annibale_gpu_ring.inc`、
  `MiniFramebufferDpuScale.inc`、`MiniFramebufferSmmu.inc` 三个新文件）合为一个补丁，覆盖
  DPU 零拷贝上屏、GPU 缓冲池与 sbmetal 注入目标等尾部成果。应用后与构建树逐文件一致
  （`kalloc.c` 由构建期 stage-8 回填、`IOExtensiblePaniclog.h` 由构建脚本恢复，不在补丁内）。
- `ci-gpu-floor.patch`：在 `ci-kernel-sync.patch` 之后应用。`star_gpu_speed_tick()` 先应用
  热控上限再应用 `adreno_speed_floor`，让 floor 成为硬下限（防止热控降档越界到 608 MHz
  以下导致 GPU 核心卡死）。
- `ci-dpu-zero-copy.patch`、`ci-gpu-memory.patch`、`ci-sbmetal-targets.patch` 已被
  `ci-kernel-sync.patch` 取代，内容不完整且不能独立从 star 基线应用，保留作历史记录，
  不要再放进构建流程。
