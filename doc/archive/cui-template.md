# 附：CUI 最小开发模板

一个可以直接改成自己应用的最小工程：**gcc 编库、tcc 编上层做迭代、gcc 出发布版**（Linux）。

```
test/
├── build.sh        构建脚本（lib / dev / release / run / shot / check / clean）
├── src/main.c      应用源码：一个窗口 + 几个组件 + 无头截图模式
├── lib/            libcui.a 放这里，由 ./build.sh lib 生成（不入库）
├── build/obj/      lib 编译的中间产物（不入库）
└── bin/            可执行文件（不入库）
```

## 快速开始

```bash
./build.sh lib        # 用 gcc 编 CUI 源码 → lib/libcui.a（首次约 5 秒，并行）
./build.sh dev        # tcc 编 src/main.c → bin/app_dev（约 0.06 秒）
./build.sh run        # 打开窗口
```

改完 `src/main.c` 只要再跑一次 `./build.sh dev`，基本上是"按回车就看到窗口"。

发布：

```bash
./build.sh release    # gcc -O2 -Wall -Wextra → bin/app
```

## 为什么是这套组合

| 阶段 | 库 | 上层 | 增量构建 | 运行时 |
|---|---|---|---|---|
| dev | gcc `-O3 -fno-lto` | **tcc** | ~60 ms | 与 release 相同（热点在库里） |
| release | 同上 | gcc `-O2` | ~200 ms | 基准 |

实测两者渲染结果**逐像素一致**（`./build.sh check` 会自己比一遍）。原因：帧时间几乎全花在
库里的软件光栅化上，上层页面代码只占几个百分点，所以用 tcc 编它不影响运行性能。

## 三条硬约束

1. **库不能带 LTO**。tcc 的链接器不认 `.gnu.lto_*`，遇到不是报错而是**直接卡死**。
   `build.sh lib` 强制 `-fno-lto`，并在打包后检查 LTO 段数，不为 0 就报错退出。
2. **tcc 只有 Linux x86-64**。Windows 的开发循环用 mingw-gcc，macOS 用 clang；
   发版本来就该用各自平台的原生编译器。
3. **中文要自己挂字体**。CUI 内置字体只覆盖 Latin / Latin-1 / Latin Extended-A，
   中文不会报错、也不会显示成豆腐块，而是**直接空白**。`src/main.c` 里的 `load_cjk_font()`
   会按平台常见路径找一份中文字体并挂成回退字体；找不到时界面自动降级为英文（`TXT()` 宏）。

## 无头验证（CI / 没有显示器）

```bash
Xvfb :99 -screen 0 1280x800x24 +extension GLX &
DISPLAY=:99 ./build.sh shot out.png     # 渲染一帧存 PNG，进程自己退出
DISPLAY=:99 ./build.sh check            # dev 与 release 各渲一张并逐像素比对
```

截图模式用 `hidden + continuous + no_vsync` 创建窗口。**别省 `continuous`**：隐藏窗口收不到任何
事件，而 `cui_app_frame()` 在"无需重绘"时会无限等待事件，不设它进程会挂死不退出。

## 改成自己的应用

`src/main.c` 里只需要关心 `frame_ui()`：

```c
static void frame_ui(cui_ctx *ui, app_state *s, cui_app *app) {
    cui_column(ui, .pad = 28, .gap = 14, .width = CUI_FILL) {
        /* 你的界面：CUI 是即时模式，每帧把界面描述一遍，
           控件自己保存焦点 / 滚动 / 动画状态 */
    }
}
```

状态放在 `app_state` 里，在 `main()` 里持有一份，跨帧存在。需要新组件时查
`CUI-master/docs/components*.md`，或直接看 `CUI-master/examples/`。

## 环境变量

| 变量 | 默认 | 说明 |
|---|---|---|
| `CUI_SOURCE` | 自动找 `../CUI-master`、`../../CUI-master` | CUI 源码目录（只有 `lib` 需要） |
| `CUI_INCLUDE` | `$CUI_SOURCE/include` | 头文件目录 |
| `CUI_LIB` | `lib/libcui.a` | 静态库路径 |
| `CC_RELEASE` | `gcc` | 发布与 `lib` 用的编译器 |
| `CC_DEV` | `tcc`（没有则退回 `$CC_RELEASE -O0`） | 迭代用的编译器 |

## 其它

- **Android**：`android/` 是一个没有 Java 代码、没有资源的最小 NativeActivity 工程，
  `./build.sh so` 只编 `.so`（只需 NDK），`./build.sh apk/install` 出 APK 并装到手机。
  体积与前置条件见 [`android/README.md`](../android/README.md)。
- `./build.sh clean` 删掉 `bin/`、`build/`、`lib/libcui.a`。
- 链接只需要 `-lcui -lX11 -ldl -lm -lpthread`：OpenGL 是运行时 `dlopen` 的，所以不用 `-lGL`；
  没有 GPU 时 CUI 自动回落到自带软件渲染器。
- 环境变量 `CUI_SCALE=1.5` 可强制缩放，`CUI_RENDERER=software` 可强制软件渲染。
