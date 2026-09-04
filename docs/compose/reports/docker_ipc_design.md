# Docker IPC 子模块设计文档

## 1. 设计目标

在 `communication` 模块下新增 Docker IPC 子模块，满足以下目标：

1. 接收用户输入的字符串格式 Docker 命令并透传执行；
2. 封装容器、镜像、网络等常用 Docker 命令；
3. Linux 平台完整实现，Windows 平台保留完全一致 API 但内部为空桩；
4. 遵循 aria2c 进程间通信架构（外观类 + 传输层 + 类型定义）；
5. 所有公共 API 返回 `mylib::result<T, E>`，并具备完善的安全校验机制。

## 2. 架构设计

### 2.1 整体结构

仿照 aria2c 子模块，Docker IPC 子模块采用三层结构：

```
┌─────────────────────────────────────────────────────────────┐
│  外观层 (Facade)                                            │
│  docker_client                                              │
│  - container_run/ps/start/stop/rm/exec/logs/inspect         │
│  - image_list/pull/rm/build                                 │
│  - network_list/create/rm/inspect                           │
│  - execute_raw / execute_request / is_docker_available      │
├─────────────────────────────────────────────────────────────┤
│  传输层 (Transport)                                         │
│  docker_transport                                           │
│  - execute(command)        → popen (Linux) / stub (Windows) │
│  - execute_request(req)    → command_builder + execute      │
│  - execute_raw(cmd)        → 安全校验 + execute             │
├─────────────────────────────────────────────────────────────┤
│  协议/类型层 (Protocol/Types)                               │
│  command_request / command_response                         │
│  container_info / image_info / network_info                 │
│  docker_error / docker_result<T>                            │
│  command_builder                                            │
└─────────────────────────────────────────────────────────────┘
```

### 2.2 与 aria2c 架构对比

| aria2c 组件 | Docker IPC 对应组件 | 说明 |
|------------|---------------------|------|
| `aria2_rpc` | `docker_client` | 外观类，暴露高层 API |
| `aria2_rpc_transport` | `docker_transport` | 传输层，负责请求/响应 |
| `aria2_daemon` | — | Docker 本身作为 daemon，无需单独管理 |
| `aria2_types` | `docker_types` | 请求/响应/实体类型 |
| JSON-RPC over HTTP | Docker CLI 命令字符串 | 协议映射为本地 Shell 调用 |

## 3. 数据格式与协议

### 3.1 请求结构 `command_request`

```cpp
struct command_request {
    std::string method;                       // "container.run" → "docker container run"
    std::vector<std::string> positional;      // 位置参数
    std::map<std::string, std::string> options; // 选项
    std::map<std::string, std::string> env;   // 环境变量
};
```

`method` 使用 `.` 分隔子命令，`command_builder::build` 将其转换为 Docker CLI 子命令。

### 3.2 响应结构 `command_response`

```cpp
struct command_response {
    bool success = false;
    int exit_code = 0;
    std::string stdout_text;
    std::string stderr_text;
    nlohmann::json parsed;
};
```

`parsed` 字段尝试将 `stdout_text` 解析为 JSON，便于 `inspect` 等返回 JSON 的命令直接使用。

## 4. 平台适配策略

### 4.1 Linux

- 使用 `popen("docker ... 2>&1", "r")` 执行命令；
- 通过 `WEXITSTATUS` 获取退出码；
- 使用 `access(..., X_OK)` 检测 `docker` 可执行文件；
- 使用 `docker info` 检测 daemon 是否运行。

### 4.2 Windows

- `is_docker_available()` / `is_daemon_running()` 固定返回 `false`；
- `execute*` 方法直接返回 `docker_error::unsupported_platform`；
- 类签名、构造函数、方法参数与 Linux 完全一致，保证调用代码跨平台无需修改。

## 5. 安全机制

### 5.1 单一 `docker` 字段校验

`execute_raw` 要求命令中 `docker` 作为 whole-word 仅出现一次：

```cpp
// 允许
docker --version
sudo docker ps

// 禁止（检测到两个 docker 字段）
docker ps; docker images
docker run mydocker
```

### 5.2 危险字符与模式过滤

`execute_raw` 在入口层禁止以下字符：
`; | & < > $ ` \`

同时禁止换行符 `\n` / `\r`。

对于通过字符过滤的命令，进一步检查危险模式：

```cpp
static const std::vector<std::string> dangerous_patterns = {
    "rm -rf /", "rm -rf /*", "rm -rf ~", "rm -rf /home",
    "dd if=", "mkfs", "fdisk", "parted",
    "chmod -r 777 /", "chmod -r 000 /", "chown -r ",
    ":(){ :|:& };:",
    "shutdown", "reboot", "poweroff",
    "mkfs.ext", "mkfs.xfs", "wipefs", "dd of=/dev"
};
```

### 5.3 `sudo` 提权白名单

当命令以 `sudo docker ...` 开头时，仅允许以下子命令：

```cpp
{ "run", "ps", "images", "pull", "build", "network", "volume",
  "inspect", "logs", "start", "stop", "restart", "rm", "rmi",
  "create", "cp", "diff", "events", "info", "version", "history" }
```

默认禁止 `exec` 子命令，避免提权后在容器内执行任意 shell 命令造成破坏。

## 6. 错误处理

### 6.1 领域错误 `docker_error`

```cpp
enum class docker_error {
    success = 0,
    not_available,
    daemon_not_running,
    invalid_command,
    command_failed,
    parse_failed,
    exec_timeout,
    unsupported_platform,
    internal_error
};
```

### 6.2 ADL 错误描述

在 `docker_ipc` 命名空间内重载 `error_message(docker_error)`，使 `mylib::result<T, docker_error>::error_string()` 自动返回中文描述。

### 6.3 与 communication 错误码集成

`include/communication/communication_error.hpp` 扩展了 `docker_not_available` 和 `docker_command_failed`，便于上层模块统一处理。

## 7. 扩展点

1. **更多 Docker 子命令**：在 `docker_client` 中新增方法，复用 `command_request` + `docker_transport::execute_request`；
2. **流式输出**：对 `docker logs -f` 等需要实时输出的场景，可扩展 `docker_transport` 使用 `comm::ProcessPipe`；
3. **超时中断**：当前 `timeout_sec` 仅用于语义控制，后续可接入 `alarm()` 或子进程超时机制；
4. **Docker Compose 支持**：可新增 `docker_compose_client` 封装 `docker compose` 命令。

## 8. 测试覆盖

`tests/test_docker_ipc.cpp` 覆盖：

- Windows 空桩行为；
- 空命令/非 docker 命令拒绝；
- 多 `docker` 字段拼接拒绝；
- `rm -rf /`、`dd` 等危险模式拒绝；
- `sudo docker exec` 提权拒绝；
- Linux 下 Docker 真实执行与列表解析（Docker 可用时）。

## 9. 已知限制

1. `execute_raw` 当前不支持管道、重定向、环境变量展开等 Shell 特性；
2. `timeout_sec` 尚未实现真正的超时中断；
3. Windows 平台仅保证 API 兼容，不提供任何实际功能。
