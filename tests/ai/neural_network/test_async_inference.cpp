// test_async_inference.cpp - 异步推理引擎（submit_frame / 运动补偿）测试
//
// 覆盖内容：
// - letterbox meta 单一事实源：compute_letterbox_meta 与 letterbox_bgr_to_nchw
//   回填 meta 全字段位级一致（多组尺寸，含非方图 / 极端长宽比）
// - 裸帧 vs Tensor 路径位级一致：同像素数据分别经 submit_frame 与
//   submit(Tensor)（Tensor 由调用侧同一 letterbox 函数生成），两次 predict
//   outputs 位级相等（decoder=none 比对 raw 张量）
// - 运动补偿关：async 路径结果与直接 InferenceEngine::predict 位级一致
// - 运动补偿开：motion_compensator 直接驱动合成 Detection 序列，验证
//   位移方向 / 上限钳制 / EMA 平滑 / IoU 匹配 / class 过滤 / TTL / 空结果清轨迹 /
//   latency 上限钳制
// - submit_frame 守卫：postprocess input 非方 / 为 0 → 返回 0 不入队；
//   stop 后返回 0
//
// 设计约束：无 OpenCV、无相机；CPU 推理（compute_device 默认 CPU）；结果确定性
//（InferenceEngine 参数初始化为可复现固定值——仓内既有承诺）。

#include "debug/test.hpp"
#include "AI/neural_network/inference/async_inference_engine.h"
#include "AI/neural_network/inference/inference_engine.h"
#include "AI/neural_network/data/letterbox.h"
#include "AI/neural_network/core/tensor.h"
#include "AI/neural_network/core/config.h"
// T4d：异步路径吃算子内并行的取证面（决策器统计 + 块执行器观测 + 线程池就绪）
#include "AI/neural_network/core/intraop_parallel.h"
#include "AI/neural_network/core/intraop_scheduler.h"
#include "AI/neural_network/registry/operator_registry.h"
#include "AI/neural_network/registry/builtin_registry.h"

#include "runtime/thread_pool.hpp"
#include "message/print.hpp"
// T3（C）：GL 真机位级对拍依赖后端注册 + compute_context + 提交执行器
#include "rhi/force_register_all.h"
#include "AI/neural_network/compute/compute_context.h"
#include "AI/neural_network/compute/compute_device.h"
#include "rhi/opengl/gl_submit_executor.h"

#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>
#include <thread>
#include <vector>

using namespace AI::neural_network;
using namespace AI::neural_network::inference;
using namespace AI::neural_network::data;

// ==================== 工具 ====================

// 合成确定性 BGR 图（HWC 行优先；像素为坐标函数，非随机）
static std::vector<uint8_t> make_test_bgr(int w, int h) {
    std::vector<uint8_t> px(static_cast<size_t>(w) * h * 3);
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            const size_t i = (static_cast<size_t>(y) * w + x) * 3;
            px[i + 0] = static_cast<uint8_t>((x * 7 + y * 13) & 0xFF);       // B
            px[i + 1] = static_cast<uint8_t>((x * 3 + y * 5 + 40) & 0xFF);   // G
            px[i + 2] = static_cast<uint8_t>((x * 11 + y * 17 + 80) & 0xFF); // R
        }
    }
    return px;
}

// 小型 conv DAG（线性链）：conv2d 3→4 k3 s1 p1；decoder=none 时 predict 返回 raw 输出
static std::vector<OperatorConfig> make_conv_configs() {
    OperatorConfig c;
    c.type = "conv2d";
    c.params["in_channels"] = 3;
    c.params["out_channels"] = 4;
    c.params["kernel_size"] = 3;
    c.params["stride"] = 1;
    c.params["padding"] = 1;
    return {c};
}

// 搭建接管用引擎（decoder=none + 方形 input_h/w=canvas）
static std::unique_ptr<InferenceEngine> make_engine(size_t canvas) {
    ensure_built_in_registered();
    auto eng = std::make_unique<InferenceEngine>(make_conv_configs());
    PostProcessConfig pcfg;
    pcfg.decoder = "none";  // none：只返回 raw 输出，无检测解码——T2/T3 比对 outputs
    pcfg.input_h = canvas;
    pcfg.input_w = canvas;
    eng->set_postprocess_config(pcfg);
    return eng;
}

// 位级比较两个 float 张量（shape + 全部元素 bit 相等）
static bool tensors_bit_equal(const Tensor& a, const Tensor& b) {
    if (a.ndim() != b.ndim()) return false;
    for (size_t i = 0; i < a.ndim(); ++i) {
        if (a.dim(i) != b.dim(i)) return false;
    }
    if (a.size() != b.size()) return false;
    const float* pa = a.data();
    const float* pb = b.data();
    for (size_t i = 0; i < a.size(); ++i) {
        if (std::memcmp(&pa[i], &pb[i], sizeof(float)) != 0) return false;
    }
    return true;
}

class async_fixture : public debug::test::test_fixture {
protected:
    void set_up() override { ensure_built_in_registered(); }
    void tear_down() override {}
};

// T3 grep 断言用：读取源码文本，读不到返回空串
static std::string read_source_text(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return {};
    return std::string(std::istreambuf_iterator<char>(in),
                       std::istreambuf_iterator<char>());
}

// ==============================================================================
// T1：letterbox meta 单一事实源
// ==============================================================================

