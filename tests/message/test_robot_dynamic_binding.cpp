/**
 * @file test_robot_dynamic_binding.cpp
 * @brief Robot Control T5 仿 ROS 动态绑定、节点发现、格式校验与弹窗测试
 *
 * 钉住：
 * 1. data_bridge 默认订阅表不含 image/depth，3D 视图不再回填深度平铺栅格；
 * 2. node_registry 汇集静态包清单与运行时发现节点；
 * 3. 绑定/解绑动态订阅计数与回调生命周期（alive=false 后迟到回调不穿透）；
 * 4. 视图格式不匹配由传输线程入队、主线程 pump 后弹 popup_manager::show_info 且进程存活；
 * 5. image_msg codec=0 raw BGR 与 codec=1 JPEG 解码路径与坏帧拒绝；
 * 6. camera_info 尺寸按当前入帧校验（首帧不符即拒绝）与弹窗长消息折行。
 */

#include <debug/test.hpp>

#include "net/data_bridge.h"
#include "net/node_registry.h"
#include "view/view_format.h"

#include <UI/Window/control/model/popup.h>
#include <message/node/node_handle.h>

#include <atomic>
#include <cstdint>
#include <string>
#include <thread>
#include <utility>
#include <vector>

using namespace robot_control;

namespace {

/// 无网络的可控双轨 transport：记录订阅并按 topic 注入回调
class fake_transport : public message::node::transport {
public:
    struct record {
        std::uint64_t id = 0;
        std::string topic;
        bool binary = false;
        std::function<void(const std::string&)> text_cb;
        std::function<void(std::vector<std::uint8_t>)> bin_cb;
    };

    void publish(const std::string&, const std::string&) override {}
    std::string call_service(const std::string&, int, const std::string&,
                             const std::string&, int) override { return {}; }
    void advertise_service(const std::string&,
                           std::function<std::string(const std::string&)>) override {}
    void start() override { running_ = true; }
    void shutdown() override { running_ = false; }
    bool is_running() const override { return running_; }
    const char* get_type() const override { return "fake_dual_track"; }
    bool supports_binary() const override { return true; }

    std::uint64_t subscribe(const std::string& topic,
                            std::function<void(const std::string&)> cb) override {
        record r;
        r.id = ++next_id_;
        r.topic = topic;
        r.binary = false;
        r.text_cb = std::move(cb);
        records_.push_back(std::move(r));
        return next_id_;
    }

    std::uint64_t subscribe_binary(
        const std::string& topic,
        std::function<void(std::vector<std::uint8_t>)> cb) override {
        record r;
        r.id = ++next_id_;
        r.topic = topic;
        r.binary = true;
        r.bin_cb = std::move(cb);
        records_.push_back(std::move(r));
        return next_id_;
    }

    void unsubscribe(std::uint64_t id) override {
        for (auto& r : records_) {
            if (r.id == id) { r.text_cb = nullptr; r.bin_cb = nullptr; }
        }
    }

    /// 保留旧回调副本用于模拟反订阅后的迟到投递（验证 alive 保护）
    bool emit_text(const std::string& topic, const std::string& payload) {
        bool called = false;
        for (const auto& r : records_) {
            if (!r.binary && r.topic == topic && r.text_cb) {
                r.text_cb(payload);
                called = true;
            }
        }
        return called;
    }

    bool emit_binary(const std::string& topic, const std::vector<std::uint8_t>& blob) {
        bool called = false;
        for (const auto& r : records_) {
            if (r.binary && r.topic == topic && r.bin_cb) {
                r.bin_cb(blob);
                called = true;
            }
        }
        return called;
    }

    int active_count() const {
        int n = 0;
        for (const auto& r : records_) if (r.text_cb || r.bin_cb) ++n;
        return n;
    }

