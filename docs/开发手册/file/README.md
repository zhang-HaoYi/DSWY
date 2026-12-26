# file 分支开发手册

> 适用范围：`My_lib/include/file/` 与 `My_lib/src/file/`
> 本分支共 **2 个模块**：`file`（文件读写与编码转换）、`path`（路径与目录操作）。
> 手册按模块拆分为 3 个文件：本文件（README）+ [file.md](./file.md) + [path.md](./path.md)。

---

## 1. 这个分支是什么

`file` 分支提供**跨平台的文件系统基础能力**，向上层所有模块提供统一的文件与路径操作接口。它解决三件事：

1. **文件内容读写**：文本（带编码）与二进制读写，统一以 `mylib::result` 返回成功/失败。
2. **文本编码转换**：UTF-8、UTF-16 LE/BE、GBK、系统 ANSI 之间互转，内部统一以 UTF-8 作为中间表示。
3. **路径与目录操作**：取当前/可执行文件路径、建目录、列目录、按条件搜索文件。

设计上的三条硬约定（两个模块共同遵守）：

| 约定 | 说明 |
| --- | --- |
| 命名空间 | 一切对外 API 在 `namespace file` 内；`file::sf` 是 `std::filesystem` 的别名 |
| 错误处理 | 不抛异常给调用方（内部捕获 `std::filesystem_error`），统一返回 `mylib::result<T, E>`；错误枚举首项必须是 `success = 0` |
| 文本表示 | 文本 API 的内存表示统一为 **UTF-8 `std::string`**；只有旧接口 `file::file::content()` 返回 `std::wstring` |

---

## 2. 文件清单与归属

### 2.1 对外头文件（只读源码）

| 相对路径（自仓库根） | 归属模块 | 作用 |
| --- | --- | --- |
| `include/file/file.hpp` | file | 文件读写、编码枚举与转换、BOM 工具、旧版 `file` 类 |
| `include/file/path.hpp` | path | 路径获取、建目录、列目录、文件搜索（**全部为头文件内联实现**，无对应 .cpp） |

### 2.2 实现与构建

| 相对路径（自仓库根） | 归属模块 | 作用 |
| --- | --- | --- |
| `src/file/file.cpp` | file | `file.hpp` 中 `DSWY_API` 标注函数的实现（读写、编码转换、旧 `file` 类） |
| `src/file/CMakeLists.txt` | file / path | 定义静态库目标 `mylib_file`（别名 `dswy_file`），引入 `cmake/DSWYDebugConfig.cmake`，公开 `include/`，链接 `mylib_message` |
| `tests/file/test_file.cpp` | file | 22 个 `debug::test` 用例（路径/目录/读写/编码/BOM/边界）；CMake 目标 `test_file` 既是唯一单测也是模块总编译目标，输出 `build/tests/<配置>/file/test_file.exe` |

> 注意：`path.hpp` 是 **header-only**，没有独立编译单元；但它 `#include` 了 `message/print.hpp`，因此链接时仍需要 `mylib_message`。

### 2.3 本手册文件（相对路径导航）

| 相对链接 | 内容 |
| --- | --- |
| [README.md](./README.md) | 本文件：分支主体介绍、文件引入方式、公共约定、最小开始 |
| [file.md](./file.md) | `file` 模块完整 API：读写、编码转换、BOM、旧接口、平台差异 |
| [path.md](./path.md) | `path` 模块完整 API：路径获取、目录操作、搜索匹配规则 |

---

## 3. 文件引入方式

### 3.1 头文件之间的相对引入（源码内部，只读，供理解依赖）

以仓库 `include/` 为引入根时，源码内部的相对引入关系如下：

```
include/file/file.hpp
  ├── #include "../config.hpp"          → include/config.hpp      （DSWY_API 导出宏、平台宏）
  └── #include "mylib/result.hpp"       → include/mylib/result.hpp（result<T,E> 返回值包装）

include/file/path.hpp
  ├── #include "../message/print.hpp"   → include/message/print.hpp（print(MES::_err, ...) 错误日志）
  ├── #include "../config.hpp"          → include/config.hpp
  └── #include "mylib/result.hpp"       → include/mylib/result.hpp

src/file/file.cpp
  ├── #include "file/file.hpp"          → include/file/file.hpp   （自研头统一用 "file/xxx.hpp" 形式）
  └── #include "message/print.hpp"      → include/message/print.hpp
```

### 3.2 用户侧引入（你的代码这样写）

`include/` 目录被 `mylib_file` 目标以 `PUBLIC` 方式导出，因此消费方直接按**模块目录 + 文件名**引入：

```cpp
#include "file/file.hpp"   // file 模块：读写 / 编码
#include "file/path.hpp"   // path 模块：路径 / 目录 / 搜索
```

