# communication / process_pipe 开发手册

> 模块文件：声明 `include/communication/process_pipe.hpp`，实现 `src/communication/core/process_pipe.cpp`（Windows + Linux 双实现）
> 命名空间：`comm`　CMake 目标：`mylib_communication`
> 职责：高级进程管道类，支持异步读写、回调、stdout/stderr 多路复用，是 communication 分支所有外部程序封装的传输底座。
> 交叉：错误码见 [communication_error.md](./communication_error.md)；分支约定见 [README.md](./README.md)。

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [完整示例](#6-完整示例)
7. [常见问题](#7-常见问题)

## 1. 模块定位

`comm::ProcessPipe` 是 communication 分支的主力进程管理类，与基础类 `comm::Communication` 的分工：

| 维度 | `ProcessPipe`（本模块） | `Communication` |
|---|---|---|
| 命令行参数 | `std::vector<std::string>` argv，逐参数转义 | 单个宽字符串 `args`，整串传给 `CreateProcessW` |
| 流 | stdin/stdout/stderr 三管道 | stdin/stdout 两管道，stderr 合并到 stdout |
| 读模型 | 后台读线程 + 缓冲 + 条件变量 + 回调 | 调用线程内 `PeekNamedPipe` 轮询 |
| 返回 | `comm_result<void> start()`、`int write()` | `comm_result<void> write()` |
| Linux | fork/execvp/poll 完整实现 | 占位，返回 `internal_error` |

设计要点（与实现一致）：

1. **PIMPL**：`struct Impl` 隐藏在 `.cpp`，头文件不含平台头；移动语义有效、禁止拷贝。
2. **三管道独立**：stdout、stderr 各一条管道，读线程用 `WaitForMultipleObjects`（Win）/`poll`（Linux）同时监听，避免互相阻塞。
3. **argv 安全**：`init/start` 不拼接 shell 文本，逐参数 `escape_arg` 转义后用 `CreateProcessW`/`execvp` 直接拉起，杜绝命令注入。
4. **回调非强制**：可同时设回调（实时消费）与 `read_output`（轮询消费），二者读同一缓冲。

## 2. 引入方式与依赖

```cpp
#include <communication/process_pipe.hpp>
```

头文件内部相对引入：

```text
process_pipe.hpp
├── <string> <vector> <thread> <mutex> <atomic> <memory> <functional>   标准库
├── config.hpp                  → MYLIB_API 导出宏
└── communication_error.hpp     → comm_result<void>（start 返回类型）
```

实现依赖：Windows 用 `Windows.h`（`CreatePipe`/`CreateProcessW`/`WaitForMultipleObjects`/`PeekNamedPipe`），Linux 用 `unistd.h`/`sys/wait.h`/`poll.h`/`fcntl.h`；日志经 `message/print.hpp` 的 `print(MES::_*, ...)`。链接目标 `mylib_communication`（PUBLIC 依赖 `mylib_message`）。

## 3. 类型定义

| 类型 | 定义 | 说明 |
|---|---|---|
| `OutputCallback` | `std::function<void(const std::string&)>` | 每收到一批 stdout 数据回调一次（非整行，按管道块） |
| `ErrorCallback` | `std::function<void(const std::string&)>` | 每收到一批 stderr 数据回调一次 |
| `ExitCallback` | `std::function<void(unsigned long)>` | 进程退出时回调，携带退出码 |

`Impl` 关键默认值（与源码一致，仅 Windows/Linux 共有项）：

| 字段 | 默认值 | 说明 |
|---|---|---|
| `read_buffer_size` | 10240 | 单次读取缓冲；`init()` 实际设为 `max_buffer_size + 32` |
| `max_buffer_size` | `10*1024*1024`（10 MiB） | 输出缓冲上限；超出则整块清空（见 §5） |
| `max_read_size` | `20*1024*1024`（20 MiB） | 单次 `ReadFile` 上限 |
| `is_running` | `false` | 原子标志，读线程与 `stop()` 协作 |
| `detached` | `false` | `detach()` 后置位，`stop()` 据此跳过杀进程 |

## 4. API 参考

### 4.1 构造与初始化

```cpp
ProcessPipe();
ProcessPipe(const std::string& executable_path,
            const std::vector<std::string>& args = {},
            const std::string& working_dir = "");
void init(const std::string& executable_path,
          const std::vector<std::string>& args = {},
          const std::string& working_dir = "");
```

| 参数 | 类型 | 说明 |
|---|---|---|
| `executable_path` | `const std::string&` | UTF-8 可执行文件路径 |
| `args` | `const std::vector<std::string>&` | argv 参数（不含程序名），逐参数转义 |
| `working_dir` | `const std::string&` | 工作目录；空 = 继承父进程当前目录 |

> ⚠️ **Linux `init()` 会先 `stop()`**（源码 `ProcessPipe::init` 首行调用 `stop()`），对运行中的对象重新 `init` 会终止旧进程；Windows 版 `init` 仅重置句柄字段，不主动 join 旧线程。跨平台 `init` 前请自行确保已 `stop()`。

### 4.2 生命周期

```cpp
comm_result<void> start();
void stop();
void detach();
bool is_process_alive() const;
bool is_running() const;
unsigned long get_exit_code() const;
void* get_process_handle() const;
```

| API | 成功 | 失败 | 处理流程（与实现一致） |
|---|---|---|---|
| `start()` | `comm_result<void>::success()` | `process_start_failed` | ① 持锁；② 若 `is_running` 直接失败"进程已在运行中"；③（Linux）`executable_path` 空→`executable_not_found`；④ 建 stdin/stdout/stderr 三管道；⑤ 构命令行 + `escape_arg`（Win）/argv 数组（Linux）；⑥ `CreateProcessW`（Win，`CREATE_NO_WINDOW`）/`fork`+`execvp`（Linux）；⑦ 关父进程继承端；⑧ 置 `is_running=true` 并起后台读线程 |
| `stop()` | void | — | ① 持锁；② 若 `detached`：置 `is_running=false`、join 读线程、关句柄但**不杀进程**，返回；③ 若未运行：仅确保 join 读线程；④ 否则：置 `is_running=false`、关 stdin 写端、join 线程；⑤ `WaitForSingleObject(1000)`，超时 `TerminateProcess`（Linux `kill`/`waitpid`）；⑥ 关全部句柄 |
| `detach()` | void | — | 置 `detached=true`、`is_running=false`；把读线程所有权转移出锁后再 join（避免持锁 join 死锁）；关管道句柄；**释放进程句柄但不杀进程**，进程在后台继续 |
| `is_process_alive()` | `true` | `false` | Win `GetExitCodeProcess==STILL_ACTIVE`；Linux `kill(pid,0)==0` |
| `get_exit_code()` | 存储的退出码 | 0 | 优先读 `exit_code` 原子；未存则查 `GetExitCodeProcess`/`waitpid(WNOHANG)`；信号终止返回 `128+signo` |
| `get_process_handle()` | 进程 HANDLE | `nullptr` | 仅暴露原始句柄，供高级用法 |

### 4.3 数据读写

```cpp
int write(const std::string& data);
int write(const char* buffer, size_t size);
std::string read_output(int timeout_ms = 0);
std::string read_error(int timeout_ms = 0);
void set_max_buffer_size(size_t max_bytes);
void set_read_buffer_size(size_t size);
void set_output_callback(OutputCallback callback);
void set_error_callback(ErrorCallback callback);
void set_exit_callback(ExitCallback callback);
```

| API | 返回 | 行为（与实现一致） |
|---|---|---|
| `write(buffer, size)` | 写入字节数；`-1` 失败 | 持锁；`!is_running` 或 stdin 写端失效→`-1`；`WriteFile` 失败→`-1`。`write(string)` 转调本重载 |
| `read_output(timeout_ms)` | 缓冲内容（并清空）；空→`""` | `timeout_ms>0`：条件变量等待该时长内非空，超时返回 `""`；`timeout_ms==0`：缓冲空立即返回 `""`。返回即清空 `output_buffer` |
| `read_error(timeout_ms)` | 同上（stderr） | 同 `read_output`，作用于 `error_buffer` |
| `set_max_buffer_size` | void | 改 `max_buffer_size`（需 `start()` 前设置才影响 `init` 算的 `read_buffer_size`） |

> ⚠️ **`read_output`/`read_error` 是"取出并清空"语义**：同一批输出只能读一次。与回调共存时，回调已把数据投递给 `output_callback`，但缓冲仍累积，二者读到的是同一份累积内容。
>
> ⚠️ **缓冲溢出会整块丢弃**：读线程在 `output_buffer.size()+data.size() > max_buffer_size` 时执行 `output_buffer.clear()`（不是逐帧淘汰），然后写入新数据；即"超出上限 → 清空 → 仅保留最新一批"。持续高频输出的场景应优先用回调消费，不要依赖 `read_output` 轮询（详见 adb.md 的泵线程方案）。

## 5. 行为详解

### 5.1 后台读线程模型

`start()` 成功后会启动一个 `std::thread` 读循环：

```text
读线程主循环
├── 每轮 WaitForMultipleObjects(2, {OUT_Rd, ERR_Rd}, FALSE, 100ms)
│   ├── WAIT_OBJECT_0        → 读 stdout（read_pipe_data）
│   ├── WAIT_OBJECT_0+1      → 读 stderr
│   └── WAIT_TIMEOUT         → 检查进程是否已退出（每 ~50 轮打一条 DBG 日志）
├── read_pipe_data：PeekNamedPipe 取可读字节数 → ReadFile →
│   加锁 append 到 output_buffer → notify → 触发 output_callback（如有）
├── PeekNamedPipe 返回 FALSE 表示写端已关（进程退出）→ 视为管道断开
├── 进程退出后 flush_pipes() 读尽残留 → 置 is_running=false → 触发 exit_callback
```

> 💡 `bytes_avail==0`（无数据）**不等于** EOF：子进程仍在运行、只是暂时没输出时保持句柄继续等待；真正的断开以 `PeekNamedPipe` 返回 FALSE（写端全部关闭）为准。源码注释明确：若在无数据时关闭句柄，子进程后续输出会堆在管道无人读取，导致前端日志空白。

### 5.2 命令行转义与编码

Windows 路径（与实现一致）：

1. `executable_path` 与各 arg 经 `escape_arg`：双引号转 `\"`，引号前的连续反斜杠加倍；
2. 拼成 `"prog" "arg1" "arg2" ...`；
3. `utf8_to_wide`（`MultiByteToWideChar(CP_UTF8)`）转宽字符；
4. `CreateProcessW` 执行，`CREATE_NO_WINDOW` 隐藏控制台。

Linux 路径：直接以 `execvp(executable_path, argv)` 传 argv 数组，不经 shell，无引号转义需求；父进程 fd 设 `FD_CLOEXEC` 防泄漏。

### 5.3 平台差异

| 平台 | start | 读 | detach | 限制 |
|---|---|---|---|---|
| Windows | `CreateProcessW` + 三匿名管道 | `WaitForMultipleObjects` 读线程 | 关句柄不杀进程 | `working_dir` 空传 `nullptr` |
| Linux/macOS | `fork` + `pipe` + `execvp` | `poll` 读线程 | 进程脱离 | `executable_path` 空即失败 |

### 5.4 线程安全

- `start/stop/detach/write/init/set_*callback/set_max_buffer_size/set_read_buffer_size` 均持 `impl_->mutex`。
- `read_output/read_error` 各持独立 `output_mutex`/`error_mutex`。
- `is_running()`/`is_process_alive()`/`get_exit_code()`/`get_process_handle()` 不加锁（读原子/简单查询），任意线程可调。

## 6. 完整示例

### 6.1 典型：启动并收集一次性输出

```cpp
#include <communication/process_pipe.hpp>
#include <iostream>

int main() {
    comm::ProcessPipe pipe("ping.exe", {"-n", "2", "127.0.0.1"});
    if (auto r = pipe.start(); !r.ok()) {
        std::cerr << "启动失败: " << r.error_string() << "\n";   // ping.exe 不存在→"进程启动失败"
        return 1;
    }
    std::string out = pipe.read_output(3000);   // 等最多 3s
    std::cout << out;
    pipe.stop();                                 // 析构也会 stop
    return 0;
}
// 预期输出：ping 的中文回显文本
```

### 6.2 进阶：回调实时消费长任务

```cpp
#include <communication/process_pipe.hpp>
#include <iostream>

int main() {
    comm::ProcessPipe pipe("python.exe", {"-u", "train.py"});   // -u 关闭 python 缓冲
    pipe.set_output_callback([](const std::string& chunk) {
        std::cout << "[stdout] " << chunk;     // 按管道块到达，非保证整行
    });
    pipe.set_exit_callback([](unsigned long code) {
        std::cout << "[exit] code=" << code << "\n";
    });
    if (!pipe.start().ok()) return 1;

    // 长任务期间进程持续输出；这里不主动 read_output，避免与回调争用缓冲
    while (pipe.is_process_alive()) {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    pipe.stop();
    return 0;
}
```

### 6.3 错误处理范式

```cpp
comm::ProcessPipe pipe;
pipe.init("cmd.exe", {"/c", "dir"});
if (auto r = pipe.start(); !r.ok()) {
    switch (r.error()) {
        case comm::communication_error::process_start_failed:
            std::cerr << "管道/进程创建失败: " << r.message() << "\n";  // message 含 GetLastError
            break;
        case comm::communication_error::executable_not_found:           // 仅 Linux 空路径分支
            std::cerr << "可执行文件路径为空\n";
            break;
        default:
            std::cerr << r.error_string() << "\n";
    }
    return 1;
}
int n = pipe.write("echo hi\n");
if (n < 0) std::cerr << "写入失败（进程可能已退出）\n";
```

## 7. 常见问题

- **`start()` 返回 `process_start_failed`**：先看 `r.message()` 里的 `GetLastError`。常见原因：① 进程已在运行（需先 `stop()`）；② 可执行文件不存在或路径错；③ 创建管道句柄失败。`ProcessPipe` 不校验可执行文件是否存在，路径错会以 `CreateProcessW` 失败（错误码 2）呈现。
- **`read_output` 总是空**：① 进程没输出；② 数据已被回调消费但 `timeout_ms=0` 时缓冲恰好为空；③ 子进程有缓冲（如 Python 默认块缓冲）——加 `-u` 或设置环境变量 `PYTHONUNBUFFERED=1`。
- **进程停不掉**：`stop()` 等 1s 后 `TerminateProcess` 强杀；若调用前已 `detach()`，则 `stop()` 不会杀进程（设计如此）。要杀已脱离的进程，需自行用 `get_process_handle()` 拿到句柄（但 `detach()` 会关闭句柄，故脱离后无法再杀）。
- **中文输出乱码**：`read_output` 返回的是子进程原始字节；Windows 控制台代码页（GBK）下 `cmd.exe`/`dir` 等输出非 UTF-8。要让子进程输出 UTF-8，启动它前先设控制台 `chcp 65001` 或在子进程内处理编码。
- **高频输出丢数据**：见 §4.3 缓冲溢出整块清空。改用回调，或调大 `set_max_buffer_size`。
- **数据事件日志刷屏**：默认关闭；置环境变量 `MYLIB_PIPE_TRACE=1` 打开逐事件 DBG，且同类 ≥1s 限流（`pipe_trace_gate`）。`WAIT_TIMEOUT` 的 ~5s 一条日志与错误日志不受该开关影响。

## 待确认清单

- [ ] `max_read_size=20MiB` 在单次 `flush_pipes` 中是否可能因 `buffer.resize(bytes_avail)` 造成大内存峰值，未做专项压测。
- [ ] Linux 实现中 `working_dir` 是否通过 `chdir`（子进程内）生效，本轮未在 Linux 环境运行验证，结论依源码分支描述。
