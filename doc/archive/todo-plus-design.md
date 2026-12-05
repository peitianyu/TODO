# Todo+ 桌面版 · 设计方案（v1，看板形态）

> ⚠️ 管理形态已改为 Win11 便签式，最新方案见 **`todo-plus-design-v2.md`**；本文件保留作为“看板形态”的技术底稿。
>
> 目标：做一个类似 VS Code 扩展 **Todo+**（`todo.md` + Kanban 看板）的原生桌面工具。
> 实现基础：本仓库 **CUI 1.5.0**（C99 即时模式 UI，MIT，约 250 KB 单文件可编译）。
> 本文只做设计，不含完整代码；所有 CUI API 均已在本仓库 `include/cui/cui.h` 中确认存在。

---

## 0. 结论摘要

| 项 | 决策 |
|---|---|
| 数据源 | 单一 Markdown 文件（默认 `todo.md`），文件是唯一真相，App 不做私有数据库 |
| 主视图 | Kanban 看板（4 列，可配置），副视图：列表 / 大纲 / 原文 |
| 列归属 | **章节模式**（`## Doing` 等二级标题分节），拖拽 = 移动行块，git diff 干净 |
| 技术栈 | CUI + CMake，Win/macOS/Linux 原生窗口，无运行时依赖 |
| 关键难点 | Markdown **无损 round-trip** + 拖拽后行区间重写 + 外部修改冲突 |
| MVP 周期 | 约 4 周（单人，含测试），M0 骨架 3 天可跑 |

不选 Electron/Tauri 的理由：本仓库已有全部所需组件（`cui_kanban`、`cui_markdown` 可勾选任务、`cui_code_editor`、`cui_command_palette`、`cui_dockspace`、`cui_app_file_dialog`），成品约 1 MB，启动 < 100 ms；代价是无屏幕阅读器、输入法候选框由系统绘制（见 §11）。

---

## 1. 需求与范围

### 1.1 参考产品

Todo+（VS Code）的核心是：用一个 `todo.md` 管理任务，提供 **看板拖拽**、多状态符号、标签/上下文过滤、子任务、归档、计时，以及一个扫描代码注释的 **Embedded 视图**。

它的公开接口是 11 条命令 + 6 个 Todo 文件内快捷键（见 §5.5），本方案把它们当作**行为契约**逐条对齐；语义（打开、切换方框/完成/取消/开始、归档、计时、嵌入视图过滤）全部保留，只把宿主从 VS Code 换成独立窗口。

### 1.2 目标用户

- 已经在用 Markdown 记 TODO、希望有看板视图的人；
- 希望任务文件能进 Git、可被别的编辑器打开的人；
- 不想为一个小工具装一个浏览器内核的人。

### 1.3 范围

**MVP（必须，对应 Todo+ 全部命令）**
1. `todo.open`：打开 / 新建 / 保存 `todo.md`，记住最近文件；
2. Kanban：列内排序、跨列拖拽、`+` 新建、WIP 上限；
3. 多状态：方框 `[ ]/ [x]`、完成 `✅`、取消 `❌`、开始 `▶`，四个 Toggle 与文件双向同步；
4. `todo.archive`：把完成项移到 `## Archive`（或归档文件，可配）；
5. `todo.toggleTimer`：开始/停止计时（数据存 sidecar，不污染 Markdown）；
6. `todo.openEmbedded`：Embedded 视图，扫描代码注释里的 `TODO/FIXME/HACK/NOTE`；
7. 嵌入视图三条命令：过滤、清过滤、当前文件 ↔ 全部文件；
8. 标签 `#tag`、上下文 `@ctx`、优先级、截止日期解析与过滤；
9. 全文搜索、命令面板（11 条命令全部可搜）、键位自定义；
10. 撤销 / 重做、自动保存、外部修改检测；
11. 列表视图（虚拟化，支持 5000+ 任务）。

**v1（应做）**
- 子任务进度（`1/3`）、右键菜单（改标签/优先级/删除/复制 Markdown 行）、
- 大纲视图（`cui_tree_table`，可拖拽改父子关系）、原文视图（`cui_code_editor`，可跳行）、
- 深色/浅色主题切换、窗口布局记忆（`cui_dock_save/load`）、
- 计时统计（按任务/标签汇总）、导出（筛选后的 Markdown 或 CSV）。

**非目标**
- 云同步、协作、移动端、提醒通知、账号体系（v2 以后再谈）。

---

## 2. 总体架构

```mermaid
flowchart TD
    A[main.c<br/>cui_app_run 帧循环] --> B[app_state<br/>全局 UI 状态]
    B --> C[ui_* 视图层<br/>board / list / outline / source / sidebar]
    C --> D[commands.c<br/>命令表：快捷键 + 命令面板 + 菜单]
    C --> E[todo_model<br/>内存任务树]
    E --> F[todo_md<br/>解析 / 序列化 / 行编辑]
    F --> G[todo_store<br/>文件 IO / 原子保存 / 撤销栈 / 变更检测]
    G --> H[(todo.md)]
```

**单向数据流（即时模式下的关键约定）**

```
读：store 检测文件变化 → md 解析 → model → 视图每帧重建
写：视图上报意图（move / toggle / edit）→ 命令层改 model + 记录行操作
    → md 写回 → store 原子保存（可延迟 300 ms 合并）
```

- 视图层**只读** model，只产生 `action` 结构体；
- 所有修改必须经过 `todo_apply(action)`，便于统一压撤销栈、统一写盘；
- 数组增删一律**延迟到本帧遍历结束之后**（`examples/todo.c` 里已有的教训，避免遍历中移动内存）。

---

## 3. 数据模型

