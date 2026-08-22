// test_batch_slice.cpp - forward_batch_slice 单元测试
//
// 功能：
//   验证各层的 forward_batch_slice 方法与 forward() 结果一致
//   测试 SPPF / C2f / Upsample / Concat / Detect 五层
//
// 用法：
//   test_batch_slice                    # 运行所有测试
//   test_batch_slice --debug_list_tests # 列出所有测试

#include <debug/test.hpp>
#include "AI/network/Compatible/yolov8/layers/sppf_layer.h"
#include "AI/network/Compatible/yolov8/layers/c2f_layer.h"
#include "AI/network/Compatible/yolov8/layers/upsample_layer.h"
#include "AI/network/Compatible/yolov8/layers/concat_layer.h"
#include "AI/network/Compatible/yolov8/layers/detect_head.h"
#include "message/print.hpp"

#include <vector>
#include <cmath>
#include <cstring>

using namespace AI::network::compatible::yolov8::layers;

// ── 辅助：生成伪随机数据 ──
static void fill_random(std::vector<float>& v, unsigned seed = 42) {
    unsigned state = seed;
    for (auto& x : v) {
        state = state * 1103515245 + 12345;
        x = static_cast<float>(static_cast<int>((state >> 16) & 0x7FFF)) / 32768.0f - 0.5f;
    }
}

// ── 辅助：比较两个 float 向量 ──
static bool approx_equal(const std::vector<float>& a, const std::vector<float>& b,
                         float atol = 1e-5f, float rtol = 1e-4f) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) {
        float diff = std::abs(a[i] - b[i]);
        float scale = std::max(std::abs(a[i]), std::abs(b[i]));
        if (diff > atol + rtol * scale) return false;
    }
    return true;
}

// ══════════════════════════════════════════════════════════════════════════════
// 测试套件：batch_slice_suite
// ══════════════════════════════════════════════════════════════════════════════

// ── Upsample batch_slice 测试 ──
DEBUG_TEST(batch_slice_suite, upsample_nearest) {
    print(MES::_inf, "[TEST] Upsample forward_batch_slice (nearest)");

    const int C = 3, H = 4, W = 4, batch_size = 4, scale = 2;
    upsample_layer upsample(scale, upsample_mode::NEAREST);
    upsample.set_input_shape(C, H, W);

    int in_size = batch_size * C * H * W;
    std::vector<float> input(in_size);
    fill_random(input);

    // 完整 forward
    std::vector<float> full_output;
    upsample.forward(input, full_output, batch_size);

    // 分片 forward：[0,2) + [2,4)
    std::vector<float> sliced_output(batch_size * C * H * scale * W * scale, 0.0f);
    upsample.forward_batch_slice(input, sliced_output, batch_size, 0, 2);
    upsample.forward_batch_slice(input, sliced_output, batch_size, 2, 4);

    DEBUG_EXPECT_TRUE(approx_equal(full_output, sliced_output));
}

DEBUG_TEST(batch_slice_suite, upsample_bilinear) {
    print(MES::_inf, "[TEST] Upsample forward_batch_slice (bilinear)");

    const int C = 2, H = 3, W = 3, batch_size = 3, scale = 2;
    upsample_layer upsample(scale, upsample_mode::BILINEAR);
    upsample.set_input_shape(C, H, W);

    int in_size = batch_size * C * H * W;
    std::vector<float> input(in_size);
    fill_random(input);

    std::vector<float> full_output;
    upsample.forward(input, full_output, batch_size);

    // 分片 forward：[0,1) + [1,2) + [2,3)
    std::vector<float> sliced_output(batch_size * C * H * scale * W * scale, 0.0f);
    for (int b = 0; b < batch_size; ++b) {
        upsample.forward_batch_slice(input, sliced_output, batch_size, b, b + 1);
    }

    DEBUG_EXPECT_TRUE(approx_equal(full_output, sliced_output));
}

// ── Concat batch_slice 测试 ──
DEBUG_TEST(batch_slice_suite, concat_channel) {
    print(MES::_inf, "[TEST] concat forward_batch_slice (channel dim)");

    const int batch_size = 4;
    concat_layer concat(1);  // 通道维度

    // 3个输入：C=2,H=4,W=4 / C=3,H=4,W=4 / C=1,H=4,W=4
    std::vector<std::tuple<int,int,int>> shapes = {{2,4,4}, {3,4,4}, {1,4,4}};
    concat.set_input_shapes(shapes);

    std::vector<std::vector<float>> inputs(3);
    inputs[0].resize(batch_size * 2 * 4 * 4);
    inputs[1].resize(batch_size * 3 * 4 * 4);
    inputs[2].resize(batch_size * 1 * 4 * 4);
    fill_random(inputs[0], 10);
    fill_random(inputs[1], 20);
    fill_random(inputs[2], 30);

    // 完整 forward
    std::vector<float> full_output;
    concat.forward(inputs, full_output, batch_size);

    // 分片 forward：[0,2) + [2,4)
    int out_c = 2 + 3 + 1;
    std::vector<float> sliced_output(batch_size * out_c * 4 * 4, 0.0f);
    concat.forward_batch_slice(inputs, sliced_output, batch_size, 0, 2);
    concat.forward_batch_slice(inputs, sliced_output, batch_size, 2, 4);

    DEBUG_EXPECT_TRUE(approx_equal(full_output, sliced_output));
}

