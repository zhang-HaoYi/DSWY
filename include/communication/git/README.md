# communication / git —— git clone/pull 通讯封装

> 位置：`include/communication/git/`（公共头）+ `src/communication/git/`（实现，细节在 `detail/`）
> 命名空间：`comm::git`（detail 层在 `comm::git::detail`）
> CMake 目标：`dswy_communication_git`（`dswy_add_library`，PUBLIC 依赖 `communication` + `message`，不链接任何 UI/示例目标）

## 模块概述

本模块以 **git CLI + argv 数组子进程**（`comm::ProcessPipe`，不经文本 shell、不拼命令行字符串）为唯一传输手段，提供 **clone / pull 子集**，供上层（如灵枢 `--install llama` 把 llama.cpp clone 到 `%TEMP%/lingshu/<git名称>`）复用：

| 能力 | 入口 | 说明 |
|------|------|------|
| 克隆 | `GitClient::clone(url, destination, options)` | 目标目录由调用方传入；已存在且非空直接报 `destination_exists`，不启动子进程 |
| 更新 | `GitClient::pull(repo_dir, options)` | `git -C <dir> pull`；目标缺 `.git` 直接报 `not_a_repository` |
| 诊断 | `GitClient::version()` / `git_path()` / `set_git_path()` | `git --version`；路径解析「显式 > `DSWY_GIT_PATH` > PATH」 |

设计要点：

- **三层结构**：上层门面（`GitClient`：PIMPL，组合执行器）→ 执行层（`detail/transport`：`CommandRunner` 抽象 + `ProcessRunner` 默认实现 + `make_*_argv` 纯函数 + `normalize` 错误归一化）→ 路径层（`GitConfig` 解析 + `detail/path_text` UTF-8 ↔ path 唯一转换）。
- **统一错误模型**：`GitError` + ADL `error_message` + `GitResult<T> = dswy::result<T, GitError>`；超时 → `timeout`，非零退出 → `nonzero_exit`（message 含 stderr 摘要）。
- **扩展点**：后续加 fetch/checkout/tag 时「同客户端新增方法 + 同名 options 结构只增字段」，既有 `clone`/`pull` 签名不变，调用方无需修改；本阶段只实现 clone/pull。
- **依赖注入**：执行器是 `detail::CommandRunner` 抽象，单测可注入 mock（无 git 环境也能覆盖参数构造与错误归一化）；生产路径固定用 `ProcessRunner`。

## 最小开始

### 构建方式

在仓库根（`<build树>` 换成你的构建目录，如 `build`）：

```bash
# 只编库目标
cmake --build <build树> --config Release --target dswy_communication_git

# 编库级测试（连带编库）
cmake --build <build树> --config Release --target test_git

# 跑库级测试（CTest 退出码 0 = 全部通过）
ctest --test-dir <build树> -C Release -R "^test_git$" --output-on-failure
```

### 最小可运行示例

```cpp
// main.cpp：clone 一个仓库并 pull 一次（目标目录由调用方给定）
#include "communication/git/git_client.hpp"

#include <iostream>
#include <string>

int main() {
    comm::git::GitClient client;                       // git_path 空 = 自动解析
    const std::string dest =
        "C:/Users/me/AppData/Local/Temp/lingshu/llama.cpp";   // 上层约定 %TEMP%/lingshu/<git名称>

    if (auto cloned = client.clone("https://github.com/ggml-org/llama.cpp", dest); !cloned.ok()) {
        std::cerr << "clone 失败: " << cloned.error_string() << "\n";   // 中文原因
        return 1;
    }
    if (auto pulled = client.pull(dest); !pulled.ok()) {
        std::cerr << "pull 失败: " << pulled.error_string() << "\n";
        return 1;
    }
    std::cout << client.version().value_or("git 不可用") << "\n";       // git version x.y.z
    return 0;
}
```

预期输出（本机装有 git 时）：

```
git version 2.51.0.windows.2
```