```c
/* 一个任务节点；用索引数组存树，避免指针失效 */
typedef struct {
    int   id;            /* 本次载入内唯一，仅用于 UI 组件 id 与选中态 */
    int   parent;        /* -1 = 顶层 */
    int   first_child;   /* 子节点链，-1 无 */
    int   next_sibling;
    int   depth;
    int   column;        /* 0..N-1，对应章节；-1 = 未知章节（保留原样） */
    int   order;         /* 列内顺序，由文件行序决定 */

    /* 状态是「行首一个符号槽位」，不是可以共存的多个标记 */
    todo_state state;    /* TODO_PLAIN / TODO_BOX / TODO_DONE / TODO_CANCELLED */
    int  symbol_id;      /* 用的是符号集里的第几个（0xFF = 默认），写回保持原字形 */
    int  symbol_len;     /* 该符号的字节数，用于原位替换 */

    /* 时间：started 是标签不是符号；timer 与估时都落在这组字段上 */
    bool    started;     /* 有 @started(...) 标签 */
    int64_t started_at;  /* 开始时刻（epoch 秒），0 = 无 */
    int64_t finished_at; /* 进入完成/取消的时刻，用于算实际耗时 */
    int     est_seconds; /* @est(3 hours) / @est(2h30m) / @2h30m，0 = 未估 */

    int   priority;      /* 0 无, 1 低, 2 中, 3 高 */
    int   due_day;       /* 儒略日，0 = 无 */
    char *text;          /* 标题，去掉 #tag/@ctx/!prio/due: 与状态符号之后可见文本，保留 **粗体** 等标记 */
    char *tags;          /* 逗号分隔的原始 token，保留原写法 */
    char *contexts;

    /* —— 与文件的双向定位，round-trip 的核心 —— */
    int   src_first_line;  /* 该任务块在文件中的首行（1 基） */
    int   src_last_line;   /* 块末行（含其子任务） */
    int   src_text_col;    /* 标题在行内的起始字节列，供跳转/选中 */
} todo_item;
```

```c
typedef enum { TODO_PLAIN = 0, TODO_BOX, TODO_DONE, TODO_CANCELLED } todo_state;
```

设计要点：

- **单槽位状态**：行首只有一个状态符号，`☐` / `☑` / `✘` 是互斥的三种；`started` 不占槽位，它是 `@started(...)` 标签；
- **字形可配**：`symbols.box / done / cancelled` 三组字符集来自 `config.json`，解析后记住「用的是哪一个」（`symbol_id`），写回时尽量用原字形而不是统一成默认值；不认识的符号原样保留；
- **命令语义**（按 Todo+ 的三个 Toggle 反推，可改）：Toggle Box 在「普通行 ↔ 方框」间切换；Toggle Done 在「方框 ↔ 完成符号」间切换；Toggle Cancelled 在「方框/完成 ↔ 取消符号」间切换；Toggle Start 加/删 `@started(...)`。命令与默认键位是分离的，如果你的 Todo+ 版本把 `Ctrl+Enter` 定义为「勾选完成」，只改一条绑定即可；
- **不用指针树**：文件重解析时整棵树重建，索引型结构复制成本低、无需释放；
- **id 只在本进程有效**：拖拽后重解析，靠 `(column, order)` 或「文本 + 第 n 次出现」恢复选中；
- **未知内容保留**：模型只覆盖能识别的任务行，其它行（说明文字、代码块、HTML）以 `raw_lines[]` 原样保留并参与写回；
- **容量**：`items` 用可增长数组（`realloc`），上限 50 000 个任务；超过时列表视图仍可用，看板视图提示切换。

---

## 4. 文件格式与无损读写（本项目的技术核心）

### 4.1 语法（Todo+ 兼容超集）

```markdown
# 我的工作

## Inbox
☐ 写 Todo+ 方案 #design @mac !high due:2026-12-10
    ☐ 数据模型
    ☑ 组件盘点

## Doing
☐ 实现 kanban 拖拽 #dev @pc @started(2026-12-04T10:00)

## Done
☑ 选定技术栈

## Cancelled
✘ 换用 Electron
```

| 记号 | 含义 | 对应命令 |
|---|---|---|
| `☐`（或 `-`、`□`、`[ ]`） | 方框：未完成的 todo | Toggle Box |
| `☑`（或 `✔`、`+`、`[x]`） | 完成 | Toggle Done |
| `✘`（或 `[-]`） | 取消 | Toggle Cancelled |
| `@started(...)` | 已开始；计时基于它，不占符号槽位 | Toggle Start / Timer |
| `@est(3 hours)` `@est(2h30m)` `@2h30m` | 估时 | — |
| `#tag` | 标签，多个可叠加 | — |
| `@ctx` | 上下文（地点/设备） | — |
| `!high` `!med` `!low` | 优先级 | — |
| `due:YYYY-MM-DD` | 截止日期 | — |
| 缩进（2 或 4 空格 / Tab） | 子任务层级 | — |
| `## 列名` | 二级标题即看板列；列名可配置（默认 Inbox/Doing/Done/Cancelled/Archive） | — |

**Embedded 视图扫描的注释形态**（`todo.openEmbedded`）：

```c
// TODO: 把重试逻辑抽出来
/* TODO: 缓存失效策略 @mac #perf */
# FIXME: 这里会重复扣款
-- HACK: 临时绕过证书校验
```

- 识别的标记默认 `TODO:` `FIXME:` `HACK:` `NOTE:`（列表可配）；
- 行内 `#tag` `@ctx` 同样解析，便于和主文件用同一套过滤；
- 只读：不修改源码，除非用户显式执行「在文件中编辑」。

**符号不是写死的：Todo+ 支持自定义，解析器按配置识别**

| 槽位 | 支持集合（默认取第一个） |
|---|---|
| Box | `-` `❍` `❑` `■` `⬜` `□` `☐` `▪` `▫` `–` `—` `≡` `→` `›` `[]` `[ ]` |
| Done | `✔` `✓` `☑` `+` `[x]` `[X]` `[+]` |
| Cancelled | `✘` `x` `X` `[-]` |

