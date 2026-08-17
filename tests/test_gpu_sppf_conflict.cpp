// test_gpu_sppf_conflict.cpp - 隔离测试：forward_dispatcher GPU 资源 + SPPF CPU forward 冲突
#include "debug/test.hpp"
#include "AI/network/Compatible/compatible_gpu_backend.h"
#include "AI/network/gpu/gpu_forward_dispatcher.h"
#include "AI/network/Compatible/yolov8/layers/sppf_layer.h"
#include "AI/network/core/aligned_allocator.h"
#include <vector>
#include <random>

using namespace AI::network;
template<typename T> using aligned_vector = AI::network::core::aligned_vector<T>;

DEBUG_TEST(gpu_sppf_conflict, conv_forward_then_sppf) {
    print(MES::_inf, "<SPPF_CONFLICT> === 测试: Conv GPU forward → SPPF CPU forward ===");

    // 1. 初始化 GPU
    auto& gpu_mgr = compatible::compatible_gpu_manager::instance();
    if (!gpu_mgr.is_initialized()) {
        compatible::compatible_gpu_config cfg;
        cfg.preferred_backend = gpu::gpu_backend_type::opengl;
        cfg.auto_fallback = false;
        gpu_mgr.initialize(cfg);
    }
    if (!gpu_mgr.is_gpu_available()) {
        print(MES::_war, "<SPPF_CONFLICT> GPU不可用，跳过");
        return;
    }

    gpu::gpu_forward_dispatcher fwd;
    if (!fwd.initialize(gpu_mgr.get_backend())) {
        print(MES::_war, "<SPPF_CONFLICT> forward dispatcher初始化失败");
        return;
    }

    print(MES::_inf, "<SPPF_CONFLICT> GPU+forward dispatcher 就绪");

    // 2. 模拟 YOLOv8 第一个 CONV 层 ( stem: 3→16, 3x3, stride=2, padding=1 )
    // 输入: [1, 3, 640, 640], 输出: [1, 16, 320, 320]
    std::mt19937 rng(42);
    std::normal_distribution<float> dist(0.0f, 0.05f);

    auto make_weights = [&](int n) { std::vector<float> v(n); for (auto& x : v) x = dist(rng); return v; };

    int IC1 = 3, OC1 = 16, K = 3, S = 2, P = 1;
    int IH = 640, IW = 640;
    int OH = 320, OW = 320;

    std::vector<float> w1 = make_weights(OC1 * IC1 * K * K);
    std::vector<float> b1 = make_weights(OC1);
    std::vector<float> input = make_weights(IC1 * IH * IW);

    // CPU 参考
    auto cpu_conv = [&](const float* X, const float* W, const float* B, float* Y,
                        int ic, int oc, int ih, int iw, int k, int s, int p, int oh, int ow) {
        for (int o = 0; o < oc; o++) {
            for (int oy = 0; oy < oh; oy++) {
                for (int ox = 0; ox < ow; ox++) {
                    float sum = B[o];
                    for (int c = 0; c < ic; c++)
                        for (int ky = 0; ky < k; ky++)
                            for (int kx = 0; kx < k; kx++) {
                                int iy = oy * s + ky - p, ix = ox * s + kx - p;
                                if (iy >= 0 && iy < ih && ix >= 0 && ix < iw)
                                    sum += X[(c * ih + iy) * iw + ix] * W[((o * ic + c) * k + ky) * k + kx];
                            }
                    Y[(o * oh + oy) * ow + ox] = sum;
                }
            }
        }
    };

    // 3. GPU forward conv1
    std::vector<float> gpu_out;
    auto r = fwd.dispatch_conv2d_forward(input, w1, b1, gpu_out, 1, IC1, OC1, IH, IW, K, S, P, OH, OW);
    DEBUG_EXPECT_TRUE(r.ok());
    print(MES::_inf, "<SPPF_CONFLICT> Conv1 GPU forward 完成, out.size()={}", gpu_out.size());

    // 4. GPU 常驻版：upload → conv → upload 结果（模拟 forward_gpu_sequential 的 CONV 路径）
    auto gpu_input = fwd.upload_tensor(input);
    auto gpu_w1 = fwd.upload_weights_persistent(w1);
    auto gpu_b1 = fwd.upload_tensor(b1);
    DEBUG_EXPECT_TRUE(gpu_input.ok());
    DEBUG_EXPECT_TRUE(gpu_w1.ok());
    DEBUG_EXPECT_TRUE(gpu_b1.ok());

    auto gpu_result = fwd.dispatch_conv2d_forward_gpu(
        gpu_input.value(), gpu_w1.value(), gpu_b1.value(),
        1, IC1, OC1, IH, IW, K, S, P, OH, OW);
    DEBUG_EXPECT_TRUE(gpu_result.ok());
    print(MES::_inf, "<SPPF_CONFLICT> Conv1 GPU常驻 forward 完成");

    // 5. 下载 GPU 结果
    std::vector<float> downloaded;
    auto dl = fwd.download_tensor(gpu_result.value(), downloaded);
    DEBUG_EXPECT_TRUE(dl.ok());
    print(MES::_inf, "<SPPF_CONFLICT> GPU结果已下载, size={}", downloaded.size());

    // 数值验证
    std::vector<float> cpu_out(OC1 * OH * OW);
    cpu_conv(input.data(), w1.data(), b1.data(), cpu_out.data(), IC1, OC1, IH, IW, K, S, P, OH, OW);
    float max_diff = 0;
    for (size_t i = 0; i < downloaded.size(); ++i)
        max_diff = std::max(max_diff, std::abs(downloaded[i] - cpu_out[i]));
    print(MES::_inf, "<SPPF_CONFLICT> Conv forward max_diff={:.6f}", max_diff);
    DEBUG_EXPECT_TRUE(max_diff < 1e-3f);

    // 6. 关键测试：SPPF CPU forward 紧跟 GPU 操作之后
    // 模拟 YOLOv8 最后一层 CONV → SPPF 的衔接
    print(MES::_inf, "<SPPF_CONFLICT> 开始 SPPF CPU forward（GPU 操作之后）...");

    print(MES::_inf, "<SPPF_CONFLICT> 创建 sppf_layer...");
    auto sppf = std::make_shared<compatible::yolov8::layers::sppf_layer>(OC1, OC1, 5);
    print(MES::_inf, "<SPPF_CONFLICT> sppf_layer 创建完成");

    print(MES::_inf, "<SPPF_CONFLICT> set_input_shape...");
    sppf->set_input_shape(OH, OW);
    print(MES::_inf, "<SPPF_CONFLICT> set_input_shape 完成");

    // SPPF 输入
    aligned_vector<float> sppf_input(downloaded.begin(), downloaded.end());
    aligned_vector<float> sppf_output;

    print(MES::_inf, "<SPPF_CONFLICT> 调用 forward_batch_slice...");
    sppf->forward_batch_slice(sppf_input, sppf_output, 1, 0, 1);

    print(MES::_inf, "<SPPF_CONFLICT> SPPF forward 完成! output.size()={}", sppf_output.size());
    DEBUG_EXPECT_GT(sppf_output.size(), 0u);

    print(MES::_inf, "<SPPF_CONFLICT> 测试通过!");
}

int main() {
    debug::test::run_all_tests();
    return 0;
}
