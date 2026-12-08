#!/usr/bin/env bash
# 只读采集 mars 的设备信息（设备树、cmdline、分区、属性），供 ADT / cmdline / 驱动参数核对。
# 用法：bash scripts/dump-mars-info.sh
# 需要：adb 可用；设备已连接；root 优先用 adb root，其次 Magisk su。
# 本脚本不写手机任何内容。
set -uo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
EXPECT="${MARS_DEVICE:-mars}"
STAMP="$(date +%Y%m%d-%H%M%S)"
OUT="$ROOT/dumps/$STAMP"

command -v adb >/dev/null 2>&1 || { echo "缺 adb" >&2; exit 1; }
adb wait-for-device

DEV="$(adb shell getprop ro.product.device 2>/dev/null | tr -d '\r')"
if [ "$DEV" != "$EXPECT" ]; then
    echo "当前设备代号为 '${DEV:-未知}'，不是 $EXPECT。中止。" >&2
    echo "确认连接的是小米 11 Pro（mars）后重试；可用 MARS_DEVICE 覆盖。" >&2
    exit 1
fi

# 选择 root 方式：adb root > Magisk su > 无。
ROOT_MODE="none"
if adb shell id 2>/dev/null | grep -q 'uid=0'; then
    ROOT_MODE="adb"
else
    adb root >/dev/null 2>&1 || true
    adb wait-for-device
    if adb shell id 2>/dev/null | grep -q 'uid=0'; then
        ROOT_MODE="adb"
    elif adb shell 'su -c id' 2>/dev/null | grep -q 'uid=0'; then
        ROOT_MODE="su"
    fi
fi
echo "root 方式：$ROOT_MODE"

# 以可用权限执行设备端命令（命令串内不要带单引号）。
sh_ro() {
    if [ "$ROOT_MODE" = "su" ]; then
        adb shell "su -c '$1'"
    else
        adb shell "$1"
    fi
}

mkdir -p "$OUT"
echo "输出目录：$OUT"

text() { sh_ro "$1" 2>/dev/null | tr -d '\r'; }

text 'getprop'                   > "$OUT/getprop.txt"
text 'cat /proc/cmdline'         > "$OUT/cmdline.txt"
text 'cat /proc/version'         > "$OUT/version.txt"
text 'cat /proc/partitions'      > "$OUT/partitions.txt"
text 'ls -l /dev/block/by-name'  > "$OUT/by-name.txt"
text 'dmesg'                     > "$OUT/dmesg.txt" || true
text 'getprop ro.boot.slot_suffix' > "$OUT/slot.txt"

# 设备树：在设备端打包到 /data/local/tmp（临时文件，采完删除），再 pull。
# 不直接 exec-out 流式 tar：toybox tar 经 adb exec-out 传输会产生损坏的归档。
echo "采集设备树..."
REMOTE_TAR=/data/local/tmp/mars-dt.tar
if [ "$ROOT_MODE" = "su" ]; then
    adb shell "su -c 'rm -f $REMOTE_TAR; tar -C /sys/firmware/devicetree/base -cf $REMOTE_TAR . && chmod 644 $REMOTE_TAR'" >/dev/null 2>&1
else
    adb shell "rm -f $REMOTE_TAR; tar -C /sys/firmware/devicetree/base -cf $REMOTE_TAR . && chmod 644 $REMOTE_TAR" >/dev/null 2>&1
fi
# 双斜杠防止 Git Bash 把远程路径改写成 Windows 路径。
if ( cd "$OUT" && adb pull //data/local/tmp/mars-dt.tar ./devicetree.tar >/dev/null 2>&1 ) \
        && tar -tf "$OUT/devicetree.tar" >/dev/null 2>&1; then
    echo "  设备树：devicetree.tar（$(tar -tf "$OUT/devicetree.tar" | wc -l) 项）"
    tar -tf "$OUT/devicetree.tar" 2>/dev/null | grep -Ei 'splash|ufs|dpu|touch|focal|qupv3_se11|reserved-memory|chosen' \
        > "$OUT/devicetree-key-nodes.txt" || true
else
    rm -f "$OUT/devicetree.tar"
    mkdir -p "$OUT/devicetree"
    if ( cd "$OUT" && adb pull //sys/firmware/devicetree/base ./devicetree >/dev/null 2>&1 ); then
        echo "  设备树：devicetree/"
    else
        echo "  警告：设备树读取失败（需要 root）。其余文件已保存。" >&2
    fi
fi
adb shell "rm -f $REMOTE_TAR" >/dev/null 2>&1 || true

echo
echo "采集完成。要点核对："
echo "  - $OUT/cmdline.txt：bootdevice / panel / slot"
echo "  - $OUT/devicetree*：UFS / DPU / splash / 触摸节点"
echo "  - $OUT/by-name.txt：分区布局（只读记录）"