    int active_binary_count() const {
        int n = 0;
        for (const auto& r : records_) if (r.binary && r.bin_cb) ++n;
        return n;
    }

private:
    std::uint64_t next_id_ = 0;
    bool running_ = false;
    std::vector<record> records_;
};

app_config make_cfg() { return app_config{}; }

image_msg make_raw(std::uint32_t w, std::uint32_t h, std::uint8_t fill = 77) {
    image_msg m;
    m.seq = 7;
    m.width = w;
    m.height = h;
    m.channels = 3;
    m.step = w * 3;
    m.codec = 0;
    m.data.assign(static_cast<std::size_t>(m.step) * h, fill);
    return m;
}

depth_msg make_depth(std::uint32_t w, std::uint32_t h) {
    depth_msg m;
    m.seq = 9;
    m.width = w;
    m.height = h;
    m.max_range = 4.5f;
    m.data.assign(static_cast<std::size_t>(w) * h, 1.5f);
    return m;
}

/// 4x3 纯色 JPEG q90 码流（PIL 生成，codec=1 解码夹具）
const std::vector<std::uint8_t>& jpeg_fixture() {
    static const std::vector<std::uint8_t> bytes = {
    0xFF, 0xD8, 0xFF, 0xE0, 0x00, 0x10, 0x4A, 0x46, 0x49, 0x46, 0x00, 0x01, 0x01, 0x00, 0x00, 0x01,
    0x00, 0x01, 0x00, 0x00, 0xFF, 0xDB, 0x00, 0x43, 0x00, 0x03, 0x02, 0x02, 0x03, 0x02, 0x02, 0x03,
    0x03, 0x03, 0x03, 0x04, 0x03, 0x03, 0x04, 0x05, 0x08, 0x05, 0x05, 0x04, 0x04, 0x05, 0x0A, 0x07,
    0x07, 0x06, 0x08, 0x0C, 0x0A, 0x0C, 0x0C, 0x0B, 0x0A, 0x0B, 0x0B, 0x0D, 0x0E, 0x12, 0x10, 0x0D,
    0x0E, 0x11, 0x0E, 0x0B, 0x0B, 0x10, 0x16, 0x10, 0x11, 0x13, 0x14, 0x15, 0x15, 0x15, 0x0C, 0x0F,
    0x17, 0x18, 0x16, 0x14, 0x18, 0x12, 0x14, 0x15, 0x14, 0xFF, 0xDB, 0x00, 0x43, 0x01, 0x03, 0x04,
    0x04, 0x05, 0x04, 0x05, 0x09, 0x05, 0x05, 0x09, 0x14, 0x0D, 0x0B, 0x0D, 0x14, 0x14, 0x14, 0x14,
    0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14,
    0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14,
    0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0xFF, 0xC0,
    0x00, 0x11, 0x08, 0x00, 0x03, 0x00, 0x04, 0x03, 0x01, 0x22, 0x00, 0x02, 0x11, 0x01, 0x03, 0x11,
    0x01, 0xFF, 0xC4, 0x00, 0x1F, 0x00, 0x00, 0x01, 0x05, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09,
    0x0A, 0x0B, 0xFF, 0xC4, 0x00, 0xB5, 0x10, 0x00, 0x02, 0x01, 0x03, 0x03, 0x02, 0x04, 0x03, 0x05,
    0x05, 0x04, 0x04, 0x00, 0x00, 0x01, 0x7D, 0x01, 0x02, 0x03, 0x00, 0x04, 0x11, 0x05, 0x12, 0x21,
    0x31, 0x41, 0x06, 0x13, 0x51, 0x61, 0x07, 0x22, 0x71, 0x14, 0x32, 0x81, 0x91, 0xA1, 0x08, 0x23,
    0x42, 0xB1, 0xC1, 0x15, 0x52, 0xD1, 0xF0, 0x24, 0x33, 0x62, 0x72, 0x82, 0x09, 0x0A, 0x16, 0x17,
    0x18, 0x19, 0x1A, 0x25, 0x26, 0x27, 0x28, 0x29, 0x2A, 0x34, 0x35, 0x36, 0x37, 0x38, 0x39, 0x3A,
    0x43, 0x44, 0x45, 0x46, 0x47, 0x48, 0x49, 0x4A, 0x53, 0x54, 0x55, 0x56, 0x57, 0x58, 0x59, 0x5A,
    0x63, 0x64, 0x65, 0x66, 0x67, 0x68, 0x69, 0x6A, 0x73, 0x74, 0x75, 0x76, 0x77, 0x78, 0x79, 0x7A,
    0x83, 0x84, 0x85, 0x86, 0x87, 0x88, 0x89, 0x8A, 0x92, 0x93, 0x94, 0x95, 0x96, 0x97, 0x98, 0x99,
    0x9A, 0xA2, 0xA3, 0xA4, 0xA5, 0xA6, 0xA7, 0xA8, 0xA9, 0xAA, 0xB2, 0xB3, 0xB4, 0xB5, 0xB6, 0xB7,
    0xB8, 0xB9, 0xBA, 0xC2, 0xC3, 0xC4, 0xC5, 0xC6, 0xC7, 0xC8, 0xC9, 0xCA, 0xD2, 0xD3, 0xD4, 0xD5,
    0xD6, 0xD7, 0xD8, 0xD9, 0xDA, 0xE1, 0xE2, 0xE3, 0xE4, 0xE5, 0xE6, 0xE7, 0xE8, 0xE9, 0xEA, 0xF1,
    0xF2, 0xF3, 0xF4, 0xF5, 0xF6, 0xF7, 0xF8, 0xF9, 0xFA, 0xFF, 0xC4, 0x00, 0x1F, 0x01, 0x00, 0x03,
    0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01,
    0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0A, 0x0B, 0xFF, 0xC4, 0x00, 0xB5, 0x11, 0x00,
    0x02, 0x01, 0x02, 0x04, 0x04, 0x03, 0x04, 0x07, 0x05, 0x04, 0x04, 0x00, 0x01, 0x02, 0x77, 0x00,
    0x01, 0x02, 0x03, 0x11, 0x04, 0x05, 0x21, 0x31, 0x06, 0x12, 0x41, 0x51, 0x07, 0x61, 0x71, 0x13,
    0x22, 0x32, 0x81, 0x08, 0x14, 0x42, 0x91, 0xA1, 0xB1, 0xC1, 0x09, 0x23, 0x33, 0x52, 0xF0, 0x15,
    0x62, 0x72, 0xD1, 0x0A, 0x16, 0x24, 0x34, 0xE1, 0x25, 0xF1, 0x17, 0x18, 0x19, 0x1A, 0x26, 0x27,
    0x28, 0x29, 0x2A, 0x35, 0x36, 0x37, 0x38, 0x39, 0x3A, 0x43, 0x44, 0x45, 0x46, 0x47, 0x48, 0x49,
    0x4A, 0x53, 0x54, 0x55, 0x56, 0x57, 0x58, 0x59, 0x5A, 0x63, 0x64, 0x65, 0x66, 0x67, 0x68, 0x69,
    0x6A, 0x73, 0x74, 0x75, 0x76, 0x77, 0x78, 0x79, 0x7A, 0x82, 0x83, 0x84, 0x85, 0x86, 0x87, 0x88,
    0x89, 0x8A, 0x92, 0x93, 0x94, 0x95, 0x96, 0x97, 0x98, 0x99, 0x9A, 0xA2, 0xA3, 0xA4, 0xA5, 0xA6,
    0xA7, 0xA8, 0xA9, 0xAA, 0xB2, 0xB3, 0xB4, 0xB5, 0xB6, 0xB7, 0xB8, 0xB9, 0xBA, 0xC2, 0xC3, 0xC4,
    0xC5, 0xC6, 0xC7, 0xC8, 0xC9, 0xCA, 0xD2, 0xD3, 0xD4, 0xD5, 0xD6, 0xD7, 0xD8, 0xD9, 0xDA, 0xE2,
    0xE3, 0xE4, 0xE5, 0xE6, 0xE7, 0xE8, 0xE9, 0xEA, 0xF2, 0xF3, 0xF4, 0xF5, 0xF6, 0xF7, 0xF8, 0xF9,
    0xFA, 0xFF, 0xDA, 0x00, 0x0C, 0x03, 0x01, 0x00, 0x02, 0x11, 0x03, 0x11, 0x00, 0x3F, 0x00, 0xE0,
    0xA8, 0xA2, 0x8A, 0xFE, 0x8D, 0x3F, 0x02, 0x3F, 0xFF, 0xD9,
    };
    return bytes;
}

nlohmann::json make_camera_info(const std::string& camera, int w, int h, int dw, int dh) {
    return {{"camera", camera}, {"fx", 600.0}, {"fy", 600.0},
            {"cx", w / 2.0}, {"cy", h / 2.0},
            {"width", w}, {"height", h},
            {"depth_width", dw}, {"depth_height", dh},
            {"stride", 1}, {"align", false}, {"depth_unit", "m"},
            {"max_range", 4.5}, {"baseline", 0.06}};
}

} // namespace

