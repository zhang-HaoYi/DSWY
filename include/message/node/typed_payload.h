#pragma once

#include "../../config.hpp"
#include "../message_compat.h"

/**
 * @file typed_payload.h
 * @brief 模板类型化载荷 traits — C4 双轨载荷的编译期选路口径
 *
 * 定位（方案 §4.3 反哺归属表「模板类型化/二进制载荷 + traits → message」）：
 *   本头只做**类型 → 轨道**的判定与字节转换，不含 socket、不含线程。
 *
 * 双轨口径（§4.4「数据量分界」硬规范）：
 *   · **JSON 轨**（`is_json = true`）：`nlohmann::json` 与 `std::string`。
 *     走既有 message_base JSON 路径（一个数据报，≤ kMaxFragmentBody(1368) B，
 *     **超限报错不分片**）。
 *   · **二进制轨**（`is_json = false`）：一切其它类型（示例侧的 odom/scan/pointcloud
 *     等 POD 结构）。结构化且 > 1 KB 或含数组/栅格（点云、深度图、地图、costmap）
 *     → 二进制模板 + §4.4 分片重组。
 *
 * 用户类型接入方式（两种皆可）：
 *   ① 为自己的类型特化 `payload_traits<T>`，提供
 *      `static constexpr bool is_json = false;` 与 `to_bytes/from_bytes`；
 *   ② 什么都不做：默认特化用 `memcpy` 直接搬运 POD（要求 `std::is_trivially_copyable_v<T>`
 *      且仅含定长成员）。含 `std::vector` / `std::string` 的可变长类型**必须**做 ①，
 *      否则 `static_assert` 会拦住（避免误把指针当数据发出去）。
 *
 * 同一 topic 只绑定一种载荷类型（§4.4）：由 `advertise_typed<T>` /
 * `subscribe_typed<T>` 的模板参数在编译期定死，运行期不做类型探测。
 *
 * 命名空间（STANDARDS §1.4 渐进整改）：规范名为 MES::node；本头暂保留
 * message::node 定义并在文末以 using-declaration 再导出到 MES::node。
 * 原因：examples/Robot Control/src/net/topic_msgs.h 在 message::node 内显式特化
 * payload_traits，跨命名空间特化非法；待示例迁移到 MES::node 后本头再收口。
 */

#include <cstdint>
#include <cstring>
#include <string>
#include <type_traits>
#include <vector>

#include <nlohmann/json.hpp>

namespace message::node {

// ============================================================
// 轨道判定
// ============================================================

/// 载荷轨道
enum class payload_track {
    json,     ///< JSON 轨（message_base 的 JSON 序列化路径）
    binary    ///< 二进制轨（§4.4 分片重组）
};

// ============================================================
// traits 主模板：默认二进制（memcpy 搬运 POD）
// ============================================================

/**
 * @brief 载荷类型 traits（主模板 = 二进制 POD 轨）
 *
 * @tparam T 载荷类型
 *
 * 默认实现要求 T 可平凡复制且不含指针/可变长成员：
 * 直接 `memcpy(&value, sizeof(T))`。这是「POD 结构零拷贝语义」的最简口径，
 * 适合示例里的 `odom_msg` / `scan_msg` 等定长结构。
 *
 * 若 T 含 `std::vector` / `std::string`，请特化本模板（见文件头 ①）。
 */
template<typename T, typename = void>
struct payload_traits {
    static constexpr bool is_json = false;
    static constexpr payload_track track = payload_track::binary;

    static_assert(std::is_trivially_copyable_v<T>,
                  "payload_traits<T> 默认特化要求 T 可平凡复制；"
                  "含 vector/string 的类型请特化 payload_traits（is_json=false + 自定义 to_bytes/from_bytes）");

    static std::vector<std::uint8_t> to_bytes(const T& value) {
        std::vector<std::uint8_t> out(sizeof(T));
        std::memcpy(out.data(), &value, sizeof(T));
        return out;
    }

