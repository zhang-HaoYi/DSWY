# file 模块开发手册

> 模块文件：`include/file/file.hpp`（声明） + `src/file/file.cpp`（实现）
> 职责：**文件内容读写（文本/二进制）与文本编码转换**。
> 分支总览见 [README.md](./README.md)；路径/目录/搜索能力见 [path.md](./path.md)。

---

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [核心读写 API](#4-核心读写-api)
5. [编码转换 API](#5-编码转换-api)
6. [行为详解](#6-行为详解)
7. [旧版兼容接口](#7-旧版兼容接口)
8. [完整示例](#8-完整示例)
9. [常见问题](#9-常见问题)

---

## 1. 模块定位

`file` 模块只关心**文件内容本身**：把文件读成内存数据、把内存数据写回文件，以及这两种方向上的编码转换。它不关心路径的拼接、目录的组织（那是 [path.md](./path.md) 的事）。

三条设计要点：

1. **内存表示统一 UTF-8**：`read_text` 无论源文件是什么编码，返回的都是 UTF-8 `std::string`；`write_text` 的入参 `content` 也约定为 UTF-8，写出时才转成目标编码。
2. **错误不外抛**：内部捕获文件系统异常并映射为 `file::io_error`，对外一律返回 `mylib::result<T, io_error>`。
3. **新旧双轨**：新版是 `read_text / write_text / read_bytes / write_bytes` 自由函数；旧版 `file` 类与 `Encoding` 枚举保留兼容，新代码不要使用。

---

## 2. 引入方式与依赖

```cpp
#include "file/file.hpp"
```

头文件内部相对引入（只读源码，供理解依赖）：

```
include/file/file.hpp
  ├── "../config.hpp"       → MYLIB_API 导出宏、平台宏
  └── "mylib/result.hpp"    → mylib::result<T, E>
```

实现文件 `src/file/file.cpp` 额外引入 `message/print.hpp`（旧 `file` 类报错时打印日志）与平台头（Windows: `windows.h`；POSIX: `iconv.h`、`unistd.h`）。链接目标：`mylib_file`。

---

## 3. 类型定义

### 3.1 `enum class encoding` —— 文本编码

| 枚举值 | 含义 |
| --- | --- |
| `utf8` | UTF-8 |
| `utf16_le` | UTF-16 Little Endian |
| `utf16_be` | UTF-16 Big Endian |
| `gbk` | 简体中文 GBK（Windows 代码页 936） |
| `system_ansi` | 当前系统 ANSI 编码：Windows = `CP_ACP`，POSIX = UTF-8 |
| `auto_detect` | **仅用于读取**：按 BOM 自动识别 UTF-8 / UTF-16 LE / UTF-16 BE；无 BOM 一律按 UTF-8 |

### 3.2 `enum class io_error` —— I/O 错误码

| 枚举值 | `error_message()` 中文描述 | 典型触发场景 |
| --- | --- | --- |
| `success` | 成功 | —— |
| `not_found` | 文件不存在 | 路径为空；文件/父目录不存在 |
| `permission_denied` | 权限不足 | 无法打开文件读/写；Windows 含共享冲突 |
| `is_directory` | 目标是目录 | 对目录调用 `read_bytes` / `read_text` |
| `encoding_failed` | 编码转换失败 | 转换结果为空但输入非空（如无法映射字符） |
| `disk_full` | 磁盘空间不足 | 仅 POSIX 映射 `ENOSPC` |
| `system_error` | 系统错误 | 读写失败、重命名失败、文件超过 `size_t` 上限等 |

错误描述函数（供 `result.error_string()` 通过 ADL 调用）：

```cpp
inline std::string file::error_message(io_error error);
```

### 3.3 `struct write_options` —— 写入选项

| 字段 | 默认值 | 说明 |
| --- | --- | --- |
| `encoding enc` | `encoding::utf8` | 目标文件编码。`write_bytes` 忽略此字段 |
| `bool create_parents` | `false` | 父目录不存在时是否自动创建（递归） |
| `bool atomic` | `true` | 原子写入：先写 `<目标>.tmp` 再 rename 覆盖 |

---

## 4. 核心读写 API

### 4.1 `read_text` —— 读取文本文件

```cpp
mylib::result<std::string, io_error>
read_text(const sf::path& p, encoding enc = encoding::utf8);
```

| 项 | 说明 |
| --- | --- |
| `p` | 文件路径 |
| `enc` | 源文件编码；传 `encoding::auto_detect` 时按 BOM 自动识别（无 BOM 当 UTF-8） |
| 成功值 | **UTF-8** `std::string`（BOM 已剥离，不含 BOM 字节） |
| 失败值 | `not_found`（路径为空/文件不存在）、`is_directory`（目标是目录）、`permission_denied`（打不开）、`system_error`（读失败/文件过大） |

处理流程（与实现一致）：

1. 委托 `read_bytes(p)` 读入原始字节（失败则原样透传错误码与 `message`）；
2. 字节为空 → 直接成功返回空字符串；
3. `enc == auto_detect` → `detect_bom(bytes)` 得到实际编码；
4. 剥离 BOM（UTF-8 去 3 字节 `EF BB BF`；UTF-16 去 2 字节 `FF FE` 或 `FE FF`）；
5. 实际编码是 `utf8` → 直接返回；否则 `convert_encoding(raw, actual_enc, utf8)`。

> 说明：即使显式指定编码（非 auto_detect），也会执行第 4 步 BOM 剥离。

### 4.2 `read_bytes` —— 读取二进制文件

```cpp
mylib::result<std::vector<uint8_t>, io_error>
read_bytes(const sf::path& p);
```

| 项 | 说明 |
| --- | --- |
| 成功值 | 文件全部字节；空文件返回空 `vector`（`ok()` 为 true） |
| 失败值 | `not_found`（路径为空 / 文件不存在）、`is_directory`（目标是目录）、`permission_denied`（存在但打不开）、`system_error`（取大小失败 / 读失败 / 文件大小超过 `size_t` 上限） |

实现要点：以 `binary | ate` 打开并 `tellg()` 取大小，一次分配整个缓冲区读入；大小为 0 时不读直接返回空数组。

### 4.3 `write_text` —— 写入文本文件

```cpp
mylib::result<void, io_error>
write_text(const sf::path& p, std::string_view content,
           const write_options& opts = {});
```

| 项 | 说明 |
| --- | --- |
| `p` | 目标路径 |
| `content` | 内容，**约定为 UTF-8** |
| `opts` | 见 §3.3；`opts.enc` 指定落盘编码 |
| 成功值 | 无（`result<void>`） |
| 失败值 | `encoding_failed`（UTF-8→目标编码失败）、`not_found` / `permission_denied` / `system_error`（底层写失败，见 §6.4） |

处理流程：UTF-8 → `opts.enc` 转码 → 若目标是 UTF-16 LE/BE 则在字节前**自动加 BOM** → 调 `write_bytes` 落盘。

### 4.4 `write_bytes` —— 写入二进制文件

```cpp
mylib::result<void, io_error>
write_bytes(const sf::path& p, std::span<const uint8_t> data,
            const write_options& opts = {});
```

| 项 | 说明 |
| --- | --- |
| `data` | 原始字节；空 `span` 表示写空文件 |
| `opts` | 仅 `create_parents`、`atomic` 生效，**`enc` 被忽略** |
| 失败值 | 见 §6.4 的错误码对照表 |

---

## 5. 编码转换 API

### 5.1 `convert_encoding` —— 编码互转

```cpp
mylib::result<std::string, io_error>
convert_encoding(std::string_view input, encoding from, encoding to);
```

- **输入/输出都是字节串**（`std::string` 承载任意编码的字节），不改写内存表示。
- `from == to` 或 `input` 为空：直接成功返回原内容（**空输入不报错**）。
- 转换结果为空但输入非空：返回 `encoding_failed`。
- 非法字节序列：UTF 系转换插入替换字符 `U+FFFD` 继续处理（不报错）；Windows 严格模式失败后自动降级为宽松模式；POSIX `iconv` 遇 `EILSEQ/EINVAL` 跳过 1 字节并插入 `U+FFFD`。

### 5.2 `detect_bom` —— BOM 检测

```cpp
inline encoding detect_bom(std::span<const uint8_t> data) noexcept;
```

| 前缀字节 | 返回值 |
| --- | --- |
| `EF BB BF` | `encoding::utf8` |
| `FF FE` | `encoding::utf16_le` |
| `FE FF` | `encoding::utf16_be` |
| 其他 / 不足长度 | `encoding::utf8`（默认值） |

> 注意：只识别以上三种 BOM。UTF-32 LE 的 BOM（`FF FE 00 00`）会被前缀规则判为 `utf16_le`；`auto_detect` 不做无 BOM 的启发式猜测，无 BOM 一律当 UTF-8。

### 5.3 BOM 字节序列获取

```cpp
inline std::span<const uint8_t> utf8_bom() noexcept;       // EF BB BF（3 字节）
inline std::span<const uint8_t> utf16_le_bom() noexcept;   // FF FE（2 字节）
inline std::span<const uint8_t> utf16_be_bom() noexcept;   // FE FF（2 字节）
```

三个函数返回静态常量数组的只读视图，无堆分配，`noexcept`。

---

## 6. 行为详解

### 6.1 编码转换矩阵（`from → to` 走哪条路）

| from \ to | utf8 | utf16_le / utf16_be | gbk / system_ansi |
| --- | --- | --- | --- |
| **utf8** | 原样返回 | 手写 UTF-8→UTF-16（含代理对生成） | 平台后端（见下） |
| **utf16_le / utf16_be** | 手写 UTF-16→UTF-8（含代理对解析） | 经 UTF-8 中转 | 平台后端（经 UTF-8 中转） |
| **gbk / system_ansi** | 平台后端 | 平台后端（经 UTF-8 中转） | 平台后端（经 UTF-8 中转） |

平台后端：

- **Windows**：`MultiByteToWideChar` / `WideCharToMultiByte`。代码页映射：`gbk`→936、`system_ansi`→`CP_ACP`、`utf8`→`CP_UTF8`。写出方向使用 `WC_NO_BEST_FIT_CHARS`（目标编码无法表示的字符不做近似替换，可能导致转换失败）。
- **POSIX**：`iconv`。编码名：`gbk`→`"GBK"`、`utf8`→`"UTF-8"`、`system_ansi`→`"UTF-8"`（POSIX 无 ANSI 概念）。

### 6.2 UTF-16 与非法序列处理

- UTF-8 解码：支持 1–4 字节序列，拒绝过长编码、代理区码点（`D800–DFFF`）、超 `0x10FFFF` 码点，非法时输出 `U+FFFD`。
- UTF-16 解码：正确处理代理对；孤立高/低代理输出 `U+FFFD`；`utf16be` 通过字节序交换复用 LE 实现。
- 结论：**转码不会因脏数据抛异常或整体失败**，最坏情况是替换字符增多；只有"整段转换输出为空"才返回 `encoding_failed`。

### 6.3 BOM 读写规则汇总

| 场景 | 行为 |
| --- | --- |
| 读（任何 enc） | 一律剥离 BOM（UTF-8 去 3 字节，UTF-16 去 2 字节） |
| 读（`auto_detect`） | 先按 BOM 判编码，再剥离，最后转 UTF-8 |
| 写 `utf8` | **不加** BOM |
| 写 `utf16_le` / `utf16_be` | **自动加** 对应 BOM |
| 写 `gbk` / `system_ansi` | **不加** BOM |

### 6.4 写入路径与错误码对照

**原子写入（`opts.atomic == true`，默认）**：

1. `create_parents` 为真时递归创建 `p.parent_path()`，失败 → `system_error("创建父目录失败")`；
2. 向临时文件 `<目标路径>.tmp` 写数据；
3. 写成功后 `rename` 覆盖目标文件；`rename` 失败会删除临时文件并返回 `system_error("重命名临时文件失败")`。

**非原子写入（`opts.atomic == false`）**：直接 `trunc` 覆盖目标文件。

失败情形与错误码：

| 失败点 | atomic = true | atomic = false |
| --- | --- | --- |
| 路径为空 | `not_found`（"路径为空"） | `not_found`（"路径为空"） |
| 创建父目录失败（`create_parents=true`） | `system_error` | `system_error` |
| 父目录不存在（`create_parents=false`） | `permission_denied`（"无法创建临时文件"） | `not_found`（"父目录不存在"） |
| 目标不可写 | `permission_denied`（"无法创建临时文件"） | `permission_denied`（"无法打开文件写入"） |
| 中途写失败 | `system_error`（"写入临时文件失败"，并删除 .tmp） | `system_error`（"写入文件失败"） |

> 提示：原子写入的临时文件固定为**目标路径 + `.tmp` 后缀**，与目标同目录（保证 rename 原子性）。进程崩溃时可能残留 `.tmp` 文件，可安全删除。`.tmp` 文件名固定，不支持多线程同时写同一目标。

### 6.5 大文件与内存

- `read_bytes` 一次性读入内存；文件大小超过 `size_t` 上限时返回 `system_error("文件过大，无法读入内存")`。
- 空文件：`read_bytes` 成功返回空数组，`read_text` 成功返回空串，均不报错。

---

## 7. 旧版兼容接口

> 全部标注 `@deprecated`，仅为兼容保留，新代码请使用 §4/§5 的自由函数。

### 7.1 `enum class Encoding` 与转换

```cpp
enum class Encoding { GBK, UTF8, UTF16LE };
inline encoding to_new_encoding(Encoding enc) noexcept;  // GBK→gbk、UTF16LE→utf16_le、UTF8/默认→utf8
```

### 7.2 `class file` —— 旧版文件类

```cpp
class MYLIB_API file {
public:
    file();                                             // 空对象
    file(sf::path path, Encoding enc = Encoding::UTF8); // 打开并读取
    ~file();
    file(file&& other) noexcept;                        // 仅可移动
    file& operator=(file&& other) noexcept;
    file(const file&) = delete;                         // 不可拷贝
    file& operator=(const file&) = delete;

    std::wstring content() const;   // 文件内容（宽字符串，缓存）
    uintmax_t size() const;         // 内容大小
    Encoding encoding() const;      // 构造时指定的编码
    sf::path path() const;          // 文件路径
    std::string name() const;       // 文件名（含扩展名）
    std::string suffix() const;     // 扩展名（含点号，如 ".txt"）
    bool exists() const;            // 路径存在且是常规文件
};
```

行为要点（与实现一致）：

| 方法/场景 | 行为 |
| --- | --- |
| 构造 | 内部调用 `read_text(path_, to_new_encoding(enc))`；**失败只 `print` 日志，不抛异常**，对象仍可用但内容为空、`size()` 为 0 |
| `content()` | 返回缓存的 `std::wstring`。Windows 下由 UTF-8 转 UTF-16（`MultiByteToWideChar`）；POSIX 下逐码点转 `wchar_t`（UTF-32）。非法字节替换为 `U+FFFD` |
| `size()` | 记录的是**读入后 UTF-8 字符串的字节数**，不是磁盘文件字节数。UTF-16/GBK 文件两者不相等 |
| `exists()` | 实时检查 `is_regular_file`，与构造是否成功无关 |

---

## 8. 完整示例

### 8.1 带编码的文本读写（GBK）

```cpp
#include "file/file.hpp"
#include <iostream>

int main() {
    // 把 UTF-8 文本存成 GBK 文件
    file::write_options wo;
    wo.enc = file::encoding::gbk;
    wo.create_parents = true;
    wo.atomic = true;

    auto w = file::write_text("out/zh_gbk.txt", "简体中文 GBK 测试", wo);
    if (!w.ok()) {
        std::cerr << "写失败: " << w.error_string() << "\n";   // 含上下文信息
        return 1;
    }

    // 显式按 GBK 读回（无 BOM 的 GBK 文件不能用 auto_detect，见 FAQ）
    auto r = file::read_text("out/zh_gbk.txt", file::encoding::gbk);
    if (!r.ok()) {
        std::cerr << "读失败: " << r.error_string() << "\n";
        return 1;
    }
    std::cout << r.value() << "\n";   // 简体中文 GBK 测试
}
```

### 8.2 手动转码 + BOM 工具

```cpp
#include "file/file.hpp"
#include <vector>

std::vector<uint8_t> to_utf16le_with_bom(std::string_view utf8) {
    auto conv = file::convert_encoding(utf8, file::encoding::utf8, file::encoding::utf16_le);
    if (!conv.ok()) return {};

    auto bom = file::utf16_le_bom();
    std::vector<uint8_t> out(bom.begin(), bom.end());
    const auto& s = conv.value();
    out.insert(out.end(),
               reinterpret_cast<const uint8_t*>(s.data()),
               reinterpret_cast<const uint8_t*>(s.data() + s.size()));
    return out;
}
```

### 8.3 错误处理范式（推荐写法）

```cpp
auto r = file::read_text("config.ini", file::encoding::auto_detect);
if (!r.ok()) {
    switch (r.error()) {
        case file::io_error::not_found:          /* 走默认配置 */ break;
        case file::io_error::permission_denied:  /* 提权/报错 */ break;
        default:                                 /* 记录 r.error_string() */ break;
    }
    return;
}
const std::string& text = r.value();   // 此处取值是安全的
```

---

## 9. 常见问题

**Q1：为什么读 GBK 文件用 `auto_detect` 会乱码？**
`auto_detect` 只看 BOM，GBK 没有 BOM，会被当成 UTF-8 解。读 GBK 文件必须显式传 `file::encoding::gbk`。

**Q2：`read_text` 返回的字符串带 BOM 吗？**
不带。读取阶段一律剥离 BOM（UTF-8 去 3 字节、UTF-16 去 2 字节）。

**Q3：`write_text` 写 UTF-8 会加 BOM 吗？**
不会。只有写 `utf16_le` / `utf16_be` 才自动加 BOM。

**Q4：原子写入会在目录里留奇怪文件吗？**
写入过程中会生成 `<目标>.tmp`，成功后被 rename 走；进程崩溃时可能残留，可安全删除。目标文件不会出现"写了一半"的状态。

**Q5：`write_bytes` 里 `opts.enc` 为什么没用？**
二进制写入不做任何转码，`enc` 只对 `write_text` 生效。

**Q6：`file` 类的 `size()` 和文件属性里的大小不一致？**
`size()` 是转成 UTF-8 后的字节数。UTF-16 文件（磁盘上每字符 2 字节 + BOM）转 UTF-8 后字节数通常更小，这是正常的。要拿磁盘大小请用 `std::filesystem::file_size`。

**Q7：转换失败为什么返回的是"结果为空"而不是具体哪个字符失败？**
底层 API（Windows 代码页转换、iconv）对非法序列的处理策略是"替换/跳过"而非整体失败；模块只在**完全无输出**时判定 `encoding_failed`。需要严格校验请在转码前自行检查字节序列。

**Q8：`system_ansi` 到底是什么？**
Windows 上是系统 ANSI 代码页（`CP_ACP`，中文系统通常为 GBK/936）；POSIX 上没有 ANSI 概念，固定视为 UTF-8。
