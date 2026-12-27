# typed_payload 模块手册

> 模块文件：`include/message/node/typed_payload.h`（声明 + 全部实现内联在头文件中，无对应 `.cpp`）
> 职责：双轨载荷 traits——编译期判定类型走 JSON 轨还是二进制轨，并提供小端字节读写器（`byte_writer`/`byte_reader`）。
> 相关：[README.md](../README.md) · [node/typed_endpoint.md](./typed_endpoint.md)（消费方）· [node/fragment_codec.md](./fragment_codec.md)（二进制轨分片）

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [完整示例](#6-完整示例)
7. [常见问题](#7-常见问题)

## 1. 模块定位

- 职责边界：只做"类型 → 轨道"判定与字节转换，不含 socket、不含线程。
- 设计要点（与头文件注释一致）：
  1. **JSON 轨**（`is_json=true`）：`nlohmann::json` 与 `std::string`，走 `message_base` 既有路径（一个数据报，≤1368 B，超限报错不分片）。
  2. **二进制轨**（`is_json=false`）：其余一切类型；默认特化用 `memcpy` 搬运 POD。
  3. 同一 topic 只绑定一种载荷类型，由端点模板参数编译期定死，运行期不探测。

## 2. 引入方式与依赖

```cpp
#include "message/node/typed_payload.h"
```

内部引入：`<cstdint>/<cstring>/<string>/<type_traits>/<vector>`、`<nlohmann/json.hpp>`、`../../config.hpp`、`../message_compat.h`。header-only。

命名空间：本头暂以历史命名空间 `message::node` 定义，并在文末以 using-declaration 把 `payload_track` / `payload_traits` / `is_json_payload_v` / `is_binary_payload_v` / `payload_track_of_v` / `byte_writer` / `byte_reader` 再导出到规范名 `MES::node`（STANDARDS §1.4）。原因：示例 `examples/Robot Control/src/net/topic_msgs.h` 在 `message::node` 内显式特化 `payload_traits`，跨命名空间特化非法；待示例迁移后收口。本手册示例统一用 `MES::node::` 写法。

## 3. 类型定义

### 3.1 `enum class payload_track`

| 取值 | 含义 |
|---|---|
| `json` | JSON 轨（message_base 序列化路径） |
| `binary` | 二进制轨（§4.4 分片重组） |

### 3.2 `payload_traits<T>` 主模板（默认二进制 POD 轨）

| 成员 | 值/签名 |
|---|---|
| `static constexpr bool is_json` | `false` |
| `static constexpr payload_track track` | `binary` |
| `static_assert` | `std::is_trivially_copyable_v<T>`，否则编译错误（防把指针/可变长结构当数据发） |
| `static std::vector<std::uint8_t> to_bytes(const T&)` | `memcpy` 整块搬运 `sizeof(T)` |
| `static bool from_bytes(const std::vector<std::uint8_t>&, T&)` | 长度必须 `== sizeof(T)`，否则 `false` |

### 3.3 JSON 轨特化

| 特化 | `is_json` | `to_bytes` / `from_bytes` |
|---|---|---|
| `payload_traits<std::string, void>` | `true` | 字符串原文字节 / 还原字符串 |
| `payload_traits<nlohmann::json, void>` | `true` | `value.dump()` 字节 / `json::parse`（失败返回 `false`） |

### 3.4 便捷谓词

| 变量 | 定义 |
|---|---|
| `is_json_payload_v<T>` | `payload_traits<T>::is_json` |
| `is_binary_payload_v<T>` | `!payload_traits<T>::is_json` |
| `payload_track_of_v<T>` | `payload_traits<T>::track` |

## 4. API 参考

### 4.1 `class byte_writer`（小端，写序 = 调用序）

| 方法 | 写入内容 |
|---|---|
| `u8/u16/u32/u64(v)` | 小端无符号整数 |
| `i32(v)` | 按 u32 写 |
| `f32/f64(v)` | IEEE 位模式（memcpy 后按 u32/u64 小端写） |
| `raw(p, n)` | 原始字节 |
| `str(s)` | `u32 长度 + 内容`（读侧 `byte_reader::str()`） |
| `f32_array(v)` | `u32 个数 + 逐个 f32` |
| `bytes()` / `take()` / `size()` | 只读引用 / 移出 / 长度 |

### 4.2 `class byte_reader`（与 writer 严格对称）

| 方法 | 行为 |
|---|---|
| 构造 | `byte_reader(const std::uint8_t*, size_t)` 或 `explicit byte_reader(const std::vector<std::uint8_t>&)` |
| `u8/u16/u32/u64/i32/f32/f64/str/f32_array` | 按 writer 的对称顺序读；**越界读置 `failed_` 并返回 0/空**（不抛异常） |
| `ok()` | `!failed_`，整体成败检查 |
| `consumed()` / `remaining()` | 已读/剩余字节数 |

> ⚠️ `f32_array` 有额外防御：个数 `n > n_/4 + 1` 时直接置失败返回空，防恶意长度放大。

## 5. 行为详解

| 事项 | 事实 |
|---|---|
| 含 `std::vector`/`std::string` 的类型 | **必须**特化 `payload_traits`（`is_json=false` + 自定义 `to_bytes/from_bytes`），否则主模板 `static_assert` 编译失败 |
| 字节序 | `byte_writer/reader` 固定小端；默认 POD 特化是原生内存布局（⚠️ 跨字节序平台不可互发） |
| JSON 轨 `from_bytes` | `json::parse` 失败返回 `false`（不抛） |
| 默认 POD `from_bytes` | 长度不等于 `sizeof(T)` 返回 `false` |

## 6. 完整示例

```cpp
#include "message/node/typed_payload.h"
#include <iostream>

struct odom_msg { double x, y; };   // ① POD：走默认二进制轨

int main() {
    static_assert(MES::node::is_binary_payload_v<odom_msg>);
    odom_msg m{1.5, 2.5};
    auto blob = MES::node::payload_traits<odom_msg>::to_bytes(m);   // ② 序列化
    odom_msg back{};
    bool ok = MES::node::payload_traits<odom_msg>::from_bytes(blob, back);  // ③ 反序列化

    // 自定义可变长类型的正确姿势：特化 traits + byte_writer/reader
    MES::node::byte_writer w;
    w.str("abc"); w.f32(0.5f);
    MES::node::byte_reader r(w.bytes());
    std::cout << ok << " " << r.str() << " " << r.f32() << " " << r.ok() << "\n";
}
```

预期输出：

```text
1 abc 0.5 1
```

## 7. 常见问题

**我的结构体里有 `std::string`，为什么编译不过？**
结论：默认 `payload_traits` 要求 `std::is_trivially_copyable_v<T>`，含 `string/vector` 的类型不满足，`static_assert` 会给出明确报错。正确写法是为该类型特化 `payload_traits`（`is_json=false` + 用 `byte_writer/reader` 自定义 `to_bytes/from_bytes`），见 §6。