- 三个槽位都是**字符集**而不是单字符；`config.json` 里可整组替换，也可只改名（如把 Done 从 `☑` 换成 `✔`）；
- 匹配按**最长优先**：先试 `[ ]` `[x]` `[-]` `[]` 这类多字节组合，再试单字符，避免 `[` 被误当 Box；
- `x`/`X` 作为 Cancelled 只在用户显式启用时生效（它太容易和正文冲突），默认用 `✘`；
- **TaskPaper 兼容**：把 Box / Done / Cancelled 全设为 `-`，完成状态改由 `@done(...)` 标签表达；Toggle 命令按当前配置自动选择「写符号」还是「写标签」，对用户是同一个按键；
- 一行只能有一个状态符号；`☑` 再按 Toggle Done 会退回 `☐`，不会出现 `☑ ✅` 这种双重状态。

解析规则：**只从行首 token 与行尾状态符号中提取元数据，其余文本原样作为标题**。未识别的 `#话题`、URL 中的 `#` 不误判（要求 `#` 前为行首或空格，且后接字母/中文）。标题里的 `**粗体**`、`*斜体*`、`~~删除线~~`、`` `代码` `` 保留原文，渲染时才解析。

解析规则：**只从行首 token 中提取元数据，其余文本原样作为标题**。未识别的 `#话题`、URL 中的 `#` 不误判（要求 `#` 前为行首或空格，且后接字母/中文）。

### 4.2 两种列归属模式（做成开关，默认章节模式）

1. **章节模式（默认）**：`## Inbox`… 分节 → 拖拽时把整个任务行块（含子任务）从 A 节移到 B 节。
   优点：Markdown 结构清晰、`git diff` 只显示移动的行；缺点：改列名要改文件。
2. **标签模式**：`#inbox` `#doing` 作为列标记 → 拖拽只改行内标签，不移动行。
   优点：任务在文件中不必分组；缺点：diff 更碎、标签与列强耦合。

> 建议：MVP 只实现章节模式；标签模式留接口 `column_source = SECTION | TAG`。

### 4.3 写回策略（不要「整文件重新生成」）

| 操作 | 写回方式 |
|---|---|
| Toggle Box | 只改该行 `[ ]`↔`[x]` 的 1 个字节（`☐`↔`☑` 同理） |
| Toggle Done/Cancelled | 替换行首符号（`☐` → `☑`/`✘`，再按则退回 `☐`），其余字节不动 |
| Toggle Start / Timer | 加/删 `@started(2026-12-04T10:00:00)`；进入完成/取消时补 `@done(...)` / `@cancelled(...)`，便于算耗时与 TaskPaper 互通 |
| 估时 | 只改该行 `@est(...)` 参数，不重排其它标签 |
| Archive | 把完成项整块搬到 `## Archive` 末尾，顺序不变 |
| 改优先级/日期/标签 | 只重写该行的元数据后缀，保留标题原文 |
| 重命名 | 只替换标题区间 |
| 列内排序 / 跨列移动 | 取出源行块 → 在目标位置插入，**保留块内所有行原样** |
| 新建 | 在目标列末尾插入一行 |
| 删除 | 删除该行块（子任务一并删除，需确认对话框） |

实现上用「**行数组 + 行块操作**」而不是字符串拼接：

```c
typedef struct { char *s; size_t len; } line;   /* 不含换行符 */
line *lines; int line_count, line_cap;
bool  crlf;            /* 保留原文件行尾风格 */
bool  has_bom;
```

- 解析与写回都在行数组上做，未知行天然保留；
- 保存时按 `crlf ? "\r\n" : "\n"` 拼回，BOM 原样写回；
- 行内只做**局部替换**，绝不 `snprintf` 重建整行。

### 4.4 原子保存与外部修改

```
保存：写 todo.md.tmp → fflush + fsync → rename(tmp, todo.md) → 记录 mtime/size/hash
检测：每 1 s（或窗口重新获得焦点时）stat 一次；mtime/size 变化则重读
冲突：本地有未保存改动 + 文件被外部改过 → 弹三选一
      [保留我的] [载入磁盘] [另存副本]
```

- 自动保存：最后一次编辑后 300 ms 合并写盘；写盘在后台线程（CUI 提供线程/后台任务范式，见 `docs/recipes.md` 的 background task 一节）；
- 写盘失败（只读、磁盘满）：转 `cui_toast` 错误 + 状态栏红色标记，不静默失败。

### 4.5 配置：符号、特殊标签、颜色（Todo+ 的三项自定义能力）

```json
{
  "archiveSection": "Archive",
  "symbols": {
    "box":       ["☐"],
    "done":      ["☑"],
    "cancelled": ["✘"]
  },
  "specialTags": {
    "due":       "due",
    "start":     "started",
    "done":      "done",
    "cancelled": "cancelled",
    "estimate":  "est"
  },
  "colors": {
    "tag":        "#7aa2f7",
    "context":    "#9ece6a",
    "due":        "@tone-danger",
    "done":       "@tone-success",
    "cancelled":  "@tone-muted",
    "started":    "@tone-warning"
  },
  "embedded": {
    "markers": ["TODO", "FIXME", "HACK", "NOTE"],
    "include": ["*.c", "*.h", "*.cpp", "*.rs", "*.ts", "*.py"],
    "excludeDirs": [".git", "node_modules", "build", "dist"]
  }
}
```

- **特殊标签名字可改**：`@due` 可改成 `@截止`，解析与写回都读这张表；
- **颜色**：内置主题令牌（`@tone-danger` 等，随深浅色变化）或直接给 `#rrggbb`；侧栏、卡片徽标、标签 chip 都引用同一张表；
- **TaskPaper 预设**：
  ```json
  { "symbols": { "box": ["-"], "done": ["-"], "cancelled": ["-"] },
    "specialTags": { "done": "done", "cancelled": "cancelled" } }
  ```
  所有状态都写在 `@done` / `@cancelled` 标签上，与 TaskPaper / Org 工具链互通；
