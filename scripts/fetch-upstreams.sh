#!/usr/bin/env bash
# 拉取缺失的上游仓库到 upstream/。已有本地克隆（../<名字> 或 upstream/<名字>）时跳过。
# 用法：bash scripts/fetch-upstreams.sh [--clone-all]
#   --clone-all  即使 ../<名字> 存在，也克隆一份到 upstream/
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
UP="$ROOT/upstream"
CLONE_ALL=0
[ "${1:-}" = "--clone-all" ] && CLONE_ALL=1

mkdir -p "$UP"

# 名字|URL|可选 ref（tag/branch）
REPOS="
IOS-LISA|https://github.com/ETCHDEV/IOS-LISA|
UniXNU-zeta|https://github.com/none24smu/UniXNU-zeta|
star-ios26-port|https://github.com/g11930/star-ios26-port|
venus-xnu-build|https://github.com/xhf0713/venus-xnu-build|
hackios-mars|https://github.com/coldreset/hackios-mars|
hakios-xnu-kernel|https://github.com/oosexgang/hakios-xnu-kernel|
Mu-Silicium|https://github.com/Project-Silicium/Mu-Silicium|
"

clone_repo() {
    local name="$1" url="$2" ref="${3:-}"
    if [ -d "$UP/$name/.git" ]; then
        echo "skip   $name（已克隆）"
        return
    fi
    if [ "$CLONE_ALL" -eq 0 ] && [ -d "$ROOT/../$name" ]; then
        echo "reuse  $name（../$name）"
        return
    fi
    echo "clone  $name <- $url"
    if [ -n "$ref" ]; then
        git clone --filter=blob:none --branch "$ref" "$url" "$UP/$name"
    else
        git clone --filter=blob:none "$url" "$UP/$name"
    fi
}

# 内核基线单独处理：必须是指定 tag。
if [ "$CLONE_ALL" -eq 0 ] && [ -d "$ROOT/../xnu" ]; then
    echo "reuse  xnu（../xnu）"
elif [ -d "$UP/xnu/.git" ]; then
    echo "skip   xnu（已克隆）"
else
    echo "clone  xnu <- apple-oss-distributions/xnu @ xnu-12377.121.6"
    git clone --depth 1 --branch xnu-12377.121.6 \
        https://github.com/apple-oss-distributions/xnu.git "$UP/xnu"
fi

echo "$REPOS" | while IFS='|' read -r name url ref; do
    [ -z "$name" ] && continue
    clone_repo "$name" "$url" "$ref"
done

echo
echo "完成。上游位置：../<名字> 或 upstream/<名字>。"
echo "注意：Mu-Silicium / hakios-xnu-kernel 体积较大（数百 MB），首次克隆需要时间。"