只用其中一个模块时，只引入对应头文件即可（`path.hpp` 不依赖 `file.hpp`，`file.hpp` 也不依赖 `path.hpp`，两者相互独立）。

---

## 4. 公共约定

### 4.1 返回值：`mylib::result<T, E>`

两个模块的所有可失败 API 都返回 `mylib::result<T, E>`（定义见 `include/mylib/result.hpp`）。常用访问方式：

| 方法 | 作用 |
| --- | --- |
| `ok()` | 是否成功（`explicit operator bool` 同义） |
| `value()` | 取成功值；`result<void>` 无此方法。失败时调用会抛 `bad_optional_access`，**必须先判 `ok()`** |
| `value_or(def)` | 取成功值，失败返回默认值 |
| `error()` | 取错误枚举（`io_error` / `mkdir_error` / `where_error`） |
| `message()` | 取构造失败时附带的上下文信息（可能为空串） |
| `error_string()` | 取人类可读描述：成功返回 `"OK"`；有 `message` 返回 `message`；否则通过 ADL 调用模块内的 `error_message(E)` |

### 4.2 错误枚举与 ADL 描述函数

每个错误枚举都在 `namespace file` 内配有 `inline std::string error_message(E)`，供 `result::error_string()` 通过 ADL 自动调用：

| 枚举 | 定义位置 | 取值 | 描述语言 |
| --- | --- | --- | --- |
| `file::io_error` | `file.hpp` | `success, not_found, permission_denied, is_directory, encoding_failed, disk_full, system_error` | 中文 |
| `file::mkdir_error` | `path.hpp` | `success, path_exists, permission_denied, invalid_path, system_error` | 英文 |
| `file::where_error` | `path.hpp` | `success, not_found, permission_denied, invalid_path, system_error` | 英文 |

旧接口 `mkdir_error_to_string()` / `where_error_to_string()` 仍保留，等价于 `error_message()`，新代码请直接用 `result.error_string()`。

### 4.3 编码约定

- `file::encoding` 是**新版**编码枚举：`utf8 / utf16_le / utf16_be / gbk / system_ansi / auto_detect`。
- 读写文本的内存表示固定为 UTF-8；指定非 UTF-8 编码时在**读入后转成 UTF-8**、**写出前从 UTF-8 转出**。
- `system_ansi`：Windows 取 `CP_ACP`，POSIX 取 UTF-8。
- 旧枚举 `file::Encoding`（`GBK / UTF8 / UTF16LE`）仅兼容保留，可用 `to_new_encoding()` 转新版。

---

## 5. 最小开始

### 5.1 构建与链接

本分支编译为静态库目标 **`mylib_file`**（`src/file/CMakeLists.txt` 定义）。它 `PUBLIC` 链接 `mylib_message`，所以消费方只需链接 `mylib_file`：

```cmake
add_executable(demo main.cpp)
target_link_libraries(demo PRIVATE mylib_file)   # 自动带上 mylib_message 与 include/ 头路径
```

编译要求：**C++20**（使用 `std::span`、`std::string_view` 等）。导出宏 `DSWY_API` 由 `include/config.hpp` 定义（兼容别名 `MYLIB_API`）；静态构建由 `DSWY_STATIC` / `MYLIB_STATIC` 判定，导出方向由 `DSWY_EXPORTS` / `MYLIB_EXPORTS` 判定，消费方无需额外宏。

构建脚本采用三段结构，顶部引入 `cmake/DSWYDebugConfig.cmake` 统合调试与条件变量；新增代码可链接别名 `dswy_file`，与历史目标 `mylib_file` 等价。

### 5.2 五步跑通（file 读写）

```cpp
#include "file/file.hpp"
#include "file/path.hpp"
#include <iostream>

int main() {
    // ① 建目录（递归创建父目录；已存在会返回 path_exists，属正常情况）
    file::mkdir("out/demo", /*create_parents = */ true);

    // ② 写文本（UTF-8 内存表示 → 默认写出 UTF-8；默认原子写入）
    file::write_options wo;
    wo.create_parents = true;   // 父目录不存在时自动创建
    auto wr = file::write_text("out/demo/hi.txt", "你好，My_lib！\n", wo);
    if (!wr.ok()) { std::cerr << "写失败: " << wr.error_string() << "\n"; return 1; }

    // ③ 读文本（auto_detect：按 BOM 识别 UTF-8/UTF-16，无 BOM 当 UTF-8）
    auto rd = file::read_text("out/demo/hi.txt", file::encoding::auto_detect);
    if (!rd.ok()) { std::cerr << "读失败: " << rd.error_string() << "\n"; return 1; }
    std::cout << rd.value() << "\n";   // rd.value() 是 UTF-8 std::string

    // ④ 二进制读写
    const uint8_t raw[] = {0xDE, 0xAD, 0xBE, 0xEF};
    file::write_bytes("out/demo/raw.bin", raw);
    auto rb = file::read_bytes("out/demo/raw.bin");
    std::cout << "字节数: " << rb.value().size() << "\n";

    // ⑤ 搜索文件：通配模式放在 where_options 中
    file::where_options opts("*.txt");          // name_pattern = "*.txt"
    auto found = file::where("*.txt", "out/demo", opts);
    if (found.ok())
        for (const auto& p : found.value())
            std::cout << "找到: " << p.string() << "\n";
}
```

