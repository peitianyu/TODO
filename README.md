<div align="center">

# Todo+ 便签

**一列便签，点开就是一张纸。数据是你自己的 Markdown 文件。**

Win11 便签的正经替代：卡片墙 + 独立便签窗口 + 桌面贴纸 + 托盘常驻。
单文件 exe，没有账号、没有云、没有数据库。

**[下载 Windows 版](https://github.com/peitianyu/TODO/releases/latest)** · 2 MB 单文件，解压即用

<img src="doc/screenshots/list.png" width="430" alt="便签列表：搜索、分类/逾期/今日/#标签 筛选、卡片上的待办数">

</div>

## 为什么值得换

|  |  |
|---|---|
| **数据就是文件** | 一条便签一个 `.md`，颜色 / 置顶 / 贴纸写在 front matter 里。任何编辑器能打开，同步盘、Git、`grep` 都能用 |
| **待办写在正文里** | `☐` `☑` `✘` 三个符号就是待办状态，不用新建条目、不用切页面，`Ctrl+Enter` 就地打勾 |
| **超时自己变红** | 行尾写 `@started(…)` `@est(30m)`，超过预计时间后**这一行在正文里整行标红**，不用盯列表 |
| **贴纸挂桌面** | 任意便签一键切成贴纸：无标题栏、不抢焦点、总在最上层，就是一张真的便利贴 |
| **随手唤起来** | 常驻托盘，`Ctrl+Alt+N` 在任意程序里唤起列表；关掉只是收进托盘 |
| **分享是一张图** | `…` → 复制为图片：无标题栏渲染一帧写进剪贴板，直接粘到微信 / Slack |
| **图片能放大看** | 点便签里的图片另开一个窗口：滚轮缩放、拖动平移、`R` 转 90°、`📍` 钉住总在最上层 |
| **自己会更新** | `…` →「检查更新」查 GitHub release，有新版本直接下载替换自己（走系统代理） |
| **一个 exe** | 内嵌 CUI 渲染库，无 Electron、无运行时、无安装包，双击就跑 |

## 看一眼

<table>
<tr>
<td width="62%"><img src="doc/screenshots/note.png" alt="便签窗口"><br>
<sub><b>便签</b>：首行即标题，任务 / 列表 / 引用 / 行内样式直接写、直接显示；倒数第二行是超时任务，整行标红</sub></td>
<td width="38%"><img src="doc/screenshots/sticker.png" alt="桌面贴纸"><br>
<sub><b>贴纸</b>：无标题栏、不抢焦点、总在最上层，约 92% 不透明</sub></td>
</tr>
</table>

<img src="doc/screenshots/help.png" width="520" alt="快捷键面板">

<sub><b>快捷键面板</b>：底栏一个 <code>?</code> 按钮或 <code>F1</code> 打开，只列当前场景用得上的键，键帽就是文档里那些组合。</sub>

**界面上还藏着这些**

- 卡片悬停才浮出删除按钮，平时不吵
- 按住卡片上下拖就能重排，松手就落盘（顺序写在 md 的 `order:` 里）
- 删错了：底栏 5 秒内点「撤销」
- 右键卡片 → 分类 / 归档到分类 / 置顶
- 键盘 `↑` `↓` 选、`Enter` 开、`Del` 删
- `Alt+O` 一键透明/不透明，`…` 菜单里的滑条可拖到任意浓度，想看清下面的窗口就调淡
- 窗口位置和大小记在 `state\windows\`，下次回到原处
- 点便签里的图片 → 独立窗口看图（滚轮缩放、拖动、双击 100%/适应、`R`/`Shift+R` 转 90°、`📍` 钉住）
- 不带参数启动会接着上次的窗口：上次在便签里就开那条便签，不再每次都开列表
- 贴纸不抢焦点，写代码时挂在旁边不打断输入

## 便签里能写什么

| 语法 | 效果 |
|---|---|
| 第一行 | 标题，1.7 倍字号加粗 |
| `☐ 任务` / `- [ ]` | 未完成；`Ctrl+Enter` 打勾，打在标题行则**新建**一条任务 |
| `☑` / `✘` | 已完成 / 已取消（红叉） |
| `**粗**` `*斜*` `<u>下划线</u>` `~~删除~~` `` `代码` `` | 行内样式，输入即渲染 |
| `# 标题` `- 列表` `1. 列表` `> 引用` | 块级样式 |
| `@due(2026-12-05)` | 到期日，列表顶部出现「今日 / 逾期」筛选 chip |
| `@est(30m)` `@started(…)` | 预计耗时与计时，超时整行标红；完成时记 `@took(1h30m)` |
| `#工作` `#生活` | 标签，列表顶部变成筛选 chip |
| 图片 | `Ctrl+V` 粘贴位图 → 存 `notes/assets/` → 正文内联；点图片开独立窗口（缩放、旋转、钉住） |
| 更新 | `…` 菜单或列表右下角 ⤓ → 检查 GitHub release，有新版本直接下载替换自己 |
| Markdown 标记 | 只在光标那一行淡显，其余行收起，写作时不碍眼 |

## 快捷键

底栏右下角 `?` 或 `F1` 打开完整面板，下面是最常用的：

| 键 | 作用 | 键 | 作用 |
|---|---|---|---|
| `Ctrl+N` | 新建便签 | `Ctrl+Enter` | 打勾 / 新建任务 |
| `Ctrl+F` | 搜索 | `Alt+D` | 完成 ⇄ 未完成 |
| `↑` `↓` | 选择便签 | `Alt+C` | 取消 ⇄ 恢复 |
| `Enter` | 打开 | `Alt+S` | 开始 / 停止计时 |
| `Del` | 删除 | `Alt+E` | 预计耗时 15m→2h→删除 |
| `Esc` | 清空搜索 / 筛选 | `Alt+Shift+A` | 归档已完成 |
| `Ctrl+Alt+N` | 任意程序里唤起列表 | `Ctrl+B/I/U` | 粗体 / 斜体 / 下划线 |
| `F1` | 快捷键面板 | `Ctrl+V` | 粘贴图片 |

## 数据长什么样

`notes\20261205-083000.md`：

```markdown
---
color: yellow
category: 工作
order: 3
pinned: true
---
本周工作
☐ 写周会材料 #工作 @due(2026-12-05)
☑ 评审接口文档 @took(40m)
☐ 修导出乱码 @started(2026-12-05T07:00:00) @est(30m)
> 周五前给结论
```

- 便签：`bin\notes\`（一便签一个 `.md`）
- 归档：`bin\notes\archive\<分类>\`
- 回收站：`bin\trash\`（可还原、可彻底删除）
- 图片：`bin\notes\assets\`
- 窗口位置：`bin\state\windows\`
- 图片窗口的钉住 / 上次检查更新的时间：`bin\state\image.ini`、`bin\state\update.txt`
- 换数据目录：设环境变量 `TODOPLUS_DIR`

## 构建

需要 gcc（MSYS2 / mingw-w64）。CUI 已内嵌在 `third_party\cui\`，构建不依赖工程目录外的任何东西。

```powershell
.\build-win.ps1 lib        # 第一次：编译内嵌的 CUI → lib\libcui.a
.\build-win.ps1 dev        # 迭代 → bin\app_dev.exe
.\build-win.ps1 release    # 发布 → bin\app.exe
.\build-win.ps1 test       # 文件层回归测试
```

Linux / WSL 用 `./build.sh lib|dev|release|test`。

## 更新日志

- **1.6.0**：列表支持手动拖拽排序 —— 按住卡片上下拖，卡片实时让位，松手把新顺序写进每条便签的
  `order:`（置顶组始终在最前，同组内重排）
- **1.5.0**：Enter 自动续写列表 —— 有序列表编号自动 +1（`9.` → `10.`），无序列表 / 任务列表
  （`- `、`- [ ] `、`☐ `）自动补标记；空列表项上回车结束列表
- **1.4.0**：点图片开独立窗口（缩放 / 旋转 90° / 钉住）、`…` →「检查更新」查 GitHub release 并一键替换、
  中文目录下内联图片不再显示「图片丢失」
- **1.3.0**：便签分类（front matter `category:`）、列表分类 chips、右键归档到分类

## 文档

| 文件 | 内容 |
|---|---|
| [`doc/features.md`](doc/features.md) | 功能清单 + 需求池（需求主档，增删改先改这里） |
| [`doc/architecture.md`](doc/architecture.md) | 代码架构：分层、进程模型、状态与数据模型、关键数据流、可演进切口 |
| [`doc/shortcuts.md`](doc/shortcuts.md) | 快捷键面板的设计与实测记录 |
| [`doc/build.md`](doc/build.md) | 构建、验证脚本、数据目录、对 CUI 的本地修改 |
| [`third_party/cui/VENDOR.md`](third_party/cui/VENDOR.md) | 内嵌 CUI 的版本、保留范围、本地补丁、升级步骤 |
| [`doc/archive/`](doc/archive/) | 初版设计（Todo+ 能力对齐）、v2 设计、任务拆分、CUI 最小模板说明 |