DEBUG_TEST(robot_dynamic_binding, default_subscriptions_exclude_camera) {
    const auto cfg = make_cfg();
    const auto defaults = data_bridge::default_subscription_topics(cfg);
    DEBUG_EXPECT_EQ(defaults.size(), 10u);
    for (const auto& t : defaults) {
        DEBUG_EXPECT_TRUE(t != cfg.topic_depth);
        DEBUG_EXPECT_TRUE(t != cfg.topic_image_stereo);
        DEBUG_EXPECT_TRUE(t != cfg.topic_image_realsense);
    }

    auto node = message::node::node_handle::create("test_bridge_default");
    auto tr = std::make_shared<fake_transport>();
    data_bridge bridge;
    DEBUG_EXPECT_EQ(bridge.attach(node, tr, cfg), 10);
    DEBUG_EXPECT_EQ(bridge.dynamic_subscription_count(), 0);
    DEBUG_EXPECT_EQ(tr->active_binary_count(), 5);

    ui::render::view_scene_data data;
    bridge.pump(data);
    const auto blob = message::node::payload_traits<depth_msg>::to_bytes(make_depth(4, 3));
    DEBUG_EXPECT_FALSE(tr->emit_binary(cfg.topic_depth, blob));
    DEBUG_EXPECT_TRUE(data.depth.values.empty());
    bridge.detach();
    DEBUG_EXPECT_EQ(tr->active_count(), 0);
    node->shutdown();
}

