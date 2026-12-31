#!/bin/bash
# 在独立目录编译实际的定位方法和模拟宿主。只测到发送坐标，不模拟 Windows 显示或游戏上屏。
set -euo pipefail
base=$(cd "$(dirname "$0")" && pwd)
tsf="$base/../../WeaselTSF"
tmp=$(mktemp -d)
trap 'rm -r "$tmp"' EXIT
sed -n '/^static bool IsPositionQueryBlocked(/,/^\/\* Composition Window Handling \*\//p' \
  "$tsf/Composition.cpp" > "$tmp/position.inc"
sed -n '/^HWND CCandidateList::_GetActiveWnd()/,/^}/p' \
  "$tsf/CandidateList.cpp" > "$tmp/active.inc"
TMPDIR="$tmp" "${CXX:-clang++}" -std=c++17 -Wall -Wextra \
  -fsanitize=undefined -fno-sanitize-recover=all -I"$tmp" \
  "$base/tsf_position_test.cpp" -o "$tmp/probe"
"$tmp/probe"
