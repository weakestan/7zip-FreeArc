# 7-Zip + FreeArc (.arc) 支持（命令行 + 中文图形界面）

> **许可证**：GNU GPL v2（见 [LICENSE](LICENSE)）。
> 本源码基于 7-Zip 26.06（LGPL + unRAR restriction）与 freearc-c 的
> FreeArc 压缩库（GPLv2），来源与许可细节见 [NOTICE.md](NOTICE.md)。
> `7zz.exe`、`7zFM.exe`、`7zG.exe`、`7z.dll` 均由本仓库源码通过
> `build.ps1` 构建。

在 [7-Zip](https://github.com/ip7z/7zip)（26.06 源码）基础上，为 7-Zip 增加
**FreeArc `.arc` 归档格式**的压缩与解压能力，并与
[freearc-c](https://github.com/seb3773/freearc-c)（FreeArc 的 C/C++ 参考实现）
的格式完全互通。

同时构建了 7-Zip 的**图形界面**，并使用 7-Zip 官方简体中文语言包
（参考 [sparanoid/7z](https://github.com/sparanoid/7z) 的汉化项目）把界面
翻译为中文。文件管理器可以直接打开、解压、创建 `.arc` 归档。

## 最新更新（v26.06-arc2）

- **4x4 并行解压**：`SetCompressionThreads(CPU)`，945 MB 块从 5.6 s 降到 2.5 s；
- **4x4 并行压缩**：默认压缩链加入 `4x4:lzma`，压缩从 16.2 s 降到 11.5 s；
- **grzip 大块修复**：`grzip:8mb` 块一次读 4.27 MB，此前被截断到 4 MB 导致 29 个文件 Data Error（`p2m.arc` 现已通过）；
- **UTF-8 文件名**：归档内文件名按 UTF-8 写入，unarc/自解压可正确解出中文名；
- **MF_ASM 汇编内核**：匹配查找器（LZFind/LzFind25/tor_match/fa_cpu）接入；
- **Arc 自解压**：`arc.sfx`（stub + 内嵌 unarc），双击解压到 exe 目录，带 FreeArc 图标；
- **GUI**：Arc 格式启用“创建自解压程序”，SFX 模块按格式选 `arc.sfx`，`.arc` 使用 `FreeArc.ico`；
- **右键菜单**：`tools/install_context_menu.ps1`（PowerShell 注册表 API，中文不乱码）或官方 `7-zip.dll` + 本仓库 `7z.dll`。

## 组件

| 文件 | 说明 |
|---|---|
| `7zFM.exe` | **7-Zip 文件管理器**（中文界面），自带全部格式支持，可直接打开 `.arc` |
| `7zG.exe` | 压缩/解压进度与配置对话框模块，由 7zFM 调用 |
| `7z.dll` | 格式/编解码库（含 ARC），7zG 通过它工作 |
| `7zz.exe` | 命令行版（与官方 7zz 用法相同，额外支持 `.arc`） |
| `7-zip.chm` | 中文帮助文件（7-Zip 官方简体中文版） |
| `Lang\zh-cn.txt` | 简体中文界面语言文件 |
| `arc.sfx` / `FreeArc.ico` | Arc 自解压 stub（内嵌 unarc + 图标）与 `.arc` 文件图标 |
| `7-zip.dll` | 7-Zip 官方 shell 扩展（右键菜单，LGPL） |
| `faunarc.dll` | 可选：FreeArc 解码 DLL（供其它程序复用） |

```
7zFM.exe                          # 启动图形界面（中文）
7zFM.exe  archive.arc             # 直接用文件管理器打开 .arc
7zz l/t/x/a archive.arc ...       # 命令行
```

---

## 1. 特性

### 图形界面（中文）

* 7zFM 文件管理器：打开 `.arc`、浏览目录、解压、测试、删除成员、
  打开压缩对话框创建/更新归档。
* 菜单、对话框、提示、错误消息均通过 `Lang\zh-cn.txt` 显示为简体中文
  （7-Zip 官方简体中文翻译，含 24.05 更新）。
* 7zFM 通过 7zG.exe 执行压缩/解压，并显示中文进度窗口。
* 界面语言随系统语言（中文系统自动使用 `zh-cn.txt`），也可在
  “工具 → 选项 → 语言”中切换。
* **文件关联**：`工具 → 选项 → 系统` 的关联列表中包含 `.arc`，
  勾选后点“确定”会写入 `HKCU\Software\Classes\.arc`（`7-Zip.*`，
  打开命令为 `"…\7zFM.exe" "%1"`），双击 `.arc` 即可用 7zFM 打开。
  （Windows 10/11 若未立即生效，可在“默认应用”中确认一次。）

### 读取（解压）

* 完整解析 FreeArc 容器：HEADER / DATA / DIRECTORY / FOOTER 控制块、
  本地描述符、1–9 字节变长整数、CRC32 校验、目录块扩展标签
  （POSIX 权限、符号链接）、归档注释。
* 支持 **SFX 自解压包**：EXE 桩 + `.arc` 拼接的文件可以直接用 7zz/7zFM 打开。
* 支持 **solid 数据块**、单归档多数据块、多目录块、空文件、目录项、
  中文/UTF-8 文件名。
* 压缩方法（任意 `+` 方法链，如 `rep:512m+exe+delta+lzma:64mb:max:bt4:128`）
  由随源码附带的 **FreeArc 压缩库**（`freearc-c` 的压缩内核，完整编译）
  处理，FreeArc 的所有解压算法都可用：

  | 类型 | 方法 | 说明 |
  |---|---|---|
  | 熵编码 | `lzma`、`ppmd`、`grzip`、`tor`（Tornado）、`tta`、`4x4` | 全部支持 |
  | 预处理器 | `rep`、`dict`、`lzp`、`delta`、`exe`/`bcj`、`mm` | 全部支持 |
  | 加密 | `aes-128/192/256`、`blowfish`、`serpent`、`twofish`（CTR/CFB） | **支持解密**（`-p` / `-hp`） |

* 每个文件解压后自动校验归档中保存的 CRC32。

### 加密归档

支持 FreeArc 的两种加密方式，密码通过 7-Zip 标准的密码回调传入：

```powershell
# 解密
7zz t  secret.arc -pPASSWORD          # -p 加密的归档（只加密数据块）
7zz x  secret.arc -oout -pPASSWORD
7zz x  secure.arc -oout -pPASSWORD    # -hp 加密的归档（也加密文件名）

# 创建
7zz a  secret.arc data -pPASSWORD                    # 数据块加密（-p）
7zz a  secure.arc data -pPASSWORD -mhp=on            # 数据 + 头部加密，同一密码（-hp）
7zz a  secure2.arc data -pDataPass -mhp=HeaderPass   # 头部使用单独密码
7zz a  secret.arc data -pPASSWORD -menc=twofish-256/cfb   # 选择加密算法
```

* `-hp`（头部加密）的归档在打开阶段就需要密码，密码错误会提示
  “Wrong password / encrypted archive”。
* 密码错误时数据块会报告 CRC/Data Error。
* 加密算法支持 AES-128/192/256、Blowfish、Serpent、Twofish（CTR/CFB），
  默认 `aes-256/ctr`（可用 `-menc=` 指定），密钥派生为 FreeArc 的
  PBKDF2-HMAC 实现；每个数据块/控制块使用独立的随机 IV 与 salt。
* 写出的加密方法字符串与 freearc 完全一致（`base+cipher/ctr:n...:i...:s...:c...`，
  归档中不保存 `:k` 密钥），freearc-c 的 `unarc` 可直接用同一密码解压。
* 注意：7-Zip 只支持一个密码，`-hp` 与 `-p` 使用不同密码的归档无法用
  `7zz` 打开（freearc 的 `unarc` 也只接受单个 `-p`），建议用 `-mhp=on`。

**GUI 用法**：7zFM/7zG 的“添加”对话框中，格式选择 **Arc** 后：

* 在“密码”框输入密码即创建 `-p` 加密归档；
* 勾选“加密文件名”即创建头部加密归档（等价于 `-mhp=on` / `-mhe=on`）；
* “加密方式”下拉可选 **AES-256 / AES-128 / Blowfish / Serpent / Twofish**
  （CTR 模式，等价于 `-menc=`）；
* “固实压缩”下拉对应 `-ms`（solid 块大小）。

### 写入（压缩）

* 创建、更新、删除归档（命令行 `a`/`d`，GUI 的“添加/删除”按钮）。
* 默认按 solid 块（512 MB）分组，使用随源码附带的 **FreeArc 编码库**
  （与 `arc.exe` 相同的编码器实现），写出与 FreeArc 一致的
  `rep + exe + delta + lzma` 方法链，因此压缩率与 `arc.exe -mX` 基本持平。
  solid 块大小可用 `-ms=<size>`（如 `-ms=2g`）、`-ms=off`（每文件一块）、
  `-ms=on`（整个归档一块）控制。
* 压缩级别 `-mx=0..9` 对应的方法链：

  | 级别 | 写入的方法字符串 |
  |---|---|
  | 0 | `storing`（不压缩） |
  | 1–2 | `rep:32m+exe+delta+lzma:16mb:fast:ht4:32` |
  | 3–4 | `rep:64m+exe+delta+lzma:32mb:normal:bt4:64` |
  | 5–6 | `rep:96m+exe+delta+lzma:64mb:normal:bt4:64` |
  | 7–8 | `rep:128m+exe+delta+lzma:64mb:max:bt4:128` |
  | 9 | `rep:128m+exe+delta+lzma:64mb:max:bt4:256` |

* 也可用 `-m` 指定任意方法链，例如：

  ```
  7zz a out.arc data -m0="ppmd:8:64m"
  7zz a out.arc data -m0="rep:64m+exe+delta+lzma:32mb:max:bt4:128"
  ```

  编码库为完整编译（含 rep/dict/lzp/delta/exe/ppmd/grzip/tor/tta/mm 的编码器），
  但默认链只使用 `rep+exe+delta+lzma`。

---

## 2. 兼容性验证

`tests/reference` 中是从 freearc-c 仓库带来的 26 个参考归档（覆盖各压缩方法、
加密、各压缩级别），实测结果：

| 归档 | 数据块方法 | `7zz t` |
|---|---|---|
| `lzma.arc` | `lzma:497kb:normal:32` | 通过 |
| `m5`…`m9`、`m6x`、`m9x`、`mx` | `rep:…+exe+delta+lzma:…` | 通过 |
| `m1.arc` | `rep:497kb:256+tor:4:497kb` | 通过 |
| `rep.arc`、`dict.arc`、`lzp.arc`、`delta.arc`、`bcj.arc` | 过滤器链 | 通过 |
| `ppmd.arc`、`grzip.arc`、`tor.arc` | `ppmd` / `grzip` / `tor` | 通过 |
| `mm.arc`、`tta.arc` | `mm` / `tta` + 过滤器链 | 通过 |
| `aes128`、`aes256`、`blowfish`、`serpent`、`twofish`、`crypto_p` | 数据块加密 | 可列出；解压提示“加密块需要密码” |
| `crypto_hp.arc` | 头部加密 | 提示“加密归档，需要密码” |

双向验证：

* 用 `7zz` 创建归档（含目录、空文件、中文名、64 MB 以上数据、`-mx=0/1/5/9`），
  freearc-c 的 `unarc.exe t` 全部 `All OK`，`unarc.exe` 可正常解压。
* 用 freearc-c 的 `arc.exe` 创建归档、或直接把 `arc.sfx` 桩与 `.arc` 拼接，
  `7zz` 均能正确列出、测试、解压（内容逐字节一致）。
* GUI：7zFM 打开 `.arc` 能列出内容；7zG 用 `7z.dll` 对 FreeArc 参考归档
  （`rep+exe+delta+lzma` 链）解压成功。
* 自动化回归测试 `tests/run_tests.ps1` 共 **60 项全部通过**（参考归档、
  往返、级别、更新/删除、SFX、GUI 组件、7zG 往返与中文菜单）。
* 大块与加密：用 `7zz` 创建 **2.4 GB 单块**归档（`-ms=3g`），`7zz t` 与
  freearc-c `unarc t` 均通过（证明没有 2 GB 限制）；用 `arc.exe -p/-hp`
  创建的加密归档可用 `7zz -pPASSWORD` 列出、测试、解压，内容逐字节一致。

**压缩率实测**（`octans` 子目录：两个 exe + 一个 txt，593,811 字节）：

| 工具 | 方法 | 归档大小 |
|---|---|---|
| freearc `arc.exe -m5` | `rep+delta+lzma:96mb` 等 | 255,293 |
| **本工具 `7zz -mx=5`** | `rep:96m+exe+delta+lzma:64mb:normal:bt4:64` | **252,045** |
| freearc `arc.exe -m9` | `rep+lzma:254m:max` 等 | 252,161 |
| **本工具 `7zz -mx=9`** | `rep:128m+exe+delta+lzma:64mb:max:bt4:256` | **252,333** |
| （旧版纯 LZMA 实现，`-mx=5`） | `lzma:16mb:normal:bt4:64` | 304,817 |

—— 与 freearc 官方压缩率基本持平（`-m5` 甚至更小），比旧的纯 LZMA 写入
方式小约 17%。

### 与 freearc 的功能对照

| 功能 | freearc-c（`arc` / `unarc`） | 本实现（7-Zip + ARC） |
|---|---|---|
| 解压 `.arc` | ✓ | ✓（`7zz x` / 7zFM） |
| 列表 / 完整性测试 | ✓ | ✓（`l` / `t`，逐文件 CRC32） |
| 创建 `.arc` | ✓ | ✓（`7zz a`） |
| 向已有归档追加 / 删除成员 | ✓（`a`/`d`/`u`，原地或重建） | ✓（`a`/`d`，重建归档） |
| 压缩级别 | ✓（`-m0`…`-m9`、`-mx`） | ✓（`-mx=0..9` 映射到方法链） |
| 自定义压缩方法链 | ✓ | ✓（`-m0="rep:...+lzma:..."`） |
| 编码器 lzma / ppmd / grzip / tornado / tta / mm / 4x4 | ✓ | ✓（FreeArc 编码库，可写入任意链） |
| 过滤器 rep / dict / lzp / delta / exe(BCJ) | ✓ | ✓ |
| solid 块控制 | ✓（`-s`、`-s-`、`-s<size>`） | ✓（`-ms=<size>/off/on`） |
| 数据加密创建 | ✓（`-p`） | ✓（`-p`） |
| 头部加密创建 | ✓（`-hp`） | ✓（`-mhp=on` / `-mhp=PASS`） |
| 加密算法选择 | ✓ | ✓（`-menc=aes-128/ctr` 等） |
| 加密归档解压 | ✓ | ✓（`-p`，含头部加密） |
| SFX 自解压包解压 | ✓ | ✓（自动识别 EXE 偏移） |
| **SFX 创建** | ✓（`-sfx`） | ✗（可用 freearc 生成 SFX 桩后拼接，本工具可解压） |
| **多卷归档** | ✓（`-v`） | ✗ |
| **恢复记录（recovery）** | ✓（`-rr`） | ✗ |
| **归档注释写入** | ✓（`-z`） | ✗（可读取并显示已有注释） |
| 文件权限 / 符号链接 / 目录项 | ✓ | ✓ |
| 中文 / UTF-8 文件名 | ✓ | ✓ |
| 大文件 / >2 GB 单块 | ✓ | ✓（流式读写，实测 2.4 GB 单块） |
| 外部压缩 DLL（arc.ini） | ✓ | ✗ |
| 图形界面 | ✗（仅命令行） | ✓（7zFM + 7zG，中文界面） |
| 命令行格式 | `arc` / `unarc` | 7-Zip 的 `7zz`（可与 `7z`/`7za` 用法一致） |
| 其它归档格式 | ✗ | ✓（7-Zip 全部格式：7z/zip/rar/tar/…） |
| 跨平台 | Linux / Windows | 目前提供 Windows 构建（gcc），源码可移植 |

---

## 3. 构建

项目基于 gcc（MinGW-w64）构建 7-Zip 的命令行版与图形界面。

```powershell
# 构建全部：7zz.exe、7z.dll、7zFM.exe、7zG.exe，并复制到 build\
.\build.ps1

# 只构建命令行版
.\build.ps1 -SkipGui

# 清理后全量重建
.\build.ps1 -Clean
```

构建脚本内部就是 7-Zip 自带的 gcc 构建流程：

```
make -f makefile.gcc O=b/g CFLAGS_WARN_WALL=-w
```

与上游 7-Zip 的差异（全部位于 `7zip/` 源码树内）：

| 文件 | 修改 |
|---|---|
| `CPP/7zip/Archive/ArcHandler.cpp` | **新增**：ARC 容器解析、IInArchive / IOutArchive / ISetProperties |
| `CPP/7zip/Compress/FreeArc/` | **新增**：FreeArc 压缩库（只解压编译）+ C 桥接层 |
| `CPP/7zip/Bundles/Format7zF/Arc_gcc.mak` | 加入 `ArcHandler` 与 FreeArc 对象 |
| `CPP/7zip/Bundles/Alone2/makefile.gcc` | 命令行版：加入 ARC/FreeArc 编译规则 |
| `CPP/7zip/Bundles/Format7zF/makefile.gcc` | 同上（7z.dll） |
| `CPP/7zip/Bundles/Fm/makefile.gcc` | **新增**：7zFM.exe 的 gcc 构建（对应 MSVC 的 makefile） |
| `CPP/7zip/UI/GUI/makefile.gcc` | **新增**：7zG.exe 的 gcc 构建 |
| `CPP/7zip/UI/FileManager/HelpUtils.cpp` | MinGW 下动态加载 `hhctrl.ocx`（无需 htmlhelp 导入库） |
| `CPP/7zip/7zip_gcc.mak` | `LIB_HTMLHELP` 允许覆盖；资源/链接规则沿用上游 |

MSVC 工程（`Arc.mak` / `FM.mak` / `GUI` 的 `makefile`）未包含 FreeArc 库；
如需 MSVC 构建，可参照上述 `makefile.gcc` 加入同样的对象与宏定义。

---

## 4. 用法

### 图形界面

```powershell
7zFM.exe                       # 打开文件管理器（中文界面）
7zFM.exe  D:\backup.arc        # 直接打开归档
```

* 打开 `.arc`：在地址栏输入路径，或“文件 → 打开”。
* 解压：选中文件 → 工具栏“提取” → 选择目标目录。
* 压缩：选中文件夹/文件 → 工具栏“添加” → 在对话框中选格式 `arc`、
  压缩级别 → 确定。
* 测试：选中文件 → “文件 → 测试”（或工具栏“测试”）。

### 命令行

```powershell
7zz l  game.arc                    # 列表（-slt 可看到每个文件的方法/CRC）
7zz t  game.arc                    # 完整性测试
7zz x  game.arc -oout              # 解压
7zz a  backup.arc D:\data -mx=9    # 创建（最高压缩）
7zz a  backup.arc extra.txt        # 向已有归档追加（重建归档）
7zz d  backup.arc old.txt          # 删除成员
7zz x  sfx_package.exe -oout       # 解压 SFX 自解压包
```

---

## 5. 目录结构

```
7zips/
├─ 7zip/                       # 7-Zip 26.06 源码 + ARC 支持 + GUI gcc 构建
│  └─ CPP/7zip/
│     ├─ Archive/ArcHandler.cpp        # ARC 容器与 7-Zip 接口
│     ├─ Compress/FreeArc/             # FreeArc 压缩库（GPLv2）+ 桥接
│     ├─ Bundles/Fm/makefile.gcc       # 7zFM（文件管理器）
│     └─ UI/GUI/makefile.gcc           # 7zG（GUI 模块）
├─ build/                      # 构建产物
│  ├─ 7zz.exe  7zFM.exe  7zG.exe  7z.dll
│  ├─ 7-zip.chm                # 中文帮助
│  └─ Lang/zh-cn.txt           # 中文界面语言文件
├─ resources/                  # 语言文件与帮助文件（供 build.ps1 复制）
├─ build.ps1                   # 构建脚本
├─ docs/ArcFormat.md           # .arc 容器格式说明
├─ tools/arcinfo.cpp           # 归档结构转储工具源码
├─ tests/
│  ├─ reference/*.arc          # freearc-c 的参考归档
│  ├─ run_tests.ps1            # 自动化回归测试
│  └─ gui_probe.ps1            # 读取运行中 GUI 的菜单/对话框文本（自检用）
└─ _src/freearc-c-main/        # freearc-c 参考实现（源码 + arc.exe/unarc.exe）
```

---

## 6. 限制与已知问题

1. **加密**：支持解密 FreeArc 的 `-p`（数据块）与 `-hp`（头部）加密归档
   （AES/Blowfish/Serpent/Twofish，密码通过 7-Zip 密码回调传入）。
   创建加密归档尚未实现，请使用 freearc-c 的 `arc.exe -p/-hp`。
2. **写入内存与速度**：压缩时 solid 块先落到临时文件（不再需要整块内存），
   `rep`/`lzma` 编码器另需约 200–300 MB；速度与 `arc.exe` 相当。
3. **64 位与内存**：FreeArc 本身没有 2 GB 内存天花板；本实现的读写都改用
   流式接口（压缩经临时文件、解压经流式回调），已实测 2.4 GB 单块归档的
   创建/测试/交叉校验。解压时仍按整个 solid 块在内存中解码，峰值内存约
   等于块大小（FreeArc 的 solid 块设计），可用 `-ms=<size>` 控制块大小。
4. **更新**：`a`/`d` 会重建整个归档；重建大归档时需要临时磁盘空间。
5. **界面翻译**：语言文件取自 7-Zip 26.00 官方简体中文包（含 24.05 更新）。
   26.06 新增的极少量字符串可能仍显示英文（7-Zip 会回退到内置英文）。
   源码中 `POPUP "2017"`（“查看 → 按时间排序”子菜单）是上游 7-Zip 自带的
   固定文本，与汉化无关。
6. 文件时间精度为秒（FreeArc 格式限制）；文件名按 ANSI/UTF-8 自动识别。

---

## 7. 许可证

* 7-Zip 部分：GNU LGPL + unRAR restriction（见 `7zip/` 内各文件头）。
* FreeArc 压缩库（`7zip/CPP/7zip/Compress/FreeArc/freearc`）：
  GNU GPL v2（见 `.../FreeArc/LICENSE-GPLv2.txt`）。
* 简体中文语言文件与帮助文件来自 7-Zip 官方中文包（LGPL / 7-Zip 许可）。
* 两者链接后的可执行文件整体按 **GPL v2** 分发。若不希望引入 GPL 代码，
  可删除 `Compress/FreeArc` 与 `ArcHandler.cpp` 中的相应调用后按 7-Zip
  原许可证使用。
