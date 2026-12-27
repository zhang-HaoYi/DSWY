# communication / communication_error 开发手册

> 模块文件：`include/communication/communication_error.hpp`（header-only，无对应 `.cpp`）
> 命名空间：`comm`　CMake 目标：`dswy_communication`
> 职责：communication 模块统一领域错误枚举、返回值别名、ADL 中文描述与到 `dswy::error_code` 的映射。
> 交叉：使用方见 [process_pipe.md](./process_pipe.md)、[communication.md](./communication.md)、[python.md](./python/python.md)、[ffmpeg_wrapper.md](./ffmpeg/ffmpeg_wrapper.md)、[whisper_wrapper.md](./whisper/whisper_wrapper.md)。

## 1. 模块定位

本头把 communication 模块从"bool/异常混用"统一迁移到 `dswy::result<T, E>`。它定义：

- `enum class communication_error` —— 领域错误码；
- `template<typename T> using comm_result = dswy::result<T, communication_error>` —— 统一返回别名；
- `error_message(communication_error)` —— ADL 重载，返回中文描述；
- `to_dswy_error(communication_error)` —— 映射为项目级通用 `dswy::error_code`（旧名 `to_mylib_error` 在别名区内联转发）。

> 说明：子模块 adb / docker 各自定义独立错误枚举（`adb_error` / `docker_error`），不复用本枚举；python/ffmpeg/whisper 复用本 `comm_result`。aria2 不使用 `result`，错误经 `comm::detail::throw_error` 抛 `std::runtime_error`。

## 2. 引入方式与依赖

```cpp
#include <communication/communication_error.hpp>
```
```text
communication_error.hpp
├── ../dswy/result.hpp    → dswy::result<T,E> / dswy::error_code
└── <string>
```

## 3. 类型定义

### 3.1 communication_error 枚举

| 枚举值 | 中文描述（`error_message`） | `to_dswy_error` 映射 | 典型触发 |
|---|---|---|---|
| `success` | 成功 | `success` | 正常返回 |
| `process_not_running` | 进程未运行 | `io_error` | `Communication::write`/`ProcessPipe::write` 管道未就绪 |
| `write_failed` | 写入失败 | `io_error` | `WriteFile` 失败/写 0 字节 |
| `read_failed` | 读取失败 | `io_error` | 读取错误 |
| `process_start_failed` | 进程启动失败 | `io_error` | 管道/`CreateProcessW`/`fork`/`execvp` 失败 |
| `executable_not_found` | 可执行文件未找到 | `not_found` | Linux `start` 空路径 |
| `python_not_found` | Python 环境未找到 | `not_found` | `set_python` 校验失败 |
| `venv_creation_failed` | 虚拟环境创建失败 | `io_error` | venv 创建命令失败 |
| `venv_not_found` | 虚拟环境未找到 | `not_found` | 删除/使用不存在 venv |
| `venv_delete_failed` | 虚拟环境删除失败 | `io_error` | 删除命令失败 |
| `uv_not_found` | uv 包管理器未找到 | `not_found` | `set_uv_path` 校验失败 |
| `ffmpeg_not_found` | FFmpeg 未找到 | `not_found` | 未检测到 ffmpeg/ffprobe |
| `media_probe_failed` | 媒体文件探测失败 | `io_error` | ffprobe 失败 |
| `download_failed` | 下载失败 | `io_error` | aria2/whisper 模型下载失败 |
| `model_not_found` | 模型未找到 | `not_found` | whisper 模型缺失 |
| `whisper_not_available` | Whisper 不可用 | `not_found` | runtime 不存在 |
| `aria2_not_available` | aria2 不可用 | `not_found` | aria2c 缺失/无法启动 |
| `docker_not_available` | Docker 不可用 | `not_found` | docker 可执行缺失 |
| `docker_command_failed` | Docker 命令执行失败 | `io_error` | 命令非零退出 |
| `rpc_error` | RPC 调用错误 | `io_error` | aria2 RPC 失败 |
| `internal_error` | 内部错误 | `internal_error` | Linux `Communication` 占位等 |

> 第一项必须为 `success = 0`（`dswy::result` 的 `is_success(E)` 默认据此判定）。`error_message` 的 `default` 分支返回"未知通信错误"。

### 3.2 comm_result<T>

`dswy::result<T, communication_error>` 通用接口：`ok()` / `has_value()` / `value()` / `value_or()` / `error()` / `message()` / `error_string()`；静态构造 `result<T>::success(value)` / `result<T>::failure(err, msg)`。`error_string()` 经 ADL 取本文件 `error_message()` 的中文描述。

## 4. 完整示例

```cpp
#include <communication/communication_error.hpp>

comm::comm_result<int> parse(const std::string& s) {
    if (s.empty())
        return comm::comm_result<int>::failure(comm::communication_error::invalid_argument /* 注意：本枚举无 invalid_argument */, "空串");
    return comm::comm_result<int>::success(std::stoi(s));
}
// 实际可用错误码见 §3.1；本枚举无 invalid_argument，参数类错误请选最贴近项或用 internal_error。
```

## 5. 常见问题

- **为何 adb/docker 不用本枚举**：它们是独立子模块命名空间，各有 `adb_error`/`docker_error`，错误语义更细（如 `shell_ack_timeout`、`unsupported_platform`）。本枚举服务于 core 与复用 `comm_result` 的 python/ffmpeg/whisper。
- **`to_dswy_error` 用途**：把领域错误降级为通用 `dswy::error_code`，供跨模块的通用错误处理；旧名 `to_mylib_error` 在别名区内联转发；多数场景直接 `result.error()` 更精确。

## 待确认清单

- [ ] 枚举未提供 `invalid_argument`，调用方需参数错误时需自行选取映射项；是否需要补充该值属库设计决策，本手册仅记录现状。
