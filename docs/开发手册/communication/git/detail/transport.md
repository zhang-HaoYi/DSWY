# communication / git detail/transport 开发手册

> **定位**：git 三层结构的最底层——`CommandRunner` 执行器抽象（依赖注入点）、`ProcessRunner`（comm::ProcessPipe argv 化执行）、`make_*_argv` 参数构造与校验、`normalize` 结果归一。
> 模块文件：声明 `include/communication/git/detail/transport.hpp`（实现 `src/communication/git/detail/transport.cpp`，T1 已落地）
> 命名空间：`comm::git::detail`（detail 符号跨 TU/单测使用，以 `DSWY_API` 导出，非对外承诺 API）
> 交叉：上层 [git_client.md](../git_client.md)、路径文本 [path_text.md](./path_text.md)、底座 [../../process_pipe.md](../../process_pipe.md)。

## 目录

1. [模块定位](#1-模块定位)
2. [类型定义](#2-类型定义)
3. [CommandRunner（执行器抽象）](#3-commandrunner执行器抽象)
4. [ProcessRunner（默认执行器）](#4-processrunner默认执行器)
5. [argv 构造与归一](#5-argv-构造与归一)
6. [完整示例（mock 注入）](#6-完整示例mock-注入)

## 1. 模块定位

公共头不暴露进程管道细节：本头不引入 communication 的进程管道头，`ProcessRunner` 的实现只在 src 侧 transport.cpp 出现。环境变量与路径均 UTF-8。本目录符号跨 TU（含单测）使用，以 `DSWY_API` 导出（非对外承诺 API），仅 git 子模块内部与单测使用。

## 2. 类型定义

### 2.1 ExecResult

| 字段 | 类型 | 默认 | 说明 |
|---|---|---|---|
| `exit_code` | `unsigned long` | 0 | 子进程退出码 |
| `out` | `std::string` | "" | stdout 原始字节（二进制安全） |
| `err` | `std::string` | "" | stderr 摘要（截断到 2048 字节，用于错误信息） |
| `timed_out` | `bool` | false | 是否因超时被中止 |

## 3. CommandRunner（执行器抽象）

```cpp
class CommandRunner {
public:
    virtual GitResult<ExecResult> run(const std::string& executable,
                                      const std::vector<std::string>& argv,
                                      int timeout_ms,
                                      std::size_t max_output_bytes) = 0;

    virtual GitResult<ExecResult> run_with_progress(const std::string& executable,
                                                    const std::vector<std::string>& argv,
                                                    int timeout_ms,
                                                    std::size_t max_output_bytes,
                                                    const GitProgressFn& on_progress = {});
};
```

纯虚 `run` 为依赖注入点：生产用 `ProcessRunner`；单测注入 mock 记录 argv 并返回脚本化结果，从而在无 git 环境下覆盖参数构造与错误归一化。executable 为空或 argv 为空返回 `invalid_argument`。`run_with_progress` 默认转调 `run` 并忽略回调；需要进度上报的执行器覆盖此方法，`GitClient::clone` / `pull` 在 `options.on_progress` 非空时经此路径逐块回调输出。

## 4. ProcessRunner（默认执行器）

`ProcessRunner::run`（transport.cpp，与实现一致）：

1. timeout_ms ≤ 0 取默认 120000ms；max_output_bytes 为 0 取默认 8 MiB。`run` 转调 `run_with_progress` 并传空回调。
2. `comm::ProcessPipe pipe(executable, argv)` + `set_max_buffer_size(max_output)`；回调非空时挂 `set_output_callback` / `set_error_callback` 到读线程，stdout/stderr 均按到达块逐块上报且不受最大缓冲截断影响（回调异常被捕获）；`start()` 失败 → process_start_failed。
3. 循环 `read_output(20)` 收 stdout：超上限即置 over_limit 中止；`!pipe.is_running() && chunk.empty()` 收尾；到 deadline 置 timed_out。
4. 收尾排空（`read_output(0)`）+ `read_error(0)`（截断到 2048）+ `get_exit_code()` + `pipe.stop()`。
5. over_limit → `output_limit_exceeded`（message 含上限字节数）；否则返回 ExecResult。

不引入文本 shell、不拼接命令行；stdout/stderr 由进程管道读循环排空，避免子进程写满管道缓冲导致死锁。

## 5. argv 构造与归一

```cpp
GitResult<std::vector<std::string>> make_clone_argv(const std::string& url, const std::string& destination, const CloneOptions& options);
GitResult<std::vector<std::string>> make_pull_argv(const std::string& repo_dir, const PullOptions& options);
GitResult<std::vector<std::string>> make_version_argv();
GitResult<void> normalize(const std::string& operation, const ExecResult& value);
```

| 函数 | 规则（与实现一致） |
|---|---|
| `make_clone_argv` | 校验 url/destination 非空且无控制字符、branch 无控制字符（空/控制字符 → invalid_argument）；产出 `clone [--progress] [--bare] [--branch <名>] -- <url> <dest>`——有 `on_progress` 回调时强制 `--progress`（git 默认只在 stderr 为 TTY 时输出进度，ProcessPipe 是非 TTY 管道），位置参数前插 `--` 防以 `-` 开头的地址/目录被当成选项 |
| `make_pull_argv` | 校验 repo_dir 非空且无控制字符；产出 `-C <dir> pull [--progress] [--ff-only]`；有 `on_progress` 时同样强制 `--progress` |
| `make_version_argv` | 产出 `--version` |
| `normalize(operation, value)` | timed_out → `timeout`；exit_code != 0 → `nonzero_exit`（摘要取 stderr，空取 stdout，再空「无输出」，截断 1 KiB）；否则 success |

控制字符判定：C0 区（< 0x20）与 DEL（0x7f）。

## 6. 完整示例（mock 注入）

```cpp
struct FakeRunner : comm::git::detail::CommandRunner {
    std::vector<std::string> last_argv;
    comm::git::GitResult<comm::git::detail::ExecResult> run(
        const std::string&, const std::vector<std::string>& argv, int, std::size_t) override {
        last_argv = argv;
        comm::git::detail::ExecResult r; r.exit_code = 0;
        return comm::git::GitResult<comm::git::detail::ExecResult>::success(r);
    }
};
// comm::git::GitClient client({}, std::make_shared<FakeRunner>());
```

> 实测参考：库级测试 `tests/communication/git/test_git.cpp`（目标 `test_git`）覆盖 argv 构造、normalize 归一、mock 注入与本机 git 真实夹具（无 git 环境跳过真实用例打印 SKIP）。
