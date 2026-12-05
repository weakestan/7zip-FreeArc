# 来源与许可证说明（NOTICE）

本项目 **7-Zip + FreeArc (.arc) 支持** 基于以下开源项目修改与组合而成。
分发时请同时遵守下列许可证；本项目整体的分发按 **GNU GPL v2** 授权。

## 1. 7-Zip（上游基础）

- 上游仓库：<https://github.com/ip7z/7zip>
- 本项目基于：**7-Zip 26.06** 源码
- 版权：Copyright (C) 1999-2026 Igor Pavlov
- 许可证：GNU LGPL；其中 `CPP/7zip/Compress/Rar*` 等文件附带
  **unRAR license restriction**
- 许可证全文：`7zip/DOC/License.txt`

## 2. FreeArc 压缩库（随源码附带，vendored）

- 上游仓库：<https://github.com/seb3773/freearc-c>
  （FreeArc 0.67 的 C/C++ 参考实现）
- 本仓库位置：`7zip/CPP/7zip/Compress/FreeArc/freearc/`
- 许可证：**GNU GPL v2**
- 许可证全文：`7zip/CPP/7zip/Compress/FreeArc/LICENSE-GPLv2.txt`
- 说明：编码/解码器（lzma、rep、delta、exe、ppmd、grzip、tor、tta、mm、4x4、
  AES/Blowfish/Serpent/Twofish 等）来自 freearc-c，未做算法修改；
  仅通过 `FaRename.h` 重命名了与 7-Zip 冲突的 LZMA/线程符号。

## 3. 简体中文语言文件与帮助文件

- `resources/Lang/zh-cn.txt`：7-Zip 官方简体中文语言包（7-Zip 许可）
- `resources/7-zip.chm`：7-Zip 官方简体中文帮助文件（7-Zip 许可）
- 汉化参考项目：<https://github.com/sparanoid/7z>

## 4. 本项目的修改

以下文件为本项目新增或修改，按 **GPL v2** 授权：

- `7zip/CPP/7zip/Archive/ArcHandler.cpp`：FreeArc `.arc` 归档处理器
  （读取、写入、更新、流式 64 位读写、加密解密）
- `7zip/CPP/7zip/Compress/FreeArc/FreeArcLib.{h,cpp}`：FreeArc 库的 C 桥接
- `7zip/CPP/7zip/Compress/FreeArc/fa_rename.h`：符号重命名
- `7zip/CPP/7zip/Compress/FreeArc/makefile.gcc`：FreeArc 库的 gcc 构建
- `7zip/CPP/7zip/Bundles/*/makefile.gcc`、`Arc_gcc.mak`：构建集成
- `7zip/CPP/7zip/UI/GUI/CompressDialog.cpp`、`UpdateGUI.cpp`：
  GUI 中的 ARC 格式与加密选项
- `7zip/CPP/7zip/UI/FileManager/*`：中文界面与帮助加载的少量修改
- `build.ps1`、`docs/ArcFormat.md`、`tests/`、`tools/`：构建/测试/文档

## 5. 为什么整体按 GPL v2 分发

7-Zip 主体使用 LGPL，但本项目链接了 **GPL v2** 的 FreeArc 压缩库。
链接后的可执行文件（`7zz.exe`、`7zFM.exe`、`7zG.exe`、`7z.dll`）整体按
**GPL v2** 分发，并随本仓库提供完整对应源码与构建脚本
（见 `build.ps1` 与 `docs/ArcFormat.md`）。

如果你不希望引入 GPL 代码，可以删除 `7zip/CPP/7zip/Compress/FreeArc`
目录以及 `ArcHandler.cpp` 中的 FreeArc 调用，恢复为纯 7-Zip（LGPL）许可。

## 6. 二进制的来源与许可

- `build/7-zip.dll`：**7-Zip 官方** shell 扩展（Windows 资源管理器右键菜单），
  取自 7-Zip 官方 7z2501-x64 安装包；许可 **GNU LGPL**（7-Zip 许可见
  `7zip/DOC/License.txt`）。本仓库仅分发该未修改的官方二进制，配合本仓库的
  `7z.dll` 使用，使 `.arc` 也能出现在右键菜单中。
- `build/arc.sfx`：本仓库 `tools/arcsfx/` 构建的 Arc 自解压 stub（GPL v2），
  内嵌 `unarc.exe`（freearc-c，GPL v2）与 `FreeArc.ico`（图标素材，随本项目按 GPL v2 分发）。
- `build/7z.sfx`、`build/7zCon.sfx`：7-Zip 官方 SFX 模块（LGPL），取自官方安装包。
- `build/faunarc.dll`：本仓库 FreeArc 解码库的 DLL 封装（GPL v2）。
- `tools/install_context_menu.ps1`、`tools/add_context_menu.reg`：本仓库右键菜单注册脚本（GPL v2）。