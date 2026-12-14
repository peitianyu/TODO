# 代码架构

> 本文只描述「现在是怎么组织的」，不做评价；文末列出可以下建议的切口。
> 需求以 [`features.md`](features.md) 为准，构建细节见 [`build.md`](build.md)。

## 1. 一句话概括

单个 C 程序、两种进程形态（列表窗口 / 便签窗口），UI 全用内嵌的 CUI 自绘；
**文件系统就是数据库**（一便签一个 `.md`），没有数据库、没有后台服务；
网络只有两处，都在独立线程里跑（查更新、局域网互传）。

## 2. 分层与依赖方向

```mermaid
graph TD
    main[main.c<br/>进程/窗口/单实例] --> ui[ui.c<br/>视图 + 命令分发]
    main --> store[store.c<br/>文件层 + 文本层]
    ui --> store
    ui --> image[image.c<br/>剪贴板图片]
    ui --> lan[lan.c<br/>局域网互传]
    store --> image
    main --> cui[CUI<br/>third_party/cui]
    ui --> cui
    image --> cui
    a[app.h<br/>唯一共享契约] -.被所有 .c 包含.-> main
    a -.-> ui
    a -.-> store
    a -.-> image
```

规则上只有两条：

1. `app.h` 是唯一的跨文件契约（类型 + `tp_*` 函数声明），没有第二份内部头。
2. 依赖是单向的：`main → ui → store`，`store` 不知道 UI 存在。
   `tests/test_store.c` 只链接 `store.c`，所以 **store 里不能调用任何 CUI 运行时**（只允许用 `cui_color` 这种纯数据类型）。

| 文件 | 行数 | 职责 |
|---|---|---|
| `src/app.h` | 140 | `tp_app` 状态结构 + 全部模块接口 + 尺寸上限宏 |
| `src/main.c` | 413 | 命令行参数、单实例锁、开窗、字体回退、帧循环、退出兜底保存、截图 |
| `src/ui.c` | 518 | 列表界面、便签界面、图片窗口、快捷键分发、右键菜单动作、删除/新建分类对话框 |
| `src/store.c` | 1326 | 目录扫描、front matter 解析/改写、原子保存、文件移动、**以及 Markdown 文本变换** |
| `src/image.c` | 103 | 剪贴板 CF_DIB → PNG，`assets/` 唯一路径 |
| `src/update.c` | 400 | 查 GitHub release（WinINet，跟系统代理）、下载 `app.exe`、临时 .cmd 重启替换 |
| `src/lan.c` | 400 | 局域网便签互传：5 位码一次投递，UDP 广播找人 + TCP 拉取（仅 Windows） |
| `src/window.c` | 111 | 窗口位置/大小记忆：`state/windows/<key>.ini`，每个窗口一份；图片窗口的钉住存 `state/image.ini` |
| `tests/test_store.c` | 221 | 文件层回归（新建/保存/重读/改色/删除） |

## 3. 进程与窗口模型

```mermaid
graph LR
    subgraph P1[列表进程 app.exe]
      L[tp_app<br/>items[0..count) 全部便签]
    end
    subgraph P2[便签进程 #1 --note notes/a.md]
      N1[tp_app<br/>items[0] = 这一条]
    end
    subgraph P3[便签进程 #2 --note notes/b.md]
      N2[tp_app]
    end
    L -- CreateProcess -- 新建/打开 --> N1
    L -- CreateProcess --> N2
    P2 -. WM_COPYDATA「是你吗」.-> P3
```

- **列表 = 一个进程**；**每条便签 = 一个独立进程 + 独立窗口**（380×420）。
  列表本身不编辑正文，只负责 `tp_spawn_note_path()`。
- **单实例**靠命名互斥体：
  - 列表：`Local\TodoPlusList`
  - 便签：`Local\TodoPlus-<路径 FNV 哈希>`
  - 拿不到锁时不死锁也不报错，`EnumWindows` + `WM_COPYDATA` 挨个问
    「这个列表/这条便签是不是你」，是就 `SetForegroundWindow`，然后自己退出。