DEBUG_TEST(robot_dynamic_binding, registry_collects_static_and_discovered) {
    const auto cfg = make_cfg();
    node_registry::registry reg;
    reg.update_static({"sim_robot_node", "stereo_camera_node_rgb"}, cfg);
    DEBUG_EXPECT_EQ(reg.count(), 2u);
    DEBUG_EXPECT_EQ(reg.camera_of("stereo_camera_node_rgb"), std::string("stereo"));

    network::discovery::discovered_node peer;
    peer.name = "realsense_camera_node_depth";
    peer.host = "127.0.0.1";
    peer.port = 11312;
    peer.last_seen_ms = 12345;
    peer.subs = {cfg.topic_scan};
    reg.update_discovered({peer}, cfg);
    DEBUG_EXPECT_EQ(reg.count(), 3u);
    DEBUG_EXPECT_TRUE(reg.known("sim_robot_node"));
    DEBUG_EXPECT_EQ(reg.camera_of("realsense_camera_node_depth"), std::string("realsense"));
    const std::string text = reg.text();
    DEBUG_EXPECT_TRUE(text.find("static") != std::string::npos);
    DEBUG_EXPECT_TRUE(text.find("mcast") != std::string::npos);
    DEBUG_EXPECT_EQ(node_registry::payload_type_of_topic(cfg.topic_depth, cfg),
                    std::string("depth_msg"));
    DEBUG_EXPECT_EQ(node_registry::payload_type_of_topic(cfg.topic_image_stereo, cfg),
                    std::string("image_msg"));
}

DEBUG_TEST(robot_dynamic_binding, bind_unbind_lifecycle_and_stale_callback) {
    const auto cfg = make_cfg();
    auto node = message::node::node_handle::create("test_bridge_dynamic");
    auto tr = std::make_shared<fake_transport>();
    data_bridge bridge;
    DEBUG_EXPECT_EQ(bridge.attach(node, tr, cfg), 10);

    DEBUG_EXPECT_TRUE(bridge.bind_view_stream(view_format::view_kind::depth,
                                              "stereo_camera_node_depth",
                                              cfg.topic_depth, "depth_msg", "stereo"));
    DEBUG_EXPECT_EQ(bridge.dynamic_subscription_count(), 2);
    DEBUG_EXPECT_TRUE(bridge.binding(view_format::view_kind::depth).bound);

    DEBUG_EXPECT_TRUE(bridge.bind_view_stream(view_format::view_kind::rgb,
                                              "stereo_camera_node_rgb",
                                              cfg.topic_image_stereo, "image_msg", "stereo"));
    DEBUG_EXPECT_EQ(bridge.dynamic_subscription_count(), 3);

    const auto depth_blob = message::node::payload_traits<depth_msg>::to_bytes(make_depth(4, 3));
    DEBUG_EXPECT_TRUE(tr->emit_binary(cfg.topic_depth, depth_blob));
    DEBUG_EXPECT_TRUE(bridge.depth_frame().valid);
    DEBUG_EXPECT_EQ(bridge.counters().depth, 1u);

    bridge.unbind_view_stream(view_format::view_kind::depth);
    DEBUG_EXPECT_EQ(bridge.dynamic_subscription_count(), 2);
    DEBUG_EXPECT_FALSE(bridge.binding(view_format::view_kind::depth).bound);
    DEBUG_EXPECT_FALSE(bridge.depth_frame().valid);
    // 反订阅后再投递同一话题：transport 已无回调，计数不增、不崩
    DEBUG_EXPECT_FALSE(tr->emit_binary(cfg.topic_depth, depth_blob));
    DEBUG_EXPECT_EQ(bridge.counters().depth, 1u);

    bridge.unbind_view_stream(view_format::view_kind::rgb);
    DEBUG_EXPECT_EQ(bridge.dynamic_subscription_count(), 0);
    DEBUG_EXPECT_EQ(tr->active_count(), 5);
    bridge.detach();
    DEBUG_EXPECT_EQ(tr->active_count(), 0);
    node->shutdown();
}

