# communication / docker docker_error 开发手册

> 模块文件：`include/communication/docker/docker_error.hpp`（header-only，无对应 `.cpp`）
> 命名空间：`docker_ipc`
> 职责：定义 docker 领域错误枚举 `docker_error`、结果别名 `docker_result<T>`、ADL 中文描述与 `to_dswy_error` 映射（旧名 `to_mylib_error` 别名转发）。
> 交叉：使用方 [docker_ipc.md](./docker_ipc.md)、[detail/docker_transport.md](./detail/docker_transport.md)。

## 1. 模块定位

仿 aria2c 的请求/响应模型，统一 docker 子模块的错误返回。第一项必须 `success = 0`（源码注释明确，符合 `dswy::result` 成功判定）。

## 2. 类型定义

### 2.1 docker_error 枚举

| 枚举值 | 中文描述（`error_message`） | `to_dswy_error` | 典型触发 |
|---|---|---|---|
| `success` | 成功 | `success` | 正常 |
| `not_available` | Docker 可执行文件未找到 | `not_found` | PATH 无 docker |
| `daemon_not_running` | Docker daemon 未运行 | `not_found` | `docker info` 失败 |
| `invalid_command` | 命令参数非法 | `invalid_argument` | 空命令/危险字符/多命令拼接/sudo 越权/必填项空 |
| `command_failed` | Docker 命令执行失败 | `io_error` | 非零退出码 |
| `parse_failed` | 输出解析失败 | `io_error` | 期望 JSON 但解析失败 |
| `exec_timeout` | 命令执行超时 | `io_error` | （预留；popen 当前不实现超时中断） |
| `unsupported_platform` | 当前平台不支持 Docker IPC | `unsupported` | Windows 调用任何执行类 API |
| `internal_error` | 内部错误 | `internal_error` | 其他 |

> 💡 提供 `operator<<(std::ostream&, docker_error)`，输出"中文描述 (枚举整数值)"，便于日志/测试断言。

## 3. docker_result<T>

`dswy::result<T, docker_error>`。

## 4. 常见问题

- **`exec_timeout` 何时返回**：当前实现 `timeout_sec` 不生效（见 docker_ipc.md §5.2），该值实际不会因超时而返回，属预留。
- **`parse_failed` vs `command_failed`**：命令成功退出但输出无法按预期解析为 JSON → `parse_failed`；命令本身非零退出 → `command_failed`。
