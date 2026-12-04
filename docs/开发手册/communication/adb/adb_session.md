# communication / adb adb_session 开发手册

> 模块文件：声明 `include/communication/adb/adb_session.hpp`，实现 `src/communication/adb/adb_session.cpp`
> 命名空间：`comm::adb`　CMake 目标：`mylib_communication_adb`
> 职责：一台设备一条会话——生命周期状态机 + 命令直传（shell/exec-out/exec-in）安全 + push/pull/install + 惰性组件访问（screen/touch/ui）。
> 交叉：[adb_config.md](./adb_config.md)、[adb_error.md](./adb_error.md)、[screen_stream.md](./screen_stream.md)、[touch_input.md](./touch_input.md)、[ui_inspector.md](./ui_inspector.md)、[detail/transport.md](./detail/transport.md)。

## 目录
1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [完整示例](#6-完整示例)
7. [常见问题](#7-常见问题)

## 1. 模块定位

`adb_session` 是单设备命令门面，组合传输层（detail/adb_transport）与持久 shell 会话（detail/shell_session），并惰性持有 `screen_stream`/`touch_input`/`ui_inspector`。

设计要点（与实现一致）：
1. **状态机**：`created → bound → ready → closed/failed`（见 §3.1）。
2. **命令一律 argv 化**：`shell/exec_out/exec_in` 只接 `vector<string>`，逐项校验（NUL/换行/控制字符）+ 设备侧 POSIX 单引号转义，**不经文本 shell**。
3. **惰性组件不自动 start/connect**：`screen()/touch()/ui()` 创建并缓存对象，但不启动流/连接设备。

## 2. 引入方式与依赖

```cpp
#include <communication/adb/adb_session.hpp>   // umbrella：含 screen_stream/touch_input/ui_inspector
```
依赖 `adb_config.hpp`/`adb_error.hpp`/`adb_types.hpp` 及三个组件头。链接 `mylib_communication_adb`（PUBLIC `communication`+`runtime`）。

## 3. 类型定义

### 3.1 session_state

`created(0)/bound/ready/closed/failed`。`session_state_name()` 给短名。

### 3.2 session_options

| 字段 | 默认 | 说明 |
|---|---|---|
| `adb_path` | "" | 空=「显式 > MYLIB_ADB_PATH > PATH」 |
| `serial` | "" | 空=不追加 `-s` |
| `command_timeout_ms` | 10000 | 控制类命令（get-state/connect/version/devices）超时 |
| `io_timeout_ms` | 15000 | IO 类（shell 批 ack / exec-out / exec-in / push / pull / install）超时 |
| `allow_raw_shell` | false | 是否允许 raw 字符串入口（须配合逐次 `allow_unsafe`） |
| `auto_connect` | true | serial 含 `:` 且离线时自动 `adb connect`（仅重试一次） |
| `verify_device` | true | bind 后用 `get-state` 确认设备为 device |

### 3.3 transfer_options

| 字段 | 默认 | 说明 |
|---|---|---|
| `timeout_ms` | 0 | 0=用 `session_options::io_timeout_ms` |
| `create_parent_dirs` | true | pull 时自动建本地父目录 |

### 3.4 session_stats

`commands/failures/shell_restarts/pushes/pulls/installs`（计数）+ `state` + `last_error`（中文，成功不清空）。

## 4. API 参考

```cpp
adb_result<void> bind();
void close();
session_state state() const noexcept;
bool is_ready() const noexcept;
bool is_closed() const noexcept;
std::string last_error() const;
session_stats stats() const;

adb_result<std::string> shell(const std::vector<std::string>& argv);
adb_result<std::string> shell_raw(const std::string& raw, bool allow_unsafe);
adb_result<std::string> exec_out(const std::vector<std::string>& argv);
adb_result<std::string> exec_in(const std::vector<std::string>& argv, const std::string& data);
adb_result<void> push(const std::string& local, const std::string& remote, const transfer_options& = {});
adb_result<void> pull(const std::string& remote, const std::string& local, const transfer_options& = {});
adb_result<void> install(const std::string& apk, bool replace = true);

adb_result<std::shared_ptr<screen_stream>> screen();
adb_result<std::shared_ptr<touch_input>> touch();
adb_result<std::shared_ptr<ui_inspector>> ui();
```

| API | 成功 | 失败 | 流程（与实现一致） |
|---|---|---|---|
| `bind()` | void | 见下 | 解析路径 → 校验 serial → `auto_connect`（TCP 且离线先 connect）→ `get-state`（`verify_device`）；失败置 `failed`；`closed`→`invalid_state`；已 `ready` 幂等成功 |
| `close()` | void | — | 幂等；停持久 shell 与惰性组件 |
| `shell(argv)` | stdout（剥 `\r`，不含 ack） | `invalid_argument`/`shell_*` | 持久 shell（`-T`），argv 逐项校验 + 设备侧单引号转义 |
| `shell_raw(raw, allow_unsafe)` | 原样执行结果 | `unsafe_raw_forbidden` | 唯一不转义入口；`allow_raw_shell` 与 `allow_unsafe` **同时为真**才放行，均写审计日志 |
| `exec_out(argv)` | 原始 stdout 字节 | `nonzero_exit`/超时 | 二进制安全（不经 PTY） |
| `exec_in(argv, data)` | 执行结果 | 同 exec_out | 把 data 写入设备命令 stdin |
| `push(local, remote)` | void | `invalid_argument` | 本地路径经 `from_utf8→to_utf8` 归一进 argv；远端原样；失败带 stderr 摘要 |
| `pull(remote, local)` | void | 同上 | 父目录自动建（可关 `create_parent_dirs=false`） |
| `install(apk, replace)` | void | `invalid_argument` | APK 必须存在且普通文件；本地路径同样归一 UTF-8 进 argv |
| `screen()/touch()/ui()` | 组件 shared_ptr | 配置错误 | 惰性创建并缓存，不自动 start/connect |

## 5. 行为详解

### 5.1 shell 协议（detail/shell_session，与实现一致）

每条命令写成 `{ <device command>; } 2>/dev/null; echo <ack_token>$?\n`，读 stdout 直到整行==`ack_token` 或 `ack_token<码>`，返回该行之前的输出（剥 `\r`）；退出码非 0 → `nonzero_exit`。adb shell 默认 `-T` 关 PTY（`prefer_no_pty`），故设备侧不回显把哨兵提前带回。ack 超时自动重启会话并重试一次（`max_shell_restarts`）。

### 5.2 路径编码（T10）

push/pull/install 的**本地路径**：先按 adb_config 规则归一为 `path`，再 `to_utf8()` 回 UTF-8 才拼进 argv（`ProcessPipe` 按 CP_UTF8 解释后 `CreateProcessW`）。直接把 ACP(GBK) 原始字节交 argv 会让 adb 收到 U+FFFD 报"文件不存在"。**远端设备路径**（如 `/data/local/tmp/...`）保持原样，不做 Windows 归一化。

> ⚠️ **`shell_raw` 是唯一原样入口，需双开关**：`allow_raw_shell=true`（会话级）**且**逐次 `allow_unsafe=true`，二者缺一返回 `unsafe_raw_forbidden`；仍拒绝 NUL/CR/LF/控制字符，通过时写审计日志。不要用它跑二进制流。

> ⚠️ **`touch()` 自动继承会话已解析 adb 路径**（C8）：经 `adb_session::touch()` 创建触控时，把会话已解析的 adb 路径填进 `touch_config::adb_path`，保证触控与同会话命令用同一个 adb；显式填了但无效直接报错不回退。

## 6. 完整示例

```cpp
#include <communication/adb/adb_session.hpp>
#include <iostream>

int main() {
    comm::adb::session_options o; o.serial = "127.0.0.1:16480";
    comm::adb::adb_session session(o);
    if (auto b = session.bind(); !b.ok()) { std::cerr << b.error_string() << "\n"; return 1; }

    auto sdk = session.exec_out({"getprop", "ro.build.version.sdk"});
    if (sdk.ok()) std::cout << "sdk=" << sdk.value() << "\n";

    session.shell({"ls", "/sdcard"});
    session.push("E:/tmp/a.txt", "/data/local/tmp/a.txt");
    return 0;
}
```

## 7. 常见问题

- **bind 返回 `device_unauthorized`**：设备端未确认调试授权。
- **shell 输出混入 `\r`/回显**：已默认 `-T` 关 PTY 并剥 `\r`；若仍异常检查设备 shell。
- **`exec_in` 超时**：远端命令需自行消费完 stdin 后退出（如 `head -c N`）；ProcessPipe 无 stdin 半关闭接口。
