// test_conv_weight_reorder.cpp - 权重CNHW转置单元测试
//
// 验证 reorder_weights_cnhw 方法正确性：
// 1. 转置后权重数值不变（仅布局改变）
// 2. 转置后 forward 输出一致（数值等价性）
// 3. 不同配置下均正确（1x1/3x3、不同通道数）
//
// 用法：
//   test_conv_weight_reorder                    # 运行所有测试
//   test_conv_weight_reorder --debug_list_tests # 列出所有测试

#include <debug/test.hpp>
#include "AI/network/layers/conv_layer.h"
#include "AI/network/core/im2col.h"
#include "AI/network/core/gemm.h"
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
// 测试套件：conv_weight_reorder
// ══════════════════════════════════════════════════════════════════════════════

// ── 测试1：转置后权重数值正确 ──
// 原始布局: weights[c_out][c_in * K * K]
// CNHW布局: weights_t[c_in][c_out * K * K]
// 验证: weights[c_out][c_in][kh][kw] == weights_t[c_in][c_out][kh][kw]
DEBUG_TEST(conv_weight_reorder, values_preserved) {
    print(MES::_inf, "[TEST] reorder_weights_cnhw values preserved");

    const int in_ch = 4, out_ch = 8, ksize = 3;
    conv2d_layer conv(in_ch, out_ch, ksize, 1, 1, _RELU);
    conv.init_weights([](int fan_in, int) { return 1.0f / std::sqrt(static_cast<float>(fan_in)); });

    // 保存原始权重
    std::vector<float> original_weights = conv.weights;

    // 执行转置
    conv.reorder_weights_cnhw();

    // 验证: 原始 weights[c_out][c_in*K*K + kh*K + kw] == 转置后 weights[c_in*K*K*K*K + c_out*K*K + kh*K + kw]
    for (int co = 0; co < out_ch; ++co) {
        for (int ci = 0; ci < in_ch; ++ci) {
            for (int kh = 0; kh < ksize; ++kh) {
                for (int kw = 0; kw < ksize; ++kw) {
                    int orig_idx = co * (in_ch * ksize * ksize) + ci * (ksize * ksize) + kh * ksize + kw;
                    int new_idx = ci * (out_ch * ksize * ksize) + co * (ksize * ksize) + kh * ksize + kw;

                    float diff = std::abs(original_weights[orig_idx] - conv.weights[new_idx]);
                    DEBUG_EXPECT_TRUE(diff < 1e-6f);
                }
            }
        }
    }
}

// ── 测试2：转置后 forward 输出一致（3x3卷积） ──
DEBUG_TEST(conv_weight_reorder, forward_3x3_equivalent) {
    print(MES::_inf, "[TEST] reorder_weights_cnhw forward 3x3 equivalence");

    const int in_ch = 4, out_ch = 8, ksize = 3;
    const int H = 8, W = 8, batch_size = 2;

    // 创建两个相同配置的层
    conv2d_layer conv_orig(in_ch, out_ch, ksize, 1, 1, _RELU);
    conv2d_layer conv_trans(in_ch, out_ch, ksize, 1, 1, _RELU);

    conv_orig.set_input_shape(H, W);
    conv_trans.set_input_shape(H, W);

    // 用相同权重初始化
    conv_orig.init_weights([](int fan_in, int) { return 1.0f / std::sqrt(static_cast<float>(fan_in)); });
    conv_trans.weights = conv_orig.weights;
    conv_trans.bias = conv_orig.bias;

    // 转置其中一个
    conv_trans.reorder_weights_cnhw();

    // 生成输入
    std::vector<float> input(batch_size * in_ch * H * W);
    fill_random(input, 123);

    // forward (原始权重)
    conv_orig.forward_cpu(input, batch_size, 1);

    // forward (转置权重) - 使用 forward_cpu 并传入转置后的权重
    // 注意：当前 forward_cpu 仍然使用原始布局访问权重
    // 这里我们手动实现 CNHW 布局的 forward 来验证等价性
    std::vector<float> output_trans(batch_size * out_ch * H * W, 0.0f);

    int col_rows = in_ch * ksize * ksize;
    int col_cols = H * W;
    std::vector<float> col_buffer(col_rows * col_cols);

    AI::network::core::activate_type act = _RELU;

    for (int b = 0; b < batch_size; ++b) {
        const float* input_ptr = &input[b * in_ch * H * W];
        float* output_ptr = &output_trans[b * out_ch * H * W];

        // im2col
        AI::network::core::im2col(input_ptr, in_ch, H, W,
                                  ksize, ksize, 1, 1, 1, 1,
                                  col_buffer.data());

        // CNHW布局的GEMM: output[oc, s] = Σ_ci weights_t[ci, oc, kh, kw] * col[ci*k*k+kh*k+kw, s]
        // 等价于: output = weights_t_reshaped × col
        // 其中 weights_t_reshaped[out_ch, col_rows] 是转置后的权重按原始GEMM格式排列
        std::vector<float> weights_gemm(out_ch * col_rows);
        for (int oc = 0; oc < out_ch; ++oc) {
            for (int ci = 0; ci < in_ch; ++ci) {
                for (int kh = 0; kh < ksize; ++kh) {
                    for (int kw = 0; kw < ksize; ++kw) {
                        int cnhw_idx = ci * (out_ch * ksize * ksize) + oc * (ksize * ksize) + kh * ksize + kw;
                        int gemm_idx = oc * col_rows + ci * (ksize * ksize) + kh * ksize + kw;
                        weights_gemm[gemm_idx] = conv_trans.weights[cnhw_idx];
                    }
                }
            }
        }

        // GEMM
        AI::network::core::gemm(out_ch, col_cols, col_rows,
                                weights_gemm.data(), col_rows,
                                col_buffer.data(), col_cols,
                                output_ptr, col_cols,
                                1.0f, 0.0f, "CNHW验证");

        // 偏置 + 激活
        if (!conv_trans.bias.empty()) {
            AI::network::core::add_bias_to_matrix(out_ch, col_cols, output_ptr, col_cols, conv_trans.bias.data());
        }
        for (int i = 0; i < out_ch * col_cols; ++i) {
            output_ptr[i] = AI::network::core::activate(output_ptr[i], act);
        }
    }

    // 比较输出
    DEBUG_EXPECT_TRUE(approx_equal(conv_orig.output, output_trans));
}