- 跨进程**没有共享内存、没有通知**，唯一交互就是「把已有窗口调到前面」。
  数据一致性的全部代价由此而来（见 §9）。
- 列表进程**常驻托盘**并注册全局热键 `Ctrl+Alt+N`：关闭列表只是隐藏窗口，真正退出走托盘菜单；
  便签进程仍是「一便签一进程」，关闭即退出。热键、托盘、隐藏/唤起都是 `main.c` 里对 HWND 的原生消息（CUI 不提供）。
- 非 Windows：多进程模型整体降级，`ui.c` 里用 `#ifndef _WIN32` 的内嵌对话框编辑正文，
  其余逻辑复用同一套 `tp_app`。

进程外的东西只有：`notes\*.md`、`notes\archive\<分类>\*.md`、`notes\assets\*.png`、`trash\*.md`。

## 4. 状态模型：一个 `tp_app` 承载三种东西

`tp_app` 按字段可分四组，但物理上在一个结构体里：

| 组 | 字段 | 谁写 |
|---|---|---|
| 路径 | `root / notes / trash / archive` | `tp_store_init`、`tp_open_single` |
| 数据（扫描结果） | `items[TP_MAX_NOTES]`、`count`、`cats[]`、`cat_count`、`note_cats[]`、`note_cat_count` | `tp_store_reload` 之后的 `store` |
| 列表视图态 | `query`、`tag_filter`、`due_filter`、`selected`、`view`、`cat_filter`、`ctx_index`、`act_kind/act_index/act_cat`、`arc_*`、`force_hover`、`card_rect[]` | `ui.c` |
| 编辑器态 | `body`、`front`、`dirty/dirty_at`、`save_failed`、`editor_open/editor_index/editor_name`、`ontop`、`focus_editor` | `ui.c` 改、`store.c` 读写 |

生命周期：

```
列表模式： tp_store_init ──► 每帧 tp_ui_list ──► 退出时 tp_save_body（若 dirty）
便签模式： tp_open_single ─► 每帧 tp_ui_note ─► 退出时 tp_save_body（若 dirty）
```

`tp_open_single()` 把同一条便签塞进 `items[0]`，`count = 1`，并把 `notes` 指向它所在目录、
`root` 指向上一级、`trash = root/trash` —— **便签窗口是「单条版的列表模型」**，
不是另一套数据结构。这也是便签窗口能复用 `tp_set_color/tp_set_ontop/...` 的原因。

## 5. 数据模型：文件即数据库

```
<exe目录>                      默认根（TODOPLUS_DIR 可覆盖）
├─ notes\
│  ├─ 20261205-085504.md        一便签一文件，文件名 = 创建时间戳
│  ├─ archive\<分类>\*.md       归档（分类 = 子目录名）
│  └─ assets\*.png              粘贴的图片
├─ state\windows\*.ini          窗口位置/大小（每个窗口一份）
└─ trash\*.md                   删除（同名冲突时加 .<时间戳>）
```

界面状态不进便签文件：窗口位置/大小存在 `<root>/state/windows/<key>.ini`（列表 `list`，
便签 `note-<文件名>`），按 key 分文件，多个进程同时退出也不会互相覆盖。

`notes` / `trash` / `archive` / `state` 都由 `tp_ensure_dir` **逐级创建**（支持多级 `TODOPLUS_DIR`）；
`tp_store_reload` 开头会再确保一次，所以运行中删掉目录也能在下一秒自愈。

