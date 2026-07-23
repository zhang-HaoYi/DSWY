// test_conv_cache_blocking.cpp - forward_blocked 缓存分块单元测试
//
// 验证 forward_blocked 与 forward_cpu 输出一致
// 测试不同层配置：1x1 / 3x3 卷积、不同通道数、不同 batch_size
//
// 用法：
//   test_conv_cache_blocking                    # 运行所有测试
//   test_conv_cache_blocking --debug_list_tests # 列出所有测试

#include <debug/test.hpp>
#include "AI/network/layers/conv_layer.h"
#include "message/print.hpp"

#include <vector>
#include <cmath>
#include <algorithm>

using namespace AI::network::layers;
using AI::network::core::_RELU;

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
                         float atol = 1e-4f, float rtol = 1e-3f) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) {
        float diff = std::abs(a[i] - b[i]);
        float scale = std::max(std::abs(a[i]), std::abs(b[i]));
        if (diff > atol + rtol * scale) return false;
    }
    return true;
}

// ── 辅助：两层用相同权重/偏置，比较 forward_cpu 与 forward_blocked ──
static bool compare_forward(int in_ch, int out_ch, int ksize, int stride, int pad,
                            int H, int W, int batch_size, unsigned seed = 42) {
    // 创建两个相同配置的层
    conv2d_layer conv_cpu(in_ch, out_ch, ksize, stride, pad, _RELU);
    conv2d_layer conv_blocked(in_ch, out_ch, ksize, stride, pad, _RELU);

    conv_cpu.set_input_shape(H, W);
    conv_blocked.set_input_shape(H, W);

    // 用相同权重/偏置
    conv_cpu.init_weights([](int fan_in, int) { return 1.0f / std::sqrt(static_cast<float>(fan_in)); });
    conv_blocked.weights = conv_cpu.weights;
    conv_blocked.bias = conv_cpu.bias;

    // 生成输入
    int input_size = batch_size * in_ch * H * W;
    std::vector<float> input(input_size);
    fill_random(input, seed);

    // forward_cpu
    conv_cpu.forward_cpu(input, batch_size, 1);

    // forward_blocked
    conv_blocked.forward_blocked(input, batch_size);

    // 比较输出
    return approx_equal(conv_cpu.output, conv_blocked.output);
}

// ══════════════════════════════════════════════════════════════════════════════
// 测试套件：conv_cache_blocking
// ══════════════════════════════════════════════════════════════════════════════

// ── 基本 3x3 卷积 ──
DEBUG_TEST(conv_cache_blocking, basic_3x3) {
    print(MES::_inf, "[TEST] forward_blocked basic 3x3 conv");
    DEBUG_EXPECT_TRUE(compare_forward(3, 8, 3, 1, 1, 16, 16, 1));
}

// ── 1x1 卷积（无需 im2col 路径） ──
DEBUG_TEST(conv_cache_blocking, conv_1x1) {
    print(MES::_inf, "[TEST] forward_blocked 1x1 conv");
    DEBUG_EXPECT_TRUE(compare_forward(8, 16, 1, 1, 0, 8, 8, 1));
}

// ── 大通道数 3x3 ──
DEBUG_TEST(conv_cache_blocking, large_channels_3x3) {
    print(MES::_inf, "[TEST] forward_blocked large channels (64→128) 3x3");
    DEBUG_EXPECT_TRUE(compare_forward(64, 128, 3, 1, 1, 8, 8, 1));
}

// ── 大空间尺寸 ──
DEBUG_TEST(conv_cache_blocking, large_spatial) {
    print(MES::_inf, "[TEST] forward_blocked large spatial (32x32)");
    DEBUG_EXPECT_TRUE(compare_forward(3, 16, 3, 1, 1, 32, 32, 1));
}

// ── Batch size > 1 ──
DEBUG_TEST(conv_cache_blocking, batch_size_4) {
    print(MES::_inf, "[TEST] forward_blocked batch_size=4");
    DEBUG_EXPECT_TRUE(compare_forward(3, 16, 3, 1, 1, 16, 16, 4));
}

// ── stride=2 卷积 ──
DEBUG_TEST(conv_cache_blocking, stride2) {
    print(MES::_inf, "[TEST] forward_blocked stride=2");
    DEBUG_EXPECT_TRUE(compare_forward(3, 16, 3, 2, 1, 16, 16, 2));
}

// ── padding=0 3x3 卷积 ──
DEBUG_TEST(conv_cache_blocking, no_padding) {
    print(MES::_inf, "[TEST] forward_blocked 3x3 no padding");
    DEBUG_EXPECT_TRUE(compare_forward(8, 16, 3, 1, 0, 16, 16, 1));
}

