# communication / git git_config 开发手册

> **定位**：git 可执行路径解析与校验入口——显式 > `MYLIB_GIT_PATH` > PATH；解析入口全部 try/catch，绝不向调用方抛出。
> 模块文件：声明 `include/communication/git/git_config.hpp`（实现 `src/communication/git/git_config.cpp`，T1 已落地）
> 命名空间：`comm::git`
> 交叉：被 [git_client.md](./git_client.md) 用于绑定路径；错误 [git_error.md](./git_error.md)；同构参考 [../adb/adb_config.md](../adb/adb_config.md)。

## 目录

1. [模块定位](#1-模块定位)
2. [API 参考](#2-api-参考)
3. [完整示例](#3-完整示例)
4. [常见问题](#4-常见问题)

## 1. 模块定位

与 adb 侧 `resolve_adb_path` 同构：提供 git 路径解析两件套。实现要点（与 `git_config.cpp` 一致）：

- 显式路径优先且**非法不回退**（直接 `git_path_invalid`），避免 PATH 中另一个可执行文件被静默使用。
- 环境变量 `MYLIB_GIT_PATH`（Windows 侧 `_wgetenv` 宽字符读取，经 path_text 转 UTF-8；POSIX `getenv`）。
- PATH 搜索：Windows 按 `;` 分段（剥引号）、找 `git.exe`，宽字符路径直接构造不经过窄串转换；POSIX 按 `:` 分段、找 `git`。
- 全程 try/catch：文件系统异常归 `git_path_invalid`（解析阶段）或 `internal_error`（其他），绝不抛给调用方。
- 命中来源经 `MES::_log` 记 `<git>` 状态行（显式 / 环境变量 / PATH 三种来源都有日志）。

## 2. API 参考

```cpp
GitResult<void> validate_git_executable(const std::string& path);
GitResult<std::string> resolve_git_path(const std::string& explicit_path);
```

| API | 成功 | 失败 | 规则（与实现一致） |
|---|---|---|---|
| `validate_git_executable(path)` | success | `git_path_invalid`（message 含原因） | path 非空（空 → 「git 路径为空」）、能经 path_text 解码（两路都失败 → 编码非法）、存在且为普通文件 |
| `resolve_git_path(explicit_path)` | 解析后 UTF-8 路径 | `git_path_invalid` / `git_not_found` | ① `explicit_path` 非空优先，非法直接失败不回退（message 前缀「显式 git 路径」语义）；② `MYLIB_GIT_PATH`（非法失败不回退 PATH）；③ PATH 搜索（Windows `git.exe`、POSIX `git`）；全部未命中 → `git_not_found` |

> ⚠️ **`resolve_git_path` 无默认实参**（区别于 adb 侧的 `explicit_path=""` 默认值）：调用方需显式传参（可传空串表示走环境变量/PATH）。

## 3. 完整示例

```cpp
auto p = comm::git::resolve_git_path("");            // 走 MYLIB_GIT_PATH > PATH
if (p.ok()) std::cout << p.value() << "\n";          // git.exe 绝对路径
auto bad = comm::git::resolve_git_path("D:/没有/git.exe");
// bad.error()==git_path_invalid，不回退
```

## 4. 常见问题

- **Windows 查找名**：`git.exe`（宽字符 PATH 搜索）；POSIX 为 `git`。
- **显式非法不回退**：`explicit_path` 给出但无效时直接 `git_path_invalid`，不继续 PATH 搜索（与 adb 一致的「显式优先且严格」）。
- **带引号的 PATH 项**：Windows 侧自动剥首尾引号后参与搜索。