| 信息 | 存在哪 |
|---|---|
| 颜色 | front matter `color: yellow\|green\|pink\|purple\|blue\|gray` |
| 列表置顶（排序） | front matter `pinned: true` |
| 手动排序 | front matter `order: N`（1 起；拖拽重排时整组重编，没排过就没有这行） |
| 窗口钉住（TopMost） | front matter `ontop: true` |
| 窗口位置/大小 | `state/windows/<key>.ini`（不进 md） |
| 标签 `#tag` | **不存**，扫描正文时提取（`scan_line_tags`），列表汇总去重后做 chips |
| 截止日期 `@due(…)` | **不存**，扫描未完成任务行时判定今日 / 逾期（`line_due` / `today_ymd`） |
| 预计耗时 `@est(…)` | **不存**，计时或扫描时解析（`line_est_min`）；预计完成 = `@started` + est（`tp_timing_get`） |
| 桌面贴纸 | front matter `sticker: true`；窗口半透明 / 不抢焦点是运行时效果 |
| 标题 / 预览 / 待办计数 | **不存**，每次扫描正文实时算（`analyse_body`） |
| 任务状态 | 正文行首符号：`☐ ☑ ✘` 或 `- [ ] - [x] - [-]` |
| 完成/开始/取消时间 | 行尾 `@done(...) @started(...) @cancelled(...)`，解析标题时剥掉 |
| 排序 | `pinned` 优先，其次手动排过的按 `order` 升序，再按 `mtime` 倒序，最后按文件名 |

约定：**派生数据一律不落盘**，所以外部用任何编辑器改 md，列表 1 秒内就能看到正确结果。

## 6. 关键数据流

### 6.1 列表的一帧（`tp_ui_list`）

```mermaid
sequenceDiagram
    participant M as main.c 帧循环
    participant U as tp_ui_list
    participant S as store.c
    M->>U: cui_app_frame() 为真
    U->>U: now = cui_time()
    alt 距上次扫描 > 1s 且无对话框
        U->>S: tp_store_reload()（扫目录 + qsort）
    end
    U->>U: 键盘：Ctrl+N / Ctrl+F / ↑↓ / Enter / Del / Esc
    U->>U: 画标题栏、搜索、分类 chips
    U->>U: 遍历 vis[]（搜索过滤后的下标），画卡片 / 悬停 / 右键菜单
    Note over U: 菜单只写 act_kind/act_index，<br/>不就地改数据
    U->>S: 循环结束后统一执行 tp_set_pinned / archive / unarchive
    U->>S: 底栏「归档 N」→ 切换 show_archive + 立即 reload
    U->>M: 若某卡片被点 → tp_open_note_window（新进程）
```

三个刻意的延迟/缓存，改代码时要保持：

1. **动作延迟执行**：菜单点击只设 `act_kind`，等 `for` 循环结束才搬文件/重排 —— 避免遍历 `items[]` 时被 `qsort` 打断。
2. **`need_reload` 帧首结算**：帧中切换筛选后不在原地 reload，下一帧开头统一做，卡片和页脚看到同一份数据。
3. **`card_rect[]` 缓存上一帧矩形**：悬停判定用卡片自身的矩形 + 3px 余量，避免「图标按钮/占位方框」之间来回抖。

键盘导航额外约定：

- 可见列表 `vis[]`（`tp_note_matches` 过滤后的下标）**键盘顺序 = 绘制顺序**，两处共用同一份；
- 选中状态只存 `tp_app.selected`（`items` 下标），不在 UI 里另存一份；
- 移动后 `cui_scroll_reveal(ui, "notes", 选中卡片 id)` 只滚最小距离；
- `Enter` / `Del` 用 `cui_key_down` 的**边沿**，按住不放不会连开窗口；`↑↓` 允许自动重复；
- `Esc` 在搜索框聚焦时也先处理（清搜索 + `cui_focus_id(ui, 0)` 收回键盘）。

### 6.2 编辑 → 保存（便签窗口）

```mermaid
sequenceDiagram
    participant E as cui_code_editor(rich)
    participant U as tp_ui_note
    participant S as tp_save_body
    E-->>U: r.changed
    U->>U: dirty = true, dirty_at = now
    Note over U: 按键命令同样只改 body + dirty
    U->>S: now - dirty_at > 0.5s
    S->>S: front_apply_color(front, item.color)
    S->>S: write_note_file: 写 *.tmp → MoveFileEx(REPLACE)
    S->>S: file_mtime + read_meta（重算 title/preview/计数）
    S-->>U: dirty = false, save_failed = false
```

