# communication / git git_types 开发手册

> **定位**：git 子模块的配置与操作选项 POD 结构，不引入进程/路径/执行细节。
> 模块文件：`include/communication/git/git_types.hpp`（header-only 纯 POD，无对应 `.cpp`）
> 命名空间：`comm::git`
> 交叉：使用方 [git_client.md](./git_client.md)、错误 [git_error.md](./git_error.md)。

## 目录

1. [模块定位](#1-模块定位)
2. [类型定义](#2-类型定义)

## 1. 模块定位

仅含轻量结构，字符串按 UTF-8 解释（Windows 下实现经 `detail/path_text` 转宽字符）。扩展点约定：后续新增 fetch/checkout/tag 等操作只增字段与新方法，**不改动既有 clone/pull 方法签名**，调用方无需修改。

## 2. 类型定义

### 2.1 GitConfig

| 字段 | 类型 | 默认 | 说明 |
|---|---|---|---|
| `git_path` | `std::string` | "" | git 路径；空=「显式 > `MYLIB_GIT_PATH` > PATH」解析 |
| `exec_timeout_ms` | `int` | 120000 | 单次 git 命令默认超时（clone 大仓库需较长预算） |
| `max_output_bytes` | `std::size_t` | 8 MiB | 单次命令输出上限 |

### 2.2 CloneOptions

| 字段 | 类型 | 默认 | 说明 |
|---|---|---|---|
| `branch` | `std::string` | "" | 指定分支；空=远端默认分支 |
| `bare` | `bool` | false | 是否克隆为裸仓库 |

### 2.3 PullOptions

| 字段 | 类型 | 默认 | 说明 |
|---|---|---|---|
| `ff_only` | `bool` | false | 仅允许快进合并（`git pull --ff-only`） |

对应 argv 落法（[detail/transport.md](./detail/transport.md)）：branch → `--branch <名>`、bare → `--bare`、ff_only → `--ff-only`；选项为空/默认时不生成对应开关。

> 说明：类名已按现码大驼峰（`GitConfig`/`CloneOptions`/`PullOptions`）；本头为 header-only 纯类型册，无实现行为可核对项。