## 核心类与函数表

| 类型 / 函数 | 头文件 | 关键成员 | 说明 |
|-------------|--------|----------|------|
| `GitError` | `git_error.hpp` | 十二项枚举 | 模块领域错误；`error_message()` 经 ADL 输出中文描述 |
| `GitResult<T>` | `git_error.hpp` | `ok()` / `value()` / `error_string()` | 统一返回类型 |
| `GitConfig` | `git_types.hpp` | `git_path`、`exec_timeout_ms`、`max_output_bytes` | 执行层配置；超时默认 120 s、输出上限默认 8 MiB |
| `CloneOptions` | `git_types.hpp` | `branch`、`bare` | clone 选项；留扩展位（只增字段不改签名） |
| `PullOptions` | `git_types.hpp` | `ff_only` | pull 选项；留扩展位 |
| `validate_git_executable` / `resolve_git_path` | `git_config.hpp` | — | 路径校验与解析「显式 > `DSWY_GIT_PATH` > PATH」 |
| `GitClient` | `git_client.hpp` | `clone()`、`pull()`、`version()`、`git_path()`、`set_git_path()` | 门面（PIMPL，不可拷贝、可移动）；构造第二参数可注入执行器 |
| `detail::CommandRunner` | `detail/transport.hpp` | `run()` | 执行器抽象（mock 注入点） |
| `detail::ProcessRunner` | `detail/transport.hpp` | `run()` | `comm::ProcessPipe` argv 化默认实现（超时/输出上限/摘要截断） |
| `detail::make_clone_argv` / `make_pull_argv` / `make_version_argv` | `detail/transport.hpp` | — | argv 构造 + 参数校验（纯函数，可单测；位置参数前插 `--`） |
| `detail::normalize` | `detail/transport.hpp` | — | 执行结果 → `timeout` / `nonzero_exit` / 成功 |
| `detail::path_text` | `detail/path_text.hpp` | `from_utf8()` / `to_utf8()` | UTF-8 ↔ `std::filesystem::path` 唯一转换入口（窄串直接构造 path 被禁止） |

### 错误码速查

| `GitError` | 触发场景 | 映射 `dswy::error_code` |
|-------------|----------|--------------------------|
| `git_not_found` | 显式/环境变量/PATH 均未命中 git | `not_found` |
| `git_path_invalid` | 路径为空、不存在、非普通文件、无法解码 | `invalid_argument` |
| `invalid_argument` | 参数为空或含控制字符、路径文本无法解码 | `invalid_argument` |
| `process_start_failed` / `process_io_failed` | 子进程创建/读写失败 | `io_error` |
| `timeout` | 超过 `GitConfig::exec_timeout_ms` 被中止 | `timeout` |
| `nonzero_exit` | git 返回非零退出码（message 含 stderr 摘要） | `io_error` |
| `output_limit_exceeded` | 输出超过 `max_output_bytes` | `io_error` |
| `destination_exists` | clone 目标已存在且非空（或不是目录） | `already_exists` |
| `not_a_repository` | pull 目标不存在/不是目录/缺 `.git` | `not_found` |
| `internal_error` | 库内兜底错误（客户端未初始化、目录检查/遍历失败、未知异常） | `internal_error` |

## 文件结构树

```
include/communication/git/
├── git_client.hpp       # 门面：clone / pull / version / 路径绑定（PIMPL）
├── git_config.hpp       # 路径解析与校验入口（显式 > DSWY_GIT_PATH > PATH）
├── git_error.hpp        # GitError / GitResult / error_message / to_dswy_error（旧名 to_mylib_error 别名转发）
├── git_types.hpp        # GitConfig / CloneOptions / PullOptions
├── README.md            # 本文件
└── detail/              # 实现细节头（跨 TU/单测使用故以 DSWY_API 导出，非对外承诺 API；公共头不得包含）
    ├── path_text.hpp    # UTF-8 ↔ path 唯一转换入口
    └── transport.hpp    # 执行器抽象 / argv 构造 / 错误归一化

src/communication/git/
├── git_config.cpp       # 路径解析实现（PATH 宽字符搜索）
├── git_client.cpp       # 门面实现（目录前置校验 + 执行链）
└── detail/
    └── transport.cpp    # ProcessRunner（ProcessPipe）+ argv 构造 + normalize

tests/communication/git/
├── CMakeLists.txt       # dswy_add_simple_test(test_git communication_git debug_test)
└── test_git.cpp         # 库级测试（debug::test，本机 git fixture + mock 执行层）
```