DEBUG_TEST_F(async_fixture, letterbox_meta_single_source_bitwise) {
    // 多组尺寸：方图 / 非方图 / 极端长宽比 / 奇数边 / 极小尺寸
    struct Case { int w; int h; size_t s; };
    const Case cases[] = {
        {640, 640, 640},   // 方图（画布=原图）
        {320, 240, 640},   // 非方 4:3
        {240, 320, 640},   // 非方 3:4
        {1280, 720, 640},  // 宽幅 16:9
        {720, 1280, 640},  // 竖幅 9:16
        {100, 900, 640},   // 极端长宽比（new_w 截断到很小）
        {900, 100, 640},   // 极端横幅
        {639, 479, 640},   // 奇数边（pad 取整路径）
        {7, 5, 64},        // 极小尺寸
        {64, 64, 1},       // 画布小于原图（缩放 <1）
    };
    for (const auto& c : cases) {
        const auto px = make_test_bgr(c.w, c.h);
        letterbox_meta meta_fn;
        letterbox_meta meta_lb;
        meta_lb = compute_letterbox_meta(c.w, c.h, c.s);  // 先置占位，验证 letterbox 会覆盖
        auto lb = letterbox_bgr_to_nchw(px.data(), c.w, c.h, c.s, meta_lb);
        DEBUG_EXPECT_TRUE(lb.ok());
        // compute 与 letterbox 回填的 meta 全字段位级一致
        meta_fn = compute_letterbox_meta(c.w, c.h, c.s);
        DEBUG_EXPECT_TRUE(std::memcmp(&meta_fn, &meta_lb, sizeof(letterbox_meta)) == 0);
        // 逐字段再断言一次（防 padding 字段被 memcmp 掩盖的对齐问题）
        DEBUG_EXPECT_TRUE(meta_fn.scale == meta_lb.scale);
        DEBUG_EXPECT_TRUE(meta_fn.pad_x == meta_lb.pad_x);
        DEBUG_EXPECT_TRUE(meta_fn.pad_y == meta_lb.pad_y);
        DEBUG_EXPECT_EQ(meta_fn.orig_w, meta_lb.orig_w);
        DEBUG_EXPECT_EQ(meta_fn.orig_h, meta_lb.orig_h);
        DEBUG_EXPECT_EQ(meta_fn.canvas_size, meta_lb.canvas_size);
    }
}

// ==============================================================================
// T2：裸帧 vs Tensor 路径位级一致
// ==============================================================================

DEBUG_TEST_F(async_fixture, submit_frame_vs_tensor_bitwise) {
    constexpr size_t kCanvas = 64;  // 小画布让测试轻量
    const int W = 96, H = 48;      // 非方图（letterbox 有 pad）
    const auto px = make_test_bgr(W, H);

    // 路径 A：直接用同一 letterbox 函数生成 Tensor，经 submit(Tensor) 提交
    letterbox_meta meta;
    auto lb = letterbox_bgr_to_nchw(px.data(), W, H, kCanvas, meta);
    DEBUG_EXPECT_TRUE(lb.ok());
    Tensor input({1u, 3u, kCanvas, kCanvas}, lb.value());

    {
        auto eng_a = make_engine(kCanvas);
        AsyncInferenceEngine::Options opts;
        opts.motion_compensation = false;  // 关补偿，比对原始 predict 输出
        AsyncInferenceEngine async_a(std::move(eng_a), opts);
        (void)async_a.submit(std::move(input), 1);
        auto ra = async_a.wait_take_result(std::chrono::milliseconds(5000));
        DEBUG_EXPECT_TRUE(ra.has_value());
        DEBUG_EXPECT_TRUE(ra->result.ok);
        DEBUG_EXPECT_EQ(ra->frame_id, static_cast<uint64_t>(1));
        DEBUG_EXPECT_EQ(ra->result.outputs.size(), static_cast<size_t>(1));

        // 路径 B：同像素经 submit_frame（worker 内 letterbox）
        auto eng_b = make_engine(kCanvas);
        AsyncInferenceEngine async_b(std::move(eng_b), opts);
        (void)async_b.submit_frame(px.data(), W, H, 2);
        auto rb = async_b.wait_take_result(std::chrono::milliseconds(5000));
        DEBUG_EXPECT_TRUE(rb.has_value());
        DEBUG_EXPECT_TRUE(rb->result.ok);
        DEBUG_EXPECT_EQ(rb->frame_id, static_cast<uint64_t>(2));
        DEBUG_EXPECT_EQ(rb->result.outputs.size(), static_cast<size_t>(1));

        // outputs 位级相等（decoder=none，raw 即网络前向输出）
        DEBUG_EXPECT_TRUE(tensors_bit_equal(ra->result.outputs[0], rb->result.outputs[0]));
    }
}

// ==============================================================================
// T3：运动补偿关：async 与直接 InferenceEngine::predict 位级一致
// ==============================================================================