- 保存是**原子替换**（先写 `.tmp` 再 rename），写失败时 `save_failed` 显示「保存失败」，`dirty` 保持。
- 退出/关窗时 `main.c` 兜底 `if (app.dirty) tp_save_body(&app)`。
- 列表在便签窗口打开期间**不做任何写入**；置顶/改色/删除都直接改写文件（必要时走 `rename`）。

### 6.3 文本命令通道（快捷键 → 文本 → 光标）

`ui.c` 不碰字符串内容，只做「键 → store 函数 → 光标偏移」：

```
cui_shortcut(...) ──► tp_toggle_box_line(buf, line, &caret)   // 或 tp_wrap_selection 等
                       └─ 返回 true/false + *caret（-1 = 不动光标）
                  ──► dirty = true; cui_code_editor_select(caret, caret)
```

所有文本函数都是**纯函数**：`char *buf` 进、`buf` 出，不做 IO、不碰 UI、不依赖 `tp_app`
（唯一例外是图片相关的 `tp_asset_path` 要目录）。这条边界使它们可以被单测直接覆盖，目前还没覆盖。

### 6.4 粘贴图片

`Ctrl+V` → 编辑器没有消费且剪贴板无文本、有 DIB → `tp_asset_path()` 生成
`assets/<时间戳>.png` → `tp_save_clipboard_image()` 落盘 → 插入 `![](assets/..)`
→ 立即 `tp_save_body()`（不等 500ms，因为后面可能不再敲键）。
渲染在 CUI 的 `rich` 模式里完成（整行图片占 5 行高）。

### 6.5 归档 / 删除 / 置顶 / 钉住

| 动作 | 实现 | 副作用 |
|---|---|---|
| 归档到分类 | `tp_archive_note` → 先 `tp_set_category` 写 front matter，再 `move_note`（`rename`） | 分类目录不存在就建；reload |
| 设置分类（列表） | `tp_set_category` → 改写 front matter `category:` | 文件重写，不 reload（由调用方 reload）；归档目录即分类，两者同步 |
| 还原 | `tp_unarchive_note` → 移到 `notes/` | reload |
| 删除 | `tp_delete_note` → `rename` 到 `trash/` | 记下 `undo_src` / `undo_dst`；5 秒内 `tp_undo_delete` 反向 `rename` 回来（原位被占则不覆盖）；reload |
| 回收站还原 | `tp_restore_note` → `rename` 回 `notes/` | 同名时加 `-时间戳`，不覆盖；reload |
| 彻底删除 / 清空 | `tp_purge_note` / `tp_empty_trash` → `remove` | 清掉指向它的撤销记录；reload |
| 置顶 | `tp_set_pinned` → 改写 front matter `pinned:` | 文件重写，不 reload（由调用方 reload） |
| 拖拽重排 | `tp_apply_order(seq[])` → 按新顺序给每条便签写 `order:` | 一拖写 N 个文件（只改 `order:` 一行），随后 reload |
| 钉住 | `tp_set_ontop` → 改写 `ontop:` + `SetWindowPos` | 仅便签窗口 |
| 改色 | `tp_set_color` → 改写 front matter `color:` | 若正是打开的便签，走内存 `front` + 立即保存 |

文件层的「移动类」操作统一走 `move_note`，编辑器打开且移动的是同一条时把编辑器关掉。

## 7. store.c 内部其实有两层

1. **文件/元数据层**：`scan_flat`、`scan_subdirs`、`parse_front`、`analyse_body`、
   `read_meta`、`write_note_file`、`move_note`、`set_note_flag`、`tp_store_init/reload`。
2. **Markdown 文本层**：`tp_toggle_box_line`、`tp_toggle_done/cancelled/started_line`、
   `tp_archive_done`、`tp_wrap_selection`、`tp_toggle_line_prefix`、`tp_cycle_est`、`tp_insert_text`。

两层之间没有调用关系（文本层不读文件），只是放在同一个 `.c` 里。文本层的统一约定：