DEBUG_TEST(robot_dynamic_binding, format_mismatch_popup_and_codec_decode) {
    const auto cfg = make_cfg();
    ui::control::popup_manager::instance().close();
    int popup_count = 0;
    std::string last_error;

    auto node = message::node::node_handle::create("test_bridge_format");
    auto tr = std::make_shared<fake_transport>();
    data_bridge bridge;
    bridge.set_error_throttle_ms(0);
    bridge.set_format_error_callback([&](const std::string& title,
                                         const std::string& message) {
        ++popup_count;
        last_error = title + ": " + message;
        ui::control::popup_manager::instance().show_info(title, message);
    });
    DEBUG_EXPECT_EQ(bridge.attach(node, tr, cfg), 10);

    // 绑定前不匹配：Depth 视图要求 depth_msg，注入 image_msg 类型
    const bool bound = bridge.bind_view_stream(view_format::view_kind::depth,
                                               "injected_bad_node",
                                               cfg.topic_image_stereo, "image_msg");
    DEBUG_EXPECT_FALSE(bound);
    DEBUG_EXPECT_EQ(bridge.dynamic_subscription_count(), 0);
    DEBUG_EXPECT_EQ(bridge.counters().bind_rejected, 1u);
    bridge.pump_popup_errors();
    DEBUG_EXPECT_EQ(popup_count, 1);
    DEBUG_EXPECT_TRUE(ui::control::popup_manager::instance().has_popup());
    DEBUG_EXPECT_TRUE(last_error.find("requires depth_msg") != std::string::npos);
    ui::control::popup_manager::instance().close();

    // 合法绑定 RGB 后注入坏帧（codec=1 但 JPEG 码流损坏，解码失败）
    DEBUG_EXPECT_TRUE(bridge.bind_view_stream(view_format::view_kind::rgb,
                                              "stereo_camera_node_rgb",
                                              cfg.topic_image_stereo, "image_msg", "stereo"));
    image_msg bad = make_raw(4, 3);
    bad.codec = 1;
    bad.data = {0xFF, 0xD8, 0x11, 0x22, 0x33, 0xFF, 0xD9};
    tr->emit_binary(cfg.topic_image_stereo,
                    message::node::payload_traits<image_msg>::to_bytes(bad));
    DEBUG_EXPECT_EQ(bridge.counters().frame_rejected, 1u);
    DEBUG_EXPECT_FALSE(bridge.rgb_frame().valid);
    bridge.pump_popup_errors();
    DEBUG_EXPECT_GE(popup_count, 2);
    DEBUG_EXPECT_TRUE(ui::control::popup_manager::instance().has_popup());
    ui::control::popup_manager::instance().close();

    // camera_info 来源不符也拒绝
    bridge.on_view_camera_info(make_camera_info("realsense", 4, 3, 4, 3));
    tr->emit_binary(cfg.topic_image_stereo,
                    message::node::payload_traits<image_msg>::to_bytes(make_raw(4, 3)));
    DEBUG_EXPECT_FALSE(bridge.rgb_frame().valid);
    DEBUG_EXPECT_GE(bridge.counters().frame_rejected, 2u);

    // 来源匹配后：codec=0 raw BGR 解码成功
    bridge.on_view_camera_info(make_camera_info("stereo", 4, 3, 4, 3));
    tr->emit_binary(cfg.topic_image_stereo,
                    message::node::payload_traits<image_msg>::to_bytes(make_raw(4, 3, 77)));
    DEBUG_EXPECT_TRUE(bridge.rgb_frame().valid);
    DEBUG_EXPECT_EQ(bridge.rgb_frame().codec, 0u);
    DEBUG_EXPECT_EQ(bridge.rgb_frame().bgr.size(), 4u * 3u * 3u);
    DEBUG_EXPECT_EQ(bridge.rgb_frame().bgr[0], static_cast<std::uint8_t>(77));

    // codec=1 JPEG 解码成功（stb_image 等价路径）
    image_msg jpg = make_raw(4, 3);
    jpg.codec = 1;
    jpg.data = jpeg_fixture();
    tr->emit_binary(cfg.topic_image_stereo,
                    message::node::payload_traits<image_msg>::to_bytes(jpg));
    DEBUG_EXPECT_TRUE(bridge.rgb_frame().valid);
    DEBUG_EXPECT_EQ(bridge.rgb_frame().codec, 1u);
    DEBUG_EXPECT_EQ(bridge.rgb_frame().width, 4);
    DEBUG_EXPECT_EQ(bridge.rgb_frame().height, 3);
    DEBUG_EXPECT_EQ(bridge.rgb_frame().bgr.size(), 4u * 3u * 3u);
    DEBUG_EXPECT_EQ(bridge.counters().rgb, 2u);

    // camera_info 尺寸不符 → 拒绝该帧并弹窗
    bridge.on_view_camera_info(make_camera_info("stereo", 8, 6, 8, 6));
    const auto before = bridge.counters().frame_rejected;
    tr->emit_binary(cfg.topic_image_stereo,
                    message::node::payload_traits<image_msg>::to_bytes(make_raw(4, 3)));
    DEBUG_EXPECT_EQ(bridge.counters().frame_rejected, before + 1u);
    bridge.pump_popup_errors();
    DEBUG_EXPECT_GE(popup_count, 4);

    ui::control::popup_manager::instance().close();
    bridge.detach();
    node->shutdown();
}