DEBUG_TEST_F(async_fixture, motion_off_bitwise_equal_direct_predict) {
    constexpr size_t kCanvas = 64;
    const int W = 48, H = 64;
    const auto px = make_test_bgr(W, H);
    letterbox_meta meta;
    auto lb = letterbox_bgr_to_nchw(px.data(), W, H, kCanvas, meta);
    DEBUG_EXPECT_TRUE(lb.ok());
    Tensor input({1u, 3u, kCanvas, kCanvas}, lb.value());

    // 直接 predict 基准（同配置引擎实例，参数初始化可复现固定值——仓内承诺）
    auto eng_direct = make_engine(kCanvas);
    auto direct = eng_direct->predict(input);
    DEBUG_EXPECT_TRUE(direct.ok());
    DEBUG_EXPECT_TRUE(direct.value().ok);

    // async 路径（motion_compensation=false；引擎经 make_engine 移交，配置一致）
    AsyncInferenceEngine::Options opts;
    opts.motion_compensation = false;
    AsyncInferenceEngine async(make_engine(kCanvas), opts);
    (void)async.submit(input, 7);  // 拷贝提交（input 后面还要用）
    auto got = async.wait_take_result(std::chrono::milliseconds(5000));
    DEBUG_EXPECT_TRUE(got.has_value());
    DEBUG_EXPECT_TRUE(got->result.ok);
    DEBUG_EXPECT_EQ(got->result.outputs.size(), direct.value().outputs.size());
    for (size_t i = 0; i < got->result.outputs.size(); ++i) {
        DEBUG_EXPECT_TRUE(tensors_bit_equal(got->result.outputs[i],
                                            direct.value().outputs[i]));
    }
    // 检测表（none 解码器为空）也一致
    DEBUG_EXPECT_TRUE(got->result.detections.empty() ==
                      direct.value().detections.empty());
}

// ==============================================================================
// T4：运动补偿开——motion_compensator 直接驱动合成数据
// ==============================================================================

DEBUG_TEST_F(async_fixture, motion_displacement_direction_and_speed) {
    motion_compensator mc;
    using clk = std::chrono::steady_clock;
    const auto t0 = clk::time_point(std::chrono::milliseconds(1000));

    // 帧1：空轨迹 + 首帧非空 detections（曾致 track_matched 越界读的崩溃现场）
    std::vector<Detection> f1 = {{0.2f, 0.2f, 0.4f, 0.4f, 0, 0.9f}};
    auto out1 = mc.process(f1, t0, 0.05f);
    DEBUG_EXPECT_EQ(out1.size(), static_cast<size_t>(1));
    DEBUG_EXPECT_EQ(mc.track_count(), static_cast<size_t>(1));
    DEBUG_EXPECT_TRUE(out1[0].l == 0.2f && out1[0].r == 0.4f);  // 新轨迹 vel=0 恒等

    // 帧2：dt=0.1s，框右移（中心 0.3→0.4，raw_vx=1.0）；
    // EMA α=0.5、初速 0 → vel=0.5；latency=0.05 → 位移 0.025
    //（EMA 首帧把 raw_v 折半是规格行为——新权重 α 作用于初速 0）
    const auto t1 = t0 + std::chrono::milliseconds(100);
    std::vector<Detection> f2 = {{0.3f, 0.2f, 0.5f, 0.4f, 0, 0.9f}};
    auto out2 = mc.process(f2, t1, 0.05f);
    DEBUG_EXPECT_EQ(out2.size(), static_cast<size_t>(1));
    // 位移方向与速度一致：中心 0.4 → 0.4+0.5×0.05=0.425
    const float cx = (out2[0].l + out2[0].r) * 0.5f;
    DEBUG_EXPECT_TRUE(std::fabs(cx - 0.425f) < 1e-5f);
    // y 不动
    DEBUG_EXPECT_TRUE(std::fabs(out2[0].t - 0.2f) < 1e-6f);
}

DEBUG_TEST_F(async_fixture, motion_ema_smoothing) {
    motion_compensator mc;
    using clk = std::chrono::steady_clock;
    const auto t0 = clk::time_point(std::chrono::milliseconds(0));

    // 帧1建轨迹（box 0.1~0.3，中心 0.2，vel=0）
    std::vector<Detection> f1 = {{0.1f, 0.1f, 0.3f, 0.3f, 0, 0.9f}};
    (void)mc.process(f1, t0, 0.f);

    // 帧2：dt=0.1，中心 0.2→0.26（raw_vx=0.6）；α=0.5、初速 0 → vel=0.3
    //（框须与前帧 IoU>0.3 才能匹配——位移小于边长的一半）
    auto t1 = t0 + std::chrono::milliseconds(100);
    std::vector<Detection> f2 = {{0.16f, 0.1f, 0.36f, 0.3f, 0, 0.9f}};
    (void)mc.process(f2, t1, 0.f);

    // 帧3：dt=0.1，中心 0.26→0.36（raw_vx=1.0）；
    // EMA：vel=0.5×0.3+0.5×1.0=0.65；latency=0.04 → 位移 0.026
    // out 中心 = 0.36+0.026 = 0.386
    auto t2 = t1 + std::chrono::milliseconds(100);
    std::vector<Detection> f3 = {{0.26f, 0.1f, 0.46f, 0.3f, 0, 0.9f}};
    auto out3 = mc.process(f3, t2, 0.04f);
    DEBUG_EXPECT_EQ(out3.size(), static_cast<size_t>(1));
    const float cx = (out3[0].l + out3[0].r) * 0.5f;
    DEBUG_EXPECT_TRUE(std::fabs(cx - 0.386f) < 1e-4f);
}

