# communication / aria2 detail/aria2_types 开发手册

> 模块文件：`include/communication/aria2/detail/aria2_types.hpp`，实现 `src/communication/aria2/aria2_rpc.cpp`（结构解析函数实现于此）
> 命名空间：`aria2_rpc`
> 职责：定义 aria2 跨组件共享的数据结构 `task_status` 与 JSON-RPC 响应封装 `rpc_response`。
> 交叉：主册 [../aria2_rpc.md](../aria2_rpc.md)、传输 [aria2_rpc_transport.md](./aria2_rpc_transport.md)。

## 1. 模块定位

本头把原先散落在 `aria2_rpc.hpp` 顶部的 `task_status`/`rpc_response` 下沉到 `detail/`，供客户端与传输层共用，并引入 `nlohmann/json.hpp`。

## 2. 类型定义

### 2.1 task_status

| 字段 | 类型 | 默认 | 来源 JSON 键 | 说明 |
|---|---|---|---|---|
| `gid` | `std::string` | "" | `gid` | 任务 GID |
| `status` | `std::string` | "" | `status` | `active/waiting/paused/error/complete/removed` |
| `total_length` | `uint64_t` | 0 | `totalLength` | 总字节；兼容字符串/数字 |
| `completed_length` | `uint64_t` | 0 | `completedLength` | 已下载；兼容字符串/数字 |
| `download_speed` | `uint64_t` | 0 | `downloadSpeed` | 字节/秒；兼容字符串/数字 |
| `upload_speed` | `uint64_t` | 0 | `uploadSpeed` | 仅 BT；兼容字符串/数字 |
| `connections` | `int` | 0 | `connections` | 当前连接数；兼容字符串/数字 |
| `error_code` | `std::string` | "" | `errorCode` | aria2 错误码 |
| `error_message` | `std::string` | "" | `errorMessage` | aria2 错误描述 |
| `files` | `vector<string>` | 空 | `files[].path` 或 `files[].uris[0].uri` | 文件路径/URI |
| `dir` | `std::string` | "" | `dir` | 保存目录 |
| `info_hash` | `std::string` | "" | `infoHash` | BT infoHash |

`static task_status parse_from_json(const nlohmann::json&)`：逐键 `contains` 判断后填入；数值字段对字符串用 `std::stoull`/`std::stoi` 转换；`files` 优先取 `path`，无 `path` 时取 `uris[0].uri`。解析异常 → `detail::throw_error`（抛 `std::runtime_error`）。

### 2.2 rpc_response

| 字段/方法 | 说明 |
|---|---|
| `jsonrpc` | 默认 `"2.0"` |
| `result` (`std::optional<json>`) | 成功结果 |
| `error` (`std::optional<json>`) | 错误对象 |
| `id` (`std::optional<string>`) | 请求 ID |
| `parse_from_json(json)` | 静态解析；JSON 异常→抛 |
| `has_error()` | `error` 有值即为真 |
| `get_error_message()` | 从 `error` 取可读消息 |

> ⚠️ **字段名是 aria2 的 camelCase**（`totalLength` 等），不是 C++ 成员名；`parse_from_json` 用 `contains` 保护，缺字段保持默认值不报错。

## 3. 完整示例

```cpp
#include <communication/aria2/detail/aria2_types.hpp>

nlohmann::json j = {{"gid","001"},{"status","active"},
                    {"totalLength","1000"},{"completedLength","250"}};
auto st = aria2_rpc::task_status::parse_from_json(j);
// st.total_length==1000, st.completed_length==250, st.status=="active"
```