// ── SPPF batch_slice 测试 ──
DEBUG_TEST(batch_slice_suite, sppf_basic) {
    print(MES::_inf, "[TEST] SPPF forward_batch_slice");

    const int in_ch = 8, out_ch = 8, H = 4, W = 4, batch_size = 4;
    sppf_layer sppf(in_ch, out_ch, 5);
    sppf.set_input_shape(H, W);

    int in_size = batch_size * in_ch * H * W;
    std::vector<float> input(in_size);
    fill_random(input);

    // 完整 forward
    std::vector<float> full_output;
    sppf.forward(input, full_output, batch_size);

    // 分片 forward：[0,2) + [2,4)
    std::vector<float> sliced_output(batch_size * out_ch * H * W, 0.0f);
    sppf.forward_batch_slice(input, sliced_output, batch_size, 0, 2);
    sppf.forward_batch_slice(input, sliced_output, batch_size, 2, 4);

    DEBUG_EXPECT_TRUE(approx_equal(full_output, sliced_output));
}

DEBUG_TEST(batch_slice_suite, sppf_uneven_split) {
    print(MES::_inf, "[TEST] SPPF forward_batch_slice (uneven split)");

    const int in_ch = 4, out_ch = 4, H = 3, W = 3, batch_size = 5;
    sppf_layer sppf(in_ch, out_ch, 5);
    sppf.set_input_shape(H, W);

    int in_size = batch_size * in_ch * H * W;
    std::vector<float> input(in_size);
    fill_random(input, 123);

    std::vector<float> full_output;
    sppf.forward(input, full_output, batch_size);

    // 分片 forward：[0,1) + [1,3) + [3,5)  不等分
    std::vector<float> sliced_output(batch_size * out_ch * H * W, 0.0f);
    sppf.forward_batch_slice(input, sliced_output, batch_size, 0, 1);
    sppf.forward_batch_slice(input, sliced_output, batch_size, 1, 3);
    sppf.forward_batch_slice(input, sliced_output, batch_size, 3, 5);

    DEBUG_EXPECT_TRUE(approx_equal(full_output, sliced_output));
}

// ── C2f batch_slice 测试 ──
DEBUG_TEST(batch_slice_suite, c2f_basic) {
    print(MES::_inf, "[TEST] C2f forward_batch_slice");

    const int in_ch = 8, out_ch = 8, n = 2, H = 4, W = 4, batch_size = 4;
    c2f_layer c2f(in_ch, out_ch, n, true, 0.5f);
    c2f.set_input_shape(H, W);

    int in_size = batch_size * in_ch * H * W;
    std::vector<float> input(in_size);
    fill_random(input);

    // 完整 forward
    std::vector<float> full_output;
    c2f.forward(input, full_output, batch_size);

    // 分片 forward：[0,2) + [2,4)
    std::vector<float> sliced_output(batch_size * out_ch * H * W, 0.0f);
    c2f.forward_batch_slice(input, sliced_output, batch_size, 0, 2);
    c2f.forward_batch_slice(input, sliced_output, batch_size, 2, 4);

    DEBUG_EXPECT_TRUE(approx_equal(full_output, sliced_output));
}

DEBUG_TEST(batch_slice_suite, c2f_uneven_split) {
    print(MES::_inf, "[TEST] C2f forward_batch_slice (uneven split)");

    const int in_ch = 16, out_ch = 16, n = 1, H = 2, W = 2, batch_size = 5;
    c2f_layer c2f(in_ch, out_ch, n, true, 0.5f);
    c2f.set_input_shape(H, W);

    int in_size = batch_size * in_ch * H * W;
    std::vector<float> input(in_size);
    fill_random(input, 456);

    std::vector<float> full_output;
    c2f.forward(input, full_output, batch_size);

    // 不等分：[0,2) + [2,3) + [3,5)
    std::vector<float> sliced_output(batch_size * out_ch * H * W, 0.0f);
    c2f.forward_batch_slice(input, sliced_output, batch_size, 0, 2);
    c2f.forward_batch_slice(input, sliced_output, batch_size, 2, 3);
    c2f.forward_batch_slice(input, sliced_output, batch_size, 3, 5);

    DEBUG_EXPECT_TRUE(approx_equal(full_output, sliced_output));
}