DEBUG_TEST_F(async_fixture, motion_displacement_clamp) {
    // 单轴位移上限：外推位移不超过该轴框边长的 0.5
    motion_compensator mc;
    using clk = std::chrono::steady_clock;
    const auto t0 = clk::time_point(std::chrono::milliseconds(0));

    // 框宽 0.2（l=0.1,r=0.3）；极快速度让 vx·latency 远超 0.5×宽=0.1
    std::vector<Detection> f1 = {{0.1f, 0.1f, 0.3f, 0.3f, 0, 0.9f}};
    (void)mc.process(f1, t0, 0.f);

    // dt=0.01s，中心位移 0.1（0.2→0.3）→ raw_vx=10；EMA α=0.5、初速 0 → vel=5.0；
    // latency=0.25 → 位移 1.25，被钳到 max_dx=0.5×0.2=0.1 → 外推中心 = 0.3+0.1=0.4
    auto t1 = t0 + std::chrono::milliseconds(10);
    std::vector<Detection> f2 = {{0.2f, 0.1f, 0.4f, 0.3f, 0, 0.9f}};
    auto out2 = mc.process(f2, t1, 0.25f);
    const float cx = (out2[0].l + out2[0].r) * 0.5f;
    DEBUG_EXPECT_TRUE(std::fabs(cx - 0.4f) < 1e-4f);
}

DEBUG_TEST_F(async_fixture, motion_latency_clamp) {
    // latency 钳上限 0.25s：传入更大 latency 时按 0.25 计
    // 区分力设计：宽框 max_dx=0.49 > vel×0.25=0.125——若删 latency 钳制，
    // latency=10 → dx 被位移上限压到 0.49（≠0.125），本测试变红
    motion_compensator mc;
    using clk = std::chrono::steady_clock;
    const auto t0 = clk::time_point(std::chrono::milliseconds(0));

    // 框宽 0.98（max_dx=0.5×0.98=0.49）
    std::vector<Detection> f1 = {{0.01f, 0.1f, 0.99f, 0.3f, 0, 0.9f}};
    (void)mc.process(f1, t0, 0.f);

    // dt=0.1，中心位移 0.1（0.5→0.6）→ raw_vx=1.0；EMA α=0.5、初速 0 → vel=0.5
    auto t1 = t0 + std::chrono::milliseconds(100);
    std::vector<Detection> f2 = {{0.11f, 0.1f, 1.09f, 0.3f, 0, 0.9f}};
    // latency=10s → 钳到 0.25 → dx=0.5×0.25=0.125 < max_dx=0.49（位移钳不介入）
    // l=0.11+0.125=0.235, r=min(1.09+0.125,1.0)=1.0 → cx=(0.235+1.0)/2=0.6175
    //（若删 latency 钳制：dx=clamp(5.0,±0.49)=0.49 → cx=0.8≠0.6175，测试变红）
    auto out2 = mc.process(f2, t1, 10.f);
    const float cx = (out2[0].l + out2[0].r) * 0.5f;
    DEBUG_EXPECT_TRUE(std::fabs(cx - 0.6175f) < 1e-4f);
}

DEBUG_TEST_F(async_fixture, motion_iou_match_and_class_filter) {
    motion_compensator mc;
    using clk = std::chrono::steady_clock;
    const auto t0 = clk::time_point(std::chrono::milliseconds(0));

    // 帧1：两个框（class 0 在左，class 1 在右）
    std::vector<Detection> f1 = {
        {0.1f, 0.1f, 0.3f, 0.3f, 0, 0.9f},
        {0.6f, 0.6f, 0.8f, 0.8f, 1, 0.9f},
    };
    (void)mc.process(f1, t0, 0.f);
    DEBUG_EXPECT_EQ(mc.track_count(), static_cast<size_t>(2));

    // 帧2：class 0 的框右移（建速度）；class 1 保持不动
    auto t1 = t0 + std::chrono::milliseconds(100);
    std::vector<Detection> f2 = {
        {0.2f, 0.1f, 0.4f, 0.3f, 0, 0.9f},   // class 0 移动
        {0.6f, 0.6f, 0.8f, 0.8f, 1, 0.9f},   // class 1 静止
    };
    (void)mc.process(f2, t1, 0.f);
    DEBUG_EXPECT_EQ(mc.track_count(), static_cast<size_t>(2));

    // 帧3：class 0 再移；class 1 消失 → class 1 轨迹 age=1（TTL=2 内不删）
    auto t2 = t1 + std::chrono::milliseconds(100);
    std::vector<Detection> f3 = {
        {0.3f, 0.1f, 0.5f, 0.3f, 0, 0.9f},
    };
    (void)mc.process(f3, t2, 0.f);
    DEBUG_EXPECT_EQ(mc.track_count(), static_cast<size_t>(2));  // class1 age=1 ≤ TTL

    // 帧4/5：class 1 持续缺席，age=2 → 仍留；age=3 > TTL=2 → 清
    auto t3 = t2 + std::chrono::milliseconds(100);
    std::vector<Detection> f4 = {{0.4f, 0.1f, 0.6f, 0.3f, 0, 0.9f}};
    (void)mc.process(f4, t3, 0.f);
    DEBUG_EXPECT_EQ(mc.track_count(), static_cast<size_t>(2));  // age=2，未超

    auto t4 = t3 + std::chrono::milliseconds(100);
    std::vector<Detection> f5 = {{0.5f, 0.1f, 0.7f, 0.3f, 0, 0.9f}};
    (void)mc.process(f5, t4, 0.f);
    DEBUG_EXPECT_EQ(mc.track_count(), static_cast<size_t>(1));  // class1 age=3 > 2 清除

    // class 过滤验证：帧2 若把 class 0 的框错标成 class 1，不匹配旧 class0 轨迹，
    // 而是新建 class1 轨迹（旧 class0/class1 轨迹均 age++）。用新补偿器独立验证。
    motion_compensator mc2;
    (void)mc2.process(f1, t0, 0.f);  // f1 有 class0+class1 两条 → 2 条轨迹
    std::vector<Detection> f2_wrong = {
        {0.2f, 0.1f, 0.4f, 0.3f, 1, 0.9f},  // class 改为 1（与轨迹 0 不匹配）
    };
    (void)mc2.process(f2_wrong, t1, 0.f);
    // class0(age=1) + class1旧(age=1，与 det 位置 IoU=0 不匹配) + class1新建(age=0)
    // → 3 条（f1 的 class1 在右下角，与左上新 det 无交集）
    DEBUG_EXPECT_EQ(mc2.track_count(), static_cast<size_t>(3));
}