- 配置非法（未知颜色、空符号集）：回退默认值 + 启动时一条 `cui_toast` 警告，绝不带着坏配置半运行。

---

## 5. UI 设计

### 5.1 布局

```
┌────┬─────────────────────────────────────────────────────────────────┐
│ ◫  │ 工具条： [打开] todo.md › 工作 [看板|列表|大纲|嵌入] [搜索…] [⚙]│
│ ▤  ├──────────────┬──────────────────────────────────────────────────┤
│ ⏱  │ 侧栏(可折叠) │  看板                                             │
│ ▦  │              │  ┌ Inbox 3 ┐ ┌ Doing 2 ┐ ┌ Done 5 ┐ ┌ Archive ┐   │
│    │ ▾ 标签       │  │ ┌──────┐│ │ ┌──────┐│ │        │ │         │   │
│    │   #design(4) │  │ │卡片  ││ │ │卡片  ││ │        │ │         │   │
│    │   #dev(9)    │  │ └──────┘│ │ └──────┘│ │        │ │         │   │
│    │ ▾ 上下文     │  │ + 新建  │ │ + 新建  │ │        │ │         │   │
│    │   @mac(3)    │  └─────────┘ └─────────┘ └────────┘ └─────────┘   │
│    │ ▾ 估时       │                                                  │
├────┴──────────────┴─────────────────────────────────────────────────┤
│ 状态栏： 12 open · 5 done · ⏱ 实现拖拽 00:23:14 · 筛选：#design · 已保存 │
└──────────────────────────────────────────────────────────────────────┘
```

左侧 40 px 活动栏对应 Todo+ 的 activity bar：◫ 任务文件 / ▤ 嵌入任务 / ⏱ 计时 / ▦ 统计，用 `cui_icon_button` 自绘窄栏即可。底部状态栏常驻显示最近一个 started 任务的已用时长。

### 5.2 卡片内容

```
┌───────────────────────────────┐
│ ● 写 Todo+ 方案      !high    │   ← 优先级圆点(cui_tone) + 标题 + 徽标
│ #design  @mac                 │   ← cui_badge / 小号彩色 chip
│ ▣ 1/3   ⏱ 12-10               │   ← 子任务进度 + 截止日期
└───────────────────────────────┘
```
- 悬停显示完整标题 tooltip；点击 → 右侧「详情」面板或就地编辑对话框；
- 卡片右侧 `⋯` 打开 `cui_context_menu`：改列、改优先级、加标签、删除、复制 Markdown 行；
- 完成后卡片压暗 + 文字删除线（`cui_text(.strike)` 或自绘）。

### 5.3 组件映射（全部为已确认 API）

| 区域 | CUI API |
|---|---|
| 看板 | `cui_kanban_begin` / `_column_begin` / `_card_begin` / `cui_kanban_end(ui,&move)`，WIP：`.limit` |
| 列/卡片计数 | 列头自带 `card_count`，超限变红 |
| 列表 / 大纲 | `cui_data_grid_*`（虚拟化行）、`cui_tree_table_*`（层级 + 拖拽 + 右键菜单） |
| 原文 | `cui_code_editor(..., .lang="markdown")` + `cui_code_editor_goto(ui,id,line,col)` 从卡片跳行 |
| 只读预览 | `cui_markdown`，勾选框回调用 `task_offset` + `cui_markdown_apply_task` |
| 侧栏 | `cui_dockspace_begin` + `cui_dock_panel` + `cui_dock_save/load` 记忆布局 |
| 顶部路径 | `cui_path_bar`（可编辑路径，支持最近文件菜单） |
| 视图切换 | `cui_segmented` |
| 筛选 | `cui_chip`（多选标签）+ `cui_select`（排序）+ `cui_input`（搜索） |
| 命令面板 | `cui_command_palette(ui,&open,cmds,n)` + `cui_command_palette_query` |
| Embedded 视图 | `cui_tree_table`（按文件分组）+ `cui_chip` 过滤 + `cui_segmented`（当前文件 / 全部文件） |
| 计时显示 | `cui_badge` + 每帧 `cui_time(ui)` 算已用时长 |
| 标题行内格式 | 卡片标题用 `cui_markdown`（`**粗体**`/`*斜体*`/`~~删除~~`/`` `代码` `` 全支持） |
| 跳转符号 | `cui_command_palette` 列出全部任务，过滤后跳转（对应 VS Code 的 Go to Symbol） |
| 统计 | `cui_data_grid` 列数字 + 图表组件画完成率；`cui_progress` 画估时进度 |
| 右键菜单 | `cui_context_menu` / `cui_tree_table_menu` |
| 对话框 | `cui_dialog` + `cui_dialog_footer` |
| 提示 | `cui_toast(.action="撤销")` 配合 `cui_toast_action_clicked` |
| 空状态 | `cui_empty_state` |
| 文件选择 | `cui_app_file_dialog(NULL, {.kind=CUI_FILE_OPEN,.filter="md;markdown"})` |
| 主题 | `cui_theme_*` + 系统深浅色 |
| 全局快捷键 | `cui_shortcut(ui, CUI_MOD_PRIMARY, CUI_KEY_K)`，外面套 `!cui_wants_keyboard(ui)` |
| 快捷键录制 | `cui_shortcut_recorder` + `cui_shortcut_label` / `cui_key_name` |
| 焦点跳转 | `cui_focus_id(ui, cui_make_id(ui, "Search"))` |
| 拖入文件 | `cui_dropped_file_count` / `cui_dropped_file`（把 todo.md 拖到窗口即打开） |

### 5.4 快捷键系统（保留 VS Code 手感，可自定义）

