# communication / git detail/path_text 开发手册

> 模块文件：`include/communication/git/detail/path_text.hpp`（header-only，全部内联实现，无对应 `.cpp`）
> 命名空间：`comm::git::detail::path_text`
> 职责：git 子模块内部「UTF-8 文本 ↔ `std::filesystem::path`」的唯一转换入口，杜绝窄串直接构造 path 引发的 locale 崩溃。
> 交叉：被 [git_client.md](../git_client.md)/[transport.md](./transport.md) 在路径处理处使用；根因同 adb 侧 `src/communication/adb/detail/path_text.hpp`。

## 1. 模块定位

根因（与 adb 侧一致，头注释明确）：`std::filesystem::path(窄串)` 的窄→宽转换跟随 C locale，进程内一旦有人调用 `setlocale(LC_ALL, "zh_CN.UTF-8")`，非 ASCII 且非 UTF-8 的路径会在窄串→宽串时抛 `filesystem_error`，调用点无 try/catch 就会 `std::terminate`。故 git 子模块内所有 path 构造都必须走本入口。

## 2. API 参考（header-only，inline 实现）

```cpp
#ifdef _WIN32
inline bool wide_from_multibyte(const std::string& text, UINT code_page, DWORD flags, std::wstring& out);
inline std::string utf8_from_wide(const std::wstring& wide);
#endif
inline std::filesystem::path from_utf8(const std::string& utf8);
inline std::string to_utf8(const std::filesystem::path& path);
```

| 函数 | 行为（与实现一致） |
|---|---|
| `from_utf8(utf8)` | 空→空 path；① `CP_UTF8 + MB_ERR_INVALID_CHARS` 严格 UTF-8 解码；② 失败→`CP_ACP + 0` 显式 ANSI 解码（不让 CRT 猜 locale）；③ 两条都失败→空 path（调用方按 `invalid_argument`）；全程 try/catch，**绝不抛异常**。非 Windows 直接 `path(utf8)` |
| `to_utf8(path)` | 空→空串；Windows `WideCharToMultiByte(CP_UTF8)`，非 Windows `path.string()`；try/catch 失败返回空串 |
| `wide_from_multibyte`（Win） | `MultiByteToWideChar` 两段式；空串清空 out 返回 true；转换失败返回 false（不抛） |
| `utf8_from_wide`（Win） | `WideCharToMultiByte(CP_UTF8)` 两段式；空→空串 |

> ⚠️ **硬约束（头注释明确）**：`src/communication/git/**` 内禁止出现窄串直接构造 `std::filesystem::path` 的写法，统一走 `from_utf8()`；路径→文本统一走 `to_utf8()`，**禁止裸 `.string()`**。审查代码时这是红线。
>
> ⚠️ **`from_utf8` 非法 UTF-8 会退到 CP_ACP**：传入既非合法 UTF-8 又与系统 ANSI 代码页不符的字节时返回空 path，对应 `git_error::invalid_argument`，而非乱码。

## 3. 完整示例

```cpp
#include <communication/git/detail/path_text.hpp>

auto p = comm::git::detail::path_text::from_utf8("E:/文档/repo");   // UTF-8 → path
std::string s = comm::git::detail::path_text::to_utf8(p);           // path → UTF-8
auto bad = comm::git::detail::path_text::from_utf8("\xFF\xFE");     // 可能空 path（两路都失败）
```

## 4. 常见问题

- **与灵枢 path_text 的差异**：灵枢侧（`examples/灵枢/src/config/path_text.h`）走 u8string 通道（与 locale/ACP 全无关），本头走「严格 UTF-8 → CP_ACP 显式解码 → 空 path」两段式——库内语义按本头为准，不要互相套用。
- **实测参考**：`tests/communication/git/test_git.cpp` 经路径解析与 clone/pull 用例间接覆盖本入口（中文路径 fixture）。
