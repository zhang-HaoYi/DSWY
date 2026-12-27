# communication / docker detail/docker_transport 开发手册

> 模块文件：声明 `include/communication/docker/detail/docker_transport.hpp`，实现 `src/communication/docker/detail/docker_transport.cpp`
> 命名空间：`docker_ipc::detail`
> 职责：执行构造好的 Docker 命令并解析响应；Linux 用 `popen` 真实执行，Windows 空桩。
> 交叉：调用方 [../docker_ipc.md](../docker_ipc.md)、构造器 [docker_command_builder.md](./docker_command_builder.md)、错误 [../docker_error.md](../docker_error.md)。

## 1. 模块定位

`docker_transport` 是 docker_client 的执行内核，承载平台差异与命令安全校验。detail 符号跨 TU（含单测）使用，以 `DSWY_API` 导出（非对外承诺 API），仅由 `docker_ipc.hpp` 间接使用。

## 2. API 参考

```cpp
docker_transport();
static bool is_docker_available();
static bool is_daemon_running();
docker_result<command_response> execute(const std::string& command, int timeout_sec = 60);
docker_result<command_response> execute_request(const command_request& req, int timeout_sec = 60);
docker_result<command_response> execute_raw(const std::string& raw_command, int timeout_sec = 60);
```

### 2.1 平台差异（与实现一致）

| 平台 | execute/execute_raw/execute_request | is_docker_available / is_daemon_running |
|---|---|---|
| Windows | 直接返回 `unsupported_platform`（空桩，`(void)command`） | 返回 false |
| Linux | `popen` 真实执行 | 真实检测（PATH 找 docker / `docker info`） |

### 2.2 execute（Linux，与实现一致）

① `check_docker_in_path()` 否则 `not_available`；② `check_daemon_running()` 否则 `daemon_not_running`；③ `execute_with_popen(command, response)`——内部 `command + " 2>&1"` 经 `popen` 捕获 stdout（含 stderr）到 `response.stdout_text`，`WEXITSTATUS` 存 `exit_code`，`success=(exit_code==0)`；④ stdout 非空则 `json::parse(...,nullptr,false)`，失败置空对象；⑤ `!ok`→`command_failed`（message 含退出码与输出）；⑥ 成功返回 `command_response`。

### 2.3 execute_raw 安全校验（Linux，与实现一致）

按顺序，任一不过返回 `invalid_command`：

| 校验 | 规则 |
|---|---|
| 空串 | 拒绝 |
| 危险字符 | 含 `; \| & > < $ ` \` 反斜杠 任一 → 拒绝（禁多命令拼接） |
| 换行 | 含 `\n`/`\r` → 拒绝 |
| `validate_docker_command` | 见 §3 |

通过后调 `execute(raw_command, timeout_sec)`。

## 3. validate_docker_command（命令白名单）

| 步骤 | 规则 | 违反→ |
|---|---|---|
| 1 | 整条命令必须**有且仅有一个** whole-word `docker` 字段 | `invalid_command`（"必须且只能包含一个 docker 字段"） |
| 2 | 必须以 `docker ` 或 `sudo docker ` 开头；`docker ` 后内容非空 | `invalid_command`（"仅允许执行以 docker 开头的命令"） |
| 3 | `contains_dangerous_pattern(cmd)`（`rm -rf /`、`dd`、`mkfs` 等高破坏性） | `invalid_command`（"包含高破坏性操作，已被拦截"） |
| 4 | 若 `sudo` 前缀：docker 子命令必须落在白名单内 | `invalid_command`（"sudo 提权场景下不允许执行 docker X 子命令"） |

sudo 子命令白名单（与源码一致）：`run, ps, images, pull, build, network, volume, inspect, logs, start, stop, restart, rm, rmi, create, cp, diff, events, info, version, history`。注意：**`exec` 不在 sudo 白名单内**——`sudo docker exec` 会被拒。

> ⚠️ **`execute`（封装路径）不做 validate_docker_command**：它假定命令来自 `command_builder`（可信）。仅 `execute_raw` 走完整安全链。
>
> ⚠️ **stderr 被合并进 stdout**：`popen` 用 `2>&1`，故 `command_response.stdout_text` 可能混入错误文本，`stderr_text` 恒空；据此判成败看 `exit_code`/`success`，不要按"stdout 纯净"假设解析。

## 4. 完整示例

```cpp
docker_ipc::detail::docker_transport t;
// 仅 Linux 有效；Windows 返回 unsupported_platform
auto r = t.execute_raw("docker ps", 30);
if (r.ok()) {
    // r.value().stdout_text 含 ps 输出（可能混入 stderr）
}
```

## 待确认清单

- [ ] `contains_dangerous_pattern` 的具体模式清单未逐条穷举（确认含 `rm -rf /`/`dd`/`mkfs`），完整集合见实现函数体。
