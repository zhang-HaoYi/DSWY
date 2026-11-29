# 模板类型化载荷与双轨选路（typed_payload / typed_endpoint）

> 模块文件：`include/message/node/typed_payload.h`（traits + 字节读写）、`include/message/node/typed_endpoint.h`（类型化 pub/sub）
> 归属：方案 §4.3 反哺归属表「模板类型化/二进制载荷 `publish<T>/subscribe<T>` + traits → message」（T5 引入）
> 交叉链接：[message README](./README.md)、[08_api_fragment_codec.md](./08_api_fragment_codec.md)、[09_api_udp_mcast_transport.md](./09_api_udp_mcast_transport.md)、[05_api_node_subsystem.md](./05_api_node_subsystem.md)

目录

1. [双轨选用口径（§4.4 分界）](#1-双轨选用口径4-4-分界)
2. [payload_traits 契约](#2-payload_traits-契约)
3. [API 参考](#3-api-参考)
4. [byte_writer / byte_reader](#4-byte_writer--byte_reader)
5. [类型化 pub/sub 行为](#5-类型化-pubsub-行为)
6. [与既有 publisher/subscriber 的关系](#6-与既有-publisher-subscriber-的关系)
7. [完整示例](#7-完整示例)
8. [常见问题](#8-常见问题)

## 1. 双轨选用口径（§4.4 分界）

同一 topic **只绑定一种载荷类型**，由模板参数在编译期定死；运行期不做类型探测。

| 轨道 | `is_json` | 类型 | 编码 | 传输 | 分片 |
|---|---|---|---|---|---|
| **JSON 轨** | `true` | `nlohmann::json`、`std::string` | `message_base` 的 `{"topic","type","payload"}` 文档 | `transport::publish`（既有路径） | 不分片；>1368 B（扣 32 B 头后的单数据报净荷上限）报错 |
| **二进制轨** | `false` | 其它一切类型（POD / 自定义特化） | `payload_traits<T>::to_bytes` | `transport::publish_binary` | §4.4 自动分片 |

**数据量分界（§4.4 原文口径）**：

- 结构化且 **> 1 KB** 或**含数组/栅格**（点云、深度图、地图、costmap）→ **二进制模板**
- **小状态**（odom、battery、tf、返航指令、快捷指令）→ **JSON**

示例侧对应关系（`examples/Robot Control/src/net/topic_msgs.h`）：

| 话题 | 类型 | 轨道 | 实测大小 |
|---|---|---|---|
| odom / battery / tf / heartbeat / home_point / quick_cmd / hello | `nlohmann::json` | JSON | 100–250 B |
| scan | `scan_msg` | 二进制 | 2020 B / 2 片 |
| pointcloud | `cloud_msg` | 二进制 | 120016 B / 88 片 |
| depth | `depth_msg` | 二进制 | 12308 B / 9 片 |
| map / costmap | `raster_msg` | 二进制 | 14432 B / 11 片 |
| path | `path_msg` | 二进制 | 496 B / 1 片（对照不分片路径） |

## 2. payload_traits 契约

```cpp
template<typename T, typename = void>
struct payload_traits {
    static constexpr bool is_json = false;
    static constexpr payload_track track = payload_track::binary;
    // 默认实现要求 std::is_trivially_copyable_v<T>，否则 static_assert 拦截
    static std::vector<std::uint8_t> to_bytes(const T& value);
    static bool from_bytes(const std::vector<std::uint8_t>& blob, T& out);
};
```

**接入方式**：

1. **POD 零配置**：`std::is_trivially_copyable_v<T>` 且无指针/可变长成员 ⇒ 直接用主模板（`memcpy` 搬运）。
2. **可变长类型必须特化**：含 `std::vector` / `std::string` 的类型**必须**自行特化，否则 `static_assert` 在编译期拦下——这是刻意的，避免误把容器内部指针当数据发出去。
3. **JSON 轨**：只需 `T` 是 `nlohmann::json` 或 `std::string`，已有特化，无需动手。

已提供的内置特化：

| 类型 | `is_json` | `track` |
|---|---|---|
| `std::string` | `true` | `json` |
| `nlohmann::json` | `true` | `json` |

便利谓词：

```cpp
template<typename T> inline constexpr bool is_json_payload_v   = payload_traits<T>::is_json;
template<typename T> inline constexpr bool is_binary_payload_v = !payload_traits<T>::is_json;
template<typename T> inline constexpr payload_track payload_track_of_v = payload_traits<T>::track;
```

## 3. API 参考

```cpp
namespace message::node {

enum class payload_track { json, binary };

// ---------------- traits ----------------
template<typename T, typename = void> struct payload_traits;

// ---------------- 类型化发布者 ----------------
template<typename MsgT>
class typed_publisher {
public:
    typed_publisher() = default;
    typed_publisher(std::string topic, std::shared_ptr<transport> transport);

    void publish(const MsgT& msg);                 // 按 is_json 自动选路

    std::string get_topic() const;
    bool valid() const;                            // 二进制轨要求 transport 支持
    const std::string& error() const;              // 不可用原因（空 = 可用）
    static constexpr const char* track_name();     // "json" / "binary"
};

// ---------------- 类型化订阅者 ----------------
template<typename MsgT>
class typed_subscriber {
public:
    using callback_type = std::function<void(const MsgT&)>;
    typed_subscriber() = default;
    typed_subscriber(std::string topic, std::shared_ptr<transport> transport);
    ~typed_subscriber();                           // 自动 unsubscribe

    void set_callback(callback_type cb);           // 替换语义：已订阅则重订阅
    void subscribe();
    void unsubscribe();

    std::string get_topic() const;
    bool is_subscribed() const;
    bool valid() const;
    const std::string& error() const;
    uint64_t subscription_id() const;
    static constexpr const char* track_name();
};

// ---------------- node_handle 上的入口 ----------------
template<typename MsgT>
typed_publisher<MsgT> advertise_typed(const std::string& topic,
                                      std::shared_ptr<transport> transport_override = nullptr);

template<typename MsgT>
typed_subscriber<MsgT> subscribe_typed(const std::string& topic,
                                       std::function<void(const MsgT&)> callback,
                                       std::shared_ptr<transport> transport_override = nullptr);

} // namespace message::node
```

`transport_override` 缺省 = 节点自身 transport（`intra_process` / `http` / `queue`）；传 `udp_mcast_transport` 即走组播分片。

## 4. byte_writer / byte_reader

供自定义特化使用，避免各处各写一套 `memcpy` 与字节序处理。**小端定序，与平台无关**，读回必须同一顺序。

```cpp
class byte_writer {
    void u8(std::uint8_t); void u16(std::uint16_t); void u32(std::uint32_t); void u64(std::uint64_t);
    void i32(std::int32_t); void f32(float); void f64(double);
    void raw(const void* p, std::size_t n);
    void str(const std::string& s);                  // 先 u32 长度再内容
    void f32_array(const std::vector<float>& v);     // 先 u32 个数再逐个 f32
    const std::vector<std::uint8_t>& bytes() const;
    std::vector<std::uint8_t> take();
    std::size_t size() const;
};

class byte_reader {
    explicit byte_reader(const std::uint8_t* data, std::size_t len);
    explicit byte_reader(const std::vector<std::uint8_t>& blob);
    std::uint8_t u8(); std::uint16_t u16(); std::uint32_t u32(); std::uint64_t u64();
    std::int32_t i32(); float f32(); double f64();
    std::string str(); std::vector<float> f32_array();
    bool ok() const;             // 越界读取置错误位，不抛异常
    std::size_t consumed() const;
    std::size_t remaining() const;
};
```

**越界不抛异常**是刻意设计：网络来的字节不可信，解析失败应能安静丢弃（`from_bytes` 返回 false），而不是让异常穿透接收线程。

## 5. 类型化 pub/sub 行为

**JSON 轨**（`is_json == true`）：

- `publish` 拼装与 `message_base::serialize()` **同结构**的文档（`{"topic","type":"json","payload"}`）后走 `transport::publish` —— 与既有 `publisher<json>` 同一路径，**零行为差异**。
- `subscribe` 走 `transport::subscribe`，按 `payload` 字段取值。反序列化失败静默忽略（与既有 `subscriber<T>` 同口径）。

**二进制轨**（`is_json == false`）：

- `publish` 调 `payload_traits<T>::to_bytes` 后走 `transport::publish_binary`。
- `subscribe` 走 `transport::subscribe_binary`，`from_bytes` 成功才回调。
- **前置校验**：若 transport `supports_binary() == false`（`intra_process` / `queue` / `http`），`valid()` 返回 false 且 `error()` 说明原因——**如实报错，不静默丢数据**。

**生命周期语义（重要）**：`typed_subscriber` 的回调捕获的是内部 `shared_ptr<shared_state>`，**不是 `this`**。因此：

- `subscribe_typed(...)` 的返回值被移动/析构不会让已在传输层注册的回调变成悬垂指针；
- `unsubscribe()` 先置 `alive=false` 再反注册，迟到的回调不会踩已失效的回调体。

这是 T5 实测过的真实坑：早期版本捕获 `this`，`auto sub = node->subscribe_typed<...>(...)` 在返回值 move 后原临时对象析构，一有数据到达就崩（UI 进程 `0xC0000005`）。

## 6. 与既有 publisher/subscriber 的关系

**完全并存，零改动。**

- `advertise<T>` / `subscribe<T>`（`publisher.h` / `subscriber.h`）的语义、行为、二进制兼容性一个字节都没变；
- `advertise_typed<T>` / `subscribe_typed<T>` 是**新增**入口，走同一份 `transport` 接口；
- 二进制通道在 `transport` 基类里是**默认空实现** + `supports_binary() = false`，因此 `intra_process_transport` / `queue_transport` / `http_transport` **一行都不用改**即可编译。

## 7. 完整示例

```cpp
#include "message/node/node_handle.h"
#include "message/node/typed_payload.h"
#include <nlohmann/json.hpp>
#include <vector>

// ---- 用户类型：含 vector ⇒ 必须自定义特化（不能靠默认 memcpy）----
struct cloud_msg {
    std::uint32_t seq = 0;
    std::uint32_t width = 0;
    std::vector<float> xyz;
};

namespace message::node {
template<>
struct payload_traits<cloud_msg, void> {
    static constexpr bool is_json = false;
    static constexpr payload_track track = payload_track::binary;

    static std::vector<std::uint8_t> to_bytes(const cloud_msg& m) {
        byte_writer w;
        w.u32(m.seq);
        w.u32(m.width);
        w.f32_array(m.xyz);
        return w.take();
    }
    static bool from_bytes(const std::vector<std::uint8_t>& blob, cloud_msg& m) {
        byte_reader r(blob);
        m.seq = r.u32();
        m.width = r.u32();
        m.xyz = r.f32_array();
        return r.ok();
    }
};
} // namespace message::node

int main() {
    using namespace message::node;

    auto node = node_handle::create("demo", "127.0.0.1", 0);
    node->enable_udp_mcast("239.255.42.97", 14550);
    auto mcast = node->get_mcast_transport();

    // 二进制轨：走组播 + §4.4 分片
    auto pub = node->advertise_typed<cloud_msg>("/robot_control/pointcloud", mcast);
    auto sub = node->subscribe_typed<cloud_msg>(
        "/robot_control/pointcloud",
        [](const cloud_msg& m) { /* 在接收线程回调，勿阻塞 */ }, mcast);

    cloud_msg m;
    m.seq = 1;
    m.width = 10000;
    m.xyz.assign(30000, 0.5f);
    pub.publish(m);                         // 120016 B ⇒ 88 片（每片净荷 ≤1368 B）

    // JSON 轨：走节点缺省 transport，与既有 publish<json> 等价
    auto jpub = node->advertise_typed<nlohmann::json>("/robot_control/battery");
    jpub.publish({{"percent", 86}});

    node->shutdown();
    return 0;
}
```

## 8. 常见问题

**Q：`static_assert` 报「payload_traits 默认特化要求 T 可平凡复制」怎么办？**
A：说明 `T` 含 `std::vector` / `std::string` / 指针。按 §7 的写法特化 `payload_traits<T>`（`is_json=false` + 自定义 `to_bytes`/`from_bytes`，用 `byte_writer`/`byte_reader`）。

**Q：二进制轨 `valid()==false`、`error()` 说 transport 不支持？**
A：`intra_process` / `queue` / `http` 三个既有 transport 的 `supports_binary()` 是 false（默认实现）。二进制轨必须显式传 `udp_mcast_transport` 给 `advertise_typed` / `subscribe_typed` 的 `transport_override`。

**Q：同进程大数据还要不要走组播？**
A：**不要**。§4.4 明确「同进程优先走 `intra_process_transport` 共享 buffer，不经 UDP 分片」。同进程用缺省 transport 的 JSON/文本通道即可承载任意长度（单测验证 128 KB 单次回调即完整，零分片）。

**Q：同一个 topic 能先发 JSON 再发二进制吗？**
A：不能。§4.4：同一 topic 只绑定一种载荷类型，由模板参数编译期定死。运行期混发会导致接收侧解析失败（JSON 侧静默忽略，二进制侧 `from_bytes` 返回 false）。