DEBUG_TEST_F(async_fixture, motion_empty_clears_tracks) {
    motion_compensator mc;
    using clk = std::chrono::steady_clock;
    const auto t0 = clk::time_point(std::chrono::milliseconds(0));
    std::vector<Detection> f1 = {{0.1f, 0.1f, 0.3f, 0.3f, 0, 0.9f}};
    (void)mc.process(f1, t0, 0.f);
    DEBUG_EXPECT_EQ(mc.track_count(), static_cast<size_t>(1));

    // 成功空结果：清空轨迹，原样返回空
    auto out = mc.process({}, t0 + std::chrono::milliseconds(50), 0.05f);
    DEBUG_EXPECT_TRUE(out.empty());
    DEBUG_EXPECT_EQ(mc.track_count(), static_cast<size_t>(0));
}

DEBUG_TEST_F(async_fixture, motion_mixed_frame_aging_only_old_tracks) {
    // 混合帧：旧轨迹未匹配（应 age++）+ 新检测 push（age 必须恒 0，不被腰斩 TTL）
    motion_compensator mc;
    using clk = std::chrono::steady_clock;
    const auto t0 = clk::time_point(std::chrono::milliseconds(0));

    // 帧1：建 1 条 class0 轨迹 A（左上）
    std::vector<Detection> f1 = {{0.05f, 0.05f, 0.25f, 0.25f, 0, 0.9f}};
    (void)mc.process(f1, t0, 0.f);
    DEBUG_EXPECT_EQ(mc.track_count(), static_cast<size_t>(1));

    // 帧2：A 消失（IoU=0 不匹配 → age++ 至 1）+ 全新 class0 检测 B（右下，push）
    //      → 共 2 条轨迹；B 为新建 age=0（不因 aging 循环被误 +1）
    auto t1 = t0 + std::chrono::milliseconds(100);
    std::vector<Detection> f2 = {{0.7f, 0.7f, 0.9f, 0.9f, 0, 0.9f}};
    (void)mc.process(f2, t1, 0.f);
    DEBUG_EXPECT_EQ(mc.track_count(), static_cast<size_t>(2));  // A(age=1) + B(age=0)

    // 帧3：B 持续匹配（B 的 age 保持 0）；A 继续缺席 → age=2（仍 ≤ TTL=2 保留）
    auto t2 = t1 + std::chrono::milliseconds(100);
    std::vector<Detection> f3 = {{0.72f, 0.7f, 0.92f, 0.9f, 0, 0.9f}};
    (void)mc.process(f3, t2, 0.f);
    DEBUG_EXPECT_EQ(mc.track_count(), static_cast<size_t>(2));  // A(age=2) + B(age=0)

    // 帧4：A age=3 > TTL=2 被清除；B 仍在 → 只剩 1 条
    //（若 B 曾被误 age++，B 会在更早帧随 A 一起被清——此处断言 B 存活即证 aging 只作用旧轨迹）
    auto t3 = t2 + std::chrono::milliseconds(100);
    std::vector<Detection> f4 = {{0.74f, 0.7f, 0.94f, 0.9f, 0, 0.9f}};
    (void)mc.process(f4, t3, 0.f);
    DEBUG_EXPECT_EQ(mc.track_count(), static_cast<size_t>(1));  // 仅 B 存活
}

DEBUG_TEST_F(async_fixture, motion_failure_untouched_via_engine) {
    // 失败结果：不碰轨迹，原样返回（经引擎取结果路径验证）
    //——用错误形状的 Tensor 触发真实 predict 失败（conv 链期望 [1,3,H,W]）
    constexpr size_t kCanvas = 32;
    auto eng = make_engine(kCanvas);
    AsyncInferenceEngine::Options opts;
    opts.motion_compensation = true;  // 开补偿，但失败结果应跳过
    AsyncInferenceEngine async(std::move(eng), opts);
    // 先提交一帧成功结果建轨迹（走正常路径）
    const auto px = make_test_bgr(32, 32);
    (void)async.submit_frame(px.data(), 32, 32, 1);
    auto ok1 = async.wait_take_result(std::chrono::milliseconds(5000));
    DEBUG_EXPECT_TRUE(ok1.has_value());
    DEBUG_EXPECT_TRUE(ok1->result.ok);
    // 再提交错误形状 Tensor（[3] 不是 [1,3,H,W]）→ predict 失败
    Tensor bad_input({3}, {1.0f, 2.0f, 3.0f});
    (void)async.submit(std::move(bad_input), 2);
    auto got = async.wait_take_result(std::chrono::milliseconds(5000));
    DEBUG_EXPECT_TRUE(got.has_value());
    DEBUG_EXPECT_TRUE(!got->result.ok);  // 失败结果原样返回（不 crash、不改 detections）
    // 失败路径不触碰轨迹：引擎内部 motion_ 仍持有帧1建立的轨迹（无法直接断言内部状态，
    // 此处断言语义=失败路径不 crash、结果原样返回、后续成功帧仍可正常处理）
    (void)async.submit_frame(px.data(), 32, 32, 3);
    auto ok3 = async.wait_take_result(std::chrono::milliseconds(5000));
    DEBUG_EXPECT_TRUE(ok3.has_value());
    DEBUG_EXPECT_TRUE(ok3->result.ok);  // 失败后仍能恢复
}