## 使用示例

```cpp
#include "communication/git/git_client.hpp"

// 1) 默认客户端：clone 到调用方给定目录（argv 化，不经文本 shell）
comm::git::GitClient client;
comm::git::CloneOptions options;
options.branch = "master";                 // 可选：指定分支（默认用远端默认分支）
auto cloned = client.clone("E:/mirror/llama.cpp",
                           "C:/Temp/lingshu/llama.cpp", options);
if (!cloned.ok()) {
    return 1;                              // cloned.error_string() 给出中文原因
}

// 2) pull：目标必须是含 .git 的工作区
comm::git::PullOptions pull_options;
pull_options.ff_only = true;               // 可选：仅快进
auto pulled = client.pull("C:/Temp/lingshu/llama.cpp", pull_options);

// 3) 路径绑定与诊断
client.set_git_path("E:/Environment/Git/bin/git.exe");   // 显式绑定，非法直接报错不回退
std::cout << client.git_path() << "\n";
```

## 依赖关系

| 方向 | 内容 |
|------|------|
| 依赖 | `communication`（`comm::ProcessPipe` 进程管道）、`message`（日志，经 communication 传递） |
| 被依赖 | 无（不参与 communicate 分发/注册器；供上层应用按需链接） |
| 明确不引入 | 不引入 libgit2 / 新增 vcpkg 依赖；不交付 python；不建远端网络重试与凭据管理 |

## 注意事项

- **目标目录由调用方传入**：模块不硬编码任何克隆目录；上层按 `%TEMP%/lingshu/<git名称>` 约定拼路径（方案 C6），本库只做校验与执行。
- **只做 clone/pull 子集**：fetch/checkout/tag 等后续以新增方法落地，options 结构只增字段，既有调用方签名不受影响。
- **argv 化纪律**：全部子进程经 `comm::ProcessPipe` 的 argv 数组启动，绝不拼 shell 字符串；`clone` 的位置参数前插 `--`，以 `-` 开头的地址/目录不会被误判为选项。
- **前置校验省子进程**：clone 目标非空、pull 目标缺 `.git` 都在库内判定并返回明确错误，不会启动 git 进程。
- **路径编码纪律**：Windows 下所有路径文本经 `detail/path_text` 显式 UTF-8 → 宽字符解码，禁止窄串直接构造 `std::filesystem::path`（避免 locale 相关崩溃）。
- **超时预算**：`GitConfig::exec_timeout_ms` 默认 120 s，覆盖大仓库首次 clone；按需调大，超时返回 `timeout` 并中止子进程。
- **日志**：库内日志走 message 模块 `MES::_log` / `MES::_war`（默认控制台不输出，由日志管理器归档）；调用方不要为本库另建日志文件。
- **无 git 环境**：`resolve_git_path` 返回 `git_not_found`；库级测试在无 git 时跳过真实夹具用例（打印 SKIP，不算失败），mock 执行层用例不依赖 git。
- **公共头约束**：公共头不包含 `detail/` 实现头（`git_client.hpp` 仅前置声明 `detail::CommandRunner`）；detail 头符号跨 TU（含单测）使用，以 `DSWY_API` 导出（非对外承诺 API）。
- **测试资源**：fixture 仓库建在系统临时目录并随用例清理，不落仓库内；测试不访问任何远端网络仓库。
