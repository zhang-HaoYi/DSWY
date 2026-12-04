# communication / aria2_rpc 开发手册

> 模块文件：声明 `include/communication/aria2/aria2_rpc.hpp`，实现 `src/communication/aria2/aria2_rpc.cpp`
> 命名空间：`aria2_rpc`（detail 层在 `aria2_rpc::detail`）　依赖：`nlohmann_json`、`cpp-httplib`
> 职责：通过 JSON-RPC over HTTP 管理 aria2c 下载任务，自动检测/启动/停止 aria2c 进程。
> 交叉：类型见 [detail/aria2_types.md](./detail/aria2_types.md)，传输见 [detail/aria2_rpc_transport.md](./detail/aria2_rpc_transport.md)，进程管理见 [detail/aria2_daemon.md](./detail/aria2_daemon.md)；公共工具见 [../shared_detail.md](../shared_detail.md)；分支总览 [../README.md](../README.md)。

## 目录
1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [旧版兼容接口](#6-旧版兼容接口)
7. [完整示例](#7-完整示例)
8. [常见问题](#8-常见问题)

## 1. 模块定位

`aria2_rpc::aria2_client` 是 aria2 下载的唯一对外门面，组合三个 detail 组件：

| 组件 | 头 | 作用 |
|---|---|---|
| `aria2_client`（本模块） | `aria2_rpc.hpp` | 业务方法（add_uri/tell_status/pause/…），JSON-RPC 方法名编排 |
| `rpc_transport` | `detail/aria2_rpc_transport.hpp` | HTTP POST `/jsonrpc` + 响应解析 |
| `daemon_manager` | `detail/aria2_daemon.hpp` | aria2c 进程启停与端口检测 |
| `task_status`/`rpc_response` | `detail/aria2_types.hpp` | 数据/响应结构 |

设计要点（与实现一致）：
1. **进程生命周期由客户端托管**：构造时若服务已运行则复用；否则（`auto_start=true`）自动 `detect_and_start()`。析构时由 `daemon_` 析构停止"由库启动"的进程（`auto_started_`）。
2. **错误经异常而非 result**：本模块不使用 `mylib::result`，所有失败路径调 `comm::detail::throw_error`（→ `std::runtime_error`）。调用方必须 `try/catch`。
3. **不解析 result 字段之外的内容**：GID 等直接取 `response.result`，aria2 端错误码原样透传到 `task_status.error_code/error_message`。

## 2. 引入方式与依赖

```cpp
#include <communication/aria2/aria2_rpc.hpp>
```
```text
aria2_rpc.hpp
├── ../../config.hpp                  → MYLIB_API
├── ../shared_detail.hpp              → comm::detail 工具
├── detail/aria2_types.hpp            → task_status / rpc_response（含 nlohmann/json.hpp）
├── detail/aria2_rpc_transport.hpp    → rpc_transport（含 httplib.h）
├── detail/aria2_daemon.hpp           → daemon_manager（含 httplib.h）
└── <string> <vector> <map> <optional> <memory> <stdexcept>
```
外部依赖：`nlohmann-json`、`cpp-httplib`（vcpkg）。

## 3. 类型定义

`aria2_client` 构造参数：

| 参数 | 默认 | 说明 |
|---|---|---|
| `rpc_url` | `"http://localhost:6800/jsonrpc"` | RPC 地址；经 `rpc_transport::parse_url` 拆出 host/port |
| `auto_start` | `true` | 服务未运行时是否自动启动 aria2c |

RPC 方法映射（`send_request(method, params)` 实际调用的 aria2 方法名）：

| 客户端方法 | aria2 JSON-RPC 方法 | params |
|---|---|---|
| `add_uri(uris, options)` | `aria2.addUri` | `[uris]` 或 `[uris, options]` |
| `add_torrent(file, options)` | `aria2.addTorrent` | `[base64(torrent)]` 或追加 options |
| `pause(gid)` | `aria2.pause` | `[gid]` |
| `unpause(gid)` | `aria2.unpause` | `[gid]` |
| `remove(gid)` | `aria2.remove` | `[gid]` |
| `remove_download_result(gid)` | `aria2.removeDownloadResult` | `[gid]` |
| `tell_status(gid)` | `aria2.tellStatus` | `[gid]` |
| `get_global_stat()` | `aria2.getGlobalStat` | `[]` |
| `tell_active()` | `aria2.tellActive` | `[]` |
| `tell_waiting(offset,num)` | `aria2.tellWaiting` | `[offset, num]` |
| `tell_stopped(offset,num)` | `aria2.tellStopped` | `[offset, num]` |

> 💡 `add_uri` 仅在 `options` 非空时才追加第二个 params 元素；空 options 发送 `[[uris]]`。

## 4. API 参考

```cpp
explicit aria2_client(const std::string& rpc_url = "http://localhost:6800/jsonrpc", bool auto_start = true);
~aria2_client();
std::string add_uri(const std::vector<std::string>& uris, const std::map<std::string,std::string>& options = {});
std::string add_torrent(const std::string& torrent_file_path, const std::map<std::string,std::string>& options = {});
void pause(const std::string& gid);
void unpause(const std::string& gid);
void remove(const std::string& gid);
void remove_download_result(const std::string& gid);
task_status tell_status(const std::string& gid);
nlohmann::json get_global_stat();
std::vector<std::string> tell_active();
std::vector<std::string> tell_waiting(int offset = 0, int num = 1000);
std::vector<std::string> tell_stopped(int offset = 0, int num = 1000);
static bool is_aria2c_available();
static bool is_service_running(const std::string& url = "http://localhost:6800/jsonrpc");
static std::string version() { return "1.0.0"; }
```

| API | 成功 | 失败 | 处理流程（与实现一致） |
|---|---|---|---|
| `add_uri` | 返回 GID 字符串 | 抛 `runtime_error` | ① `uris` 空→抛"uris 参数不能为空"；② 组 params；③ `send_request("aria2.addUri")`；④ `response.has_error()`→抛 `get_error_message()`；⑤ result 为 string→返回 GID，否则抛"无法解析返回的 GID" |
| `add_torrent` | 返回 GID | 抛异常 | ① `read_file_content` 读种子→`base64_encode`；② 组 params；③ `send_request("aria2.addTorrent")`；④ 同 add_uri 校验 |
| `pause/unpause/remove/remove_download_result` | void | 抛异常 | 组 `[gid]`→`send_request`→`has_error()` 则抛 |
| `tell_status` | `task_status` | 抛异常 | `send_request("aria2.tellStatus")`→有错抛→result 解析为 `task_status::parse_from_json`，否则抛"无法解析返回的状态" |
| `get_global_stat` | `nlohmann::json` | 抛异常 | 取 result，否则抛 |
| `tell_active/waiting/stopped` | GID 列表 | 抛异常 | 取 result 数组逐元素转 string（waiting/stopped 带 `[offset,num]`） |
| `is_service_running(url)`（静态） | `bool` | 不抛 | `parse_url`→`httplib::Client`（连接/读超时 2s）→ POST `aria2.getVersion`→`status==200` 为 `true`，异常吞掉返回 `false` |
| `is_aria2c_available()`（静态） | `bool` | — | 委托 `daemon_manager::is_aria2c_available()`（PATH 找 aria2c） |

## 5. 行为详解

### 5.1 构造流程（与实现一致）

```text
aria2_client(rpc_url, auto_start)
├── parse_url(rpc_url) → (host, port)
├── 建 transport_(host,port)、daemon_(rpc_url)
├── is_aria2c_available() && daemon_->is_service_running()
│     → 已运行，直接返回（不接管进程）
├── !auto_start → throw_error("RPC 服务未运行，且 auto_start 为 false ...")
└── daemon_->detect_and_start()
```

> ⚠️ **构造可能抛异常**：aria2c 不在 PATH 且 `auto_start=true` 时，`detect_and_start()` 会因找不到可执行文件而 `throw_error`。`auto_start=false` 且服务未运行也抛。务必在 `try/catch` 中构造。
>
> ⚠️ **析构只杀"库启动"的进程**：`daemon_` 仅在 `auto_started_=true`（即本客户端亲自启动过）时才向 aria2c 发 `aria2.shutdown` 并终止；连接他人已启动的服务时析构不影响该服务。

### 5.2 线程安全

`send_request` 经 `rpc_transport` 持 `mutex_` 串行化。`aria2_client` 非线程安全（内部 `httplib::Client` 每次新建），多线程共享同一 client 需外部加锁。

## 6. 旧版兼容接口

`aria2_rpc::detail` 重新导出公共工具以向后兼容：

```cpp
using comm::detail::throw_error;
using comm::detail::get_path_separator;
using comm::detail::is_executable_exists;
using comm::detail::base64_encode;
```
新代码应直接用 `comm::detail::`。

## 7. 完整示例

### 7.1 典型：下载 + 进度

```cpp
#include <communication/aria2/aria2_rpc.hpp>
#include <iostream>

int main() {
    try {
        aria2_rpc::aria2_client client;               // 自动启动 aria2c（若在 PATH）
        std::string gid = client.add_uri(
            {"https://example.com/file.zip"},
            {{"dir", "D:/Downloads"}, {"out", "file.zip"}});
        std::cout << "GID=" << gid << "\n";

        for (;;) {
            auto st = client.tell_status(gid);
            if (st.total_length > 0)
                std::cout << st.status << " "
                          << (st.completed_length*100/st.total_length) << "%\n";
            if (st.status == "complete" || st.status == "error") break;
            std::this_thread::sleep_for(std::chrono::seconds(1));
        }
    } catch (const std::runtime_error& e) {
        std::cerr << "aria2 错误: " << e.what() << "\n";
        return 1;
    }
    return 0;
}
```

### 7.2 连接已有服务（不自动启动）

```cpp
aria2_rpc::aria2_client client("http://192.168.1.10:6800/jsonrpc", /*auto_start=*/false);
// 若对端未运行，构造直接抛 runtime_error
auto stat = client.get_global_stat();
```

### 7.3 错误处理范式（catch 统一处理）

```cpp
try {
    client.pause(gid);
} catch (const std::runtime_error& e) {
    std::cerr << "暂停失败: " << e.what() << "\n";   // message 含 aria2 端错误码/描述
}
```

## 8. 常见问题

- **构造报"系统中未找到 aria2c 可执行文件"**：aria2c 不在 PATH。安装 aria2 并确保 `aria2c`/`aria2c.exe` 在 PATH，或先手动起服务再用 `auto_start=false`。
- **启动 aria2c 报超时**：端口 6800 被占用或 aria2c 异常。`daemon_manager` 等待就绪最多 30×100ms=3s 后抛错；检查 `netstat` 端口占用。
- **`add_uri` 返回的 GID 解析失败**：aria2 返回的不是 string（如批量模式返回数组）。本实现只处理单 GID 字符串。
- **想加 `split`/`max-connection-per-server` 等**：通过 `options` map 透传，键名即 aria2 选项名（如 `{"split","5"}`）。
- **BT 磁力**：`add_uri({"magnet:?xt=..."})` 即可，aria2 原生支持；需要 `dir`/`save-path` 时走 options。

## 待确认清单

- [ ] `rpc_response::get_error_message()` 具体拼接格式未逐字节核对，仅确认来自 `error` 字段（见 detail/aria2_types.md）。
- [ ] aria2c 实际启动参数含 `--daemon=true`，Windows 下与 `CreateProcessA` 并存，进程句柄是否仍可靠跟踪未在真机验证（依源码分支）。