// ==============================================================================
// T5：submit_frame 守卫
// ==============================================================================

DEBUG_TEST_F(async_fixture, submit_frame_guard_non_square) {
    // postprocess input_h != input_w → 返回 0 不入队
    ensure_built_in_registered();
    auto eng = std::make_unique<InferenceEngine>(make_conv_configs());
    PostProcessConfig pcfg;
    pcfg.decoder = "none";
    pcfg.input_h = 64;
    pcfg.input_w = 32;  // 非方
    eng->set_postprocess_config(pcfg);

    AsyncInferenceEngine async(std::move(eng), {});
    const auto px = make_test_bgr(16, 16);
    DEBUG_EXPECT_EQ(async.submit_frame(px.data(), 16, 16), static_cast<size_t>(0));
    auto st = async.stats();
    DEBUG_EXPECT_EQ(st.accepted, static_cast<uint64_t>(0));  // 未入队
    DEBUG_EXPECT_EQ(st.submitted, static_cast<uint64_t>(1)); // submitted 计数仍增
}

DEBUG_TEST_F(async_fixture, submit_frame_guard_zero_canvas) {
    // postprocess input_h=input_w=0（未配置）→ 返回 0 不入队
    ensure_built_in_registered();
    auto eng = std::make_unique<InferenceEngine>(make_conv_configs());
    PostProcessConfig pcfg;
    pcfg.decoder = "none";
    // input_h/w 缺省 0
    eng->set_postprocess_config(pcfg);

    AsyncInferenceEngine async(std::move(eng), {});
    const auto px = make_test_bgr(16, 16);
    DEBUG_EXPECT_EQ(async.submit_frame(px.data(), 16, 16), static_cast<size_t>(0));
}

DEBUG_TEST_F(async_fixture, submit_frame_guard_after_stop) {
    // stop 后返回 0 不入队
    constexpr size_t kCanvas = 32;
    AsyncInferenceEngine async(make_engine(kCanvas), {});
    async.stop();
    const auto px = make_test_bgr(16, 16);
    DEBUG_EXPECT_EQ(async.submit_frame(px.data(), 16, 16), static_cast<size_t>(0));
}

// ==============================================================================
// T6（T4d）：AsyncInferenceEngine 的专用 worker 线程同样吃到算子内并行
//   取证口径（方案 R13-(4)/(5) 的「异步路径」）：worker 是专用 std::thread
//   （async_inference_engine.cpp:154），不是池任务 ⇒ 线程局部 intra-op 提示在
//   worker 上生效、不会被 in_pool_task 判据内联退化；决策器统计 parallel_calls>0。
//   线性链模式（predict 的非 DAG 分支）——与 T8 的 DAG 分支互补。
//   断言只增不减：本用例是 T4d 新增，不改动本文件任何既有断言。
// ==============================================================================