目标不是「有一张键表」，而是**命令 + 键位 + 分派**三层分离：所有操作都有稳定 id，键位可改、可查、可冲突检测，不用鼠标能走完全流程。

```
commands[]  命令表（唯一真相：id / 标题 / 分类 / when / enabled / run）
    ↑ 被引用
keymap[]    { 命令id, 组合键, when }；内置默认 + 用户覆盖
    ↓ 每帧顶部
分派：if (!cui_wants_keyboard(ui)) 查表 → 执行命令
```

**分派优先级（高 → 低）**
1. 模态层（对话框、命令面板、搜索栏、快捷键录制中）：只认 Esc / Enter 和自身按键；
2. 文本输入：`cui_wants_keyboard(ui)` 为真时，除 `CUI_MOD_PRIMARY` 组合与 Esc 外全部让给输入控件；
3. 组件自身键盘：看板拖动中（Space 提起 → 方向键 → Enter 放下）、列表多选，由组件内部处理；
4. 全局 keymap：按 `when` 匹配；
5. 都未命中 → 丢弃。

> 看板拖动期间必须让全局方向键绑定失效，做法是给默认键位写上 `when: "board.focused && !board.dragging"`，而不是在代码里到处加判断。

**键位文件 `keymap.json`**

```json
{
  "version": 1,
  "bindings": [
    { "command": "task.new",     "key": "Ctrl+N" },
    { "command": "view.board",   "key": "Ctrl+1" },
    { "command": "task.toggle",  "key": "X", "when": "board.focused && !board.dragging" },
    { "command": "palette.open", "key": "Ctrl+Shift+P" },
    { "command": "palette.open", "key": "Ctrl+P" },
    { "command": "search.focus", "key": "/" }
  ]
}
```

- `Ctrl` 在 macOS 上按 `CUI_MOD_PRIMARY` 解析为 Command；`Ctrl+Alt+…` 等组合直接映射 `cui_key_combo`；
- 一个命令可绑多个键；后出现的绑定覆盖同键的先前绑定（用户覆盖内置）；
- 未知命令 id、不认识的键名：载入时收集 warning，设置页列出来，不静默丢弃。

**和弦（`Ctrl+K Ctrl+D` 这类）**

- v1 支持在 JSON 里手写两段组合：第一段按下后进入 pending，状态栏显示 `Ctrl+K 已按下，等待第二个键…`，1.2 s 内等第二段，超时或 Esc 取消（约 60 行状态机）；
- `cui_shortcut_recorder` 一次只能录一个组合，所以 UI 里标注「和弦请编辑 keymap.json」，两段录制放 v2。

**设置页「键盘快捷方式」**

- 表格：命令 / 分类 / 当前键位 / when（`cui_data_grid`）；
- 点某行 → `cui_shortcut_recorder` 录制，Backspace 清除、Esc 取消（组件自带）；
- 冲突检测：同一 `when` 下同一组合被两个命令占用 → 行标红 +「与 X 冲突」+ 一键解绑；
- 支持按命令名搜索、恢复默认、导出/导入键位。

**默认键位**

A. Todo 文件内（**与 Todo+ 完全一致，必须保留**）：

| 键 | 命令 | 说明 |
|---|---|---|
| `Cmd/Ctrl+Enter` | `todo.toggleBox` | 切换方框 |
| `Alt+Enter` | `todo.toggleBox` | 同一命令的第二个绑定 |
| `Alt+D` | `todo.toggleDone` | 方框 ↔ 完成符号 |
| `Alt+C` | `todo.toggleCancelled` | 方框/完成 ↔ 取消符号 |
| `Alt+S` | `todo.toggleStarted` | 加/删 `@started(...)`（开始计时） |
| `Cmd/Ctrl+Shift+A` | `todo.archive` | 归档已完成 |

B. 应用级（本工具新增，不与 A 冲突）：

| 键 | 命令 | 说明 |
|---|---|---|
| `Ctrl/Cmd+P` | `palette.open` | 命令面板（11 条命令都能搜到） |
| `Ctrl/Cmd+Shift+P` | `palette.open` | 第二绑定 |
| `Ctrl/Cmd+F` / `/` | `search.focus` | 搜索（`/` 用 `cui_focus_id` 聚焦） |
| `Ctrl/Cmd+O` | `todo.open` | 打开 Todo 文件 |
| `Ctrl/Cmd+S` | `file.save` | 立即保存 |
| `Ctrl/Cmd+Z` / `Ctrl/Cmd+Shift+Z` | `edit.undo` / `edit.redo` | 撤销/重做 |
| `F2` | `task.rename` | 重命名 |
| `Delete` | `task.delete` | 删除（需确认） |
| `Ctrl/Cmd+1..4` | `view.board/list/outline/embedded` | 视图切换 |
| `?` | `app.help` | 快捷键速查浮层 |

> `Ctrl+Enter` 在 CUI 的多行输入里本来就是「提交」，所以在详情编辑框内它等于「保存并勾选方框」，语义柔和；`Alt+Enter` 在文本框里不拦截，让给系统/输入法。
>
> macOS 上 `Alt` 即 `Option`，`Option+D` 会输入字符——只要输入焦点不在文本框，组合键仍能被 `cui_shortcut` 匹配；这一项列入 M2 的 macOS 实测清单。

**冲突的自查结果**：A、B 两组不重叠；与看板组件占用的 `Space`/方向键/`Tab` 不重叠；`Ctrl+Shift+A` 与常见的「全选」无关。

**无鼠标走查（M2 验收录屏）**

新建任务 → 输入 → `F2` 改名 → `Tab` 到标签 → `Enter` 保存 → 方向键浏览 → `X` 完成 → `Ctrl+Shift+→` 换列 → `Ctrl+F` 搜索 → `Ctrl+P` 执行任意命令 → `Delete` 删除 → `Ctrl+Z` 撤销。全流程不碰鼠标。

**CUI 实现骨架**

