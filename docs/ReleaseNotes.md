# 7-Zip 26.06 + FreeArc (.arc) — Windows x64

基于 **7-Zip 26.06** 源码，增加 FreeArc `.arc` 格式的压缩、解压与更新，命令行与中文图形界面均可使用。

## 功能

- 读取 / 写入 / 更新 `.arc`；支持 SFX 自解压包、POSIX 权限、符号链接、中文文件名
- FreeArc 编解码器与过滤器：`lzma`、`ppmd`、`grzip`、`tornado`、`tta`、`mm`、`4x4`；`rep`、`dict`、`lzp`、`delta`、`exe`(BCJ)
- 压缩率与 `freearc -m5 / -m9` 持平（octans 测试：252,045 / 252,333 字节）
- 流式 64 位读写，无 2 GB 限制（已实测 2.4 GB 单块归档）
- 加密：`-p`（数据）与 `-hp`（头部）的创建与解密；AES-128/192/256、Blowfish、Serpent、Twofish（CTR）
- 中文界面（7zFM + 7zG），支持 `.arc` 文件关联

## 文件

| 文件 | 说明 |
|---|---|
| `7zFM.exe` | 文件管理器（中文界面） |
| `7zG.exe` | 压缩/解压 GUI 模块（由 7zFM 调用） |
| `7z.dll` | 格式/编解码库（含 ARC） |
| `7zz.exe` | 命令行版（额外支持 `.arc`） |
| `7-zip.chm` | 中文帮助 |
| `zh-cn.txt` | 简体中文语言文件（放到 `Lang\` 目录） |
| `arcinfo.exe` | ARC 结构查看工具（可选） |

## 用法

```powershell
7zz a out.arc data -mx=5              # 创建
7zz a out.arc data -pPASSWORD         # 数据加密
7zz a out.arc data -pPASSWORD -mhp=on # 数据 + 文件名加密
7zz t out.arc -pPASSWORD              # 测试（解密）
7zz x out.arc -oout -pPASSWORD        # 解压（解密）
```

GUI：运行 `7zFM.exe` → 工具 → 选项 → 系统 → 勾选 `arc` 即可关联 `.arc`。

## 来源与许可证

- 7-Zip：<https://github.com/ip7z/7zip>（LGPL + unRAR license restriction）
- FreeArc 压缩库：<https://github.com/seb3773/freearc-c>（GPLv2）
- 简体中文语言/帮助：7-Zip 官方中文包（参考 <https://github.com/sparanoid/7z>）
- 本项目整体按 **GPLv2** 分发，完整源码与构建脚本见仓库：
  <https://github.com/weakestan/7zip-FreeArc>

## 构建

由本仓库源码使用 `build.ps1`（MinGW-w64 gcc）构建：

```powershell
.\build.ps1
```

## 验证

- `7zz t`、`7zz x` 与 freearc-c `unarc t` 双向通过
- 回归测试 `tests/run_tests.ps1`：75 项全部通过
