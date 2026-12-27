# communication / adb detail/transport 开发手册

> 模块文件：声明 `include/communication/adb/detail/transport.hpp`，实现 `src/communication/adb/detail/transport.cpp`
> 命名空间：`comm::adb::detail`（detail 符号跨 TU/单测使用，以 `DSWY_API` 导出，非对外承诺 API）
> 职责：adb 下层传输——只经 `comm::ProcessPipe` + adb CLI，提供一次性 argv 执行（exec/exec-out/exec-in）与持久 shell 会话（ack 哨兵）。
> 交叉：被 [adb_session.md](../adb_session.md) 使用；转义 [escape.md](./escape.md)；分支总览 [../../README.md](../../README.md)。

## 1. 模块定位

公共头不得暴露进程管道/线程池细节：本头只前置声明 Impl。环境变量与路径均 UTF-8。detail 符号跨 TU（含单测）使用，以 `DSWY_API` 导出（非对外承诺 API）。

## 2. 类型定义

### 2.1 exec_options / exec_result

`exec_options`：`timeout_ms`（0=`adb_config::exec_timeout_ms`）、`max_output_bytes`（0=用 config）、`strip_cr`（文本模式 `\r\n`→`\n`）。

`exec_result`：`exit_code/out（原始 stdout）/err（stderr 摘要，截断）/timed_out`。

## 3. adb_transport API

```cpp
static adb_result<adb_transport> create(adb_config config);
const adb_config& config() const;  const std::string& adb_path() const;  bool ready() const;
std::vector<std::string> global_args() const;      // 当前只有 "-s <serial>"
adb_result<exec_result> run(const std::string& executable, const std::vector<std::string>& argv,
                            const exec_options& = {}, const std::string* stdin_data = nullptr) const;
adb_result<exec_result> exec(const std::vector<std::string>& argv, const exec_options& = {}) const;
adb_result<std::string> exec_out(const std::vector<std::string>& argv, const exec_options& = {}) const;
adb_result<exec_result> exec_in(const std::vector<std::string>& argv, const std::string& stdin_data,
                                const exec_options& = {}) const;
shell_session create_shell() const;                // 创建未启动会话
adb_result<shell_session> open_shell() const;      // 创建并启动 adb shell 会话
```

| API | 说明（与实现一致） |
|---|---|
| `create(config)` | 解析 adb 路径 + 校验 serial；adb_path 空按环境变量/PATH |
| `run(exe, argv, opts, stdin_data)` | 执行任意可执行文件（单测复用）；`stdin_data` 非空则启动后写子进程 stdin |
| `exec(argv)` | adb shell（文本），逐参数设备侧转义，输出剥 `\r`；非零→`nonzero_exit`（含 stderr 摘要） |
| `exec_out(argv)` | adb exec-out（原始二进制），非零→`nonzero_exit` |
| `exec_in(argv, data)` | adb exec-in，向设备命令 stdin 写 data |
| `open_shell()` | 创建并启动 adb shell 会话 |

> ⚠️ **`run` 的 stdin_data 无半关闭**：ProcessPipe 不提供 stdin 半关闭接口，使用 `stdin_data` 时远端命令必须消费完预期数据后自行退出（如 `head -c N`），否则超时。建议 stdin_data < 64 KiB。

## 4. shell_session（持久 shell）

```cpp
shell_session();
adb_result<void> start(const adb_transport& transport);
adb_result<void> start_with(const std::string& executable, const std::vector<std::string>& argv,
                            const adb_config& config = {});
adb_result<std::string> run_batch(const std::vector<std::vector<std::string>>& commands, int timeout_ms = 0);
void close(); bool running() const; int restart_count() const;
std::uint64_t last_write_us() const; const std::string& last_error() const;
```

协议（与实现一致）：每条命令写成 `{ <cmd>; } 2>/dev/null; echo <ack_token>$?\n`，读 stdout 直到整行==`ack_token` 或 `ack_token+<码>`，返回该行之前的输出（剥 `\r`）；退出码非 0 → `nonzero_exit`。adb shell 默认 `-T` 关 PTY（`prefer_no_pty`），故设备不回显哨兵。ack 超时自动重启会话并重试一次（`max_shell_restarts`）。

| run_batch 失败 | 条件 |
|---|---|
| `invalid_argument` | 某参数含控制字符/NUL/CR/LF |
| `shell_not_running` | 会话未运行 |
| `shell_ack_timeout` | ack 超时且重启仍失败 |

> 💡 `last_write_us()`：最近一条命令写 stdin 的耗时（微秒，通常个位数），用于「库侧 submit 开销」与「设备侧执行开销」分界——端到端延迟几乎全来自设备执行。

## 5. 命令安全（C4，与实现一致）

- 一律 argv 数组（`comm::ProcessPipe`），**禁止** `comm::shell()`/文本拼接/`popen`/`fgets`；
- `exec/exec_in` 逐项拒绝 NUL/CR/LF/控制字符，逐项设备侧 POSIX 单引号转义，单条命令 ≤ 64 KiB；
- 二进制流走 `exec-out`；持久 shell 剥 `\r`、设备侧 stderr 重定向。

## 6. 完整示例

```cpp
auto tr = comm::adb::detail::adb_transport::create(cfg);   // cfg: adb_path+serial
auto r = tr->exec_out({"getprop","ro.build.version.sdk"});
// r.value().out == "34\n"
auto sh = tr->open_shell();
if (sh.ok()) {
    auto out = sh->run_batch({{"ls","/sdcard"}});          // 复用一条常驻 shell
}
```