DEBUG_TEST(robot_dynamic_binding, transport_thread_error_pumped_on_main_thread) {
    const auto cfg = make_cfg();
    ui::control::popup_manager::instance().close();
    const auto main_tid = std::this_thread::get_id();
    std::atomic<int> callback_count{0};
    std::atomic<bool> callback_on_main{true};
    std::atomic<bool> injected_off_main{false};

    auto node = message::node::node_handle::create("test_bridge_transport_thread");
    auto tr = std::make_shared<fake_transport>();
    data_bridge bridge;
    bridge.set_error_throttle_ms(0);
    bridge.set_format_error_callback([&](const std::string&, const std::string&) {
        ++callback_count;
        if (std::this_thread::get_id() != main_tid) callback_on_main = false;
    });
    DEBUG_EXPECT_EQ(bridge.attach(node, tr, cfg), 10);
    DEBUG_EXPECT_TRUE(bridge.bind_view_stream(view_format::view_kind::rgb,
                                              "stereo_camera_node_rgb",
                                              cfg.topic_image_stereo, "image_msg", "stereo"));

    image_msg bad = make_raw(4, 3);
    bad.channels = 4;   // RGB 视图要求 3 通道
    bad.step = 16;
    bad.data.assign(48, 77);
    const auto blob = message::node::payload_traits<image_msg>::to_bytes(bad);

    // 在独立线程经订阅的 transport 回调投递坏帧：模拟组播/HTTP 传输线程
    std::thread transport_thread([&]() {
        injected_off_main.store(std::this_thread::get_id() != main_tid);
        tr->emit_binary(cfg.topic_image_stereo, blob);
    });
    transport_thread.join();

    DEBUG_EXPECT_TRUE(injected_off_main.load());
    DEBUG_EXPECT_EQ(bridge.counters().frame_rejected, 1u);
    DEBUG_EXPECT_EQ(callback_count.load(), 0);

    // 主线程消费入队错误后才执行 UI 回调，popup_manager 全程仅主线程访问
    bridge.pump_popup_errors();
    DEBUG_EXPECT_EQ(callback_count.load(), 1);
    DEBUG_EXPECT_TRUE(callback_on_main.load());
    bridge.pump_popup_errors();
    DEBUG_EXPECT_EQ(callback_count.load(), 1);
    bridge.detach();
    node->shutdown();
}

