#!/usr/bin/env bash
# 在 WSL 内打包 mars 的 fastboot boot 镜像：U-Boot + HKUB(loader, payload)。
# 用法：bash scripts/pack-mars-boot.sh KERNEL [RAMDISK] [CMDLINE]
#   默认 RAMDISK = $HAKIOS_MARS/prebuilt/userland/hello，CMDLINE = cpus=1
# 依赖（见 docs/BOOT-CHAIN.md）：
#   $HAKIOS_MARS/u-boot/build-mars/u-boot.bin
#   $HAKIOS_MARS/xnuloader/loader.efi
#   $HAKIOS_MARS/devices/mars/prebuilt/device-tree.dtb（手机 live FDT，不提交）
#   $HAKIOS_MARS/devices/mars/prebuilt/mkbootimg.py
set -euo pipefail

HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO="$(cd "$HERE/.." && pwd)"
H="${HAKIOS_MARS:-/root/star26/hackios-mars}"

KERNEL="${1:?用法: pack-mars-boot.sh KERNEL [RAMDISK] [CMDLINE]}"
RAMDISK="${2:-$H/prebuilt/userland/hello}"
CMDLINE="${3:-cpus=1}"
OUT="${OUT:-$REPO/out/mars-boot.img}"

for p in "$H/u-boot/build-mars/u-boot.bin" "$H/xnuloader/loader.efi" \
         "$H/devices/mars/prebuilt/device-tree.dtb" "$H/devices/mars/prebuilt/mkbootimg.py" \
         "$KERNEL" "$RAMDISK"; do
    [ -f "$p" ] || { echo "缺文件: $p" >&2; exit 1; }
done

mkdir -p "$REPO/out" "$REPO/work"
TMP="$REPO/work/payload.bin"

python3 "$H/xnuloader/mkpayload.py" -o "$TMP" \
    "kernel=$KERNEL" "ramdisk=$RAMDISK" --cmdline "$CMDLINE"

python3 "$H/tools/mkubootimg.py" -d mars -p "$TMP" \
    -l "$H/xnuloader/loader.efi" -o "$OUT"

ls -l "$OUT"
echo "下一步（仅 RAM 启动，不刷分区）："
echo "  adb reboot bootloader && fastboot boot $OUT"
