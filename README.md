# Todo+ 便签（Windows）

Win11 便签风格的桌面便签：一列便签，点开是独立窗口；数据就是普通 Markdown 文件，边写边自动保存。

```powershell
.\build-win.ps1 lib        # 第一次：用 gcc 编译内嵌的 CUI → lib/libcui.a
.\build-win.ps1 dev        # 迭代 → bin/app_dev.exe
.\build-win.ps1 release    # 发布 → bin/app.exe
.\build-win.ps1 test       # 文件层回归测试
```

便签存在 `bin\notes\`（一便签一个 `.md`），删除的进 `bin\trash\`。
CUI 已内嵌在 `third_party\cui\`，构建不需要工程目录外的任何东西。

## 目录

```
todo/
├─ build-win.ps1        Windows 构建（lib / dev / release / test / shot / clean）
├─ build.sh             Linux / WSL 构建（gcc 编库，tcc 编上层）
├─ src/                 应用源码
│  ├─ main.c            窗口、启动、单实例
│  ├─ ui.c              列表与便签界面
│  ├─ store.c           便签文件读写（Markdown + front matter）
│  ├─ image.c           粘贴图片落盘
│  ├─ window.c          窗口位置/大小记忆（state\windows）
│  ├─ app.h             共享类型与内部接口
│  └─ app.rc app.ico    图标资源（由 scripts/make-icon.ps1 生成）
├─ tests/test_store.c   文件层回归测试
├─ scripts/             辅助脚本
│  ├─ make-icon.ps1     生成 src/app.ico
│  ├─ shot-menu.ps1     真实鼠标点「…」后截图
│  ├─ shot-demo.sh      Linux：Xvfb 里渲染演示截图
│  ├─ test-keys.ps1     Markdown 快捷键回读验证
│  ├─ verify.ps1        逐项功能验证（真实窗口 + 真实输入）
│  ├─ hammer.ps1        反复交互压测，抓崩溃
│  └─ window.ps1        找窗口 / 移动 / 置顶（被上面几个脚本引用）
├─ third_party/cui/     内嵌的 CUI 库（版本与本地补丁见 VENDOR.md）
├─ doc/                 功能清单、构建说明
│  └─ archive/          早期设计与任务拆分（仅存档）
├─ lib/                 libcui.a 输出（不入库）
├─ build/               编译中间产物（不入库）
└─ bin/                 可执行文件 + 便签数据（不入库）
```

## 文档

| 文件 | 内容 |
|---|---|
| [`doc/features.md`](doc/features.md) | **功能清单 + 需求池**（需求主档，增删改先改这里） |
| [`doc/architecture.md`](doc/architecture.md) | **代码架构**：分层、进程模型、状态与数据模型、关键数据流、可演进切口 |
| [`doc/build.md`](doc/build.md) | 构建、验证脚本、数据目录、对 CUI 的本地修改 |
| [`doc/shortcuts.md`](doc/shortcuts.md) | **快捷键可发现性设计稿**（`F1` 面板 / 底栏入口，未实现） |
| [`third_party/cui/VENDOR.md`](third_party/cui/VENDOR.md) | 内嵌 CUI 的版本、保留范围、本地补丁、升级步骤 |
| [`doc/archive/`](doc/archive/) | 初版设计（Todo+ 能力对齐）、v2 设计、任务拆分、CUI 最小模板说明 |
