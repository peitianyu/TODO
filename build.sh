#!/bin/sh
# CUI 开发模板的构建脚本：gcc 编库，tcc 编上层（本地迭代），gcc 发布。
#
#   ./build.sh lib       用 gcc 编出 lib/libcui.a（-O3 -fno-lto）
#   ./build.sh dev       tcc 编 src/*.c → bin/app_dev    迭代用，约 0.1 秒
#   ./build.sh release   gcc 编 src/*.c → bin/app        发布用
#   ./build.sh run       运行 bin/app_dev                （需要 DISPLAY）
#   ./build.sh shot FILE 无头渲染一张 PNG 到 FILE
#   ./build.sh check     dev 与 release 各渲染一张并逐像素比对
#   ./build.sh test      编译并运行 tests/test_store.c
#   ./build.sh clean     删掉 bin/ 
#
# 环境变量：
#   CUI_SOURCE   CUI 源码目录（默认 third_party/cui，已内嵌）
#   CUI_INCLUDE  头文件目录（默认 $CUI_SOURCE/include）
#   CUI_LIB      库文件路径（默认 lib/libcui.a）
#   CC_RELEASE   发布用的编译器（默认 gcc）
#   CC_DEV       迭代用的编译器（默认 tcc，没有就退回 $CC_RELEASE -O0）
set -eu

root=$(cd "$(dirname "$0")" && pwd)
cd "$root"

die() { echo "错误：$*" >&2; exit 1; }
say() { echo "==> $*"; }

find_source() {
    if [ -n "${CUI_SOURCE:-}" ]; then echo "$CUI_SOURCE"; return; fi
    if [ -d "$root/third_party/cui/src" ]; then (cd "$root/third_party/cui" && pwd); return; fi
    echo ""
}

CUI_SOURCE=$(find_source)
CUI_INCLUDE=${CUI_INCLUDE:-${CUI_SOURCE:+$CUI_SOURCE/include}}
CUI_LIB=${CUI_LIB:-$root/lib/libcui.a}
CC_RELEASE=${CC_RELEASE:-gcc}

# tcc 没有 SSE 内建头，而 stb_image 在 __SSE2__ 下会包含 emmintrin.h
DEV_EXTRA=${DEV_EXTRA:--DSTBI_NO_SIMD}
LINK_LIBS="-lX11 -ldl -lm -lpthread"   # 窗口后端要 X11，GL 是 dlopen 的，所以不用 -lGL

need_headers() {
    [ -n "$CUI_INCLUDE" ] && [ -f "$CUI_INCLUDE/cui/cui.h" ] ||
        die "找不到 cui/cui.h。设置 CUI_SOURCE 指向 CUI 源码目录，或 CUI_INCLUDE 指向 include 目录。"
}

need_lib() {
    [ -f "$CUI_LIB" ] || die "缺少 $CUI_LIB，先跑：./build.sh lib"
}