    static bool from_bytes(const std::vector<std::uint8_t>& blob, T& out) {
        if (blob.size() != sizeof(T)) return false;
        std::memcpy(&out, blob.data(), sizeof(T));
        return true;
    }
};

// ============================================================
// JSON 轨特化
// ============================================================

/// `std::string` → JSON 轨（内容按 JSON 字符串编码，保持既有 message_base 语义）
template<>
struct payload_traits<std::string, void> {
    static constexpr bool is_json = true;
    static constexpr payload_track track = payload_track::json;

    static std::vector<std::uint8_t> to_bytes(const std::string& value) {
        return std::vector<std::uint8_t>(value.begin(), value.end());
    }

    static bool from_bytes(const std::vector<std::uint8_t>& blob, std::string& out) {
        out.assign(blob.begin(), blob.end());
        return true;
    }
};

/// `nlohmann::json` → JSON 轨（既有路径不变）
template<>
struct payload_traits<nlohmann::json, void> {
    static constexpr bool is_json = true;
    static constexpr payload_track track = payload_track::json;

    static std::vector<std::uint8_t> to_bytes(const nlohmann::json& value) {
        const std::string s = value.dump();
        return std::vector<std::uint8_t>(s.begin(), s.end());
    }

    static bool from_bytes(const std::vector<std::uint8_t>& blob, nlohmann::json& out) {
        try {
            out = nlohmann::json::parse(std::string(blob.begin(), blob.end()));
            return true;
        } catch (...) {
            return false;
        }
    }
};

// ============================================================
// 便捷谓词
// ============================================================

/// 该类型走 JSON 轨？
template<typename T>
inline constexpr bool is_json_payload_v = payload_traits<T>::is_json;

/// 该类型走二进制轨？
template<typename T>
inline constexpr bool is_binary_payload_v = !payload_traits<T>::is_json;

/// 该类型对应的轨道枚举
template<typename T>
inline constexpr payload_track payload_track_of_v = payload_traits<T>::track;

// ============================================================
// 二进制载荷的小端读写工具（示例侧结构体序列化用）
// ============================================================

/**
 * @brief 二进制写入器（小端，字节序跨平台固定）
 *
 * 供示例侧自定义 `payload_traits<T>::to_bytes` 使用：避免各处各写一套 memcpy
 * 与字节序处理。写入顺序 = 调用顺序，读回时必须同一顺序。
 */
class DSWY_API byte_writer {
public:
    void u8(std::uint8_t v) { buf_.push_back(v); }
    void u16(std::uint16_t v) {
        buf_.push_back(static_cast<std::uint8_t>(v & 0xFFu));
        buf_.push_back(static_cast<std::uint8_t>((v >> 8) & 0xFFu));
    }
    void u32(std::uint32_t v) {
        for (int i = 0; i < 4; ++i) {
            buf_.push_back(static_cast<std::uint8_t>((v >> (8 * i)) & 0xFFu));
        }
    }
    void u64(std::uint64_t v) {
        for (int i = 0; i < 8; ++i) {
            buf_.push_back(static_cast<std::uint8_t>((v >> (8 * i)) & 0xFFu));
        }
    }
    void i32(std::int32_t v) { u32(static_cast<std::uint32_t>(v)); }
    void f32(float v) {
        std::uint32_t bits = 0;
        std::memcpy(&bits, &v, sizeof(bits));
        u32(bits);
    }
    void f64(double v) {
        std::uint64_t bits = 0;
        std::memcpy(&bits, &v, sizeof(bits));
        u64(bits);
    }
    /// 原始字节块
    void raw(const void* p, std::size_t n) {
        const auto* b = static_cast<const std::uint8_t*>(p);
        buf_.insert(buf_.end(), b, b + n);
    }
    /// 先写 u32 长度，再写内容（读侧用 byte_reader::str()）
    void str(const std::string& s) {
        u32(static_cast<std::uint32_t>(s.size()));
        raw(s.data(), s.size());
    }
    /// 先写 u32 个数，再把每个元素的 f32 依次写入
    void f32_array(const std::vector<float>& v) {
        u32(static_cast<std::uint32_t>(v.size()));
        for (float f : v) f32(f);
    }