```c
/* 帧顶先分派，再画界面 */
if (!cui_wants_keyboard(ui) && !app->modal)
    keymap_dispatch(&app, ui);      /* 内部用 cui_shortcut / cui_key_pressed */

/* 快捷键要把光标送进某个框 */
cui_focus_id(ui, cui_make_id(ui, "Search"));
```

- 分派只产生「意图」（action），真正的数据修改仍在视图构建之后执行，与 §2 的单向数据流一致；
- 录制快捷键时置 `app->modal = 1`，帧顶直接跳过全局分派：录制器要能收到任何键；
- 极端情况（要在文本提交前拦截）用 `cui_set_input_hook`，但 MVP 不需要。

### 5.5 命令表（一处定义，四处复用：面板 / 菜单 / 快捷键 / 工具栏）

```c
typedef struct {
    const char *id;        /* 稳定 id：keymap、命令面板、菜单都引用它 */
    const char *label;     /* 面板与菜单里显示的名字 */
    const char *category;  /* 任务 / 视图 / 文件 / 编辑 */
    const char *when;      /* 可用上下文，如 "board.focused && !board.dragging" */
    bool (*enabled)(app *a);
    void (*run)(app *a);
} cmd;

```
命令里不写键位：默认键位在 `keymap_default[]`，用户键位在 `keymap.json`，启动时合并。
命令面板、右键菜单、快捷键、工具栏全部读同一张命令表。命令 id 与 Todo+ 的命令一一对应：

| 命令 id | 面板标题 | 桌面版行为 | 默认键 |
|---|---|---|---|
| `todo.open` | Todo: 打开 | 打开或新建 todo.md，记住最近文件 | `Ctrl/Cmd+O` |
| `todo.openEmbedded` | Todo: 打开嵌入任务 | 切到 Embedded 视图并触发扫描 | — |
| `todo.toggleBox` | Todo: 切换方框 | 普通行 ↔ 方框行 | `Ctrl/Cmd+Enter`、`Alt+Enter` |
| `todo.toggleDone` | Todo: 切换完成 | 方框 ↔ 完成符号 | `Alt+D` |
| `todo.toggleCancelled` | Todo: 切换取消 | 方框/完成 ↔ 取消符号 | `Alt+C` |
| `todo.toggleStarted` | Todo: 切换开始 | 加/删 `@started(...)` | `Alt+S` |
| `todo.toggleTimer` | Todo: 切换计时 | 开始/停止计时，写 `@started(...)` | — |
| `todo.archive` | Todo: 归档 | 完成项搬到 `## Archive` | `Ctrl/Cmd+Shift+A` |
| `embedded.filter` | Todo: 嵌入视图 - 过滤 | 聚焦过滤输入框 | — |
| `embedded.clearFilter` | Todo: 嵌入视图 - 清除过滤 | 清空过滤并重扫 | — |
| `embedded.toggleAllFiles` | Todo: 嵌入视图 - 全部文件 | 当前文件 ↔ 工作区全部文件 | — |

另有四条 Todo+ 没有、但桌面版需要的应用命令（同样进命令面板、可重绑）：

| 命令 id | 面板标题 | 行为 | 默认键 |
|---|---|---|---|
| `app.goToSymbol` | 跳转到符号 | 列出全部任务，输入过滤后跳转（对应 VS Code 的 Go to Symbol） | `Ctrl/Cmd+Shift+O` |
| `view.stats` | 统计 | 切到统计视图 | `Ctrl/Cmd+5` |
| `app.settings` | 设置 | 符号、颜色、键位 | `Ctrl/Cmd+,` |
| `file.reload` | 从磁盘重载 | 外部修改后手动刷新 | `Ctrl/Cmd+R` |

---

## 6. 模块划分与文件清单

```
todo-plus/
  CMakeLists.txt
  src/
    main.c            窗口、帧循环、事件分发                      (~120 行)
    app.h/.c          app_state、视图切换、选中态、筛选条件       (~300)
    todo_model.h/.c   任务树：增删改查、列/顺序、过滤、统计        (~550)
    todo_md.h/.c      行数组、解析、序列化、块搬移、局部替换      (~750)  ★最重
    symbols.h/.c      符号集匹配、配置文件解析、TaskPaper 预设    (~300)
    estimate.c        估时解析（3 hours / 2h30m / 2小时）与汇总    (~200)
    timer.h/.c        started/done 时间戳、实时耗时               (~150)
    todo_scan.h/.c    注释扫描（后台线程 + 按 mtime 缓存）        (~400)
    todo_store.h/.c   打开/保存/原子写/变更检测/最近文件          (~300)
    undo.h/.c         快照栈（文本 + 选中态），上限 100 步        (~200)
    commands.h/.c     命令表 + 应用级命令 + 菜单构建              (~250)
    keymap.h/.c       键位解析、合并、分派、冲突检测、和弦状态机  (~350)
    config.h/.c       config.json / keymap.json 读写、最近文件   (~250)
    ui_board.c        看板视图                                   (~250)
    ui_list.c         列表/大纲视图                              (~300)
    ui_source.c       原文视图 + 行高亮 + 跳转                    (~200)
    ui_embedded.c     Embedded 视图：分组、过滤、全部文件         (~300)
    ui_stats.c        统计视图（项目/标签/估时/完成率）           (~250)
    ui_sidebar.c      标签/上下文/计时侧栏                        (~250)
    ui_detail.c       详情编辑面板                                (~250)
    ui_settings.c     设置页：快捷键 + 符号 + 颜色 + 扫描配置     (~300)
    util.c            字符串、UTF-8、日期、路径、JSON               (~400)
  tests/
    test_md.c         round-trip / 边界语法 / 块搬移              (~700)
    test_model.c      模型操作不变量                              (~300)
    test_symbols.c    三套符号 + TaskPaper 预设 + 冲突优先级       (~300)
    test_estimate.c   估时写法与统计 token                        (~200)
    test_keymap.c     解析 / 合并 / 冲突 / 分派优先级               (~250)
    fixtures/*.md     正常、CRLF、BOM、嵌套、混合符号、TaskPaper、超大文件
```

