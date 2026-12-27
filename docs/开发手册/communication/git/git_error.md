# communication / git git_error 开发手册

> **定位**：git 子模块领域错误枚举、`GitResult<T>` 别名、ADL 中文描述、`operator<<` 与 `to_dswy_error`（旧名 `to_mylib_error` 别名转发）。
> 模块文件：`include/communication/git/git_error.hpp`（header-only，无对应 `.cpp`）
> 命名空间：`comm::git`
> 交叉：使用方 [git_client.md](./git_client.md)。

## 目录

1. [模块定位](#1-模块定位)
2. [类型定义](#2-类型定义)
3. [常见问题](#3-常见问题)

## 1. 模块定位

与 adb/docker 同构的错误模型：`GitResult<T> = dswy::result<T, GitError>`，第一项 `success = 0`。`error_message(GitError)` 经 ADL 被 `dswy::result` 的 `error_string()` 找到，输出模块级中文描述。

## 2. 类型定义

### 2.1 GitError 枚举

| 枚举值 | 中文描述 | 典型触发 |
|---|---|---|
| `success` | 成功 | 正常 |
| `git_not_found` | 未找到 git 可执行文件 | 路径解析全失败（显式/DSWY_GIT_PATH/PATH 均未命中） |
| `git_path_invalid` | git 路径无效（不存在或不是文件） | 显式/环境变量路径非法、路径编码非法 |
| `invalid_argument` | 参数非法 | 空参数/控制字符/路径文本无法解码 |
| `process_start_failed` | 子进程创建失败 | ProcessPipe 启动失败 |
| `process_io_failed` | 管道读写失败 | 管道错误 |
| `timeout` | 命令执行超时 | 超过 `exec_timeout_ms` |
| `nonzero_exit` | 子进程返回非零退出码 | git 命令失败（message 含 stderr 摘要，截断到 1 KiB） |
| `output_limit_exceeded` | 输出超上限 | 输出 > `max_output_bytes`（已中止子进程） |
| `destination_exists` | clone 目标已存在且非空 | git 不允许克隆进非空目录（目标不是目录同码） |
| `not_a_repository` | 目标不是 git 工作区（缺少 .git） | pull 目标目录无效（.git 为文件或目录均可） |
| `internal_error` | 内部错误 | 客户端未初始化、目录检查/遍历失败、未知异常等兜底 |

> 💡 `operator<<(ostream&, GitError)` 输出 `error_message(e)` + ` (整数)`；枚举 12 值（含 success）。

## 3. 常见问题

- **`destination_exists` 何时返回**：`clone` 目标目录已存在且非空、或存在但不是目录（`git_client.cpp` 的 ensure_clone_destination 前置校验，不浪费子进程启动）。
- **`invalid_argument` 含「路径文本无法解码」**：见 [detail/path_text.md](./detail/path_text.md) 的 UTF-8→path 解码失败路径（严格 UTF-8 → CP_ACP 显式解码 → 空 path）。
- **`nonzero_exit` 的摘要**：取 stderr（空则取 stdout、再空则「无输出」），截断到 1 KiB 进 message。