- 行号 1 基；
- 失败返回 `false` 且**不改** `buf`；
- `int *caret` 可选，`-1` 表示不需要重定位；
- 符号常量 `SYM_BOX / SYM_DONE / SYM_CANCEL`（UTF-8 三字节）。

## 8. 与 CUI 的耦合面（升级时要重新打补丁）

`third_party/cui` 是内嵌源码 + 本地补丁（见 `third_party/cui/VENDOR.md`），应用依赖它的：

| 依赖 | 位置 |
|---|---|
| 自绘标题栏、卡片、菜单、对话框、chips、搜索框 | `ui.c` 全程 |
| `cui_code_editor` 的 `rich` 富文本模式 | 便签正文（行内样式、任务框、图片内联） |
| `bg` / `no_chrome` 选项 | 便签整窗铺色、去掉编辑器边框 |
| `read_only` 正文 | 贴纸形态只看不改 |
| `danger_lines`（超时任务行整行标红） | `ui.c` 每帧用 `tp_over_lines` 算行号传给编辑器 |
| `cui_window_placement`（逻辑尺寸 + 桌面坐标 + 最大化） | `main.c` 开窗时恢复、退出前保存 |
| `cui_title_bar_hit_test` 的命中行为 | 贴纸无标题栏，拖拽带由 `WM_NCHITTEST` 自己补 |
| 编辑器内部焦点 id：`make_id("body") ^ 0xED1B0D1u` | `ui.c` 开窗时把焦点塞进正文 |
| 字体回退（中文字体 + 符号字体） | `main.c::load_fonts` |
| 无头渲染 + 截图 | `--shot` 流程与 `scripts/` |
| 窗口截图 + 系统剪贴板（复制为图片） | `main.c::copy_window_image`，`image.c::tp_clipboard_set_rgba`（CF_DIB） |

最后一条「焦点 id 异或常量」是直接读 CUI 内部实现的结果 —— 属于**已知的隐式契约**，
CUI 改动焦点生成方式时这里会静默失效（表现为开窗不聚焦）。

## 9. 当前的一致性模型（了解它能避免误判 bug）

- 列表**每秒重扫一次全部 `.md`**（跳过正在编辑/弹窗的帧）；没有 inotify/`ReadDirectoryChangesW`。
- 便签窗口**开窗后不再读取文件**，外部改动不会出现在界面上；保存时会用内存里的 `body` 覆盖。
- 便签窗口保存写入的是**开窗时记住的 `items[0].path`**。
  若期间列表把这条便签归档/删除（只是 `rename`），旧路径已不存在，下一次自动保存会
  **在原路径重新写出文件**（表现为「删掉的便签又回来了」/归档件在 notes 下复活）。
- 同一便签不会被两个便签窗口同时打开（互斥体），但列表进程始终可以操作它。
- 所有 IO 都在 UI 帧内同步完成：大目录（`TP_MAX_NOTES = 512`，每篇最多 512 KB）
  会直接表现为掉帧。

## 10. 规模与上限（全是编译期常量）

| 宏 | 值 | 影响 |
|---|---|---|
| `TP_MAX_NOTES` | 512 | 列表容量 |
| `TP_BODY_CAP` | 512 KB | 单便签正文上限，也决定 `tp_app` 常驻内存 |
| `TP_PATH_CAP` | 512 | 路径拼接 |
| `TP_CAT_MAX` / `TP_CAT_LEN` | 12 / 64 | 归档分类数 / 名字长度 |
| `TP_TITLE_CAP` / `TP_PREV_CAP` | 160 / 256 | 列表卡片显示 |

`main.c` 里的 `static tp_app app` 约占 **1.1 MB** BSS；此外 `tp_archive_done()`
内部还有两块 `static char[TP_BODY_CAP]`（合计 1 MB，非可重入、不可嵌套调用）。

## 11. 平台分支分布

