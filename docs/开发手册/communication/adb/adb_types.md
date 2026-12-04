# communication / adb adb_types 开发手册

> 模块文件：`include/communication/adb/adb_types.hpp`（header-only 纯 POD，无对应 `.cpp`）
> 命名空间：`comm::adb`
> 职责：定义 adb 传输层 POD 配置/描述结构，不引入进程、线程或编解码细节。
> 交叉：被 [adb_config.md](./adb_config.md)、[adb_session.md](./adb_session.md)、[../detail/transport.md](./detail/transport.md) 等使用。

## 1. 模块定位

只含与传输层相关的轻量结构，所有字符串按 UTF-8 解释（Windows 下实现转宽字符）。

## 2. 类型定义

### 2.1 adb_config

| 字段 | 类型 | 默认 | 说明 |
|---|---|---|---|
| `adb_path` | `string` | "" | adb 路径；空=按「显式 > `MYLIB_ADB_PATH` > PATH」解析 |
| `serial` | `string` | "" | 设备序列号；空=不追加 `-s`（多设备时 adb 自行报错） |
| `exec_timeout_ms` | `int` | 15000 | 一次性命令默认超时 |
| `shell_start_timeout_ms` | `int` | 3000 | 持久 shell 启动后等待可用预算（当前仅日志/上层轮询） |
| `shell_ack_timeout_ms` | `int` | 3000 | 单条命令等待 ack 哨兵超时 |
| `max_shell_restarts` | `int` | 1 | ack 超时后允许自动重启会话的次数 |
| `max_output_bytes` | `size_t` | 8 MiB | 一次性命令输出上限 |
| `log_throttle_ms` | `int` | 1000 | 同类日志限流窗口 |
| `allow_unsafe_raw` | `bool` | false | 是否允许 raw 字符串命令入口（须显式开启） |
| `prefer_no_pty` | `bool` | true | 启动 adb shell 优先追加 `-T` 关 PTY（避免 `\r\n` 与命令回显） |

### 2.2 device_info

`serial/state/model/product/device/transport_id/android_version/sdk/abi`（均 `string`，默认空）。`adb devices -l` 解析的条目（上层补充 android_version/sdk/abi）。

### 2.3 adb_auth

| 字段 | 说明 |
|---|---|
| `serial` | 授权对应设备序列号（空=不绑定设备） |
| `allow_unsafe_raw` | 是否允许 raw 字符串命令 |
| `reason` | 审计原因（建议非空，便于追溯） |

> ⚠️ **`adb_config` 与 `session_options` 是不同结构**：会话配置（command_timeout_ms、auto_connect、verify_device 等）在 [adb_session.md](./adb_session.md)；本 `adb_config` 偏传输层（exec/shell 超时、max_output、unsafe）。`device_info`（含 android_version/sdk/abi）是上层补齐，`device_entry`（在 [adb_client.md](./adb_client.md)）是 `adb devices -l` 原始解析条目，二者别混。

## 3. 常见问题

- **adb_auth 何时用**：raw 命令入口（`shell_raw`）需要传授权信息；普通 argv 命令不涉及。