DEBUG_TEST(robot_dynamic_binding, camera_info_size_checked_on_first_frame) {
    const auto cfg = make_cfg();
    ui::control::popup_manager::instance().close();
    int error_count = 0;
    auto node = message::node::node_handle::create("test_bridge_first_frame");
    auto tr = std::make_shared<fake_transport>();
    data_bridge bridge;
    bridge.set_error_throttle_ms(0);
    bridge.set_format_error_callback([&](const std::string&, const std::string&) {
        ++error_count;
    });
    DEBUG_EXPECT_EQ(bridge.attach(node, tr, cfg), 10);

    // RGB：camera_info 声明 8x6，首帧 4x3 必须立即拒绝（不依赖上一帧快照）
    DEBUG_EXPECT_TRUE(bridge.bind_view_stream(view_format::view_kind::rgb,
                                              "stereo_camera_node_rgb",
                                              cfg.topic_image_stereo, "image_msg", "stereo"));
    bridge.on_view_camera_info(make_camera_info("stereo", 8, 6, 8, 6));
    tr->emit_binary(cfg.topic_image_stereo,
                    message::node::payload_traits<image_msg>::to_bytes(make_raw(4, 3)));
    DEBUG_EXPECT_EQ(bridge.counters().frame_rejected, 1u);
    DEBUG_EXPECT_FALSE(bridge.rgb_frame().valid);
    DEBUG_EXPECT_EQ(bridge.counters().rgb, 0u);

    // Depth：camera_info 声明深度 8x6，首帧 4x3 同样立即拒绝
    bridge.unbind_view_stream(view_format::view_kind::rgb);
    DEBUG_EXPECT_TRUE(bridge.bind_view_stream(view_format::view_kind::depth,
                                              "stereo_camera_node_depth",
                                              cfg.topic_depth, "depth_msg", "stereo"));
    bridge.on_view_camera_info(make_camera_info("stereo", 8, 6, 8, 6));
    tr->emit_binary(cfg.topic_depth,
                    message::node::payload_traits<depth_msg>::to_bytes(make_depth(4, 3)));
    DEBUG_EXPECT_EQ(bridge.counters().frame_rejected, 2u);
    DEBUG_EXPECT_FALSE(bridge.depth_frame().valid);
    DEBUG_EXPECT_EQ(bridge.counters().depth, 0u);

    bridge.pump_popup_errors();
    DEBUG_EXPECT_GE(error_count, 2);
    bridge.detach();
    node->shutdown();
}