约 6 900 行 C（不含 CUI 自身），单人 5.5 周可交付 MVP。

构建：在 `CMakeLists.txt` 里 `add_subdirectory(CUI-master)` 后 `target_link_libraries(todo_plus PRIVATE cui::cui)`，Windows 用 `cui_app_target` 去掉控制台窗口。

---

## 7. 状态、撤销与自动保存

**撤销粒度**：以「用户动作」为单位，不是以帧为单位。

```c
typedef struct { char *text; int sel_id; int view; int sel_column, sel_index; } snapshot;
```
- 每次 `todo_apply()` 前压入快照（整份文本 8 KB 量级，内存可接受；> 1 MB 时改用 diff 补丁）；
- 连续输入合并：同一任务 800 ms 内的文本编辑合并为一个快照；
- 撤销/重做后重新解析并恢复选中；
- 保存成功后 `cui_toast("已保存", .action="撤销")` 里点撤销 → 回滚并再次写盘。

---

## 8. 里程碑

| 阶段 | 内容 | 验收 | 估时 |
|---|---|---|---|
| **M0 骨架** | 打开/新建、行数组解析（符号可配）、4 列看板只读、Toggle Box 写回 | 手改文件后卡片变化；切换后方框字符正确 | 4 d |
| **M1 编辑** | 拖拽/排序、新建、重命名、删除、撤销 + Done/Cancelled/Started + Archive | 拖拽后 `git diff` 只有行移动；20 次随机拖拽 round-trip 等价 | 6 d |
| **M2 组织** | 标签/上下文/优先级/日期、筛选、搜索、命令面板、11 条命令 + 键位分派 | 5000 任务搜索 < 50 ms；无鼠标走查全流程通过 | 6 d |
| **M3 视图** | 列表、大纲、原文（跳行）、侧栏、Embedded（扫描+过滤+全部文件）、布局记忆 | 扫描 1 万文件 < 3 s；四个视图数据一致 | 6 d |
| **M4 时间与统计** | started/done 时间戳、状态栏计时、估时解析、统计视图、设置页 | `[est-total]` 等 token 与手算一致；重绑后重启仍生效 | 5 d |
| **M5 打磨** | 变更检测/冲突、自动保存、深浅色、空状态、错误提示 | 外部改文件 3 种场景行为正确 | 3 d |
| **M6 发布** | 三平台构建、图标、签名、README、截图 | `ctest` 全绿；二进制 < 2 MB | 2 d |

---

## 9. 测试策略

1. **解析 round-trip（最高优先级）**
   `parse → serialize` 与原文**逐字节相等**（覆盖 fixture 全集）；对 10 000 个随机生成的合法任务行做同样断言。
2. **行块搬移幂等性**
   随机 `move(from_col, from_idx, to_col, to_idx)` 序列后，解析出的模型与「在内存模型上直接搬移」的结果一致；再连续 `undo` 应回到原文。
3. **键位系统（表驱动）**
   - `"Ctrl+Shift+K"` 等写法 → `cui_key_combo` 的解析与回写（`cui_shortcut_label`）互逆；
   - 非法键名、未知命令 id 产生 warning 而不是崩溃；
   - 用户绑定覆盖内置绑定；同 `when` 下重复键被检测为冲突；
   - 分派优先级：输入焦点中不触发全局命令；`modal` 中只走录制器；`when` 不满足时不执行。
   用模拟按键事件跑表格用例，不依赖真实窗口。
4. **模糊测试**：随机字节喂解析器和 `keymap.json` 解析器，要求不崩溃、不越界（复用仓库 ASan/UBSan 配置）。
5. **截图回归**：复用本仓库 `tools/app_shots.c` + `tools/imgdiff.py`，对看板/列表/详情/设置页做浅色+深色基线图，容忍 1/255。
6. **性能预算**：5 000 任务、20 列，滚动 60 fps；首帧 < 150 ms；键位查表 O(k)（k = 绑定数，< 200）；自动保存不阻塞 UI。
7. **平台**：Windows（GL + 软件）、Linux X11、macOS 各跑一遍；HiDPI 150% 检查；macOS 上 `Ctrl` 键位应显示为 `Cmd`。
8. **符号矩阵**：上表每个符号 × Box/Done/Cancelled 槽位都能识别且 round-trip；TaskPaper 预设下 Toggle 写 `@done` 标签而不是符号；同一行多个状态并存时解析结果正确。
9. **估时与统计**：`@est(3 hours)` / `@est(2h30m)` / `@2h30m` / `@2小时30分` 解析结果一致；`[est]` `[est-total]` `[est-finished]` `[est-finished-percentage]` 四个 token 与手算一致（含 0 与四舍五入边界）。

---

## 10. 打包发布

- 单文件分发：`cui.c` + `cui.h` 直接编进来，无需安装依赖；
- Windows：MSVC/MinGW 静态链接，`cui_app_target` 隐藏控制台；可选 `CUI_D3D12=ON`；
- macOS：`.app` bundle（`MACOSX_BUNDLE`），拖放文件夹到 Dock 也能开；
- Linux：静态二进制 + `.desktop` 文件；
- 版本检查：读取 `CUI_VERSION`，避免与库不兼容。

---

## 11. 风险与对策

