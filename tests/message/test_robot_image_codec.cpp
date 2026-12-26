/**
 * @file test_robot_image_codec.cpp
 * @brief Robot Control image_msg codec=0/1 序列化往返单测（T2B）
 *
 * 钉住 net/topic_msgs.h 中 payload_traits<robot_control::image_msg> 的口径：
 * 1. 头部 6 个 u32（seq/width/height/channels/step/codec，共 24 字节）；
 * 2. codec=0 按 step*height 截取原始 BGR 字节，越界或头部截断判无效；
 * 3. codec=1 把 24 字节头之后剩余全部字节当作 JPEG 码流，不按 step*height 校验；
 * 4. 未知 codec 判无效，不按 raw 错位解码。
 */

#include <debug/test.hpp>

#include "net/topic_msgs.h"

#include <cstdint>
#include <vector>

using message::node::payload_traits;
using robot_control::image_msg;

namespace {

image_msg make_raw_image(std::uint32_t seq, std::uint32_t w, std::uint32_t h) {
    image_msg m;
    m.seq = seq;
    m.width = w;
    m.height = h;
    m.channels = 3;
    m.step = w * 3;
    m.codec = 0;
    m.data.resize(static_cast<std::size_t>(m.step) * h);
    for (std::size_t i = 0; i < m.data.size(); ++i) {
        m.data[i] = static_cast<std::uint8_t>((i * 37 + seq) & 0xFFu);
    }
    return m;
}

} // namespace

DEBUG_TEST(robot_image_codec, raw_roundtrip) {
    const image_msg src = make_raw_image(11, 4, 3);
    const auto blob = payload_traits<image_msg>::to_bytes(src);
    DEBUG_EXPECT_EQ(blob.size(), 24u + 4u * 3u * 3u);

    image_msg out;
    DEBUG_EXPECT_TRUE(payload_traits<image_msg>::from_bytes(blob, out));
    DEBUG_EXPECT_EQ(out.seq, src.seq);
    DEBUG_EXPECT_EQ(out.width, src.width);
    DEBUG_EXPECT_EQ(out.height, src.height);
    DEBUG_EXPECT_EQ(out.channels, src.channels);
    DEBUG_EXPECT_EQ(out.step, src.step);
    DEBUG_EXPECT_EQ(out.codec, 0u);
    DEBUG_EXPECT_TRUE(out.data == src.data);
}

DEBUG_TEST(robot_image_codec, jpeg_roundtrip_short_stream) {
    // JPEG 码流远短于 step*height（模拟 1280x720 压缩后数万字节）
    image_msg src = make_raw_image(23, 1280, 720);
    src.codec = 1;
    src.data = {0xFF, 0xD8, 0xFF, 0xE0, 0x00, 0x10, 0x4A, 0x46, 0x49, 0x46, 0xFF, 0xD9};
    const auto blob = payload_traits<image_msg>::to_bytes(src);
    DEBUG_EXPECT_EQ(blob.size(), 24u + src.data.size());

    image_msg out;
    DEBUG_EXPECT_TRUE(payload_traits<image_msg>::from_bytes(blob, out));
    DEBUG_EXPECT_EQ(out.seq, src.seq);
    DEBUG_EXPECT_EQ(out.width, 1280u);
    DEBUG_EXPECT_EQ(out.height, 720u);
    DEBUG_EXPECT_EQ(out.channels, 3u);
    DEBUG_EXPECT_EQ(out.step, 3840u);
    DEBUG_EXPECT_EQ(out.codec, 1u);
    DEBUG_EXPECT_TRUE(out.data == src.data);
}

DEBUG_TEST(robot_image_codec, malformed_inputs_rejected) {
    const auto raw = payload_traits<image_msg>::to_bytes(make_raw_image(7, 4, 3));
    image_msg out;

    // 头部不足 24 字节
    DEBUG_EXPECT_FALSE(payload_traits<image_msg>::from_bytes(
        std::vector<std::uint8_t>(raw.begin(), raw.begin() + 20), out));

    // raw 声明的 step*height 越界
    DEBUG_EXPECT_FALSE(payload_traits<image_msg>::from_bytes(
        std::vector<std::uint8_t>(raw.begin(), raw.end() - 4), out));

    // 未知 codec 拒绝
    image_msg bad = make_raw_image(8, 4, 3);
    bad.codec = 2;
    DEBUG_EXPECT_FALSE(payload_traits<image_msg>::from_bytes(
        payload_traits<image_msg>::to_bytes(bad), out));
}

int main(int argc, char** argv) {
    auto config = debug::test::init(&argc, argv);
    return debug::test::run_all_tests(config);
}