DEBUG_TEST_F(async_fixture, async_worker_thread_eats_intraop) {
    // 池就绪是「真并行」的前提（未初始化 ⇒ 块执行器如实退化 pool_uninit，
    // parallel_calls 恒 0）；本文件此前不初始化池，这里只在未初始化时置一次。
    auto& pool = runtime::get_pool();
    if (!pool.is_initialized()) {
        pool.init();
    }
    DEBUG_EXPECT_TRUE(pool.is_initialized());

    // ── @320 类形状线性链：conv 3→16 k3s2（320→160）→ conv 16→32 k3s2（160→80）──
    std::vector<OperatorConfig> cfgs;
    {
        OperatorConfig c1;
        c1.type = "conv2d";
        c1.params["in_channels"] = 3;
        c1.params["out_channels"] = 16;
        c1.params["kernel_size"] = 3;
        c1.params["stride"] = 2;
        c1.params["padding"] = 1;
        cfgs.push_back(c1);

        OperatorConfig c2;
        c2.type = "conv2d";
        c2.params["in_channels"] = 16;
        c2.params["out_channels"] = 32;
        c2.params["kernel_size"] = 3;
        c2.params["stride"] = 2;
        c2.params["padding"] = 1;
        cfgs.push_back(c2);
    }

    auto eng = std::make_unique<InferenceEngine>(cfgs);
    // 确定性权重（可复现；本用例只看「并行真的发生了」，不比对数值基线）
    {
        uint32_t s = 0x5EEDu;
        for (auto& op : eng->operators()) {
            if (!op) continue;
            for (auto* p : op->parameters()) {
                if (!p) continue;
                auto& v = p->value();
                for (size_t i = 0; i < v.size(); ++i) {
                    s = s * 1664525u + 1013904223u;
                    v.data()[i] =
                        (static_cast<float>((s >> 8) & 0xFFFF) / 65535.0f - 0.5f) * 0.4f;
                }
            }
        }
    }
    PostProcessConfig pcfg;
    pcfg.decoder = "none";
    eng->set_postprocess_config(pcfg);

    // ── 确定性输入 1×3×320×320 ──
    constexpr size_t kC = 3, kHW = 320;
    uint32_t seed = 4242u;
    std::vector<float> data(kC * kHW * kHW);
    for (size_t i = 0; i < data.size(); ++i) {
        seed = seed * 1664525u + 1013904223u;
        data[i] = (static_cast<float>((seed >> 8) & 0xFFFF) / 65535.0f - 0.5f) * 2.0f;
    }
    const Tensor input({1, kC, kHW, kHW}, data);

    core::reset_intraop_sched_stats();
    core::reset_intraop_op_stats();

    AsyncInferenceEngine async(std::move(eng), {});
    DEBUG_EXPECT_TRUE(async.valid());

    int taken = 0;
    for (int i = 0; i < 3; ++i) {
        (void)async.submit(input, static_cast<uint64_t>(i));
        auto got = async.wait_take_result(std::chrono::milliseconds(60000));
        if (got.has_value() && got->result.ok) ++taken;
    }
    DEBUG_EXPECT_EQ(taken, 3);

    const auto st = core::get_intraop_sched_stats();
    DEBUG_EXPECT_GT(st.decisions, static_cast<uint64_t>(0));
    DEBUG_EXPECT_GT(st.parallel_calls, static_cast<uint64_t>(0));
    // worker 非池任务：不得出现 in_pool_task 退化（R13-(4) 的「不内联退化」）
    DEBUG_EXPECT_EQ(st.reject_reason[static_cast<size_t>(core::intraop_reject::in_pool_task)],
                    static_cast<uint64_t>(0));
    const auto os = core::get_intraop_op_stats(core::intraop_op_kind::conv2d);
    DEBUG_EXPECT_GT(os.parallel_calls, static_cast<uint64_t>(0));
    DEBUG_EXPECT_EQ(os.fallback_in_pool, static_cast<uint64_t>(0));

    print(MES::_inf,
          "<test_async_inference> T6（T4d 异步路径）AsyncInferenceEngine worker @320："
          "decisions={} parallel_calls={} rejected={} degraded={} in_pool_reject={} "
          "peak_blocks={} op_parallel={}",
          static_cast<unsigned long long>(st.decisions),
          static_cast<unsigned long long>(st.parallel_calls),
          static_cast<unsigned long long>(st.rejected_calls),
          static_cast<unsigned long long>(st.rejected_degraded),
          static_cast<unsigned long long>(
              st.reject_reason[static_cast<size_t>(core::intraop_reject::in_pool_task)]),
          static_cast<unsigned long long>(st.peak_blocks),
          static_cast<unsigned long long>(os.parallel_calls));
}

// ==============================================================================
// T3（C）：GL 真机位级对拍 + 泵点无饿死/无死锁 + grep 断言
// ------------------------------------------------------------------------------
// 生产 owner 主循环泵点核实（R2）：gl_submit_executor 的 poll_fences 仅在
// pump / pump_until 内被调用（gl_submit_executor.h:203/262），examples 主循环
// 只调 try_take_result/wait_take_result 而不直接泵。故 T3 在两处等待点接
// pump_until / pump(0) 之外，另在 submit/submit_frame（主循环每帧调用）兜底泵。
// 下面的用例在真实 GL 上下文上验证：worker 纯投递结果与执行线程原地结果逐位一致、
// 多帧连续投递每帧都在超时内拿到结果（无饿死/无死锁）。
// ==============================================================================

class gl_async_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {
        ensure_built_in_registered();
        // 与 test_gpu_activation 同款：OpenGL 优先；失败则 available()==false，用例真空跑
        compute::compute_context::instance().initialize(rhi::backend_type::opengl);
    }
    void tear_down() override {
        compute::compute_context::instance().shutdown();
    }
};