| 风险 | 影响 | 对策 |
|---|---|---|
| **输入法**：CUI 只在系统窗口里组合，候选框不内联绘制 | 中文输入体验略差（字符提交后才显示） | 实测验收；标题编辑接受现状，长文本建议用 `cui_code_editor`；文档中说明 |
| **CJK 字体**：需显式加回退字体 | 中文显示方框 | 启动时 `cui_font_add_fallback` 加载系统中文字体（雅黑/思源/Noto） |
| **Markdown 解析歧义** | 误改用户文本 | 只做行级局部替换；未知行永不重写；round-trip 测试兜底 |
| **大文件** | 首帧卡顿 | 8 MB 上限 + 列表虚拟化 + 超限提示；看板仅渲染可见列 |
| **看板非虚拟化** | 5 000 卡片时帧率下降 | MVP 限制看板单列 300 张，超出提示用列表视图；v2 自绘虚拟看板 |
| **外部修改冲突** | 数据丢失 | 原子保存 + mtime/size 检测 + 三选一对话框 + 写前备份 `.bak` |
| **无屏幕阅读器** | 无障碍不达标 | 明确不在目标内；如需要，改用 Qt 版本 |
| **快捷键与组件冲突**（Space 提起卡片、方向键移动、Tab 遍历） | 误操作或双向触发 | 默认键位避开组件占用键；统一用 `!cui_wants_keyboard(ui)` 门控；`when` 里禁止拖动期间的方向键绑定；冲突检测在启动时跑一遍 |
| **键位文件被改坏** | 应用打不开或没快捷键 | 解析失败时回退内置默认 + 状态栏警告；原文件另存 `.bak`，不覆盖 |
| **和弦状态机吞键** | 第一段按下后普通输入被延迟 | pending 只对「以修饰键开头的组合」生效，纯字母键不走和弦 |
| **符号歧义**：`-` 既是列表符又可能是 Box，`x` 可能出现在正文 | 状态误判 | 只在行首的固定位置匹配；`x`/`X` 默认不启用为 Cancelled；启动时校验符号集冲突并告警 |
| **时间戳写进 Markdown** | 用户不喜欢「机器字段」 | 全部写成 `@started(...)` 这类可读标签，可在 `config.json` 关闭；关闭后只在内存与状态栏计时 |
| **macOS 的 Alt/Option 组合** | Option+D 会输入特殊字符 | 只在无文本焦点时匹配；M2 实测，必要时改用 `Ctrl+Alt+D` 作为第二默认绑定 |

---

## 12. Embedded 视图与统计（核心功能）

Todo+ 的 `Todo: Open Embedded` 加上三条 `Embedded View` 命令，说明这不是可选项，而是与看板并列的一等视图。

### 12.1 注释扫描

- **工作区根**：打开 `todo.md` 时向上找 `.git`，找不到就用文件所在目录；用户可在设置里改；
- **遍历**：`FindFirstFile` / `nftw`，按 `embedded.excludeDirs` 跳过 `.git`、`node_modules`、`build`、`dist`；
- **只扫文本**：按 `embedded.include` 扩展名白名单；单文件上限 2 MB，前 512 字节含 NUL 判定为二进制并跳过；
- **匹配**：手写行匹配器（不引入 regex 库），识别 `TODO:` `FIXME:` `HACK:` `NOTE:`（可配），顺带抓 `#tag` / `@ctx`；
- **线程**：后台线程扫描，主线程只合并结果；按 `(path, mtime, size)` 缓存，未变文件不重读；
- **模型**：结果复用 `todo_item`，额外存 `file` / `line` / `col`，`src_first_line` 直接用于跳转；
- **展示**：`cui_tree_table`，两种分组（按文件 / 按标记），顶部过滤框 + `cui_chip` 快捷过滤；
- **三条命令的落地**：
  - `embedded.filter` → `cui_focus_id` 把焦点送进过滤框；
  - `embedded.clearFilter` → 清空条件并重扫（走缓存，不重读磁盘）；
  - `embedded.toggleAllFiles` → 当前文件 ↔ 整个工作区；
- **点击结果** → 切到原文视图并 `cui_code_editor_goto` 到对应行；扫描结果是**只读**的，不在结果里直接改源码（v2 再做「跳回外部编辑器」集成）。

### 12.2 统计（时间与估时）

- **对象**：整个 `todo.md`、按项目（一级标题区块）、按标签、按状态；
- **指标**：open / done / cancelled / started 数量，估时总和、已完成估时、完成率、实际耗时；
- **估时语法**：`@est(3 hours)`、`@est(2h30m)`、`@2h30m`，单位 `d/h/m/w`，容忍空格与中文「小时/分钟」；
- **实际耗时**：`@started(...)` 到 `@done(...)` / `@cancelled(...)` 的差值；仍在计时的按 `cui_time(ui)` 实时累加；
- **统计 token**：`[est]` `[est-total]` `[est-finished]` `[est-finished-percentage]` 对应统计表的四列，v1 先做表格，v2 允许写进自定义报告模板；
- **状态栏计时**：列出所有 started 任务中最近启动的一个，显示 `⏱ 实现拖拽 00:23:14`；多个同时计时时显示 `⏱ 2 个进行中 · 最早 00:23:14`。

---

## 13. 需要你拍板的五件事

1. **默认符号集**：Markdown 风（`- [ ]` / `- [x]`）、Todo+ 图形符（`☐` / `☑` / `✘`），还是 TaskPaper（全 `-` + `@done`）？三者都支持，只定默认值。
2. **列归属**：章节模式（默认，推荐）还是标签模式？
3. **工作区**：只管理一个 `todo.md`，还是以目录为工作区（Embedded 的「全部文件」需要一个根目录）？
4. **归档落点**：`## Archive` 同文件，还是单独的 `archive.md`？
5. **键位范围**：只做「内置默认 + JSON 覆盖」（推荐，M4 完成），还是 M2 就要设置页可视化重绑？是否需要 `Ctrl+K` 和弦？

其余按文档默认值走（章节模式、同文件 Archive、`☐/☑/✘` 符号、`##` 章节列）。

确认后按 M0 起骨架：`main.c` + `todo_md.c` 解析器 + 看板只读渲染，先拿一个真实 `todo.md` 跑通。
