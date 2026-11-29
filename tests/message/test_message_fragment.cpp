/**
 * @file test_message_fragment.cpp
 * @brief §4.4 分片/重组 + 模板类型化载荷 + 周期定时器的最小单测（T5 反哺回归）
 *
 * 覆盖：
 *   1. 分片头编解码（32 B 固定头、网络字节序、magic 校验）
 *   2. 不分片路径（≤1368 B 单数据报）+ 单数据报边界 1368/1369/1400/1401
 *   3. >MTU 分片 + 乱序重组（单帧 ≥ 20 片）
 *   4. 重组超时丢弃计数（注入假时钟，500 ms 阈值）
 *   5. version 不匹配 / CRC 失败 / 重复片 / 超长头 各自计数
 *   6. 重组缓冲上限淘汰最老未完成消息（16 MB → 测试用小上限）
 *   7. payload_traits 双轨判定（json/string → JSON 轨；POD → 二进制轨）
 *   8. byte_writer / byte_reader 对称性
 *   9. runtime::periodic_timer 触发次数与 stop 幂等
 *
 * 说明：本文件是 T5 的**新增测试**（方案 C1 允许 tests/** 最小增量），
 *       不改动既有 tests/message 下任何文件的内容。
 */

#include "message/node/fragment_codec.h"
#include "message/node/node_handle.h"
#include "message/node/typed_payload.h"
#include "runtime/periodic_timer.hpp"

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

using namespace message::node;