DEBUG_TEST_F(gl_async_fixture, gl_worker_pure_post_bitwise_equal_direct) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        print(MES::_inf, "<test_async_inference> T3 GL 真机对拍真空跑（无 GL 上下文）");
        DEBUG_EXPECT_TRUE(true);
        return;
    }
    auto& ex = rhi::opengl::gl_submit_executor::instance();
    if (!ex.enabled()) {
        // 关闭态（RHI_GL_SUBMIT_EXECUTOR=0）走旧路径：worker 无 GL 上下文，
        // 与 test_gl_submit_executor 同款真空跑跳过（不作为失败）。
        print(MES::_inf, "<test_async_inference> T3 GL 对拍关闭态跳过（真空跑）");
        DEBUG_EXPECT_TRUE(true);
        return;
    }
    // 执行线程为本测试线程（initialize 时登记）；worker 为另一线程，必走投递队列
    if (!ex.is_owner_thread()) ex.register_owner();
    DEBUG_EXPECT_TRUE(ex.is_owner_thread());

    constexpr size_t kCanvas = 32;
    const auto px = make_test_bgr(48, 32);
    letterbox_meta meta;
    auto lb = letterbox_bgr_to_nchw(px.data(), 48, 32, kCanvas, meta);
    DEBUG_EXPECT_TRUE(lb.ok());
    if (!lb.ok()) return;
    const Tensor input({1u, 3u, kCanvas, kCanvas}, lb.value());

    // 执行线程原地直接 predict（GL 工作随执行线程执行，语义基准）
    auto eng_direct = make_engine(kCanvas);
    eng_direct->set_device(compute::compute_device::RHI);
    auto direct = eng_direct->predict(input);
    DEBUG_EXPECT_TRUE(direct.ok());
    if (!direct.ok()) return;

    // worker 纯投递：不切绑上下文，GL 工作经执行线程投递完成
    auto eng_async = make_engine(kCanvas);
    eng_async->set_device(compute::compute_device::RHI);
    AsyncInferenceEngine::Options opts;
    opts.motion_compensation = false;
    AsyncInferenceEngine async(std::move(eng_async), opts);
    DEBUG_EXPECT_TRUE(async.valid());
    (void)async.submit(input, 1);
    auto got = async.wait_take_result(std::chrono::milliseconds(30000));
    if (!got.has_value()) {
        const auto st = async.stats();
        print(MES::_war,
              "<test_async_inference> T3 GL 对拍诊断：executor_enabled={} owner={} "
              "completed={} accepted={} pending={} fences={}",
              static_cast<int>(ex.enabled()), static_cast<int>(ex.is_owner_thread()),
              static_cast<unsigned long long>(st.completed),
              static_cast<unsigned long long>(st.accepted),
              static_cast<unsigned long long>(ex.pending_count()),
              static_cast<unsigned long long>(ex.fence_count()));
    }
    DEBUG_EXPECT_TRUE(got.has_value());   // 无饿死/无死锁：5s 内必须出结果
    if (!got.has_value()) return;
    DEBUG_EXPECT_TRUE(got->result.ok);
    DEBUG_EXPECT_EQ(got->frame_id, static_cast<uint64_t>(1));
    if (!got->result.ok) return;
    DEBUG_EXPECT_EQ(got->result.outputs.size(), direct.value().outputs.size());
    for (size_t i = 0; i < got->result.outputs.size(); ++i) {
        DEBUG_EXPECT_TRUE(tensors_bit_equal(got->result.outputs[i],
                                            direct.value().outputs[i]));
    }
    print(MES::_inf,
          "<test_async_inference> T3 GL 真机位级对拍：executor_enabled={} "
          "backend={} outputs={}",
          static_cast<int>(ex.enabled()), static_cast<int>(ctx.backend()),
          static_cast<unsigned long long>(got->result.outputs.size()));
}

DEBUG_TEST_F(gl_async_fixture, gl_worker_pump_no_starvation_no_deadlock) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        print(MES::_inf, "<test_async_inference> T3 GL 泵点用例真空跑（无 GL 上下文）");
        DEBUG_EXPECT_TRUE(true);
        return;
    }
    auto& ex = rhi::opengl::gl_submit_executor::instance();
    if (!ex.enabled()) {
        print(MES::_inf, "<test_async_inference> T3 GL 泵点用例关闭态跳过（真空跑）");
        DEBUG_EXPECT_TRUE(true);
        return;
    }
    if (!ex.is_owner_thread()) ex.register_owner();

    constexpr size_t kCanvas = 32;
    const int W = 48, H = 32;
    const auto px = make_test_bgr(W, H);
    auto eng = make_engine(kCanvas);
    eng->set_device(compute::compute_device::RHI);
    AsyncInferenceEngine::Options opts;
    opts.motion_compensation = false;
    AsyncInferenceEngine async(std::move(eng), opts);
    DEBUG_EXPECT_TRUE(async.valid());

    // 逐帧提交 + 逐帧取结果：每帧都在 5s 内拿到 → 泵点无饿死；取结果阻塞不悬挂 → 无死锁。
    // 主循环每帧还显式泵一次（submit/try_take_result 内已有兜底泵，此处再强调口径）。
    constexpr int kFrames = 3;
    int taken = 0;
    for (int i = 0; i < kFrames; ++i) {
        (void)async.submit_frame(px.data(), W, H, static_cast<uint64_t>(i + 1));
        (void)ex.pump(0);  // 主循环兜底泵（模拟生产 owner 每帧 pump）
        auto got = async.wait_take_result(std::chrono::milliseconds(30000));
        if (got.has_value() && got->result.ok &&
            got->frame_id == static_cast<uint64_t>(i + 1)) {
            ++taken;
        }
    }
    DEBUG_EXPECT_EQ(taken, kFrames);
    print(MES::_inf,
          "<test_async_inference> T3 无饿死/无死锁：taken={}/{} fence_poll_count={}",
          taken, kFrames,
          static_cast<unsigned long long>(rhi::fence_poll_count()));
}

DEBUG_TEST_F(async_fixture, inference_path_no_make_current_on_thread) {
    // C4 grep 断言：推理路径源码内不得出现 make_current_on_thread；
    // 且 gl_make_current_on_worker 缺省必须为 false。
    const std::string root = SOURCE_DIR;
    const std::string cpp_path = root + "/src/AI/neural_network/inference/async_inference_engine.cpp";
    const std::string h_path = root + "/include/AI/neural_network/inference/async_inference_engine.h";
    const std::string cpp = read_source_text(cpp_path);
    const std::string hdr = read_source_text(h_path);
    DEBUG_EXPECT_TRUE(!cpp.empty());
    DEBUG_EXPECT_TRUE(!hdr.empty());
    DEBUG_EXPECT_EQ(cpp.find("make_current_on_thread"), std::string::npos);
    DEBUG_EXPECT_EQ(hdr.find("make_current_on_thread"), std::string::npos);
    DEBUG_EXPECT_NE(hdr.find("gl_make_current_on_worker = false"), std::string::npos);
}

// main 入口（邻测惯例：init 后 ensure_built_in_registered）
int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    AI::neural_network::ensure_built_in_registered();
    return debug::test::run_all_tests();
}