DEBUG_TEST(robot_dynamic_binding, camera_info_mismatch_from_transport_thread_no_race) {
    const auto cfg = make_cfg();
    const auto main_tid = std::this_thread::get_id();
    std::atomic<int> callback_count{0};
    std::atomic<int> callback_on_main{0};
    std::atomic<bool> last_title_ok{true};
    std::atomic<bool> injected_off_main{false};

    auto node = message::node::node_handle::create("test_bridge_camera_info_thread");
    auto tr = std::make_shared<fake_transport>();
    data_bridge bridge;
    bridge.set_error_throttle_ms(0);
    bridge.set_format_error_callback([&](const std::string& title,
                                         const std::string& message) {
        ++callback_count;
        if (std::this_thread::get_id() == main_tid) ++callback_on_main;
        if (title != "Camera info mismatch" || message.empty()) last_title_ok = false;
    });
    DEBUG_EXPECT_EQ(bridge.attach(node, tr, cfg), 10);
    DEBUG_EXPECT_TRUE(bridge.bind_view_stream(view_format::view_kind::rgb,
                                              "stereo_camera_node_rgb",
                                              cfg.topic_image_stereo, "image_msg", "stereo"));

    // 合法 message_base 信封 + 非法 camera_info 载荷（width=0 / camera 字段类型错）
    const auto bad_width = make_camera_info("stereo", 0, 3, 0, 3);
    const std::string bad_width_envelope =
        nlohmann::json{{"topic", cfg.topic_camera_info}, {"payload", bad_width}}.dump();
    const std::string bad_json_envelope =
        nlohmann::json{{"topic", cfg.topic_camera_info},
                       {"payload", {{"camera", 123}}}}.dump();

    // 阶段一：传输线程注入单条非法 camera_info，主线程 pump 后回调恰好一次
    std::thread transport_thread([&]() {
        injected_off_main.store(std::this_thread::get_id() != main_tid);
        tr->emit_text(cfg.topic_camera_info, bad_width_envelope);
    });
    transport_thread.join();
    DEBUG_EXPECT_TRUE(injected_off_main.load());
    DEBUG_EXPECT_EQ(bridge.counters().camera_info, 1u);
    DEBUG_EXPECT_EQ(bridge.counters().frame_rejected, 1u);
    DEBUG_EXPECT_EQ(callback_count.load(), 0);
    bridge.pump_popup_errors();
    DEBUG_EXPECT_EQ(callback_count.load(), 1);
    DEBUG_EXPECT_EQ(callback_on_main.load(), 1);
    DEBUG_EXPECT_TRUE(last_title_ok.load());
    bridge.pump_popup_errors();
    DEBUG_EXPECT_EQ(callback_count.load(), 1);

    // 阶段二：传输线程持续注入非法 camera_info，主线程并发 pump_popup_errors()，
    // 钉住 pending_errors_ / last_error_at_ / error_throttle_ms_ / error_cb_ 的锁域
    constexpr int kInjections = 200;
    std::thread stress_thread([&]() {
        for (int i = 0; i < kInjections; ++i) {
            tr->emit_text(cfg.topic_camera_info,
                          (i % 2 == 0) ? bad_width_envelope : bad_json_envelope);
        }
    });
    for (int i = 0; i < 400; ++i) {
        bridge.pump_popup_errors();
    }
    stress_thread.join();
    bridge.pump_popup_errors();
    DEBUG_EXPECT_EQ(bridge.counters().camera_info,
                    static_cast<std::uint64_t>(kInjections + 1));
    DEBUG_EXPECT_EQ(bridge.counters().frame_rejected,
                    static_cast<std::uint64_t>(kInjections + 1));
    DEBUG_EXPECT_EQ(callback_count.load(), kInjections + 1);
    DEBUG_EXPECT_EQ(callback_on_main.load(), kInjections + 1);
    DEBUG_EXPECT_TRUE(last_title_ok.load());

    bridge.detach();
    node->shutdown();
}

DEBUG_TEST(robot_dynamic_binding, popup_message_wraps_long_text) {
    ui::control::popup p;
    p.set_title("View format mismatch");
    p.set_message("short");
    p.set_window_size(1280, 800);
    const int short_h = p.get_bounds().height;
    DEBUG_EXPECT_EQ(short_h, 134);

    std::string long_msg;
    for (int i = 0; i < 12; ++i) {
        long_msg += "topic=/camera/image_raw depth_msg width=640 height=480 ";
    }
    p.set_message(long_msg);
    p.set_window_size(1280, 800);
    DEBUG_EXPECT_EQ(p.get_bounds().width, 400);
    DEBUG_EXPECT_GT(p.get_bounds().height, short_h);
    DEBUG_EXPECT_LE(p.get_bounds().height, 800);
}

DEBUG_TEST(robot_dynamic_binding, pending_errors_hard_cap_drops_oldest) {
    data_bridge bridge;
    bridge.set_error_throttle_ms(0);
    std::vector<std::string> titles;
    bridge.set_format_error_callback([&](const std::string& title,
                                         const std::string&) {
        titles.push_back(title);
    });
    constexpr std::size_t kOldCount = 32;
    constexpr std::size_t kNewCount = data_bridge::max_pending_errors;
    // 先入队 32 条旧标题错误，再洪泛 max_pending_errors 条新标题错误
    for (std::size_t i = 0; i < kOldCount; ++i) {
        DEBUG_EXPECT_FALSE(bridge.bind_view_stream(view_format::view_kind::depth,
                                                   "injected_bad_node",
                                                   "topic_image", "image_msg"));
    }
    for (std::size_t i = 0; i < kNewCount; ++i) {
        bridge.on_view_camera_info(make_camera_info("stereo", 0, 3, 3, 3));
    }
    DEBUG_EXPECT_EQ(bridge.dropped_error_count(),
                    static_cast<std::uint64_t>(kOldCount));
    DEBUG_EXPECT_TRUE(titles.empty());
    bridge.pump_popup_errors();
    DEBUG_EXPECT_EQ(titles.size(), kNewCount);
    for (const auto& t : titles) {
        DEBUG_EXPECT_EQ(t, std::string("Camera info mismatch"));
    }
}

int main(int argc, char** argv) {
    auto config = debug::test::init(&argc, argv);
    return debug::test::run_all_tests(config);
}