// ── 测试3：1x1卷积 ──
DEBUG_TEST(conv_weight_reorder, forward_1x1_equivalent) {
    print(MES::_inf, "[TEST] reorder_weights_cnhw forward 1x1 equivalence");

    const int in_ch = 8, out_ch = 16, ksize = 1;
    const int H = 16, W = 16, batch_size = 1;

    conv2d_layer conv_orig(in_ch, out_ch, ksize, 1, 0, _RELU);
    conv2d_layer conv_trans(in_ch, out_ch, ksize, 1, 0, _RELU);

    conv_orig.set_input_shape(H, W);
    conv_trans.set_input_shape(H, W);

    conv_orig.init_weights([](int fan_in, int) { return 1.0f / std::sqrt(static_cast<float>(fan_in)); });
    conv_trans.weights = conv_orig.weights;
    conv_trans.bias = conv_orig.bias;

    conv_trans.reorder_weights_cnhw();

    std::vector<float> input(batch_size * in_ch * H * W);
    fill_random(input, 456);

    conv_orig.forward_cpu(input, batch_size, 1);

    // 1x1 卷积: output[oc, h, w] = Σ_ci weights[oc, ci] * input[ci, h, w]
    // CNHW: output[oc, h, w] = Σ_ci weights_t[ci, oc] * input[ci, h, w]
    std::vector<float> output_trans(batch_size * out_ch * H * W, 0.0f);
    int spatial = H * W;

    AI::network::core::activate_type act = _RELU;

    for (int b = 0; b < batch_size; ++b) {
        const float* input_ptr = &input[b * in_ch * spatial];
        float* output_ptr = &output_trans[b * out_ch * spatial];

        // weights_t[c_in][c_out] -> GEMM格式 weights_gemm[c_out][c_in]
        std::vector<float> weights_gemm(out_ch * in_ch);
        for (int ci = 0; ci < in_ch; ++ci) {
            for (int oc = 0; oc < out_ch; ++oc) {
                int cnhw_idx = ci * out_ch + oc;
                weights_gemm[oc * in_ch + ci] = conv_trans.weights[cnhw_idx];
            }
        }

        AI::network::core::gemm(out_ch, spatial, in_ch,
                                weights_gemm.data(), in_ch,
                                input_ptr, spatial,
                                output_ptr, spatial,
                                1.0f, 0.0f, "CNHW 1x1验证");

        if (!conv_trans.bias.empty()) {
            AI::network::core::add_bias_to_matrix(out_ch, spatial, output_ptr, spatial, conv_trans.bias.data());
        }
        for (int i = 0; i < out_ch * spatial; ++i) {
            output_ptr[i] = AI::network::core::activate(output_ptr[i], act);
        }
    }

    DEBUG_EXPECT_TRUE(approx_equal(conv_orig.output, output_trans));
}

