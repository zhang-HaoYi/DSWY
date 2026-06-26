# Network 模块开发记录

> **整合日期**: 2026-06-26
> **来源**: 测试整合过程中发现的问题与已知限制
> **最新修复日期**: 2026-06-26

---

## 一、测试文件整合

原 examples 目录下有 27+ 个分散的网络测试文件，已整合为 3 个统一测试程序：

| 文件 | 覆盖范围 | 依赖 |
|------|----------|------|
| `test_network.cpp` | 网络核心全量测试 + 压力测试 | mylib_network |
| `test_network_api.cpp` | HTTP API 全量测试 + 压力测试 | mylib_network |
| `test_httplib_direct.cpp` | httplib 对照测试 | httplib |

删除的文件：test_network_full、test_http_api、test_http_functional、test_tcpclient_direct、test_tcpclient_flow、test_tcpclient_nothreadpool、test_tcpclient_no_print、test_two_clients、test_client_close_first、test_second_client_compare、test_compare_connect、test_debug_accept、test_server_debug、test_server_accept_debug、test_server_thread、test_server_state、test_select_debug、test_so_reuseaddr、test_nonblocking_connect、test_socket_creation、test_socket_open_vs_create、test_socket_open_after_first、test_socket_only、test_platform_socket、test_tcp_minimal、test_byteorder、test_raw_winsock、test_tcp_connect

---

## 二、已修复问题

### 2.1 network_init RAII 析构缺陷

**现象**: 创建多个 `network_init` 实例时，非初始化方的析构函数会无条件调用 `WSACleanup()`，导致 Winsock 提前释放，后续 socket 操作报 "应用程序没有调用 WSAStartup" 错误。

**根因**: 析构函数始终执行清理，未区分本实例是否执行了初始化。

**修复**: 在 `network_init` 中增加 `owns_init_` 标志，只有执行了 `init_network()` 的实例才在析构时调用 `cleanup_network()`。

**涉及文件**: `include/network/network.hpp`, `src/network/network.cpp`

### 2.2 TCP Server 无条件 echo bug（2026-06-26 新修复）

**现象**: `tcp_server::handle_client` 在调用 `on_data_received_` 回调后无条件 `send_socket` 将数据 echo 回客户端，污染了上层协议（如 HTTP）的数据流。

**根因**: 原代码假设 TCP 服务器总是作为 echo server，未考虑注册回调后由上层协议负责响应的场景。

**修复**: 当 `on_data_received_` 回调注册时，不再自动 echo；未注册回调时保持默认 echo 行为。

**涉及文件**: `src/network/tcp_server.cpp`

### 2.3 HTTP 服务器不支持 Keep-Alive（2026-06-26 已修复）

**现象**: HTTP 客户端在同一连接上发送多个请求时，第二个请求返回状态码 0（解析失败）。

**原因**: `http_server` 处理完一个请求后关闭连接，不保持 Keep-Alive。

**修复方案**:
1. 在 `http_server` 中增加 `should_keep_alive()` 方法，根据 HTTP 版本和 Connection 头判断是否保持连接。
2. 响应中正确设置 `Connection: keep-alive` 或 `Connection: close`。
3. Keep-Alive 时不关闭 socket，等待下一个请求或客户端断开。
4. 增加客户端缓冲区 `client_buffers_`，支持流式解析和 HTTP pipelining。
5. 新增 `try_parse_request()` 方法判断缓冲区是否包含完整请求。

**涉及文件**: `include/network/api/http_server.hpp`, `src/network/api/http_server.cpp`, `include/network/core/http_parser.hpp`, `src/network/core/http_parser.cpp`

**验证结果**: 同一 `http_client` 实例连续发送 5 个请求全部成功（5/5 OK）。

### 2.4 HTTP 服务器大请求体截断（2026-06-26 已修复）

**现象**: 客户端发送 > 3KB 的 POST body 时，服务器接收到的数据量少于实际发送量。

**原因**: `http_parser::parse_request` 未按 Content-Length 严格截断 body，且 TCP 数据分块到达时未累积。

**修复方案**:
1. `parse_request` 严格按 Content-Length 截断 body，避免 pipelining 场景下后续请求污染。
2. `http_server::handle_raw_data` 使用客户端缓冲区累积 TCP 数据，直到完整请求到达才处理。

**涉及文件**: `src/network/core/http_parser.cpp`, `src/network/api/http_server.cpp`

**验证结果**: POST 10KB body，服务器完整接收（size=10240）。

### 2.5 HTTP 服务器查询参数路由不匹配（2026-06-26 已修复）

**现象**: 客户端请求 `/echo?msg=test123&num=42` 时返回 404。

**原因**: 路由匹配直接使用完整 URL（含 query string），而注册的路由模式是 `/echo`（不含 query）。

**修复方案**:
1. `find_handler` 在路由匹配前剥离 URL 的 query string 和 fragment，仅用 path 部分匹配。
2. `parse_request` 正确填充 `request.query_params`，支持相对路径 URL（如 `/echo?msg=test`）。

**涉及文件**: `src/network/api/http_server.cpp`, `src/network/core/http_parser.cpp`

**验证结果**: GET `/echo?msg=test&num=42` 返回 200，query_params 正确解析为 `msg=test` 和 `num=42`。

---

## 三、已知限制（未修复）

### 3.1 TCP Server echo 回调按块接收

**现象**: 发送 64KB 数据时，服务器的 `on_data_received` 回调被多次调用，每次只接收一个 chunk（约 4KB）。

**原因**: TCP 是流式协议，数据按内核缓冲区分块到达，不是一次性完整到达。

**影响**: 测试中需要累积接收数据，不能假设单次回调收到完整消息。

**当前规避**: 测试中使用 `std::string::append` 累积数据。

**建议**: 在回调中累积数据，或提供"完整消息"语义的更高层 API。

### 3.2 HTTP 服务器并发请求处理稳定性（待进一步调查）

**现象**: 多客户端并发请求时，偶发 abort() 崩溃（验证程序测试 4）。

**可能原因**: 线程池任务调度、客户端断开与缓冲区清理的时序竞态。

**当前状态**: 核心功能修复已验证，并发稳定性问题后续专项调查。

---

## 四、网络模块测试结果

| 测试程序 | 通过 | 失败 | 说明 |
|---------|------|------|------|
| example_network | 25 | 0 | 核心功能 + 压力测试全部通过 |
| test_network_api | 30 | 0 | HTTP API 单元 + 集成 + 压力测试全部通过 |
| test_httplib_direct | - | - | 编译通过（对照组） |
| test_network_fix_verify | 7 | 1 | 专项验证：查询参数、大请求体、Keep-Alive 通过；并发测试崩溃待调查 |

---

## 五、修复涉及文件汇总

| 文件 | 修改内容 |
|------|----------|
| `src/network/tcp_server.cpp` | 修复无条件 echo bug |
| `include/network/core/http_parser.hpp` | 新增 `try_parse_request` 流式解析方法 |
| `src/network/core/http_parser.cpp` | 填充 query_params；按 Content-Length 截断 body；新增流式解析 |
| `include/network/api/http_server.hpp` | 新增 `should_keep_alive`、`send_response`、客户端缓冲区、断开清理方法 |
| `src/network/api/http_server.cpp` | 流式解析、Keep-Alive、路由匹配剥离 query、客户端断开清理 |