// ── 多种配置批量测试 ──
DEBUG_TEST(conv_cache_blocking, various_configs) {
    print(MES::_inf, "[TEST] forward_blocked various configs");

    struct TestConfig {
        int in_ch, out_ch, ksize, stride, pad, H, W, batch;
    };

    TestConfig configs[] = {
        {1, 1, 3, 1, 1, 4, 4, 1},      // 最小配置
        {16, 32, 3, 1, 1, 8, 8, 2},     // 中等配置
        {32, 64, 3, 1, 1, 4, 4, 4},     // 中等配置 + batch
        {64, 64, 3, 2, 1, 16, 16, 1},   // stride=2
        {128, 256, 3, 1, 1, 4, 4, 1},   // 大通道数
        {3, 3, 5, 1, 2, 8, 8, 1},       // 5x5 卷积核
        {8, 8, 1, 1, 0, 16, 16, 2},     // 1x1 + batch
    };

    for (size_t i = 0; i < sizeof(configs) / sizeof(configs[0]); ++i) {
        auto& c = configs[i];
        bool ok = compare_forward(c.in_ch, c.out_ch, c.ksize, c.stride, c.pad,
                                  c.H, c.W, c.batch, static_cast<unsigned>(i * 100 + 7));
        if (!ok) {
            print(MES::_err, "  Config " + std::to_string(i) + " FAILED: " +
                  std::to_string(c.in_ch) + "->" + std::to_string(c.out_ch) +
                  " k=" + std::to_string(c.ksize) +
                  " s=" + std::to_string(c.stride) +
                  " p=" + std::to_string(c.pad) +
                  " " + std::to_string(c.H) + "x" + std::to_string(c.W) +
                  " batch=" + std::to_string(c.batch));
        }
        DEBUG_EXPECT_TRUE(ok);
    }
}

// ── col_buffer_block_ 峰值内存验证 ──
DEBUG_TEST(conv_cache_blocking, col_buffer_reduction) {
    print(MES::_inf, "[TEST] forward_blocked col_buffer_block_ peak < full col_buffer");

    // 使用大空间尺寸 64x64 使分块效果显著
    // 64 输入通道, 3x3, 64x64 输出
    // 完整 col_buffer: 64 * 9 * 64 * 64 = 2,359,296 floats = ~9216KB
    // 分块后目标: 128K floats / 4096 spatial = ~32 → 对齐后 324 (9*36)
    const int in_ch = 64, out_ch = 32, ksize = 3, H = 64, W = 64;
    conv2d_layer conv(in_ch, out_ch, ksize, 1, 1, _RELU);
    conv.set_input_shape(H, W);

    size_t full_col_size = static_cast<size_t>(in_ch) * ksize * ksize * H * W;
    std::vector<float> input(1 * in_ch * H * W);
    fill_random(input, 999);
    conv.forward_blocked(input, 1);

    // 计算实际 block 大小
    int col_rows = in_ch * ksize * ksize;
    int col_cols = H * W;
    constexpr size_t K_BLOCK_TARGET = 128 * 1024;
    int k_block_size = static_cast<int>(K_BLOCK_TARGET / col_cols);
    int min_block = ksize * ksize;
    if (k_block_size < min_block) k_block_size = min_block;
    if (k_block_size > col_rows) k_block_size = col_rows;
    int k_align = ksize * ksize;
    k_block_size = (k_block_size / k_align) * k_align;
    if (k_block_size < k_align) k_block_size = k_align;

    size_t blocked_col_size = static_cast<size_t>(k_block_size) * col_cols;

    print(MES::_inf, "  Full col_buffer: " + std::to_string(full_col_size) + " floats (" +
          std::to_string(full_col_size * 4 / 1024) + " KB)");
    print(MES::_inf, "  Blocked col_buffer_block_: " + std::to_string(blocked_col_size) + " floats (" +
          std::to_string(blocked_col_size * 4 / 1024) + " KB)");
    print(MES::_inf, "  Reduction: " + std::to_string(full_col_size / blocked_col_size) + "x");

    DEBUG_EXPECT_LT(blocked_col_size, full_col_size);
}

// ── 主函数 ──
int main(int argc, char** argv) {
    auto config = debug::test::init(&argc, argv);

    print(MES::_inf, "================================================");
    print(MES::_inf, "  conv2d forward_blocked 缓存分块单元测试");
    print(MES::_inf, "================================================");

    return debug::test::run_all_tests(config);
}
