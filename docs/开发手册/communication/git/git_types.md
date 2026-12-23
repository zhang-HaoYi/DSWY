# communication / git git_types 开发手册

> **定位**：git 子模块的配置、操作选项与进度回调类型，不引入进程/路径/执行细节。
> 模块文件：`include/communication/git/git_types.hpp`（header-only，无对应 `.cpp`）
> 命名空间：`comm::git`
> 交叉：使用方 [git_client.md](./git_client.md)、错误 [git_error.md](./git_error.md)。

## 目录

1. [模块定位](#1-模块定位)
2. [类型定义](#2-类型定义)
3. [进度回调用法](#3-进度回调用法)

## 1. 模块定位

仅含轻量类型，字符串按 UTF-8 解释（Windows 下实现经 `detail/path_text` 转宽字符）。扩展点约定：后续新增 fetch/checkout/tag 等操作只增字段与新方法，**不改动既有 clone/pull 方法签名**，调用方无需修改；选项结构字段只增不删不改语义。

## 2. 类型定义

### 2.1 GitProgressFn

| 类型 | 定义 | 说明 |
|---|---|---|
| `GitProgressFn` | `std::function<void(const std::string&)>` | 命令输出进度回调；参数为 git 子进程单块输出文本（stdout/stderr 均逐块上报）；空回调表示不上报；按块触发，不受 `GitConfig::max_output_bytes` 截断影响 |

### 2.2 GitConfig

| 字段 | 类型 | 默认 | 说明 |
|---|---|---|---|
| `git_path` | `std::string` | "" | git 路径；空=「显式 > `MYLIB_GIT_PATH` > PATH」解析 |
| `exec_timeout_ms` | `int` | 120000 | 单次 git 命令默认超时（clone 大仓库需较长预算） |
| `max_output_bytes` | `std::size_t` | 8 MiB | 单次命令输出上限 |

### 2.3 CloneOptions

| 字段 | 类型 | 默认 | 说明 |
|---|---|---|---|
| `branch` | `std::string` | "" | 指定分支；空=远端默认分支 |
| `bare` | `bool` | false | 是否克隆为裸仓库 |
| `on_progress` | `GitProgressFn` | 空 | 输出进度回调；空=不上报（供上层展示下载进度） |

### 2.4 PullOptions

| 字段 | 类型 | 默认 | 说明 |
|---|---|---|---|
| `ff_only` | `bool` | false | 仅允许快进合并（`git pull --ff-only`） |
| `on_progress` | `GitProgressFn` | 空 | 输出进度回调；空=不上报（供上层展示下载进度） |

对应 argv 落法（[detail/transport.md](./detail/transport.md)）：branch → `--branch <名>`、bare → `--bare`、ff_only → `--ff-only`；选项为空/默认时不生成对应开关。`on_progress` 不参与 argv 构造，只在执行层逐块回调输出。

## 3. 进度回调用法

| 要点 | 口径 |
|---|---|
| 触发时机 | `GitClient::clone` / `GitClient::pull` 执行期间，git 子进程 stdout 与 stderr 每到达一块即触发一次 |
| 回调内容 | 原始输出块文本（含换行，未做行切分或进度百分比解析）；上层按需解析 `Receiving objects` 等进度行 |
| 输出上限 | `GitConfig::max_output_bytes` 只约束 `ExecResult` 缓冲与子进程中止，已发出的回调保留 |
| 异常与线程 | 回调在进程管道读线程触发；实现会捕获回调抛出的异常，避免影响读线程；回调内不宜长时间阻塞 |

> 说明：类名已按现码大驼峰（`GitConfig`/`CloneOptions`/`PullOptions`）；本头为 header-only 纯类型册，无实现行为可核对项。