输出：

```
你好，My_lib！
字节数: 4
找到: out/demo/hi.txt
```

### 5.3 关于 `where()` 两个模式参数（易错点）

`file::where(name_pattern, search_path, options)` 有两个"模式"来源，**作用不同**：

- 第 1 个参数 `name_pattern`：用于**精确文件名比较**（`filename == name_pattern`，受 `case_sensitive` 影响）。
- `options.name_pattern`：用于**通配符匹配**（`*` 任意、`?` 单字符、`.` 字面点，自动加 `^...$` 锚定）。

只要两者任一命中即算匹配（或关系），再叠加 `extensions` 扩展名匹配与 `min_size/max_size` 大小过滤。**推荐做法：两者传相同的模式串**，如 5.2 ⑤ 所示。完整规则见 [path.md §4.3](./path.md)。

---

## 6. 两个模块的分工速查

| 能力 | 模块 | 入口 API | 详见 |
| --- | --- | --- | --- |
| 读文本（含编码识别） | file | `read_text(p, enc)` | [file.md](./file.md) |
| 读二进制 | file | `read_bytes(p)` | [file.md](./file.md) |
| 写文本（含编码转出、原子写） | file | `write_text(p, content, opts)` | [file.md](./file.md) |
| 写二进制 | file | `write_bytes(p, data, opts)` | [file.md](./file.md) |
| 编码互转 | file | `convert_encoding(in, from, to)` | [file.md](./file.md) |
| BOM 检测 / 取 BOM 字节 | file | `detect_bom()` / `utf8_bom()` 等 | [file.md](./file.md) |
| 当前目录 / 可执行文件路径 | path | `get_current_path()` / `get_executable_path()` | [path.md](./path.md) |
| 创建目录 | path | `mkdir(path, create_parents)` | [path.md](./path.md) |
| 列目录 | path | `dir(dir_path, recursive)` | [path.md](./path.md) |
| 搜索文件 | path | `where(name, search_path, options)` | [path.md](./path.md) |

---

## 7. 依赖与平台

### 7.1 依赖关系

```
用户代码
  └── mylib_file (src/file/file.cpp)
        ├── file.hpp / path.hpp
        ├── mylib::result   （include/mylib/result.hpp，header-only）
        └── mylib_message   （message/print.hpp，path.hpp 的错误日志依赖）
```

- `file` 模块实现仅依赖标准库 + 平台 API（Windows: `windows.h`；POSIX: `iconv`、`unistd.h` 等）。
- `path` 模块 header-only，但调用 `print(MES::_err, ...)` 输出错误日志，故链接期依赖 `mylib_message`。
- `include/file/` 下的 `README.md` 为历史遗留说明文件，本手册（`docs/开发手册/file/`）为准。

### 7.2 平台支持

| 平台 | 可执行文件路径获取 | 编码转换后端 | 路径分隔符宏 |
| --- | --- | --- | --- |
| Windows | `GetModuleFileNameW` | `MultiByteToWideChar` / `WideCharToMultiByte`（GBK=936，ANSI=`CP_ACP`，UTF-8=`CP_UTF8`） | `DSWY_PATH_SEPARATOR = '\\'` |
| macOS | `_NSGetExecutablePath` | `iconv` | `DSWY_PATH_SEPARATOR = '/'` |
| Linux | `readlink("/proc/self/exe")` | `iconv`（`system_ansi` 视为 UTF-8） | `DSWY_PATH_SEPARATOR = '/'` |

> POSIX 侧编码转换依赖系统 `iconv`；Windows 侧不需要额外库。

---

## 8. 手册使用建议

- 想快速上手：只看本文件 §5「最小开始」，够用。
- 要查某个函数的参数、返回、错误码、边界行为：进 [file.md](./file.md) 或 [path.md](./path.md) 的 API 参考表。
- 遇到编码乱码、BOM、原子写入、搜索不命中等问题：看对应模块文档的「行为详解」与「常见问题」小节。
