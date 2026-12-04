# FreeArc `.arc` 归档格式说明

本文是 `ArcHandler.cpp` 的实现依据，内容来自
[Bulat-Ziganshin/FA 的格式文档](https://github.com/Bulat-Ziganshin/FA/blob/master/FreeArc-archive-format.md)
以及 freearc-c 的 `src/ArcStructure.h`、`src/arc.cpp` 源码，并用实际归档验证过。

数值均为小端序。

---

## 1. 整体布局

```
+---------------------------------------------------+
| [可选 SFX EXE 桩]                                  |
+---------------------------------------------------+
| HEADER 块 + 本地描述符                             |
+---------------------------------------------------+
| DATA 块 #1（solid 压缩数据，无描述符）              |
| DATA 块 #2 ...                                     |
+---------------------------------------------------+
| DIRECTORY 块 + 本地描述符（描述其前面的 DATA 块）   |
+---------------------------------------------------+
| FOOTER 块 + 本地描述符（描述 HEADER/DIR 等控制块）  |
+---------------------------------------------------+
```

* 所有控制块（HEADER/DIR/FOOTER/RECOVERY）后面紧跟一个 **本地描述符**。
* DATA 块没有描述符，它的位置/大小/方法记录在后面的 DIRECTORY 块里。
* 归档以 FOOTER 的本地描述符结束；描述符自身带 CRC32，且签名在最后
  4096 字节内，因此可以从文件尾部反向定位。

---

## 2. 签名与 FOOTER 定位

签名 4 字节：`41 72 43 01`（"ArC\1"，按小端读作 `0x01437241`）。

打开归档的步骤：

1. 读取文件末尾 `min(file_size, 4096)` 字节（不足则整个文件）。
2. 从后往前查找 4 字节签名，找到的位置即 FOOTER 本地描述符的起点 `descrPos`。
3. 描述符长度 = `file_size - descrPos`，最后一个 4 字节是描述符 CRC32，
   计算 `[descrPos, file_size-4)` 的 CRC32 并比对。
4. 解析描述符得到 FOOTER 块的压缩方法、原始大小、压缩大小，从而
   `footerPos = descrPos - compSize`。
5. 解压 FOOTER 块并校验其 CRC32，然后从 FOOTER 中读出所有控制块的位置。

---

## 3. 变长整数（1–9 字节）

首字节的最低位模式决定长度与有效位数：

| 首字节模式 | 总长 | 数值位 | 编码（首字节起） |
|---|---|---|---|
| `xxxxxxx0` | 1 | 7 | `value << 1` |
| `xxxxxx01` | 2 | 14 | `(value << 2) \| 1` |
| `xxxxx011` | 3 | 21 | `(value << 3) \| 3` |
| `xxxx0111` | 4 | 28 | `(value << 4) \| 7` |
| `xxx01111` | 5 | 35 | `(value << 5) \| 15` |
| `xx011111` | 6 | 42 | `(value << 6) \| 31` |
| `x0111111` | 7 | 49 | `(value << 7) \| 63` |
| `01111111` | 8 | 56 | `(value << 8) \| 127` |
| `11111111` | 9 | 64 | `0xFF` 后跟 8 字节原始值 |

（低字节在前；实现见 `CByteWriter::WriteNumber` / `CCursor::ReadNumber`。）

---

## 4. 本地描述符（LOCAL BLOCK DESCRIPTOR）

出现在每个控制块之后，结构为：

| 字段 | 类型 |
|---|---|
| signature | u32（`0x01437241`） |
| type | varint，块类型 |
| compressor | 以 `\0` 结尾的方法字符串 |
| origsize | varint |
| compsize | varint |
| crc | u32（原始数据的 CRC32） |
| descriptor crc | u32（以上所有字节的 CRC32） |

块类型：`DESCR=0, HEADER=1, DATA=2, DIR=3, FOOTER=4, RECOVERY=5`。

---

## 5. HEADER 块

内容固定 8 字节：签名 `ArC\1` + 版本号（`make4byte(0,0,5,9)`，字节为
`00 00 05 09`）。用 `storing`（不压缩）存储。SFX 归档中 HEADER 块的
绝对位置就是 EXE 桩的长度。

---

## 6. FOOTER 块

内容：

```
varint  num_control_blocks
repeat num_control_blocks:
    varint  type
    string  compressor
    varint  pos          // 相对 FOOTER 块起点的“向后距离”
    varint  origsize
    varint  compsize
    u32     crc
u8          arc_locked
varint      comment_len
comment_len * u32   注释（旧格式：UCS-4 码点）
string      recovery record 设置（通常为空）
varint      comment_len2
comment_len2 bytes  注释（新格式：UTF-8，freearc-c 使用）
```

控制块的绝对位置 = `footerPos - pos`。

---

## 7. DIRECTORY 块

内容按“结构数组”顺序排列：

```
varint  num_blocks
varint  num_files[num_blocks]        // 每个数据块包含的条目数
string  compressors[num_blocks]      // 数据块的方法字符串
varint  offsets[num_blocks]          // 相对 DIR 块起点的向后距离
varint  compsizes[num_blocks]
varint  num_dirs
string  dirs[num_dirs]               // 目录路径（'/' 分隔）
string  names[total_files]           // 基本名
varint  dir_numbers[total_files]     // 所属目录索引
varint  sizes[total_files]
u32     times[total_files]           // Unix 时间戳（秒）
u8      is_dirs[total_files]         // 0=文件, 1=目录
u32     crcs[total_files]            // 原始数据 CRC32
// 可选扩展标签（读到 tag==0 或结束为止）
varint tag
  1: varint count; u32 modes[count]              // POSIX 权限
  2: varint count; string symlink_target[count]  // 符号链接目标
  0: 结束
```

* `total_files = sum(num_files[])`。文件按顺序依次归入各个数据块，
  因此第 i 个数据块的文件区间可由前面的计数累计得到。
* 数据块的绝对位置 = `dirBlockPos - offsets[i]`；其原始大小 = 该块内
  所有文件 `sizes[]` 之和（目录/符号链接大小为 0）。
* 目录项、空文件也计入 `num_files`，所以块与文件的对应关系与解压顺序一致。

---

## 8. 压缩方法链

方法字符串由 `+` 分隔，例如：

```
rep:512m+bcj+delta+lzma:64mb:max:bt4:128
```

**压缩**时从左到右应用；**解压**时从右到左（先解 LZMA，再逆 delta、逆 bcj、
逆 rep）。

### LZMA 参数

规范形式：

```
lzma[:<dict>][:<level>][:<matchfinder>][:<fastbytes>][:mc<cycles>][:pb<n>][:lc<n>][:lp<n>]
```

* `<dict>`：`1mb`、`64mb`、`4m`、`d1m` 等；
* `<level>`：`fastest`/`fast`/`normal`/`max`/`ultra` 或 `a<algorithm>`；
* 解码只需要 **字典大小 + lc/lp/pb**（默认 `3/0/2`）。数据是裸 LZMA1 流
  （没有 5 字节属性头，也没有 8 字节大小字段），流末尾带 end marker。

### 其它常用方法

| 方法 | 参数（示例） | 说明 |
|---|---|---|
| `storing` | — | 原样存储 |
| `rep` | `rep:64mb`、`rep:64mb:256` | 长距离重复预处理 |
| `dict` | `dict:64mb` | 字典/单词替换 |
| `lzp` | `lzp:64mb:64:h18` | LZP 预处理 |
| `delta` | `delta`、`delta:8mb`、`delta:x` | 表格差分 |
| `exe`/`bcj` | `exe` | x86 分支转换 |
| `mm`/`tta` | `mm`、`tta` | 多媒体预处理 |
| `ppmd` | `ppmd:8:1mb` | PPMd |
| `grzip` | `grzip:64mb:m1:l32:h15` | GRZip II |
| `tor` | `tor:4:64mb` | Tornado |
| `4x4` | `4x4:lzma:...:<chunk>:<threads>` | 分块并行包装 |
| 加密 | `aes-256/ctr:n1000:r0:i<iv>:s<salt>:c<crc>` 等 | 见第 9 节 |

---

## 9. 加密

FreeArc 把加密写入方法链的最后一环，例如：

```
rep:627kb+exe+delta+lzma:627kb:normal:32:mc32+aes-256/ctr:n1000:r0:i...:s...:c...
```

* `-p`：只加密 DATA 块；DIR/FOOTER 仍是明文，所以能列出文件名。
* `-hp`：加密 DIR 与 FOOTER（本实现检测后提示“需要密码”）。
* 参数：`n` = PBKDF2 迭代次数，`r` = 轮数，`i` = IV，`s` = salt，`c` = 校验值。

本项目当前不实现解密；检测到加密方法时给出明确提示。

---

## 10. 本实现的补充约定

* 打开归档时要求描述符 CRC、FOOTER CRC、HEADER 内容签名都正确，以避免把
  其它格式误判为 ARC；
* 读取 DATA 块时按 `sum(sizes)` 计算原始大小并整体解码，解码后校验每个文件
  的 CRC32；
* 创建归档时：HEADER 用 `storing`，DATA 块按 64 MB 分组，用随源码附带的
  FreeArc 编码库写出 `rep + exe + delta + lzma` 方法链（与 `arc.exe -mX`
  一致，压缩率相当），DIR/FOOTER 用 `lzma:1mb:normal:bt4:32`；
* 写入的 LZMA 流使用 `lc=3, lp=0, pb=2`，带 end marker，字典大小与写入的
  方法字符串一致，保证 FreeArc/freearc-c 能解码；
* 压缩时的整块数据在内存中交给 FreeArc 的 `MultiCompress`；解压时同样用
  `MultiDecompress` 逆序还原方法链。
