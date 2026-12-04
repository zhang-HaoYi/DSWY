# communication / python types 开发手册

> 模块文件：`include/communication/python/types.hpp`（header-only 纯类型定义，无对应 `.cpp`、无函数实现）
> 命名空间：`python`
> 职责：定义 Python 服务/脚本状态、消息类型、资源使用等枚举/结构。
> 交叉：原计划供 Python 服务进程管理使用；当前 python/venv/uv 模块主要用字符串/`comm::shell`，本头类型供上层扩展。

## 1. 模块定位

纯类型头，不含函数。

## 2. 类型定义

### 2.1 ServiceStatus（C 风格 enum）

| 值 | 名称 |
|---|---|
| 0 | `STOPPED` |
| 1 | `STARTING` |
| 2 | `RUNNING` |
| 3 | `STOPPING` |
| 4 | `SERVICE_ERROR` |

### 2.2 ScriptStatus

`SCRIPT_STOPPED=0`、`SCRIPT_STARTING=1`、`SCRIPT_RUNNING=2`、`SCRIPT_STOPPING=3`、`SCRIPT_ERROR=4`。

### 2.3 MessageType

`COMMAND=0`、`RESPONSE=1`、`ERROR_MSG=2`（IPC 消息分类）。

### 2.4 ResourceUsage

| 字段 | 类型 | 说明 |
|---|---|---|
| `cpu_usage` | `float` | 0–100 |
| `memory_usage` | `float` | 0–100 |
| `disk_usage` | `float` | 0–100 |
| `network_usage` | `float` | 0–100 |

> ⚠️ **这些是 `typedef enum`（C 风格，非 enum class）**：值名进入 `python` 命名空间作用域，可能与其它宏/符号冲突（如 `RUNNING`、`COMMAND`）。包含本头时注意。

## 3. 常见问题

- **ResourceUsage 谁来填充**：本头只定义结构，填充逻辑属上层（服务监控），core python 模块不主动产出。