// ── Detect forward_batch_slice 测试 ──
DEBUG_TEST(batch_slice_suite, detect_training_slice) {
    print(MES::_inf, "[TEST] detect forward_batch_slice (training mode)");

    detect_config cfg;
    cfg.num_classes = 5;
    cfg.strides = {8, 16};
    cfg.reg_max = 4;
    cfg.training = true;

    detect_head detect(cfg);
    detect.set_input_shapes({{16, 8, 8}, {16, 4, 4}});

    const int batch_size = 3;
    std::vector<std::vector<float>> feature_maps(2);
    feature_maps[0].resize(batch_size * 16 * 8 * 8);
    feature_maps[1].resize(batch_size * 16 * 4 * 4);
    fill_random(feature_maps[0], 789);
    fill_random(feature_maps[1], 101);

    // 构建期望输出：按batch分组（与forward_batch_slice一致的布局）
    // full_training输出按feature map分组: [fm0_batch0..2, fm1_batch0..2]
    // forward_batch_slice输出按batch分组: [fm0_batch0..1, fm1_batch0..1, fm0_batch2..2, fm1_batch2..2]
    // 所以逐slice比较

    // slice [0,1)：提取 batch 0
    std::vector<float> sliced0;
    detect.forward_batch_slice(feature_maps, sliced0, batch_size, 0, 1);
    // 期望: [fm0_batch0, fm1_batch0]
    size_t expected0_size = feature_maps[0].size() / batch_size + feature_maps[1].size() / batch_size;
    DEBUG_EXPECT_EQ(static_cast<int>(sliced0.size()), static_cast<int>(expected0_size));

    // slice [1,3)：提取 batch 1,2
    std::vector<float> sliced1;
    detect.forward_batch_slice(feature_maps, sliced1, batch_size, 1, 3);
    size_t expected1_size = (feature_maps[0].size() / batch_size) * 2 + (feature_maps[1].size() / batch_size) * 2;
    DEBUG_EXPECT_EQ(static_cast<int>(sliced1.size()), static_cast<int>(expected1_size));

    // 验证数据正确性：手动构建期望数据
    std::vector<float> expected;
    for (const auto& fm : feature_maps) {
        int elem_per_batch = static_cast<int>(fm.size()) / batch_size;
        // batch [0,3) 全部
        expected.insert(expected.end(), fm.begin(), fm.end());
    }
    // 合并 sliced0 + sliced1
    std::vector<float> combined;
    combined.insert(combined.end(), sliced0.begin(), sliced0.end());
    combined.insert(combined.end(), sliced1.begin(), sliced1.end());

    // 比较：combined 应该与 expected 包含相同数据（可能顺序不同）
    // 但 combined 的布局是 [fm0_batch0, fm1_batch0, fm0_batch1, fm1_batch1, fm0_batch2, fm1_batch2]
    // 而 expected 的布局是 [fm0_batch0, fm0_batch1, fm0_batch2, fm1_batch0, fm1_batch1, fm1_batch2]
    // 所以直接比较 combined 和 expected 会失败

    // 改为：验证每个slice的数据与expected中对应batch的数据一致
    {
        int elem_per_batch_fm0 = static_cast<int>(feature_maps[0].size()) / batch_size;
        int elem_per_batch_fm1 = static_cast<int>(feature_maps[1].size()) / batch_size;

        // slice [0,1) 应该包含 fm0_batch0 和 fm1_batch0
        DEBUG_EXPECT_TRUE(approx_equal(
            std::vector<float>(sliced0.begin(), sliced0.begin() + elem_per_batch_fm0),
            std::vector<float>(feature_maps[0].begin(), feature_maps[0].begin() + elem_per_batch_fm0)
        ));
        DEBUG_EXPECT_TRUE(approx_equal(
            std::vector<float>(sliced0.begin() + elem_per_batch_fm0, sliced0.end()),
            std::vector<float>(feature_maps[1].begin(), feature_maps[1].begin() + elem_per_batch_fm1)
        ));

        // slice [1,3) 应该包含 fm0_batch1+2 和 fm1_batch1+2
        DEBUG_EXPECT_TRUE(approx_equal(
            std::vector<float>(sliced1.begin(), sliced1.begin() + elem_per_batch_fm0 * 2),
            std::vector<float>(feature_maps[0].begin() + elem_per_batch_fm0, feature_maps[0].end())
        ));
        DEBUG_EXPECT_TRUE(approx_equal(
            std::vector<float>(sliced1.begin() + elem_per_batch_fm0 * 2, sliced1.end()),
            std::vector<float>(feature_maps[1].begin() + elem_per_batch_fm1, feature_maps[1].end())
        ));
    }
}

