# 构建与验证（Windows）

## 命令

```powershell
.\build-win.ps1 lib        # 第一次：用 gcc 编译内嵌的 CUI（third_party\cui）→ lib/libcui.a
.\build-win.ps1 dev        # 迭代：gcc -O0 → bin/app_dev.exe
.\build-win.ps1 release    # 发布：gcc -O2 -Wall -Wextra → bin/app.exe
.\build-win.ps1 test       # 文件层回归（tests/test_store.c）
.\build-win.ps1 shot       # 无头截图 → out\list.png / out\note.png
.\build-win.ps1 clean      # 清产物，保留 bin\notes、bin\trash
```

Linux / WSL 用 `./build.sh lib|dev|release|test|shot|check|clean`，默认同样取
`third_party/cui`；需要换一份 CUI 源码时用环境变量 `CUI_SOURCE` 指过去。

## 验证脚本

```powershell
.\scripts\shot-menu.ps1              # 真实鼠标点「…」后截便签窗口 → out\menu.png
.\scripts\shot-menu.ps1 -List        # 截列表窗口
.\scripts\shot-menu.ps1 -Plain       # 只截图不点击
.\scripts\shot-menu.ps1 -Close       # 点标题栏 ✕，并报告进程是否退出
.\scripts\shot-readme.ps1            # 造 6 条演示便签，生成 README 用截图 → doc\screenshots\
.\scripts\test-keys.ps1              # 真实按键 Ctrl+B / Ctrl+I / Alt+Shift+X / Ctrl+Shift+L，回读文件
.\scripts\test-drag.ps1              # 真实鼠标拖拽重排：读回 order:，并确认拖完没多开便签窗口
.\scripts\test-help.ps1              # 真实按 F1 开合快捷键面板 → out\help-*.png
.\scripts\test-help.ps1 -Mode hover  # 悬浮底栏 ? 看 tooltip「快捷键 F1」
.\scripts\test-help.ps1 -Mode click  # 点底栏 ? 打开面板
.\scripts\test-help.ps1 -Mode wheel  # 面板内滚轮滚动（键盘面板超过一屏）
.\scripts\test-help.ps1 -Mode f1 -List   # 列表窗口的 F1 面板
.\scripts\test-opacity.ps1            # 真实按 Alt+O 循环透明度：读回分层 alpha + 屏幕截图
.\scripts\test-opacity.ps1            # 真实按 Alt+O 循环透明度：读回分层 alpha + 屏幕截图
.\scripts\verify.ps1                 # 逐项功能验证（每条都开真实窗口 + 真实输入）
.\scripts\hammer.ps1 -Loops 20       # 反复悬停/右键/点菜单压测，崩溃时打印 gdb 栈
.\scripts\release.ps1 -Version 1.1.0 -NotesFile notes.md   # 打包 → 打 tag → 建 Release → 上传 exe + zip
```

> 这两个脚本走真实窗口：`--shot` 的窗口是隐藏的，收不到鼠标/键盘事件。
> 脚本里用了 `SetProcessDPIAware`，否则在 150% 缩放下拿到的坐标是虚拟化的。

## 数据目录

默认在**执行文件所在目录**下：

```
bin\
├─ app.exe
├─ notes\          每张便签一个 .md
│  ├─ archive\     归档的便签（列表底栏「归档 N」查看）
│  └─ assets\      粘贴进来的图片
├─ state\windows\  窗口位置与大小（每个窗口一个 .ini，不进便签文件）
└─ trash\          删除的便签
```

环境变量 `TODOPLUS_DIR` 可指向别的目录（同样用它的 `notes\`、`archive\`、`trash\`），
`build-win.ps1 shot` 就用它指到临时目录做演示数据。

## 关于 tcc

tcc 只能链接 Linux ELF。Windows 上实测 tcc 读 mingw 的 `.o` 会报
`unrecognized file type`，所以 Windows 的 dev/release 都用 gcc；
Linux/WSL 下 `build.sh` 的 tcc 流程仍然可用。

## 对 CUI 的本地修改（升级 CUI 时要重新打）

CUI 内嵌在 `third_party/cui/`，版本与升级步骤见 `third_party/cui/VENDOR.md`。

1. `third_party/cui/src/cui_editor.c`
   - 代码编辑器原来按「每个码位 1 列」的等宽假设计算光标、选区与点击位置，
     中文字形宽度与等宽 ASCII 不成整数倍，汉字越多偏移越大。
     现在改为**按真实字形宽度测量**（`cui__ed_w` / `cui__ed_at_x`），
     光标、选区、点击命中、IME 候选窗锚点都用实测像素；纯 ASCII 行为不变。
   - 新增 `cui_code_editor_opts.bg` 与 `.no_chrome`：便签要整窗铺便签颜色、不要边框。
   - 新增 `.danger_lines` / `.danger_line_count`：按行号把整行文字画成危险色（超时任务行标红）。
3. `src/cui_core.c` / `src/cui_widgets.c`
   - 纯横向滚动区（分类/标签 chips）在**无纵向溢出**时，普通滚轮直接驱动横向滚动，
     不再要求 Shift；有纵向溢出的区域行为不变。
2. `third_party/cui/include/cui/cui.h`
   - `cui_code_editor_opts` 增加 `cui_color bg;`、`bool no_chrome;`、`bool rich;`、`const char *image_base;`
   - `rich` 是 Markdown 富文本模式：编辑器按行内样式绘制（粗体/删除线/行内代码/标题/
     列表符号/任务框/引用条），标记在非光标行隐藏、光标行淡色显示；行高 1.9 倍。
     实现见 `cui_editor.c` 的 `cui__md_scan` 与 `cui__ed_rich_line`。
   - `image_base`：整行 `![](path)` 显示为图片（占 5 行高，等比缩放），
     点击/滚动/光标行号都已按“图片多占的行”换算（`ed_visual_line` / `ed_text_line_at`）。
