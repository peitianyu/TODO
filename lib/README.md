# lib/

`.\build-win.ps1 lib`（Linux 上是 `./build.sh lib`）把内嵌的 CUI 编成 `libcui.a` 放在这里
（约 3.4 MB），`dev` / `release` 都链接它。源码在 `../third_party/cui/`。

这个文件不入库（见 `../.gitignore`）：库由源码生成，保证用的是自己平台的编译器，
并且带 `-fno-lto`（tcc 链接 LTO 库会卡死）。

> Windows 与 Linux 编出的 `.a` 不通用，换平台先 `clean` 再 `lib`。