# --- lib：用 gcc 编 CUI 源码，产出静态库 ----------------------------------
# 关键约束：必须 -fno-lto。tcc 的链接器不认 .gnu.lto_* 字节码，遇到不是报错
# 而是直接卡死（无输出、不退出）。
cmd_lib() {
    [ -n "$CUI_SOURCE" ] || die "找不到 CUI 源码；请设置 CUI_SOURCE=/path/to/third_party/cui"
    need_headers
    rm -rf "$root/build/obj"
    mkdir -p "$root/lib" "$root/build/obj"

    files=$(ls "$CUI_SOURCE"/src/*.c \
               "$CUI_SOURCE"/src/render/cui_render_gl.c "$CUI_SOURCE"/src/render/cui_render_sw.c \
               "$CUI_SOURCE"/src/platform/cui_app.c "$CUI_SOURCE"/src/platform/cui_app_x11.c \
               "$CUI_SOURCE"/src/platform/cui_dialogs.c 2>/dev/null |
            grep -vE '/(cui_bidi|cui_shape)\.c$')   # 这两个只在 CUI_TEXT_SHAPING=ON 时编译

    say "用 $CC_RELEASE 编译 $(echo "$files" | wc -l) 个文件（-O3 -fno-lto）"
    # 每个文件在子 shell 里算输出名，避免 basename 在 xargs 之前被提前展开
    echo "$files" | xargs -P "$(nproc 2>/dev/null || echo 4)" -I{} sh -c '
        out="$2/$(basename "$1" .c).o"
        exec "$3" -c -O3 -std=gnu99 -DNDEBUG -fno-lto -ffunction-sections -fdata-sections \
                  -Wno-unused-parameter -Wno-missing-field-initializers \
                  -I"$4" -o "$out" "$1"
    ' _ {} "$root/build/obj" "$CC_RELEASE" "$CUI_INCLUDE"

    ar rcs "$CUI_LIB" "$root"/build/obj/*.o

    # 顺手校验：vcs 里的库若含 LTO 段，tcc 链接会挂死
    if command -v objdump >/dev/null 2>&1; then
        lto=$(objdump -h "$CUI_LIB" 2>/dev/null | grep -c 'gnu\.lto' || true)
        [ "$lto" -eq 0 ] || die "$CUI_LIB 里有 $lto 个 LTO 段，tcc 会卡死；确认用了 -fno-lto"
    fi
    say "生成 $CUI_LIB（$(du -h "$CUI_LIB" | cut -f1)）"
}

# --- dev：tcc 编上层，链接 gcc 编好的库 ------------------------------------
cmd_dev() {
    need_headers
    need_lib
    mkdir -p "$root/bin"
    if command -v "${CC_DEV:-tcc}" >/dev/null 2>&1; then
        cc=${CC_DEV:-tcc}; flags="$DEV_EXTRA"; say "tcc 编上层（迭代构建）"
    else
        cc=$CC_RELEASE; flags="-O0"; say "没有 tcc，退回 $cc -O0"
    fi
    $cc -std=gnu99 -DNDEBUG $flags -I"$CUI_INCLUDE" -o bin/app_dev src/*.c "$CUI_LIB" $LINK_LIBS
    say "生成 bin/app_dev"
}

# --- release：gcc 编上层，带警告 ------------------------------------------
cmd_release() {
    need_headers
    need_lib
    mkdir -p "$root/bin"
    say "$CC_RELEASE 编上层（发布构建，-O2 -Wall -Wextra）"
    # CUI 的组件用 CUI__OPTS 宏做指定初始化器，只写关心的字段；库自己的构建也是
    # 带 -Wno-missing-field-initializers，这里保持一致，否则每个组件都会报一条。
    $CC_RELEASE -O2 -std=gnu99 -DNDEBUG -Wall -Wextra -Wno-missing-field-initializers \
        -Wno-unused-parameter -I"$CUI_INCLUDE" -o bin/app src/*.c "$CUI_LIB" $LINK_LIBS
    say "生成 bin/app"
}

cmd_run() { need_lib; [ -x bin/app_dev ] || die "先跑 ./build.sh dev"; exec ./bin/app_dev; }

cmd_shot() {
    out=${1:-shot.png}
    [ -x bin/app_dev ] || die "先跑 ./build.sh dev"
    [ -n "${DISPLAY:-}" ] || say "提示：没有 DISPLAY，用 Xvfb 例如：Xvfb :99 -screen 0 1280x800x24 & DISPLAY=:99 ./build.sh shot out.png"
    ./bin/app_dev --shot "$out"
}

# --- check：两个构建各出一张图，比像素 ------------------------------------
cmd_check() {
    tmp=${TMPDIR:-/tmp}/cui-template-check
    mkdir -p "$tmp"
    cmd_dev
    cmd_shot "$tmp/dev.png" >/dev/null
    cmd_release
    ./bin/app --shot "$tmp/release.png" >/dev/null
    python3 - "$tmp" <<'PY'
import sys, os
try:
    from PIL import Image, ImageChops
except ImportError:
    print("没有 PIL，跳过像素比对"); raise SystemExit(0)
d = sys.argv[1]
a = Image.open(os.path.join(d, "dev.png")).convert("RGB")
b = Image.open(os.path.join(d, "release.png")).convert("RGB")
if a.size != b.size:
    print("尺寸不同：", a.size, b.size); raise SystemExit(1)
diff = ImageChops.difference(a, b).convert("L")
h = diff.histogram(); total = a.size[0] * a.size[1]
mean = sum(i * c for i, c in enumerate(h)) / total
changed = 100.0 * sum(h[1:]) / total
print(f"dev(tcc) vs release(gcc): 平均差 {mean:.4f}/255，不同像素 {changed:.3f}%，最大 {max(i for i, c in enumerate(h) if c)}")
print("结论：一致" if mean < 0.5 else "结论：有实质差异，检查一下")
PY
}

cmd_clean() { rm -rf "$root/bin" "$root/build" ; say "已清理"; }

cmd_test() {
    need_headers
    mkdir -p "$root/bin"
    say "$CC_RELEASE 编译 tests/test_store.c"
    $CC_RELEASE -std=gnu99 -O1 -I"$CUI_INCLUDE" -I"$root/src" \
        -o "$root/bin/test_store" "$root/tests/test_store.c" "$root/src/store.c"
    "$root/bin/test_store"
}

case ${1:-} in
    lib)     cmd_lib ;;
    dev)     cmd_dev ;;
    release) cmd_release ;;
    run)     cmd_run ;;
    shot)    shift; cmd_shot "$@" ;;
    check)   cmd_check ;;
    test)    cmd_test ;;
    clean)   cmd_clean ;;
    *)       sed -n '2,20p' "$0" | sed 's/^# \{0,1\}//'; exit 1 ;;
esac