// ── Detect anchor decode slice 测试 ──
DEBUG_TEST(batch_slice_suite, detect_decode_slice) {
    print(MES::_inf, "[TEST] detect forward_decode_slice");

    detect_config cfg;
    cfg.num_classes = 3;
    cfg.strides = {8, 16};
    cfg.reg_max = 4;
    cfg.training = false;

    detect_head detect(cfg);
    detect.set_input_shapes({{16, 4, 4}, {16, 2, 2}});

    const int batch_size = 2;
    // 每个尺度的通道 = reg_max*4 + num_classes = 16 + 3 = 19
    int channels = cfg.reg_max * 4 + cfg.num_classes;
    std::vector<std::vector<float>> feature_maps(2);
    feature_maps[0].resize(batch_size * channels * 4 * 4);
    feature_maps[1].resize(batch_size * channels * 2 * 2);
    fill_random(feature_maps[0], 200);
    fill_random(feature_maps[1], 300);

    // 总anchor数 = batch_size * (4*4 + 2*2) = 2 * (16+4) = 40
    int total_anchors = batch_size * (4 * 4 + 2 * 2);

    // 完整decode
    std::vector<float> full_decoded;
    detect.forward_decode_slice(feature_maps, full_decoded, batch_size, 0, total_anchors);

    // 分片decode：[0,20) + [20,40)
    std::vector<float> sliced_decoded;
    detect.forward_decode_slice(feature_maps, sliced_decoded, batch_size, 0, 20);
    std::vector<float> sliced_decoded2;
    detect.forward_decode_slice(feature_maps, sliced_decoded2, batch_size, 20, 40);
    sliced_decoded.insert(sliced_decoded.end(), sliced_decoded2.begin(), sliced_decoded2.end());

    DEBUG_EXPECT_TRUE(approx_equal(full_decoded, sliced_decoded));

    // 验证输出维度
    int values_per_anchor = 4 + cfg.num_classes;
    DEBUG_EXPECT_EQ(static_cast<int>(full_decoded.size()), total_anchors * values_per_anchor);
}

// ── 多slice单batch测试（每个batch一个slice） ──
DEBUG_TEST(batch_slice_suite, single_batch_slices) {
    print(MES::_inf, "[TEST] 各层 single-batch slices");

    const int C = 4, H = 3, W = 3, batch_size = 3;

    // Upsample
    {
        upsample_layer up(2, upsample_mode::NEAREST);
        up.set_input_shape(C, H, W);
        std::vector<float> input(batch_size * C * H * W);
        fill_random(input, 500);
        std::vector<float> full_out;
        up.forward(input, full_out, batch_size);
        std::vector<float> sliced_out(batch_size * C * H * 2 * W * 2, 0.0f);
        for (int b = 0; b < batch_size; ++b) {
            up.forward_batch_slice(input, sliced_out, batch_size, b, b + 1);
        }
        DEBUG_EXPECT_TRUE(approx_equal(full_out, sliced_out));
    }

    // SPPF
    {
        sppf_layer sppf(C, C, 3);
        sppf.set_input_shape(H, W);
        std::vector<float> input(batch_size * C * H * W);
        fill_random(input, 600);
        std::vector<float> full_out;
        sppf.forward(input, full_out, batch_size);
        std::vector<float> sliced_out(batch_size * C * H * W, 0.0f);
        for (int b = 0; b < batch_size; ++b) {
            sppf.forward_batch_slice(input, sliced_out, batch_size, b, b + 1);
        }
        DEBUG_EXPECT_TRUE(approx_equal(full_out, sliced_out));
    }

    // C2f
    {
        c2f_layer c2f(C, C, 1, true, 0.5f);
        c2f.set_input_shape(H, W);
        std::vector<float> input(batch_size * C * H * W);
        fill_random(input, 700);
        std::vector<float> full_out;
        c2f.forward(input, full_out, batch_size);
        std::vector<float> sliced_out(batch_size * C * H * W, 0.0f);
        for (int b = 0; b < batch_size; ++b) {
            c2f.forward_batch_slice(input, sliced_out, batch_size, b, b + 1);
        }
        DEBUG_EXPECT_TRUE(approx_equal(full_out, sliced_out));
    }
}

// ── 主函数 ──
int main(int argc, char** argv) {
    auto config = debug::test::init(&argc, argv);

    print(MES::_inf, "================================================");
    print(MES::_inf, "  forward_batch_slice 单元测试");
    print(MES::_inf, "================================================");

    return debug::test::run_all_tests(config);
}
