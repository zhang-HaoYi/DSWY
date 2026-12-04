# communication / python python 开发手册

> 模块文件：声明 `include/communication/python/python.hpp`，实现 `src/communication/python/python.cpp`
> 命名空间：`python`　CMake 目标：python 子模块（依赖 communication）
> 职责：Python 环境检测、设置、脚本执行（全局单路径）。
> 交叉：虚拟环境 [venv.md](./venv.md)、包管理 [uv.md](./uv.md)、类型 [types.md](./types.md)；底层 [../shell.md](../shell.md)。

## 目录
1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [完整示例](#6-完整示例)
7. [常见问题](#7-常见问题)

## 1. 模块定位

`python` 命名空间提供基于全局状态 `g_python_path` 的 Python 环境管理（单环境）。脚本执行走 `comm::shell`（一次性，无交互）。

## 2. 引入方式与依赖

```cpp
#include <communication/python/python.hpp>
```
依赖：`config.hpp`、`../communication_error.hpp`、`<filesystem>`；实现含 `venv.hpp`、`uv.hpp`、`communication/shell.hpp`、`message/print.hpp`。

## 3. 类型定义

| 别名 | 定义 | 说明 |
|---|---|---|
| `python::python_result<T>` | `comm::comm_result<T>` | = `mylib::result<T, communication_error>` |

全局状态：`static std::filesystem::path g_python_path;`（进程内单例）。

## 4. API 参考

```cpp
MYLIB_API std::filesystem::path get_python_path();
MYLIB_API bool check_python();
MYLIB_API python_result<void> set_python(std::filesystem::path python_path);
MYLIB_API std::string python_run(std::filesystem::path py_path);
```

| API | 返回 | 行为（与实现一致） |
|---|---|---|
| `get_python_path()` | 当前路径 | 读 `g_python_path`（未设置为空） |
| `check_python()` | bool | `g_python_path` 空→false；否则 `comm::shell(g_python_path + " -h")`，输出含 `"[option] ... [-c cmd | -m mod | file | -]"` 即视为正常 |
| `set_python(path)` | result | ① 置 `g_python_path=path`；② `check_python()`；③ 失败→清空 + 返回 `python_not_found`（message 含路径）；④ 成功返回 success |
| `python_run(py_path)` | stdout 字符串 | `check_python()` 假→返回 `""`；否则 `comm::shell(g_python_path + " " + py_path)` |

> ⚠️ **`check_python` 依赖 `python -h` 的固定帮助文本**：判定靠 `python -h` 输出包含特定子串（`"[option] ... [-c cmd | -m mod | file | -]"`）。Python 版本/发行版若改动 usage 行措辞会导致误判为"环境不存在"。这是实现事实，不是文档约定。

## 5. 行为详解

### 5.1 执行模型

`python_run` 是"单次执行、无交互"：把脚本路径拼到 `python` 命令后交给 `comm::shell`，返回全部 stdout。不捕获 stderr（`comm::shell` 用 `_popen` 只读 stdout，PowerShell 的 stderr 不进结果）。脚本若抛异常，错误不会回传到 `python_run` 的返回值，进程退出码也不返回。

### 5.2 全局单环境的并发

`g_python_path` 是进程级全局，`set_python` 影响所有调用方；多线程并发 `set_python`/`python_run` 存在竞态。需要多环境并存请用 [venv.md](./venv.md) 的新 API（`venv_env` 句柄，无全局）。

## 6. 完整示例

```cpp
#include <communication/python/python.hpp>
#include <iostream>

int main() {
    auto r = python::set_python("python");          // 从 PATH 找
    if (!r.ok()) { std::cerr << "设置失败: " << r.error_string() << "\n"; return 1; }
    std::string out = python::python_run("hello.py");
    std::cout << out;
    return 0;
}
```

## 7. 常见问题

- **`set_python` 返回 `python_not_found`**：路径不可执行或 `python -h` 输出不含判定子串（见 §4 警告）。试 `python3` 或显式绝对路径。
- **脚本错误看不见**：`python_run` 只回 stdout；调试请用 `comm::shell` 手动加 `2>&1` 或改用 `ProcessPipe`。
- **中文输出乱码**：底层 `comm::shell` 窄字符，Windows 下受代码页影响；非 ASCII 场景参考 [../shell.md](../shell.md) 与 venv 新 API（用 `shell_w`）。