    const std::vector<std::uint8_t>& bytes() const { return buf_; }
    std::vector<std::uint8_t> take() { return std::move(buf_); }
    std::size_t size() const { return buf_.size(); }

private:
    std::vector<std::uint8_t> buf_;
};

/**
 * @brief 二进制读取器（与 byte_writer 严格对称）
 *
 * 越界读取时置错误位并返回 0，调用方用 `ok()` 检查整体成败（不抛异常）。
 */
class DSWY_API byte_reader {
public:
    byte_reader(const std::uint8_t* data, std::size_t len) : p_(data), n_(len) {}
    explicit byte_reader(const std::vector<std::uint8_t>& blob)
        : p_(blob.data()), n_(blob.size()) {}

    std::uint8_t u8() {
        if (!need(1)) return 0;
        return p_[pos_++];
    }
    std::uint16_t u16() {
        if (!need(2)) return 0;
        const std::uint16_t v = static_cast<std::uint16_t>(p_[pos_]) |
                                static_cast<std::uint16_t>(p_[pos_ + 1] << 8);
        pos_ += 2;
        return v;
    }
    std::uint32_t u32() {
        if (!need(4)) return 0;
        std::uint32_t v = 0;
        for (int i = 0; i < 4; ++i) {
            v |= static_cast<std::uint32_t>(p_[pos_ + i]) << (8 * i);
        }
        pos_ += 4;
        return v;
    }
    std::uint64_t u64() {
        if (!need(8)) return 0;
        std::uint64_t v = 0;
        for (int i = 0; i < 8; ++i) {
            v |= static_cast<std::uint64_t>(p_[pos_ + i]) << (8 * i);
        }
        pos_ += 8;
        return v;
    }
    std::int32_t i32() { return static_cast<std::int32_t>(u32()); }
    float f32() {
        const std::uint32_t bits = u32();
        float v = 0.0f;
        std::memcpy(&v, &bits, sizeof(v));
        return v;
    }
    double f64() {
        const std::uint64_t bits = u64();
        double v = 0.0;
        std::memcpy(&v, &bits, sizeof(v));
        return v;
    }
    std::string str() {
        const std::uint32_t n = u32();
        if (!need(n)) return {};
        std::string s(reinterpret_cast<const char*>(p_ + pos_), n);
        pos_ += n;
        return s;
    }
    std::vector<float> f32_array() {
        const std::uint32_t n = u32();
        if (n > n_ / sizeof(float) + 1) { failed_ = true; return {}; }
        if (!need(static_cast<std::size_t>(n) * sizeof(float))) return {};
        std::vector<float> v;
        v.reserve(n);
        for (std::uint32_t i = 0; i < n; ++i) v.push_back(f32());
        return v;
    }

    bool ok() const { return !failed_; }
    std::size_t consumed() const { return pos_; }
    std::size_t remaining() const { return n_ - (pos_ < n_ ? pos_ : n_); }

private:
    bool need(std::size_t bytes) {
        if (pos_ + bytes > n_) {
            failed_ = true;
            return false;
        }
        return true;
    }

    const std::uint8_t* p_ = nullptr;
    std::size_t n_ = 0;
    std::size_t pos_ = 0;
    bool failed_ = false;
};

} // namespace message::node

// ==============================================================================
// 变量别名向后兼容区（本头历史命名空间 message::node 的符号再导出到规范名 MES::node）
// ==============================================================================

namespace MES::node {
using message::node::payload_track;
using message::node::payload_traits;
using message::node::is_json_payload_v;
using message::node::is_binary_payload_v;
using message::node::payload_track_of_v;
using message::node::byte_writer;
using message::node::byte_reader;
} // namespace MES::node
