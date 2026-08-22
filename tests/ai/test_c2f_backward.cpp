// test_c2f_backward.cpp — 数值梯度验证 C2f backward
// 核心测试：验证 C2f backward() 的 grad_input 是否与数值梯度一致

#include "../../include/AI/network/Compatible/yolov8/layers/c2f_layer.h"
#include <cmath>
#include <cstdio>
#include <random>

using namespace AI::network::compatible::yolov8::layers;

static float cosine_sim(const std::vector<float>& a, const std::vector<float>& b) {
    if (a.size() != b.size()) return 0.0f;
    float dot_ab = 0, dot_aa = 0, dot_bb = 0;
    for (size_t i = 0; i < a.size(); ++i) {
        dot_ab += a[i] * b[i];
        dot_aa += a[i] * a[i];
        dot_bb += b[i] * b[i];
    }
    float denom = std::sqrt(dot_aa) * std::sqrt(dot_bb);
    if (denom < 1e-12f) return 0.0f;
    return dot_ab / denom;
}

static float simple_loss(const std::vector<float>& output) {
    float sum = 0;
    for (float v : output) sum += v * v;
    return sum;
}

int main() {
    printf("=== C2f Backward Numerical Gradient Test ===\n\n");

    const int in_ch = 32, out_ch = 32, H = 4, W = 4, n_blocks = 1, batch_size = 1;
    const float eps = 1e-4f;

    c2f_layer c2f(in_ch, out_ch, n_blocks, true);
    c2f.init_weights();
    c2f.set_input_shape(H, W);

    // 保存所有权重
    std::vector<float> all_params;
    c2f.collect_parameters(all_params);
    printf("[INFO] c2f 总参数量: %zu\n", all_params.size());

    std::mt19937 rng(42);
    std::normal_distribution<float> dist(0.0f, 0.5f);
    int input_size = batch_size * in_ch * H * W;
    std::vector<float> input(input_size);
    for (auto& v : input) v = dist(rng);

    // Forward
    std::vector<float> output;
    c2f.forward(input, output, batch_size, 1);

    // 检查 forward 输出非零
    float out_sum = 0;
    for (float v : output) out_sum += std::abs(v);
    printf("[CHECK] forward output: size=%zu sum_abs=%.6f\n", output.size(), out_sum);
    if (out_sum < 1e-6f) {
        printf("FAIL: forward output 全零！\n");
        return 1;
    }

    // Analytical backward
    std::vector<float> grad_output(output.size(), 1.0f);
    std::vector<float> grad_input_ana;
    c2f.backward(grad_output, grad_input_ana, batch_size);

    float grad_ana_sum = 0;
    for (float v : grad_input_ana) grad_ana_sum += std::abs(v);
    printf("[CHECK] analytical grad_input: size=%zu sum_abs=%.6f\n", grad_input_ana.size(), grad_ana_sum);

    // Numerical gradient
    std::vector<float> grad_input_num(input_size, 0.0f);
    float loss_center = simple_loss(output);
    int test_count = std::min(input_size, 100);
    printf("[INFO] 数值梯度测试 %d/%d 个元素...\n", test_count, input_size);

    for (int i = 0; i < test_count; ++i) {
        std::vector<float> input_plus = input;
        input_plus[i] += eps;
        c2f_layer c2f_p(in_ch, out_ch, n_blocks, true);
        c2f_p.init_weights();
        size_t off = 0;
        c2f_p.load_parameters(all_params, off);  // 复制完全相同的权重
        c2f_p.set_input_shape(H, W);
        std::vector<float> out_p;
        c2f_p.forward(input_plus, out_p, batch_size, 1);
        grad_input_num[i] = (simple_loss(out_p) - loss_center) / eps;
    }

    // 比较
    std::vector<float> ana_sub(grad_input_ana.begin(), grad_input_ana.begin() + test_count);
    std::vector<float> num_sub(grad_input_num.begin(), grad_input_num.begin() + test_count);
    float cos_sim = cosine_sim(ana_sub, num_sub);

    printf("\n[RESULT] cosine similarity = %.8f\n", cos_sim);
    // 打印前 20 个元素的逐元素对比
    printf("  idx | analytical  | numerical   | ratio\n");
    for (int i = 0; i < std::min(20, test_count); ++i) {
        float ratio = (std::abs(num_sub[i]) > 1e-8f) ? ana_sub[i] / num_sub[i] : 0.0f;
        printf("  %3d | %+10.6f  | %+10.6f  | %+.4f\n", i, ana_sub[i], num_sub[i], ratio);
    }

    if (cos_sim > 0.99f) {
        printf("\nPASS: C2f backward grad_input 方向正确\n");
        return 0;
    } else {
        printf("\nFAIL: C2f backward grad_input 方向错误! cos_sim=%.6f\n", cos_sim);
        return 1;
    }
}
