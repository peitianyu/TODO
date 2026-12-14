# CUI（内嵌副本）

本目录是 CUI 的**源码内嵌副本**，让本项目不依赖工程目录外的任何路径即可构建。

- 上游：<https://github.com/yappologistic/CUI>
- 版本：本地 `CUI-master` 快照（`CHANGELOG.md` 顶部为 `Unreleased`，最后一条为 PR #164）
- 许可：MIT，见 `LICENSE`；第三方组件（stb、字体、Unicode）见 `THIRD_PARTY.md` 与 `assets/fonts/LICENSE-*.txt`

## 保留了什么

| 目录 | 用途 |
|---|---|
| `include/cui/` | 公共头文件（`cui.h`、`cui_app.h`、`cui_render.h`…） |
| `src/` | 库源码；各窗口后端在 `src/platform/`，渲染后端在 `src/render/` |
| `third_party/` | `stb_image` / `stb_truetype` / `stb_rect_pack` / `stb_image_write` |
| `assets/fonts/` | 内置字体（已编进 `src/cui_font_data.c`）及其许可证 |
| `CHANGELOG.md` | 用于判断内嵌的是哪个上游版本 |

上游的 `docs/`（38 MB 截图）、`examples/`、`web/`、`tests/`、`tools/`、`cmake/`、
`platform/`（Android/iOS 工程）**没有**内嵌：本项目用 `build-win.ps1` / `build.sh`
直接编 `src`，用不到它们。要查组件用法，去上游仓库看 `docs/`。

## 本项目对 CUI 的本地修改（升级时要重新打）

1. `src/cui_editor.c`
   - 代码编辑器的光标、选区、点击命中改为**按真实字形宽度测量**
     （`cui__ed_w` / `cui__ed_at_x`），修复中文等宽假设导致的偏移；纯 ASCII 行为不变。
   - 新增 `cui_code_editor_opts.bg`、`.no_chrome`、`.rich`、`image_base` 的实现
     （`cui__md_scan`、`cui__ed_rich_line`、`ed_visual_line`／`ed_text_line_at`）。
   - 新增 `.danger_lines`、`.danger_line_count`：按 1 基行号把整行画成危险色（超时任务行标红）。
   - 富文本的内联图片可点：`cui_code_editor_result.clicked_image` 返回这一帧被按下的
     图片相对路径（悬停显示手形光标，按下不像点正文那样移动光标），应用据此放大看大图。
   - 富文本（`.rich`）的 Enter 会续写列表：`- ` `* ` `+ `、`- [ ] `、`☐ ` 换行后自动补上标记；
     `1. ` / `1) ` 编号自动 +1；标记后面没有内容时 Enter 结束列表（`cui__ed_md_marker`）。
   - 富文本的**多级列表**：`cui__md_scan` 允许列表标记前面有缩进（`cui__md_prefix.indent`），
     非光标行按缩进做 x 偏移、无序符号按层级换成 `•`/`◦`/`▪`；列表行按 Tab / Shift+Tab
     走 `cui__ed_indent` 整行缩进 / 回退（4 空格一级），不再只在光标处补空格。
2. `src/cui_core.c`、`src/cui_widgets.c`
   - 只能横向滚的窄条（分类/标签 chips）：无纵向溢出时普通滚轮直接横向滚（不必 Shift）。
2. `include/cui/cui.h`
   - `cui_code_editor_opts` 增加 `cui_color bg;`、`bool no_chrome;`、`bool rich;`、
     `const char *image_base;`、`const int *danger_lines;`、`int danger_line_count;`
## 怎么升级

```powershell
# 1. 用新版覆盖 include/ src/ third_party/ assets/（不要删 VENDOR.md）
# 2. 按上面「本地修改」重新打补丁
# 3. 重新构建：.\build-win.ps1 lib ; .\build-win.ps1 dev ; .\build-win.ps1 verify 前先跑 test
```

`build-win.ps1 lib` 只编 `src/*.c`（跳过 `cui_bidi.c`、`cui_shape.c`）、
`src/render/cui_render_{gl,sw}.c`、`src/platform/cui_app*.c`，与上游
`CUI_TEXT_SHAPING=OFF` 的默认配置一致。
