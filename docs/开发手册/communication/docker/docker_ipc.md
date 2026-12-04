# communication / docker docker_ipc 开发手册

> 模块文件：声明 `include/communication/docker/docker_ipc.hpp`，实现 `src/communication/docker/docker_ipc.cpp`
> 命名空间：`docker_ipc`　CMake 目标：docker 子模块（依赖 communication）
> 职责：Docker 命令透传与容器/镜像/网络高层封装；Linux 完整实现，Windows 空桩。
> 交叉：错误 [docker_error.md](./docker_error.md)、类型 [docker_types.md](./docker_types.md)、传输 [detail/docker_transport.md](./detail/docker_transport.md)、构造器 [detail/docker_command_builder.md](./detail/docker_command_builder.md)；分支总览 [../README.md](../README.md)。

## 目录
1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [完整示例](#6-完整示例)
7. [常见问题](#7-常见问题)

## 1. 模块定位

`docker_ipc::docker_client` 是 Docker 的唯一对外门面，仿 aria2c 的"请求/传输"分层：把高层调用序列化为 `docker ...` 命令字符串，交 `detail::docker_transport` 经 `popen` 执行并解析。

| 组件 | 头 | 作用 |
|---|---|---|
| `docker_client`（本模块） | `docker_ipc.hpp` | 高层封装方法 |
| `docker_transport` | `detail/docker_transport.hpp` | 安全校验 + popen 执行 |
| `command_builder` | `detail/docker_command_builder.hpp` | 命令字符串构造 + 转义 |

设计要点（与实现一致）：
1. **统一返回 `docker_result<T>`**：所有公共方法返回 `mylib::result<T, docker_error>`。
2. **平台分野**：Linux 下 `popen` 真实执行；**Windows 下 `transport_->execute/execute_raw/execute_request` 全部返回 `unsupported_platform`**（空桩），即 Windows 调任何执行类 API 都会失败。
3. **命令安全前置**：透传/构造命令在 `execute_raw` 内做"单 docker 字段 + 危险字符 + sudo 白名单"校验。

## 2. 引入方式与依赖

```cpp
#include <communication/docker/docker_ipc.hpp>
```
```text
docker_ipc.hpp
├── docker_error.hpp / docker_result.hpp / docker_types.hpp
├── detail/docker_transport.hpp
└── detail/docker_command_builder.hpp
```
依赖 `nlohmann_json`（`docker_types.hpp` 含 `nlohmann/json.hpp`）。`communication_module.hpp` 也包含本头，故 core 目标需 PUBLIC 传递 nlohmann_json。

## 3. 类型定义

详见 [docker_types.md](./docker_types.md)。`docker_client` 关键依赖类型：`command_response`（透传返回）、`container_info`/`image_info`/`network_info`（列表）、`run_options`/`exec_options`（选项）。

## 4. API 参考

```cpp
docker_client();  ~docker_client();
// 通用查询（静态）
static bool is_docker_available();
static bool is_daemon_running();
static std::string version();               // "1.0.0"

// 透传
docker_result<command_response> execute_raw(const std::string& raw_command, int timeout_sec = 60);
docker_result<command_response> execute_request(const command_request& req, int timeout_sec = 60);

// 容器
docker_result<std::string> container_run(const std::string& image, const std::vector<std::string>& command = {}, const run_options& opts = {});
docker_result<std::vector<container_info>> container_ps(bool all = false);
docker_result<void> container_start(const std::string& id);
docker_result<void> container_stop(const std::string& id, int timeout = 10);
docker_result<void> container_rm(const std::string& id, bool force = false);
docker_result<std::string> container_exec(const std::string& id, const std::vector<std::string>& command, const exec_options& opts = {});
docker_result<std::string> container_logs(const std::string& id, int tail = 100);
docker_result<nlohmann::json> container_inspect(const std::string& id);

// 镜像
docker_result<std::vector<image_info>> image_list();
docker_result<void> image_pull(const std::string& name, const std::string& tag = "latest");
docker_result<void> image_rm(const std::string& id, bool force = false);
docker_result<std::string> image_build(const std::string& path, const std::string& tag, const std::map<std::string,std::string>& options = {});

// 网络
docker_result<std::vector<network_info>> network_list();
docker_result<void> network_create(const std::string& name, const std::string& driver = "bridge", const std::map<std::string,std::string>& options = {});
docker_result<void> network_rm(const std::string& id);
docker_result<nlohmann::json> network_inspect(const std::string& id);
```

| API | 超时 | 命令/校验（与实现一致） |
|---|---|---|
| `container_run` | 300s（拉镜像可能慢） | `build_run`→`execute`；成功返回 trim 后容器 ID |
| `container_ps(all)` | 60s | `command_request{method:"container.ls", options:{format:json, (all)}}` |
| `container_exec` | 60s | **空 id 或空 command→`invalid_command`**；`build_exec`→`execute` |
| `container_logs` | 60s | `--tail <n>` 行 |
| `container_inspect` | 30s | 取 `parsed`；`parsed` null/空→`parse_failed` |
| `image_pull(name,tag)` | 300s | **空 name→`invalid_command`**；positional=`name:tag` |
| `network_create(name,driver,options)` | 30s | **空 name→`invalid_command`**；`build_network_create` |

> ⚠️ **Windows 平台所有执行类方法返回 `unsupported_platform`**：`is_docker_available()`/`is_daemon_running()` 在 Windows 也返回 false（空桩），封装方法内部经 `transport_->execute` 失败。仅静态 `version()` 不受平台影响。

## 5. 行为详解

### 5.1 透传 vs 封装两条路径

- `execute_raw`：用户给原始字符串 → `transport_->execute_raw` 做严格安全校验 → 执行。
- 封装方法：高层参数 → `command_builder` 生成命令 → `transport_->execute`/`execute_request`（封装方法走 `execute` 时不再做 raw 的那套"单 docker 字段"校验，因为命令由构造器生成）。

### 5.2 命令失败的处理

`transport_->execute` 内部：① Linux 检查 docker 在 PATH（否则 `not_available`）、daemon 运行（否则 `daemon_not_running`）；② `popen(cmd 2>&1)` 捕获输出；③ 尝试把 stdout 解析为 JSON 存入 `response.parsed`；④ 退出码非 0 → `command_failed`（message 含退出码与输出）。封装方法把 transport 的错误原样透传。

> ⚠️ **`timeout_sec` 当前不生效**：`docker_transport::execute` 注释明确"timeout_sec 当前仅用于日志/语义，popen 方式暂不实现超时中断"。`container_run` 等传的 300/60/30 不会真正中断命令，调用方需自行控制长任务的等待。

### 5.3 JSON 解析

`container_ps`/`image_list`/`network_list` 依赖 `docker ... --format json` 的多行输出，逐行 `parse_json_lines`（跳过无法解析的行），再 `*_info::parse_from_json` 填充。

## 6. 完整示例

### 6.1 Linux：列出容器

```cpp
#include <communication/docker/docker_ipc.hpp>
#include <iostream>

int main() {
    if (!docker_ipc::docker_client::is_docker_available()) {
        std::cerr << "docker 不可用\n"; return 1;
    }
    docker_ipc::docker_client client;
    if (auto r = client.container_ps(true); r.ok()) {
        for (const auto& c : r.value())
            std::cout << c.id << " " << c.names << " " << c.status << "\n";
    } else {
        std::cerr << "失败: " << r.error_string() << "\n";   // 如 "Docker daemon 未运行"
    }
    return 0;
}
```

### 6.2 透传执行

```cpp
auto r = client.execute_raw("docker ps -a", 30);
if (r.ok() && r.value().success) {
    std::cout << r.value().stdout_text;
}
```

### 6.3 错误处理范式

```cpp
auto r = client.image_pull("nginx", "1.25");
if (!r.ok()) {
    switch (r.error()) {
        case docker_ipc::docker_error::daemon_not_running: /* 起 daemon */ break;
        case docker_ipc::docker_error::command_failed:
            std::cerr << "拉取失败: " << r.message() << "\n"; break;
        case docker_ipc::docker_error::unsupported_platform:
            std::cerr << "当前为 Windows，Docker IPC 未实现\n"; break;
        default: std::cerr << r.error_string() << "\n";
    }
}
```

## 7. 常见问题

- **Windows 调什么都是 `unsupported_platform`**：设计如此，Docker IPC 仅 Linux 实现。需要 Windows 跑 docker 请直接 `comm::shell`/`ProcessPipe` 调 `docker.exe`，或自行扩展 transport 的 Windows 分支。
- **`execute_raw("docker rm -rf /")` 被拦**：`transport` 的 `validate_docker_command` 会因危险字符/危险模式返回 `invalid_command`。
- **命令挂住不超时**：`timeout_sec` 不生效（见 §5.2），popen 会阻塞到命令结束。
- **inspect 返回 `parse_failed`**：docker 输出非 JSON（多为 stderr 被 `2>&1` 合并进来致整段非 JSON）。

## 待确认清单

- [ ] `command_response.parsed` 在 `2>&1` 合并后对纯文本命令（如 `docker run` 不带 json 输出）多为非 JSON，`parse` 失败时置空对象，调用方应判 `parsed.is_null()`。
- [ ] `image_build`/`container_logs` 的具体 stdout 形态依 docker 版本，本手册按"返回 stdout_text"描述，未对每个 docker 子命令输出格式做穷举。
