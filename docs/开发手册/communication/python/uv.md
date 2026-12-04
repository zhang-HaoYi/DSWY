# communication / python uv 开发手册

> 模块文件：声明 `include/communication/python/uv.hpp`，实现 `src/communication/python/uv.cpp`
> 命名空间：`python`
> 职责：uv（极快 Python 包管理器）命令行封装，含自动发现。
> 交叉：venv 依赖本模块（[venv.md](./venv.md)），底层 [../shell.md](../shell.md)。

## 目录
1. [模块定位](#1-模块定位)
2. [类型定义](#2-类型定义)
3. [API 参考](#3-api-参考)
4. [行为详解](#4-行为详解)
5. [完整示例](#5-完整示例)
6. [常见问题](#6-常见问题)

## 1. 模块定位

`uv()` 把命令字符串拼到 uv 可执行文件后交 `comm::shell` 执行。全局状态 `g_uv_path` 与自动发现配合。

## 2. 类型定义

`python::python_result<T>` = `comm::comm_result<T>`（同 [python.md](./python.md)）。全局 `static std::filesystem::path g_uv_path;`。

## 3. API 参考

```cpp
MYLIB_API std::filesystem::path& get_uv_path();
MYLIB_API python_result<void> set_uv_path(std::filesystem::path path);
MYLIB_API std::string uv(std::string cmd);
```

| API | 行为（与实现一致） |
|---|---|
| `get_uv_path()` | 返回 `g_uv_path` 引用（可被 `get_uv_path()=""` 形式重置） |
| `set_uv_path(path)` | 置 `g_uv_path=path`；跑 `uv("help")`，输出含 `"An extremely fast Python package manager."`→success；否则清空 + 返回 `uv_not_found` |
| `uv(cmd)` | ① `g_uv_path` 空→`auto_discover_uv()`（PowerShell `Get-Command uv ... Source`）；失败→返回 `""`；② 拼 `g_uv_path + " " + cmd`→`comm::shell`；③ 日志开启时打返回 |

`auto_discover_uv`（与实现一致）：`comm::shell("Get-Command uv -ErrorAction SilentlyContinue | Select-Object -ExpandProperty Source")`，去首尾空白，含 `uv` 则 `set_uv_path(该路径)`。

> ⚠️ **`auto_discover_uv` 用 PowerShell 的 `Get-Command`**：这是 Windows/PowerShell 专有语法，依赖 `comm::shell` 在 Windows 走 powershell.exe。POSIX 下该命令不存在，自动发现会失败（返回空）。跨平台请显式 `set_uv_path` 或确保 PATH。

> ⚠️ **`uv()` 不检查退出码**：与 `comm::shell` 一致，非零退出不报错，只返回 stdout。成败需自行解析输出（venv_install_deps 即用 `error` 子串判定）。

## 4. 行为详解

`set_uv_path` 的判定字符串是 uv `help` 输出的固定标语。若 uv 版本变更措辞，`set_uv_path` 会误判 `uv_not_found`（实现事实，同 python 的 `check_python` 模式）。

## 5. 完整示例

```cpp
#include <communication/python/uv.hpp>
int main() {
    auto r = python::set_uv_path("uv");          // 或自动发现：直接 python::uv("pip list")
    if (r.ok()) {
        std::string out = python::uv("venv .venv --python 3.11");
        std::cout << out;
    }
    return 0;
}
```

## 6. 常见问题

- **`set_uv_path` 报 `uv_not_found`**：uv 不在 PATH 或 help 标语不匹配。`python::uv(" --version")` 看是否有输出。
- **Windows 外自动发现失败**：见上文 PowerShell 限制。
