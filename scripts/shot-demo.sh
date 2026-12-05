#!/bin/sh
# 生成三条示例便签，并在 Xvfb 里各渲染一张列表/弹窗截图。
#   scripts/shot-demo.sh [演示目录]
set -eu

root=$(cd "$(dirname "$0")/.." && pwd)
demo=${1:-/tmp/tp-demo}

rm -rf "$demo"
mkdir -p "$demo/notes"

cat > "$demo/notes/20261204-101500.md" <<'EOF'
---
color: yellow
---

2d slam 的仿真环境设计
1. 传感器设计
• lds
• cam
☐ 完成位姿图优化
☑ 调研 SelfToF
EOF

cat > "$demo/notes/20261203-120000.md" <<'EOF'
---
color: green
---

任务列表
• 完成位姿图优化
• 调研 SelfToF 算法
☐ 单点 tof 方案
EOF

cat > "$demo/notes/20261202-090000.md" <<'EOF'
---
color: pink
---

周五复盘
☐ 整理会议纪要
☑ 更新周报
EOF

out="$root/out"
mkdir -p "$out"

pkill Xvfb 2>/dev/null || true
Xvfb :98 -screen 0 1280x900x24 +extension GLX >/dev/null 2>&1 &
trap 'pkill Xvfb 2>/dev/null || true' EXIT
sleep 1

cd "$root"
DISPLAY=:98 TODOPLUS_DIR="$demo" ./bin/app_dev --shot "$out/list.png" --frames 30
DISPLAY=:98 TODOPLUS_DIR="$demo" ./bin/app_dev --shot "$out/note.png" --frames 30 --open 0
