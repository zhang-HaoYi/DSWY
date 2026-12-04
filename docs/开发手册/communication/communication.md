# communication / communication 开发手册

> 模块文件：声明 `include/communication/communication.hpp`，实现 `src/communication/core/communication.cpp`
> 命名空间：`comm`　CMake 目标：`mylib_communication`
> 职责：基础进程通信类，子进程创建 + 标准输入/输出管道双向通信 + 超时读取。
> 交叉：返回值 `comm_result<void>` 见 [communication_error.md](./communication_error.md)；高级用法请用 [process_pipe.md](./process_pipe.md)。

## 目录
1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [完整示例](#6-完整示例)
7. [常见问题](#7-常见问题)

## 1. 模块定位

`comm::Communication` 是面向"简单双向管道"的轻量类，适合"启动一个子进程、写命令、读回显"的场景（源码内 README 示例即用它跑交互式 Python）。

| 维度 | `Communication`（本模块） | `ProcessPipe` |
|---|---|---|
| 参数形式 | 单个宽字符串 `args`（整串） | `std::vector<std::string>` argv |
| 流 | stdin + stdout（stderr 合并进 stdout） | stdin + stdout + stderr 三路分离 |
| 读模型 | 调用线程内 `PeekNamedPipe` 轮询，带超时 | 后台读线程 + 缓冲 + 回调 |
| 跨平台 | **仅 Windows 实现，Linux 为占位** | Windows + Linux 完整 |

设计要点（与实现一致）：
1. **PIMPL**：`struct Impl` 在 `.cpp`，持有 `PROCESS_INFORMATION` 与四个管道 HANDLE 及 `return_data` 缓冲；头文件只存 `Impl*`。
2. **stderr 并入 stdout**：`STARTUPINFOW.hStdError = hChildStd_OUT_Wr`，故 `read` 读到的是 stdout+stderr 混合流。
3. **移动可用、拷贝禁用**：`Communication(Communication&&)=default`，拷贝 `=delete`。

> ⚠️ **Linux 平台本类不可用**：`communication.cpp` 在非 Windows 分支的构造函数打印"`Linux implementation not available`"，`write` 直接返回 `internal_error`（"Linux 平台未实现"），`read`/`get_data` 空操作/空串。跨平台代码请改用 `ProcessPipe`。

## 2. 引入方式与依赖

```cpp
#include <communication/communication.hpp>
```

```text
communication.hpp
├── <string> <functional>                       标准库
├── ../config.hpp                               → MYLIB_API
└── communication_error.hpp                     → comm_result<void>（write 返回）
```

实现依赖 `Windows.h`（`CreatePipe`/`SetHandleInformation`/`CreateProcessW`/`PeekNamedPipe`/`ReadFile`/`WriteFile`/`GetExitCodeProcess`）与 `message/print.hpp`。

## 3. 类型定义

| 类型 | 定义位置 | 说明 |
|---|---|---|
| `comm::Communication` | 头 | 进程通信类（PIMPL） |
| `comm_result<void>` | [communication_error.md](./communication_error.md) | `mylib::result<void, communication_error>`，`write` 的返回 |

`Impl` 字段（与源码一致，全部 Windows 实现内部）：

| 字段 | 说明 |
|---|---|
| `pi` (`PROCESS_INFORMATION`) | 子进程/线程信息 |
| `hChildStd_IN_Rd/_Wr` | 子进程 stdin 管道的读/写端 |
| `hChildStd_OUT_Rd/_Wr` | 子进程 stdout（含 stderr）管道的读/写端 |
| `return_data` (`std::string`) | `read` 累积的读取缓冲 |

## 4. API 参考

### 4.1 构造/析构

```cpp
Communication(const std::wstring& exe_path, const std::wstring& args = L"");
~Communication();
```

| 参数 | 说明 |
|---|---|
| `exe_path` | 可执行文件路径（宽字符，UTF-16） |
| `args` | 命令行参数（宽字符串，整串）；空则命令行只有 `exe_path` |

> 构造函数**立即拉起进程**（无独立 `start()`）。流程：建 stdout 管道→设读端不继承→建 stdin 管道→设写端不继承→`CreateProcessW`（`STARTF_USESTDHANDLES`，`hStdError` 指向 stdout 写端）→关闭父进程侧多余句柄（stdin 读端、stdout 写端、线程句柄）。
> ⚠️ **构造失败不抛异常**：任一 `CreatePipe`/`SetHandleInformation`/`CreateProcessW` 失败时调用 `close_handles()` 后 `return`，对象处于"无有效句柄"状态；`is_process_running()` 返回 `false`，`write` 返回 `process_not_running`。调用方需通过 `is_process_running()` 判断启动是否成功。

### 4.2 通信

```cpp
void read(unsigned long timeout_ms = 1000, unsigned long min_bytes = 1);
comm_result<void> write(const std::string& data);
std::string get_data() const;
bool is_process_running() const;
```

| API | 返回 | 处理流程（与实现一致） |
|---|---|---|
| `read(timeout_ms, min_bytes)` | void | ① 清空 `return_data`；② 循环 `PeekNamedPipe` 探测可用字节；③ 可用 ≥`min_bytes` 时 `ReadFile`（单次 ≤10239 字节）追加；④ 无数据 `sleep 5ms`；⑤ 退出条件见"超时判断"；⑥ 进程结束后再 flush 一次剩余数据 |
| `write(data)` | `comm_result<void>` | 无 stdin 写端→`process_not_running`；按 4096 字节分块 `WriteFile`，某块写 0 字节或失败→`write_failed`（message 含 `GetLastError`） |
| `get_data()` | 读缓冲 | 返回上次 `read` 累积的字符串副本 |
| `is_process_running()` | bool | `GetExitCodeProcess==STILL_ACTIVE` |

`read` 的超时判断（与实现一致）：
1. 进程已结束且已有数据 → 继续（收尾）；
2. `total_read > last_data_size`（有新数据）→ 重置计时、继续；
3. 否则 `当前时间 - last_read_time >= timeout_ms` → 停止。

> 💡 即：`timeout_ms` 是"**静默超时**"——只要持续有新数据，读取会一直进行；只有在 `timeout_ms` 内没有新到达数据时才返回。

## 5. 行为详解

### 5.1 单次读取上限

`read` 的 `buffer_size=10240`，每次最多取 `10239` 字节（留 1 字节 `'\0'`）。`min_bytes` 是"至少累积这么多才尝试读"的阈值，不是"读满这么多才返回"——返回与否由静默超时决定。

### 5.2 析构行为

`~Communication()` 调 `close_handles()`：若进程仍在运行且 stdout 读端有效，先 `read(500)`（收尾 500ms 内数据），再关闭四个管道句柄与进程句柄。**不会主动杀进程**——子进程若因等待 stdin 阻塞，析构不会终止它（与 `ProcessPipe::stop()` 的 `TerminateProcess` 不同）。

> ⚠️ 需要确保子进程随对象销毁而退出时，请自行向 stdin 发送退出指令（如交互式解释器的 `exit()`/`\nquit\n`），或改用 `ProcessPipe` 以 `stop()` 强杀。

### 5.3 平台差异

| 平台 | 行为 |
|---|---|
| Windows | 完整（见上） |
| Linux/macOS | 占位实现：构造打印错误、`write`→`internal_error`、`read`/`get_data` 空、`is_process_running()`→`false` |

## 6. 完整示例

```cpp
#include <communication/communication.hpp>
#include <iostream>

int main() {
    // 启动 python 交互解释器（stderr 已并入 stdout）
    comm::Communication proc(L"python.exe", L"-i");
    if (!proc.is_process_running()) {
        std::cerr << "启动失败：python.exe 不存在或无法创建\n";
        return 1;
    }
    if (auto r = proc.write("print('Hello from parent!')\n"); !r.ok()) {
        std::cerr << "写入失败: " << r.error_string() << "\n";
        return 1;
    }
    proc.read(1000);          // 静默 1s 内无新数据即返回
    std::cout << proc.get_data();
    proc.write("exit()\n");   // 主动结束，避免析构后残留解释器
    return 0;
}
// 预期输出：含 "Hello from parent!"
```

## 7. 常见问题

- **`write` 返回 `process_not_running`**：构造时 `CreateProcessW` 失败（无 stdin 写端），或进程已退出致管道关闭。先查 `is_process_running()`。
- **`read` 拿不到数据但进程在跑**：子进程有输出缓冲（如 Python 非 `-u`、C 程序未 `fflush`），未把数据写进管道。启动参数加 `-u` 或让子进程行缓冲。
- **析构后子进程还活着**：本类析构不杀进程（见 §5.2）。改用 `ProcessPipe::stop()`，或构造 `Communication` 时不要 `detach` 语义地用完即发退出命令。
- **Linux 上完全无效**：设计如此，本类未做 Linux 实现。

## 待确认清单

- [ ] `read` 中 `ERROR_IO_PENDING` 被当作"继续"处理、其余 `PeekNamedPipe` 错误码 `break`，实际异步 IO 场景是否触发未单独验证。