`#ifdef _WIN32` 分散在四个文件、十几处：互斥体/`WM_COPYDATA`/`CreateProcess`/图标
（`main.c`）、剪贴板（`image.c`）、目录遍历与 ANSI↔UTF-8 编码转换（`store.c`）、
内嵌编辑对话框与 `SetProcessDPIAware` 相关（`ui.c`）。没有独立的 `platform.c`。
编码策略是「目录名在磁盘上保持系统 ANSI，进内存转成 UTF-8，回写时再转回」
（`cats[]` 与 `cat_dir[]` 两份平行数组就是为此存在）。

## 12. 构建与验证的结构约束

- `build-win.ps1` 的 `App-Sources` 用 `src/*.c` 通配 → **新增 `.c` 自动进构建**，不用改脚本。
- `build-win.ps1 test` 只编译 `tests/test_store.c + src/store.c` → 这是 store 必须保持
  「无 UI 依赖」的硬约束。
- `scripts/verify.ps1 / test-keys.ps1 / hammer.ps1` 走**真实窗口**（`--shot` 的窗口是隐藏的，
  收不到输入）；`--click/--rclick/--hover/--frames` 等参数是为它们准备的消息注入口，
  和产品功能混在同一套 `main()` 参数里。
- `scripts/` 与 `doc/archive/` 是工具与历史，不属于运行时架构。

## 13. 可以下建议的切口（按耦合度从高到低）

| # | 现状 | 典型代价 | 可演进方向 |
|---|---|---|---|
| 1 | `tp_app` 把数据/列表态/编辑态塞在一个结构体 | 两种进程形态语义混淆，测试要构造整个 app | 拆 `tp_store`（数据）+ `tp_list_ui` / `tp_note_ui`（视图态） |
| 2 | `store.c` 1326 行同时管文件与 Markdown 变换 | 单测只能整体链接；改文本逻辑要读文件代码 | 拆 `md.c`（纯文本变换）+ `fs.c`（目录/原子写） |
| 3 | 便签保存按开窗时旧路径写 | 删除/归档后「复活」 | 保存前校验路径存在 / 比对 mtime / 改用 id 定位 |
| 4 | 跨窗口零通知、列表 1 秒全量重扫 | 掉帧、外部改动延迟 | 目录变更通知 + 只重读改动的文件 |
| 5 | 快捷键是 `ui.c` 里的一长串 `if/else if` | 加功能要改两处（命令 + 键） | 命令表：`{mod, key, fn, needs_editor}` |
| 6 | 定长缓冲 + 固定上限 | 上限即功能上限 | 动态分配 / 分块加载 |
| 7 | UTF-8/ANSI 双份分类名 | 跨平台与改名易错 | Windows 全面走 `W` API + UTF-16 内部 |
| 8 | 平台代码分散 | 三平台移植成本 | 抽 `platform.c`（锁、进程、目录、剪贴板） |
| 9 | 测试只覆盖文件层 | 文本命令回归靠手工脚本 | 给 §7 的纯函数加表驱动单测 |
| 10 | 截图/点击参数与产品参数混用 | 发布版带测试入口 | 编译期 `-DTP_TEST_HOOKS` 或单独 harness |
| 11 | `static` 全局状态（`g_self_hwnd`、`g_watch_path`、`last_scan`、`g_caret_*`、`tp_archive_done` 的静态缓冲） | 不可重入、测试难并行 | 收进 `tp_app` / 传入上下文 |
| 12 | 无回收站 UI、无自定义排序、无 `#tag` | 功能面 | 见 `features.md` 待定项，注意先改文档再改代码 |

## 14. 建议的阅读顺序

1. `src/app.h` —— 先看类型和函数清单，知道有哪些能力。
2. `src/main.c` —— 看两个进程形态怎么起来、帧循环边界在哪。
3. `src/ui.c::tp_ui_list` → `tp_ui_note` —— 看「按键只改状态，动作在帧末执行」。
4. `src/store.c` 的 `parse_front` / `analyse_body` / `write_note_file` —— 看文件格式与原子保存。
5. `src/store.c` 末尾的 `tp_toggle_*` / `tp_wrap_selection` —— 看纯文本变换约定。
6. `tests/test_store.c` —— 看哪些东西被认为必须稳定。