namespace {

int g_passed = 0;
int g_failed = 0;

void check(bool cond, const std::string& what) {
    if (cond) {
        ++g_passed;
        std::printf("[PASS] %s\n", what.c_str());
    } else {
        ++g_failed;
        std::printf("[FAIL] %s\n", what.c_str());
    }
}

/// 造一条可复现的伪随机二进制载荷
std::vector<std::uint8_t> make_blob(std::size_t n, std::uint32_t seed = 12345u) {
    std::vector<std::uint8_t> v(n);
    std::uint32_t s = seed;
    for (std::size_t i = 0; i < n; ++i) {
        s = s * 1664525u + 1013904223u;
        v[i] = static_cast<std::uint8_t>((s >> 16) & 0xFFu);
    }
    return v;
}

// ---------------------------------------------------------------- 1. 头编解码
void test_header_codec() {
    std::printf("--- 1. 分片头编解码 ---\n");
    fragment_header h;
    h.flags = kFragmentFlagFragmented | kFragmentFlagBinary;
    h.topic_hash = topic_hash("/robot_control/pointcloud");
    h.msg_seq = 4242;
    h.frag_idx = 7;
    h.frag_count = 92;
    h.payload_len = 1368;
    h.total_len = 125864;
    h.crc32 = 0xDEADBEEFu;

    std::uint8_t raw[kFragmentHeaderSize] = {0};
    encode_header(h, raw);
    check(kFragmentHeaderSize == 32, "分片头固定 32 B");
    check(raw[0] == 0x4D && raw[1] == 0x4C && raw[2] == 0x46 && raw[3] == 0x47,
          "magic 'MLFG' 按网络字节序写在首 4 B");
    check(raw[4] == kFragmentVersion, "version 字节 = 1");
    check(raw[5] == (kFragmentFlagFragmented | kFragmentFlagBinary), "flags 字节");
    // topic_hash 大端：0x?? 在 raw[6..9]
    check(raw[6] == static_cast<std::uint8_t>((h.topic_hash >> 24) & 0xFFu),
          "topic_hash 网络字节序（大端）");

    fragment_header d;
    check(decode_header(raw, sizeof(raw), d), "decode_header 成功");
    check(d.magic == kFragmentMagic && d.version == h.version && d.flags == h.flags &&
              d.topic_hash == h.topic_hash && d.msg_seq == h.msg_seq &&
              d.frag_idx == h.frag_idx && d.frag_count == h.frag_count &&
              d.payload_len == h.payload_len && d.total_len == h.total_len &&
              d.crc32 == h.crc32,
          "编解码往返字段一致");

    // 短于 32 B / magic 错 → 拒收
    check(!decode_header(raw, 31, d), "长度不足 32 B → 拒收");
    std::uint8_t bad[kFragmentHeaderSize] = {0};
    check(!decode_header(bad, sizeof(bad), d), "magic 不匹配 → 拒收");
    check(!is_fragment_datagram(bad, sizeof(bad)), "is_fragment_datagram 对非本协议返回 false");

    // topic 归一化：前导 '/' 不影响哈希（与 http_transport 的 normalize 同口径）
    check(topic_hash("/a/b") == topic_hash("a/b"),
          "topic_hash 对前导 '/' 归一化");
}

// ---------------------------------------------------------------- 2. 不分片
void test_single_datagram() {
    std::printf("--- 2. 不分片路径 ---\n");
    const std::string topic = "/robot_control/battery";
    const std::vector<std::uint8_t> payload = {'{', '"', 'p', '"', ':', '8', '6', '}'};

    datagram_list out;
    const std::size_t n = fragment_message(topic, 1, /*binary=*/false,
                                           payload.data(), payload.size(), out);
    check(n == 1 && out.size() == 1, "≤1368 B → 恰好 1 片");
    check(out[0].size() == kFragmentHeaderSize + payload.size(), "数据报长度 = 头 + 净荷");

    fragment_header h;
    decode_header(out[0].data(), out[0].size(), h);
    check((h.flags & kFragmentFlagFragmented) == 0, "单片 flags 不含分片位");
    check(h.frag_count == 1 && h.frag_idx == 0, "frag_count=1");
    check(h.total_len == payload.size(), "total_len = 净荷长度");

    reassembler r;
    r.register_topic(topic);
    std::vector<std::uint8_t> got;
    std::uint8_t flags = 0;
    std::string got_topic;
    check(r.on_datagram(out[0].data(), out[0].size(), got, flags, &got_topic),
          "单片消息直接产出");
    check(got == payload, "净荷字节一致");
    check(got_topic == "robot_control/battery", "回传 topic（已归一化）");
    check(r.stats().get(topic).reassembled == 1, "统计：reassembled = 1");

    // 空载荷也产出 1 片
    datagram_list empty_out;
    check(fragment_message(topic, 2, false, nullptr, 0, empty_out) == 1,
          "空载荷仍产出 1 片");
}

// ---------------------------------------------------------------- 3. 大消息 + 乱序
void test_fragmented_out_of_order() {
    std::printf("--- 3. >MTU 分片 + 乱序重组 ---\n");
    const std::string topic = "/robot_control/pointcloud";
    const std::size_t size = 128 * 1024;   // 128 KB（§4.4 单帧上限）
    const auto blob = make_blob(size);

    datagram_list out;
    const std::size_t n = fragment_message(topic, 7, /*binary=*/true,
                                           blob.data(), blob.size(), out);
    std::printf("        payload=%zu B → %zu 片（单片净荷 ≤ %zu B）\n",
                size, n, kMaxFragmentBody);
    check(n >= 20, "单帧 ≥ 20 片（§4.4 质量门口径）");
    check(n == (size + kMaxFragmentBody - 1) / kMaxFragmentBody, "片数 = ceil(len / 单片净荷)");

    // 每片净荷 ≤ 1400（含头后数据报 ≤ 1400）
    bool all_fit = true;
    for (const auto& d : out) {
        if (d.size() > kMaxDatagramPayload) all_fit = false;
    }
    check(all_fit, "每条数据报 ≤ 1400 B（≤ MTU 净荷）");

    // 乱序喂入（奇数片先、偶数片后）
    reassembler r;
    r.register_topic(topic);
    std::vector<std::uint8_t> got;
    std::uint8_t flags = 0;
    bool done = false;
    std::size_t produced = 0;
    for (std::size_t i = 1; i < out.size(); i += 2) {
        if (r.on_datagram(out[i].data(), out[i].size(), got, flags)) { ++produced; }
    }
    check(produced == 0, "乱序前半（奇数片）不产出整消息");
    for (std::size_t i = 0; i < out.size(); i += 2) {
        if (r.on_datagram(out[i].data(), out[i].size(), got, flags)) { ++produced; done = true; }
    }
    check(done && produced == 1, "收齐后产出且仅产出一次");
    check(got == blob, "乱序重组字节完全一致（128 KB）");
    check((flags & kFragmentFlagBinary) != 0, "flags 保留二进制位");
    const auto st = r.stats().get(topic);
    check(st.reassembled == 1, "统计：reassembled = 1");
    check(st.rx_fragments == out.size(), "统计：rx_fragments = 片数");
    check(st.drop_rate() == 0.0, "统计：无丢弃时 drop_rate = 0");
}

// ---------------------------------------------------------------- 3b. 单数据报边界
/**
 * 单数据报边界的四个长度点（T5 修复轮新增）：
 *   · 1368 = kMaxFragmentBody：仍单数据报直发，无分片位；
 *   · 1369 = kMaxFragmentBody + 1：必须切成 2 片；
 *   · 1400 = kMaxDatagramPayload（含头口径）：必须切成 2 片，且首片净荷仍是 1368；
 *   · 1401：同样 2 片，第二片净荷 33 B。
 * 关键不变量：**任一路径**产出的数据报 ≤ 1400 B，且接收侧不把它判成畸形。
 * 修复前 1369..1400 走不分片路径，做出一条 32+len > 1400 的数据报，
 * 接收侧按 payload_len > kMaxFragmentBody 判 malformed → 静默黑洞。
 */
void test_single_datagram_boundary() {
    std::printf("--- 3b. 单数据报边界 1368 / 1369 / 1400 / 1401 ---\n");
    const std::string topic = "/robot_control/boundary";

    check(kMaxDatagramPayload == 1400, "kMaxDatagramPayload = 1400（含 32 B 头的总口径）");
    check(kMaxFragmentBody == 1368, "kMaxFragmentBody = 1400 - 32 = 1368（净荷口径）");

    struct point {
        std::size_t len;
        std::size_t want_frags;   ///< 期望片数
        bool want_split;          ///< 期望 flags bit0
    };
    const point points[] = {
        {kMaxFragmentBody, 1, false},               // 1368：单数据报直发
        {kMaxFragmentBody + 1, 2, true},            // 1369：必须分片
        {kMaxDatagramPayload, 2, true},             // 1400（含头口径）：必须分片
        {kMaxDatagramPayload + 1, 2, true},         // 1401：必须分片
    };

    for (const auto& p : points) {
        const auto blob = make_blob(p.len, static_cast<std::uint32_t>(p.len));
        datagram_list out;
        const std::size_t n = fragment_message(topic, static_cast<std::uint32_t>(p.len),
                                               /*binary=*/true, blob.data(), blob.size(), out);
        std::printf("        len=%zu B → %zu 片，首片数据报=%zu B\n",
                    p.len, n, out.empty() ? 0 : out[0].size());
        check(n == p.want_frags && out.size() == p.want_frags,
              "len=" + std::to_string(p.len) + " → 片数正确（期望 " +
                  std::to_string(p.want_frags) + "）");

        // 不变量 1：每条数据报（头+净荷）≤ 1400 B
        bool all_fit = true;
        bool all_body_fit = true;
        for (const auto& d : out) {
            if (d.size() > kMaxDatagramPayload) all_fit = false;
            fragment_header fh;
            if (!decode_header(d.data(), d.size(), fh)) { all_fit = false; continue; }
            if (fh.payload_len > kMaxFragmentBody) all_body_fit = false;
        }
        check(all_fit, "len=" + std::to_string(p.len) + " 每条数据报 ≤ 1400 B");
        check(all_body_fit, "len=" + std::to_string(p.len) + " 每片净荷 ≤ 1368 B");

        // 不变量 2：flags bit0 与是否真的分片一致
        fragment_header h0;
        decode_header(out[0].data(), out[0].size(), h0);
        check(((h0.flags & kFragmentFlagFragmented) != 0) == p.want_split,
              "len=" + std::to_string(p.len) + " 分片位与片数一致");

        // 不变量 3：接收侧不得把合法片判成畸形；整消息必须能重组回来
        reassembler r;
        r.register_topic(topic);
        std::vector<std::uint8_t> got;
        std::uint8_t flags = 0;
        std::string got_topic;
        std::size_t produced = 0;
        for (const auto& d : out) {
            if (r.on_datagram(d.data(), d.size(), got, flags, &got_topic)) ++produced;
        }
        const auto st = r.stats().get(topic);
        check(produced == 1 && got == blob,
              "len=" + std::to_string(p.len) + " 接收侧重组成功且字节一致");
        check(st.malformed_dropped == 0 && st.oversize_dropped == 0,
              "len=" + std::to_string(p.len) + " 接收侧不误判畸形/超限");
        check(st.drop_rate() == 0.0, "len=" + std::to_string(p.len) + " drop_rate = 0");
    }

    // 边界 1368 是多数据报直发的最后一档：数据报长度 = 32 + 1368 = 1400，恰好顶到上限
    {
        const auto blob = make_blob(kMaxFragmentBody, 99u);
        datagram_list out;
        fragment_message(topic, 1, true, blob.data(), blob.size(), out);
        check(out.size() == 1 && out[0].size() == kMaxDatagramPayload,
              "1368 B 载荷的数据报长度恰为 1400 B（顶到上限但不超）");
    }
}

// ---------------------------------------------------------------- 4. 超时丢弃
void test_timeout_drop() {
    std::printf("--- 4. 重组超时丢弃 ---\n");
    const std::string topic = "/robot_control/depth";
    const auto blob = make_blob(8192);
    datagram_list out;
    fragment_message(topic, 9, true, blob.data(), blob.size(), out);
    check(out.size() > 2, "测试载荷产生多片");

    std::int64_t fake_now = 1000;
    reassembler r([&fake_now]() { return fake_now; });
    r.register_topic(topic);

    std::vector<std::uint8_t> got;
    std::uint8_t flags = 0;
    // 只喂第 0 片（缺其余片）
    r.on_datagram(out[0].data(), out[0].size(), got, flags);
    check(r.pending_count() == 1, "未收齐 → 挂起 1 条");

    // 未到 500 ms：不清扫
    fake_now += 400;
    check(r.purge() == 0, "400 ms 未超时，不清扫");
    // 到 500 ms：清扫并计数
    fake_now += 100;
    check(r.purge() == 1, "500 ms 超时 → 丢弃 1 条");
    check(r.stats().get(topic).timeout_dropped == 1, "统计：timeout_dropped = 1");
    check(r.stats().get(topic).drop_rate() > 0.0, "统计：drop_rate > 0");
    check(r.pending_count() == 0, "超时后无挂起消息");
}

// ---------------------------------------------------------------- 5. 各类丢弃
void test_error_counters() {
    std::printf("--- 5. version / CRC / 重复片 / 畸形头 ---\n");
    const std::string topic = "/robot_control/scan";
    const auto blob = make_blob(4096, 777);
    datagram_list out;
    fragment_message(topic, 11, true, blob.data(), blob.size(), out);

    // 5.1 version 不匹配
    {
        reassembler r;
        r.register_topic(topic);
        auto d = out[0];
        d[4] = 99;   // 改 version
        std::vector<std::uint8_t> got;
        std::uint8_t flags = 0;
        const bool produced = r.on_datagram(d.data(), d.size(), got, flags);
        check(!produced, "version 不匹配 → 不产出");
        check(r.stats().get(topic).version_dropped == 1, "统计：version_dropped = 1");
    }
    // 5.2 CRC 失败
    {
        reassembler r;
        r.register_topic(topic);
        auto d = out[0];
        d[d.size() - 1] ^= 0xFFu;   // 破坏净荷
        std::vector<std::uint8_t> got;
        std::uint8_t flags = 0;
        check(!r.on_datagram(d.data(), d.size(), got, flags), "CRC 失配 → 不产出");
        check(r.stats().get(topic).crc_failed == 1, "统计：crc_failed = 1");
    }
    // 5.3 重复片
    {
        reassembler r;
        r.register_topic(topic);
        std::vector<std::uint8_t> got;
        std::uint8_t flags = 0;
        r.on_datagram(out[0].data(), out[0].size(), got, flags);
        r.on_datagram(out[0].data(), out[0].size(), got, flags);
        check(r.stats().get(topic).duplicate_fragments == 1,
              "统计：duplicate_fragments = 1");
        check(r.pending_count() == 1, "重复片不增加挂起数");
    }
    // 5.4 畸形：payload_len 与数据报长度不符
    {
        reassembler r;
        r.register_topic(topic);
        std::vector<std::uint8_t> got;
        std::uint8_t flags = 0;
        check(!r.on_datagram(out[0].data(), out[0].size() - 8, got, flags),
              "数据报短于头声明的 net_len → 拒收");
        check(r.stats().get(topic).malformed_dropped >= 1, "统计：malformed_dropped ≥ 1");
    }
    // 5.5 未注册 topic → 静默丢弃（不计错误）
    {
        reassembler r;
        std::vector<std::uint8_t> got;
        std::uint8_t flags = 0;
        check(!r.on_datagram(out[0].data(), out[0].size(), got, flags),
              "未注册 topic 不产出");
        check(r.stats().get(topic).rx_fragments == 0,
              "未注册 topic 不计入 rx_fragments（不算错误）");
    }
    // 5.6 单片净荷超限（payload_len > kMaxFragmentBody）→ 计 oversize（片级，不进 drop_rate）
    {
        reassembler r;
        r.register_topic(topic);
        fragment_header h;
        decode_header(out[0].data(), out[0].size(), h);
        h.payload_len = static_cast<std::uint32_t>(kMaxFragmentBody + 1);
        std::vector<std::uint8_t> d(kFragmentHeaderSize + h.payload_len, 0x11);
        encode_header(h, d.data());
        std::vector<std::uint8_t> got;
        std::uint8_t flags = 0;
        check(!r.on_datagram(d.data(), d.size(), got, flags),
              "payload_len > 1368 → 拒收");
        const auto st = r.stats().get(topic);
        check(st.oversize_dropped == 1, "统计：oversize_dropped = 1（超限片计数器有真实调用点）");
        check(st.malformed_dropped == 0, "超限片不计入 malformed（分类不重叠）");
        check(st.drop_rate() == 0.0, "片级超限不进 drop_rate 分子");
    }
}

// ---------------------------------------------------------------- 6. 缓冲上限
void test_buffer_limit_eviction() {
    std::printf("--- 6. 重组缓冲上限淘汰 ---\n");
    const std::string topic = "/robot_control/map";
    std::int64_t fake_now = 0;
    // 缓冲上限压到 4 KB 便于触发淘汰
    reassembler r([&fake_now]() { return fake_now; }, /*buffer_limit=*/4096,
                  kReassemblyTimeoutMs);
    r.register_topic(topic);

    // 造 3 条互不相同的大消息，各只喂第 0 片（每片 ~1368 B）
    int evicted_seen = 0;
    for (std::uint32_t seq = 1; seq <= 4; ++seq) {
        const auto blob = make_blob(128 * 1024, seq * 31u);
        datagram_list out;
        fragment_message(topic, seq, true, blob.data(), blob.size(), out);
        std::vector<std::uint8_t> got;
        std::uint8_t flags = 0;
        r.on_datagram(out[0].data(), out[0].size(), got, flags);
        fake_now += 10;   // 让 first_ms 递增，淘汰最老
    }
    evicted_seen = static_cast<int>(r.stats().get(topic).evicted);
    check(evicted_seen > 0, "超过缓冲上限 → 淘汰最老未完成消息（evicted > 0）");
    check(r.pending_bytes() <= r.buffer_limit(), "淘汰后挂起字节数回到上限内");
}

// ---------------------------------------------------------------- 7. 双轨 traits
struct pod_demo {
    std::int32_t seq = 0;
    float x = 0.0f;
    float y = 0.0f;
    float yaw = 0.0f;
};

void test_typed_traits() {
    std::printf("--- 7. payload_traits 双轨判定 ---\n");
    check(is_json_payload_v<nlohmann::json>, "nlohmann::json → JSON 轨");
    check(is_json_payload_v<std::string>, "std::string → JSON 轨");
    check(!is_json_payload_v<pod_demo>, "POD 结构 → 二进制轨");
    check(payload_track_of_v<nlohmann::json> == payload_track::json, "轨道枚举 json");
    check(payload_track_of_v<pod_demo> == payload_track::binary, "轨道枚举 binary");

    // POD 往返
    pod_demo a;
    a.seq = 42;
    a.x = 1.25f;
    a.y = -3.5f;
    a.yaw = 0.75f;
    auto blob = payload_traits<pod_demo>::to_bytes(a);
    check(blob.size() == sizeof(pod_demo), "POD to_bytes 长度 = sizeof(T)");
    pod_demo b;
    check(payload_traits<pod_demo>::from_bytes(blob, b), "POD from_bytes 成功");
    check(b.seq == a.seq && b.x == a.x && b.y == a.y && b.yaw == a.yaw,
          "POD 往返数值一致");
    check(!payload_traits<pod_demo>::from_bytes(std::vector<std::uint8_t>{1, 2}, b),
          "长度不符 → from_bytes 返回 false");

    // JSON 往返
    nlohmann::json j = {{"node", "sim_robot_node"}, {"seq", 3}};
    auto jb = payload_traits<nlohmann::json>::to_bytes(j);
    nlohmann::json j2;
    check(payload_traits<nlohmann::json>::from_bytes(jb, j2) && j2 == j,
          "JSON 往返一致");
}

// ---------------------------------------------------------------- 8. byte_writer/reader
void test_byte_io() {
    std::printf("--- 8. byte_writer / byte_reader 对称性 ---\n");
    byte_writer w;
    w.u8(7);
    w.u16(0xBEEF);
    w.u32(0x12345678u);
    w.u64(0x1122334455667788ull);
    w.i32(-42);
    w.f32(3.5f);
    w.f64(-1.25);
    w.str("hello-frag");
    w.f32_array({1.0f, 2.0f, 3.0f});

    byte_reader r(w.bytes());
    check(r.u8() == 7, "u8 往返");
    check(r.u16() == 0xBEEFu, "u16 小端往返");
    check(r.u32() == 0x12345678u, "u32 小端往返");
    check(r.u64() == 0x1122334455667788ull, "u64 小端往返");
    check(r.i32() == -42, "i32 往返");
    check(r.f32() == 3.5f, "f32 往返");
    check(r.f64() == -1.25, "f64 往返");
    check(r.str() == "hello-frag", "str 往返");
    const auto arr = r.f32_array();
    check(arr.size() == 3 && arr[0] == 1.0f && arr[2] == 3.0f, "f32_array 往返");
    check(r.ok() && r.remaining() == 0, "读取过程无越界且恰好读完");

    // 越界 → ok() 为 false（不抛异常）
    byte_reader bad(std::vector<std::uint8_t>{1, 2});
    bad.u32();
    check(!bad.ok(), "越界读取置错误位而非抛异常");
}

// ---------------------------------------------------------------- 9. periodic_timer
void test_periodic_timer() {
    std::printf("--- 9. runtime::periodic_timer ---\n");
    std::atomic<int> count{0};
    runtime::periodic_timer t(std::chrono::milliseconds(20), [&count]() {
        count.fetch_add(1);
    }, "unit_test_20ms");

    check(!t.is_running(), "构造后未运行");
    check(t.start(), "start() 成功");
    check(t.is_running(), "运行中");
    std::this_thread::sleep_for(std::chrono::milliseconds(220));
    t.stop();
    check(!t.is_running(), "stop() 后不再运行");
    check(count.load() >= 5, "约 10 次触发（实测 >= 5）");
    t.stop();   // 幂等
    check(!t.is_running(), "重复 stop() 幂等");

    const auto s = t.stats();
    std::printf("       %s\n", s.format("unit_test_20ms").c_str());
    check(s.trigger_count == static_cast<std::uint64_t>(count.load()),
          "stats().trigger_count = 实际回调次数");
    check(s.period_ms == 20.0, "stats().period_ms = 20");
    check(s.avg_jitter_ms >= 0.0, "avg_jitter_ms >= 0");

    // set_period 运行中生效
    std::atomic<int> c2{0};
    runtime::periodic_timer t2;
    runtime::periodic_timer t3 = runtime::periodic_timer::from_hz(50.0, [&c2]() {
        c2.fetch_add(1);
    }, "hz50");
    check(t3.period() == std::chrono::milliseconds(20), "from_hz(50) → 20 ms");
    check(t3.start(), "from_hz 定时器可启动");
    std::this_thread::sleep_for(std::chrono::milliseconds(120));
    t3.set_hz(10.0);
    check(t3.period() == std::chrono::milliseconds(100), "set_hz(10) → 100 ms");
    t3.stop();
    check(c2.load() >= 3, "改周期前已触发若干次");

    // 回调异常被吞掉并计数
    std::atomic<int> c4{0};
    runtime::periodic_timer t4(std::chrono::milliseconds(10), [&c4]() {
        c4.fetch_add(1);
        throw std::runtime_error("boom");
    }, "thrower");
    t4.start();
    std::this_thread::sleep_for(std::chrono::milliseconds(80));
    t4.stop();
    check(t4.stats().errors >= 1, "回调异常被吞掉并计入 errors");
    check(c4.load() >= 3, "异常后定时线程仍在跑（未死）");
}

// ---------------------------------------------------------------- 7b. 同进程共享路径
/**
 * 同进程大数据走 intra_process 共享路径（§4.4「同进程优先走 intra_process，
 * 不经 UDP 分片」）。验证点：
 *   · 大数据（128 KB）同进程收发零分片、零 UDP、单次回调即完整；
 *   · 用 node_handle::create(name) 走 intra_router，不启用任何 socket。
 */
void test_intra_process_shared_path() {
    std::printf("--- 7b. 同进程 intra_process 共享路径（不经 UDP）---\n");
    using namespace message::node;

    auto node = node_handle::create("t5_intra_sender");
    // 大数据：二进制轨在 intra_process 上不支持（默认空实现），这符合设计——
    // 同进程语义是「共享 buffer 直传」，用文本/JSON 通道即可承载任意长度。
    const std::string big(128 * 1024, 'D');   // 128 KB 单条，远超 UDP MTU
    std::atomic<int> got{0};
    std::string received;
    auto sub = node->subscribe<std::string>("/t5/intra/big", [&](const std::string& s) {
        received = s;
        got.fetch_add(1);
    });
    auto pub = node->advertise<std::string>("/t5/intra/big");
    pub.publish(big);

    check(got.load() == 1, "同进程 128 KB 单次回调即完整（不分片）");
    check(received.size() == big.size(), "同进程 128 KB 长度一致（不经 UDP 分片）");
    check(received == big, "同进程 128 KB 内容一致");

    // 二进制轨在 intra_process 上不支持 → typed 接口如实报错而非静默丢数据
    struct pod_big {
        std::int32_t v = 0;
        float f[8] = {};
    };
    // 用 advertise_typed 的缺省 transport（= 本节点 intra_process），走二进制轨
    typed_publisher<pod_big> bpub = node->advertise_typed<pod_big>("/t5/intra/bin");
    check(!bpub.valid(), "intra_process 不支持二进制轨 → valid()=false（不静默丢）");
    check(!bpub.error().empty(), "intra_process 二进制轨 error() 有说明");

    // JSON 轨在 intra_process 上正常（等价既有 advertise<json>）
    std::atomic<int> json_got{0};
    auto jsub = node->subscribe_typed<nlohmann::json>(
        "/t5/intra/json", [&](const nlohmann::json&) { json_got.fetch_add(1); });
    auto jpub = node->advertise_typed<nlohmann::json>("/t5/intra/json");
    jpub.publish(nlohmann::json{{"k", 1}});
    check(json_got.load() == 1, "typed JSON 轨经 intra_process 正常收发");

    sub.unsubscribe();
    jsub.unsubscribe();
    node->shutdown();
}

} // namespace

int main() {
    std::printf("===== T5 §4.4 分片/重组 + 类型化载荷 + 周期定时器单测 =====\n");
    test_header_codec();
    test_single_datagram();
    test_single_datagram_boundary();
    test_fragmented_out_of_order();
    test_timeout_drop();
    test_error_counters();
    test_buffer_limit_eviction();
    test_typed_traits();
    test_byte_io();
    test_intra_process_shared_path();
    test_periodic_timer();

    std::printf("===== 结果: %d 通过 / %d 失败 =====\n", g_passed, g_failed);
    return g_failed == 0 ? 0 : 1;
}