// ── 测试4：转置后值对应关系正确（非幂等性） ──
// 注意：CNHW转置不是幂等操作（T(T(W)) != W），因为维度交换后布局不同
// 此测试验证：转置后的值与原始值有正确的映射关系
DEBUG_TEST(conv_weight_reorder, value_mapping_correct) {
    print(MES::_inf, "[TEST] reorder_weights_cnhw value mapping correct");

    const int in_ch = 4, out_ch = 8, ksize = 3;
    conv2d_layer conv(in_ch, out_ch, ksize, 1, 1, _RELU);
    conv.init_weights([](int fan_in, int) { return 1.0f / std::sqrt(static_cast<float>(fan_in)); });

    std::vector<float> original_weights = conv.weights;
    conv.reorder_weights_cnhw();

    // 验证映射关系：原始 weights[co, ci, kh, kw] == 转置后 weights[ci, co, kh, kw]
    for (int co = 0; co < out_ch; ++co) {
        for (int ci = 0; ci < in_ch; ++ci) {
            for (int kh = 0; kh < ksize; ++kh) {
                for (int kw = 0; kw < ksize; ++kw) {
                    int new_idx = ci * (out_ch * ksize * ksize) + co * (ksize * ksize) + kh * ksize + kw;

                    // 转置后，新位置 (ci, co) 的值应该等于原始位置 (co, ci) 的值
                    int expected_orig_idx = co * (in_ch * ksize * ksize) + ci * (ksize * ksize) + kh * ksize + kw;
                    float expected_val = original_weights[expected_orig_idx];

                    DEBUG_EXPECT_FLOAT_EQ(conv.weights[new_idx], expected_val, 1e-6f);
                }
            }
        }
    }
}

// ── 测试5：不同通道数配置 ──
DEBUG_TEST(conv_weight_reorder, various_configs) {
    print(MES::_inf, "[TEST] reorder_weights_cnhw various configs");

    struct TestConfig {
        int in_ch, out_ch, ksize;
    };

    TestConfig configs[] = {
        {1, 1, 3},     // 最小配置
        {1, 8, 3},     // 单输入通道
        {8, 1, 3},     // 单输出通道
        {16, 32, 3},   // 中等配置
        {64, 128, 1},  // 大通道数 1x1
        {32, 64, 5},   // 5x5卷积核
    };

    for (size_t i = 0; i < sizeof(configs) / sizeof(configs[0]); ++i) {
        auto& c = configs[i];
        conv2d_layer conv(c.in_ch, c.out_ch, c.ksize, 1, c.ksize / 2, _RELU);
        conv.init_weights([](int fan_in, int) { return 1.0f / std::sqrt(static_cast<float>(fan_in)); });

        std::vector<float> original = conv.weights;
        conv.reorder_weights_cnhw();

        // 验证转置正确
        bool ok = true;
        for (int co = 0; co < c.out_ch && ok; ++co) {
            for (int ci = 0; ci < c.in_ch && ok; ++ci) {
                for (int kh = 0; kh < c.ksize && ok; ++kh) {
                    for (int kw = 0; kw < c.ksize && ok; ++kw) {
                        int orig_idx = co * (c.in_ch * c.ksize * c.ksize) + ci * (c.ksize * c.ksize) + kh * c.ksize + kw;
                        int new_idx = ci * (c.out_ch * c.ksize * c.ksize) + co * (c.ksize * c.ksize) + kh * c.ksize + kw;
                        if (std::abs(original[orig_idx] - conv.weights[new_idx]) > 1e-6f) {
                            ok = false;
                        }
                    }
                }
            }
        }

        if (!ok) {
            print(MES::_err, "  Config " + std::to_string(i) + " FAILED: " +
                  std::to_string(c.in_ch) + "->" + std::to_string(c.out_ch) +
                  " k=" + std::to_string(c.ksize));
        }
        DEBUG_EXPECT_TRUE(ok);
    }
}

// ── 测试6：转置后权重大小不变 ──
DEBUG_TEST(conv_weight_reorder, size_unchanged) {
    print(MES::_inf, "[TEST] reorder_weights_cnhw size unchanged");

    const int in_ch = 16, out_ch = 32, ksize = 3;
    conv2d_layer conv(in_ch, out_ch, ksize, 1, 1, _RELU);

    size_t original_size = conv.weights.size();
    conv.reorder_weights_cnhw();

    DEBUG_EXPECT_EQ(original_size, conv.weights.size());
}

// ── 主函数 ──
int main(int argc, char** argv) {
    auto config = debug::test::init(&argc, argv);

    print(MES::_inf, "================================================");
    print(MES::_inf, "  conv2d 权重CNHW转置单元测试");
    print(MES::_inf, "================================================");

    return debug::test::run_all_tests(config);
}
