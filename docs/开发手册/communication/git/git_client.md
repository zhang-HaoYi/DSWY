# communication / git git_client 开发手册

> **定位**：git 客户端门面——git 路径解析、clone、pull、version；以 git CLI 为唯一传输手段，全部 argv 化启动子进程，不经文本 shell。
> 模块文件：声明 `include/communication/git/git_client.hpp`（实现 `src/communication/git/git_client.cpp`，T1 已落地）
> 命名空间：`comm::git`
> 交叉：配置/选项 [git_types.md](./git_types.md)、错误 [git_error.md](./git_error.md)、路径解析 [git_config.md](./git_config.md)、执行层 [detail/transport.md](./detail/transport.md)、路径文本 [detail/path_text.md](./detail/path_text.md)、源码侧 README `include/communication/git/README.md`。

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [进度上报](#5-进度上报)
6. [完整示例](#6-完整示例)
7. [常见问题](#7-常见问题)

## 1. 模块定位

`GitClient`（PIMPL，不可拷贝、可移动）是 comm 反哺模块的上层入口。能力边界（本阶段只做 clone/pull 子集）：

| 已实现 | 明确不做 | 扩展点 |
|---|---|---|
| clone（克隆到调用方给定目录）、pull（更新已克隆工作区）、version | fetch/checkout/tag/branch 管理、远端网络重试、凭据管理 | 新操作=「同客户端新增方法 + 同名 options 结构增字段」；既有 clone/pull 签名不变 |

执行链：argv 构造（`detail::make_clone_argv` 等）→ 目录前置校验（clone 目标非空 / pull 目标缺 .git）→ 路径解析（git_config）→ 执行器（注入的 mock 或默认 `ProcessRunner`）→ 错误归一化（`detail::normalize`）。

## 2. 引入方式与依赖

```cpp
#include <communication/git/git_client.hpp>
```
依赖：`git_config.hpp`、`git_error.hpp`、`git_types.hpp`、`<memory> <string>`；公共头不暴露进程管道/线程池（仅前置声明 `detail::CommandRunner`）。

## 3. 类型定义

- `GitConfig`/`CloneOptions`/`PullOptions` 见 [git_types.md](./git_types.md)。
- git 路径解析优先级：`GitConfig::git_path` > `MYLIB_GIT_PATH` > PATH；显式非法不回退。

## 4. API 参考

```cpp
explicit GitClient(GitConfig config = {}, std::shared_ptr<detail::CommandRunner> runner = nullptr);
GitResult<void> clone(const std::string& url, const std::string& destination, const CloneOptions& options = {});
GitResult<void> pull(const std::string& repo_dir, const PullOptions& options = {});
GitResult<std::string> version();
std::string git_path() const;
GitResult<void> set_git_path(const std::string& path);
```

| API | 处理流程（与 `src/communication/git/git_client.cpp` 一致） |
|---|---|
| 构造 | `config`：执行层配置；`runner`：执行器注入（空=默认 `ProcessRunner`；单测传 mock）。未初始化（移动后）调用返回 `internal_error` |
| `clone(url, destination, options)` | ① make_clone_argv 校验参数（空/控制字符 → invalid_argument）；② 目标目录前置校验：已存在且非空→`destination_exists`（存在但不是目录同码），不存在或存在但为空放行；③ 路径解析；④ 执行器跑 `git clone -- [url] [dest]`（分支/裸仓库按 options 拼开关；`options.on_progress` 逐块上报输出）；⑤ normalize 归一（非零 → nonzero_exit，message 含 stderr 摘要；失败另记 MES 警告） |
| `pull(repo_dir, options)` | ① make_pull_argv；② 前置校验：目录必须存在且含 `.git`（文件或目录均可，兼容子模块/工作树），否则 `not_a_repository`；③ 路径解析 + 执行 `git -C <dir> pull [--ff-only]`（`options.on_progress` 逐块上报输出）；④ normalize 同上 |
| `version()` | `git --version` 的 stdout 去首尾空白，形如 `git version 2.51.0.windows.2` |
| `git_path()` | 已解析路径（未配置且解析失败为空串） |
| `set_git_path(path)` | 绑定 git 可执行（经 validate_git_executable：非空且普通文件，否则 git_path_invalid） |

> ⚠️ **路径约定**：克隆目标目录由调用方传入（上层灵枢按 `%TEMP%/lingshu/<git名称>` 约定拼路径），模块本身**不硬编码任何目标目录**。

## 5. 进度上报

`clone` / `pull` 的公开签名未变；上层通过 options 的 `on_progress` 字段（`GitProgressFn`）接收进度，不设置时与旧版行为完全一致。

| 项 | 口径 |
|---|---|
| 回调来源 | git 子进程的 stdout 与 stderr 均挂到进程管道读线程，按输出到达块逐块触发 |
| 回调参数 | 单块原始输出文本（含换行，未做行切分）；git clone 的 `Cloning into` / `Receiving objects` 等进度文本主要走 stderr |
| 输出上限 | `GitConfig::max_output_bytes` 仅影响 `ExecResult` 缓冲与超限中止，已发出的回调不丢失 |
| 异常隔离 | 回调抛出的异常被捕获，不影响读线程排空管道 |
| 单测注入 | mock 执行器覆盖 `detail::CommandRunner::run_with_progress` 即可按块投递进度，无须真实 git |

## 6. 完整示例

```cpp
#include <communication/git/git_client.hpp>
#include <iostream>

int main() {
    comm::git::GitClient client;
    comm::git::CloneOptions options;
    options.on_progress = [](const std::string& chunk) {
        std::cout << chunk << std::flush;
    };
    auto cloned = client.clone("https://github.com/ggml-org/llama.cpp",
                               "C:/Users/me/AppData/Local/Temp/lingshu/llama.cpp", options);
    if (!cloned.ok()) { std::cerr << cloned.error_string() << "\n"; return 1; }
    client.pull("C:/Users/me/AppData/Local/Temp/lingshu/llama.cpp");
    return 0;
}
```

预期输出：clone 过程中逐块打印 git 输出（如 `Cloning into ...`、`Receiving objects: ...`），完成后 `pull` 正常执行；移除 `options.on_progress` 即回到静默模式。

## 7. 常见问题

- **非 ASCII 路径报 `invalid_argument`**：路径文本经 `detail::path_text::from_utf8` 解码失败（见 [detail/path_text.md](./detail/path_text.md)）。
- **clone 报 `destination_exists`**：git 不允许克隆进非空目录；半截残目录由调用方先清理（灵枢 `--install llama` 判定表即此口径）。
- **超时/输出上限**：`GitConfig::exec_timeout_ms` 默认 120s、`max_output_bytes` 默认 8 MiB；clone 大仓库按需调大；进度回调不受输出上限截断影响。
- **进度回调不触发**：确认回调挂在 `CloneOptions::on_progress` / `PullOptions::on_progress` 上，且执行器为默认 `ProcessRunner` 或已覆盖 `run_with_progress` 的 mock；命令未实际启动（前置校验失败）时不会触发回调。
- **日志**：库内走 `MES::_log` / `MES::_war`（`<git>` 前缀），默认控制台不输出。
