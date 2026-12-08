#!/usr/bin/env bash
# 检查 mars-ios26-port 的主机前置条件。只读，不改动任何东西。
# 用法：bash scripts/check-prereqs.sh
set -uo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
FAIL=0
WARN=0

say()  { printf '%-6s %s\n' "$1" "$2"; }
fail() { say "FAIL" "$1"; FAIL=$((FAIL + 1)); }
warn() { say "WARN" "$1"; WARN=$((WARN + 1)); }
ok()   { say "OK"   "$1"; }

echo "== 仓库 =="
[ -f "$ROOT/README.md" ] && ok "仓库根：$ROOT" || fail "找不到 README.md，脚本不在仓库内？"

echo
echo "== 设备工具 =="
for t in adb fastboot; do
    if command -v "$t" >/dev/null 2>&1; then
        ok "$t：$(command -v "$t")"
    else
        fail "缺 $t（Android SDK platform-tools）"
    fi
done

if command -v adb >/dev/null 2>&1; then
    adb_out="$(adb devices 2>/dev/null | sed -n '2,$p' | grep -v '^$' || true)"
    if [ -n "$adb_out" ]; then
        ok "adb 设备：$(echo "$adb_out" | tr '\n' ' ')"
    else
        warn "adb 无设备连接（fastboot boot 前需要）"
    fi
fi
if command -v fastboot >/dev/null 2>&1; then
    fb_out="$(fastboot devices 2>/dev/null | grep -v '^$' || true)"
    [ -n "$fb_out" ] && ok "fastboot 设备：$fb_out" || warn "fastboot 无设备（可选，bootloader 模式才需要）"
fi

echo
echo "== 上游克隆 =="
check_upstream() {
    local name="$1"
    if [ -d "$ROOT/../$name" ]; then
        ok "$name：../$name"
    elif [ -d "$ROOT/upstream/$name" ]; then
        ok "$name：upstream/$name"
    else
        warn "$name 缺失（运行 scripts/fetch-upstreams.sh）"
    fi
}
for n in star-ios26-port hackios-mars venus-xnu-build UniXNU-zeta IOS-LISA hakios-xnu-kernel Mu-Silicium; do
    check_upstream "$n"
done
if [ -d "$ROOT/../xnu" ]; then
    ok "xnu：../xnu"
elif [ -d "$ROOT/upstream/xnu" ]; then
    ok "xnu：upstream/xnu"
else
    warn "xnu 基线缺失（tag xnu-12377.121.6）"
fi

echo
echo "== WSL 构建环境（star 流水线要求 Ubuntu 24.04） =="
if command -v wsl.exe >/dev/null 2>&1; then
    distros="$(wsl.exe -l -q 2>/dev/null | tr -d '\0' | tr -d '\r' | sed '/^$/d' || true)"
    if [ -n "$distros" ]; then
        ok "WSL 发行版：$(echo "$distros" | tr '\n' ' ')"
        if echo "$distros" | grep -qi 'Ubuntu-24.04'; then
            ok "Ubuntu-24.04 存在"
        else
            warn "未发现 Ubuntu-24.04（star AI_BUILD.md 要求）"
        fi
    else
        warn "wsl.exe 存在但读不到发行版列表"
    fi
else
    warn "未发现 wsl.exe（构建需在 WSL Ubuntu 24.04 内进行）"
fi

echo
echo "== 构建环境（仅在 WSL 内检查） =="
if grep -qi microsoft /proc/version 2>/dev/null; then
    for t in python3 flex bison m4 llvm-nm llvm-objdump; do
        command -v "$t" >/dev/null 2>&1 && ok "工具 $t" || fail "缺工具 $t"
    done
    for p in /root/xnu26-test/bin/xnu26-clang \
             /root/xnu26-test/bin/iig \
             /root/xnu26-test/bin/xnu26-migcc \
             /root/star-build/xnu-deps/host/bin/xcrun; do
        [ -x "$p" ] && ok "工具链 $p" || warn "缺工具链 $p（见 docs/PORT-PLAN.md M1）"
    done
    for p in /root/star26/baseline/s221parts/loader.efi \
             /root/star26/baseline/s221parts/ramdisk \
             /root/star26/baseline/s221parts/rdimage \
             /root/star26/baseline/s221parts/memsize \
             /root/star26/baseline/s221parts/identity \
             /root/star26/baseline/s207parts/cmdline \
             /root/star26/p2/p2-boot.img; do
        [ -f "$p" ] && ok "基线部件 $p" || warn "缺基线部件 $p（从自己的设备提取）"
    done
else
    say "SKIP" "当前不是 WSL/Linux，跳过工具链与基线部件检查"
fi

echo
echo "== 结果：FAIL=$FAIL WARN=$WARN =="
[ "$FAIL" -eq 0 ] || exit 1
