# communication / aria2 detail/aria2_daemon 开发手册

> 模块文件：声明 `include/communication/aria2/detail/aria2_daemon.hpp`，实现 `src/communication/aria2/detail/aria2_daemon.cpp`
> 命名空间：`aria2_rpc::detail`　依赖：`cpp-httplib`
> 职责：aria2c 进程生命周期管理——PATH 查找、端口检测、启动、停止。
> 交叉：主册 [../aria2_rpc.md](../aria2_rpc.md)。

## 1. 模块定位

`daemon_manager` 只在"服务未运行"时才介入：先检测端口上是否已有 aria2c，没有再启动一个由本对象负责停止的 aria2c 子进程。

## 2. API 参考

```cpp
daemon_manager(const std::string& rpc_url);
~daemon_manager();
bool detect_and_start();
void stop();
static bool is_aria2c_available();
bool is_service_running() const;
bool is_process_running() const;
```

| API | 行为（与实现一致） |
|---|---|
| 构造 | 由 `rpc_url` 解析 `host_`/`port_`（默认 localhost:6800） |
| 析构 | 若曾启动过进程则 `stop()` |
| `detect_and_start()` | ① `find_aria2c_in_path()` 找 aria2c；② 空→`throw_error("系统中未找到 aria2c ...")`；③ `start_aria2c(path)` |
| `is_aria2c_available()` | `!find_aria2c_in_path().empty()` |
| `is_service_running()` | 对 host:port 探测 RPC 端口是否在监听 |
| `is_process_running()` | Win `WaitForSingleObject(handle,0)` / POSIX `kill(pid,0)` |
| `stop()` | 见 §3 |

## 3. 启动与停止行为

`find_aria2c_in_path()`：遍历 `PATH`（`comm::detail::get_path_separator()` 分隔），Windows 找 `aria2c.exe`、POSIX 找 `aria2c`，用 `comm::detail::is_executable_exists` 判定。

`start_aria2c(path)` 启动参数（与源码一致）：

```text
aria2c --enable-rpc --rpc-listen-all=true --rpc-allow-origin-all --rpc-listen-port=<port> --daemon=true
```

- Windows：`CreateProcessA` + `CREATE_NO_WINDOW`，保存 `process_handle_`/`process_id_`，置 `auto_started_=true`；
- POSIX：`fork`+`execvp`，子进程 stdout/stderr 重定向到 `/dev/null`。
- 启动后轮询最多 30 次 × 100ms 等待 `is_process_running() && is_service_running()`；超时则 `stop()` 后 `throw_error("aria2c 服务启动超时 ...")`。

`stop()`（Windows）：先发 `aria2.shutdown` RPC（连接超时 2s，异常忽略），再 `WaitForSingleObject(3000)`，未退出则 `TerminateProcess`，最后 `CloseHandle`。POSIX 同理对 `process_id_` 处理。

> ⚠️ **只有"库亲自启动"的进程才被停止**：`stop()` 以 `process_handle_`/`process_id_` 是否非空为条件；连接他人已运行服务时本对象不持有进程，析构不杀对方。
>
> ⚠️ **`--daemon=true` 与 `--rpc-listen-all=true`**：aria2c 以守护模式监听所有网卡；安全敏感环境注意端口暴露。

## 4. 完整示例

```cpp
aria2_rpc::detail::daemon_manager dm("http://localhost:6800/jsonrpc");
if (!dm.detect_and_start()) {
    // detect_and_start 失败会抛 std::runtime_error，正常返回即已就绪
}
// 作用域结束析构自动 stop()
```
