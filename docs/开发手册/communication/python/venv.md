# communication / python venv 开发手册

> 模块文件：声明 `include/communication/python/venv.hpp`，实现 `src/communication/python/venv.cpp`
> 命名空间：`python`
> 职责：Python 虚拟环境创建/检测/删除；两套 API——旧（全局单例）与新（无状态多环境）。
> 交叉：`set_python`/`python_run` 见 [python.md](./python.md)，`uv` 见 [uv.md](./uv.md)，底层 [../shell.md](../shell.md)。

## 目录
1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [旧版兼容接口](#6-旧版兼容接口)
7. [完整示例](#7-完整示例)
8. [常见问题](#8-常见问题)

## 1. 模块定位

新 API（`venv_check/venv_create/venv_install_deps/venv_run`）无全局状态，用 `venv_env` 句柄支持多环境并存，底层依赖 uv。旧 API（`set_venv/venv_exist/delete_venv`）维持向后兼容，操作全局 `g_venv_path`。

## 2. 类型定义

### 2.1 venv_env（新 API 句柄）

| 字段 | 类型 | 说明 |
|---|---|---|
| `path` | `filesystem::path` | 环境根目录 |
| `python_path` | `filesystem::path` | 环境内 python 可执行文件路径 |
| `valid()` | `bool` | `!python_path.empty()` |

环境内 python 的相对位置 `resolve_python_in_venv`：Windows `path/Scripts/python.exe`，POSIX `path/bin/python`。

## 3. API 参考（新 API）

```cpp
MYLIB_API bool venv_check(const std::filesystem::path& path);
MYLIB_API venv_env venv_create(const std::filesystem::path& path, const std::string& python_version = "");
MYLIB_API bool venv_install_deps(const venv_env& env, const std::vector<std::string>& dependencies);
MYLIB_API std::string venv_run(const venv_env& env, const std::string& script_path, const std::vector<std::string>& args = {});
```

| API | 行为（与实现一致） |
|---|---|
| `venv_check(path)` | 空→false；解析 `.../python`，不存在→false；否则 `comm::shell_w("\"<py>\" -c \"print('this is python')\"")`，输出含 `this is python` 为真 |
| `venv_create(path, ver)` | 空 path→返回 `{path,""}`（invalid）；已 `venv_check`→直接给 python 路径；否则 `uv(" venv <path> --seed"[+" --python <ver>"])` 后再 check；仍失败→invalid |
| `venv_install_deps(env, deps)` | `!env.valid()` 或 deps 空→true（no-op）；拼 `uv("pip install d1 d2 ...")`；输出含 `ERROR`/`error`→false，否则 true |
| `venv_run(env, script, args)` | `!env.valid()`→`""`；拼 `"<py>" "<script>" "<arg>"...` 交 `comm::shell`；`catch(std::exception)`→`""` |

> ⚠️ **`venv_create` 用 `uv venv --seed`**：`--seed` 让 venv 内含 pip，后续 `uv pip install` 才工作。若未装 uv，`venv_create` 仍会返回 invalid（`uv()` 返回空）。先确认 [uv.md](./uv.md) 可用。

## 4. 行为详解

### 4.1 新旧 API 的 shell 差异

- `venv_check`（新）用 **`comm::shell_w`（cmd.exe，宽字符）**——避开 PowerShell 引号嵌套与中文路径问题（源码注释明确）。
- 旧 `venv_exist` 用 **`comm::shell`（PowerShell）**——同样跑 `<py> -c "print('this is python')"`，但解释器不同。

> 💡 这意味着含中文/空格路径下，旧 API 可能因 PowerShell 引号问题误判环境不存在；新 API 更稳。迁移建议优先新 API。

### 4.2 venv_install_deps 的失败判定

靠子串匹配 `ERROR`/`error`，**存在误判**：若包名或正常输出含 `error`（如某包描述），会被判失败。这是实现事实，调用方需结合返回值谨慎处理。

## 5. 旧版兼容接口

| API | 说明 |
|---|---|
| `get_venv_path()` | 返回全局 `g_venv_path` 引用 |
| `get_venv_python_path()` | `g_venv_path / g_python_venv_path`（旧相对布局） |
| `venv_exist(path="")` | path 空用全局；跑 `<py> -c "print('this is python')"`，命中则（path 非空时）顺带设 `g_venv_path=path` 返回 true |
| `set_venv(path, python_path)` | path 空默认 `.venv`；已存在→success；否则 `uv venv`（带/不带 `--python`）创建，失败→`venv_creation_failed` |
| `delete_venv()` | 不存在→success（顺带清 uv 路径）；否则 shell 执行删除（Windows `rm -r -fo`，POSIX `rm -rf`），删后仍存在→`venv_delete_failed` |

> ⚠️ 旧 `set_venv` 不带 `--seed`（新 `venv_create` 带），创建的 venv 可能不含 pip，影响后续 `pip install`。这是两套 API 的真实差异。

## 6. 完整示例

```cpp
#include <communication/python/venv.hpp>
#include <iostream>

int main() {
    auto env = python::venv_create(".venv", "3.11");
    if (!env.valid()) { std::cerr << "venv 创建失败\n"; return 1; }
    if (!python::venv_install_deps(env, {"numpy","pandas"}))
        std::cerr << "部分依赖安装失败\n";
    std::string out = python::venv_run(env, "train.py", {"--epochs","3"});
    std::cout << out;
    return 0;
}
```

## 7. 常见问题

- **`venv_create` 一直 invalid**：uv 不可用或网络受限无法拉 python。先 `python::set_uv_path("uv")` 验证（uv.md）。
- **删除 venv 失败**：Windows 下 `rm -r -fo` 依赖 PowerShell 的 `rm`(Remove-Item) 别名；若被策略禁用，旧 `delete_venv` 会判 `venv_delete_failed`。
- **`venv_install_deps` 误报失败**：输出含 `error` 子串即误判（见 §4.2）。
