// CIoU loss 梯度数值检验
// 使用 finite difference 方法验证 analytical gradient 是否正确
#include "AI/network/Compatible/yolov8/layers/detect_head.h"
#include <iostream>
#include <cmath>
#include <iomanip>
#include <algorithm>

using namespace AI::network::compatible::yolov8::layers;

// 包装函数：调用 ciou_loss
static float call_ciou_loss(float px, float py, float pw, float ph,
                            float tx, float ty, float tw, float th, float* grad) {
    return detect_head::ciou_loss(px, py, pw, ph, tx, ty, tw, th, grad);
}

// 数值梯度计算（central difference）
static float numerical_gradient(float px, float py, float pw, float ph,
                                float tx, float ty, float tw, float th,
                                int param_idx, float h = 1e-4f) {
    float grad_unused[4];

    // f(x+h)
    float px_p = px, py_p = py, pw_p = pw, ph_p = ph;
    if (param_idx == 0) px_p += h;
    else if (param_idx == 1) py_p += h;
    else if (param_idx == 2) pw_p += h;
    else if (param_idx == 3) ph_p += h;

    float loss_plus = call_ciou_loss(px_p, py_p, pw_p, ph_p, tx, ty, tw, th, grad_unused);

    // f(x-h)
    float px_m = px, py_m = py, pw_m = pw, ph_m = ph;
    if (param_idx == 0) px_m -= h;
    else if (param_idx == 1) py_m -= h;
    else if (param_idx == 2) pw_m -= h;
    else if (param_idx == 3) ph_m -= h;

    float loss_minus = call_ciou_loss(px_m, py_m, pw_m, ph_m, tx, ty, tw, th, grad_unused);

    return (loss_plus - loss_minus) / (2.0f * h);
}

static void test_case(const char* name, float px, float py, float pw, float ph,
               float tx, float ty, float tw, float th) {
    std::cout << "\n=== " << name << " ===" << std::endl;
    std::cout << std::fixed << std::setprecision(6);
    std::cout << "Pred: (" << px << ", " << py << ", " << pw << ", " << ph << ")" << std::endl;
    std::cout << "True: (" << tx << ", " << ty << ", " << tw << ", " << th << ")" << std::endl;

    // 计算 analytical gradient
    float analytical_grad[4];
    float loss = detect_head::ciou_loss(px, py, pw, ph, tx, ty, tw, th, analytical_grad);

    std::cout << "Loss = " << loss << std::endl;
    std::cout << "\nGradient comparison:" << std::endl;
    std::cout << std::setw(10) << "Param" << std::setw(15) << "Analytical" << std::setw(15) << "Numerical"
              << std::setw(15) << "Diff" << std::setw(15) << "Rel Error" << std::endl;

    const char* param_names[] = {"px", "py", "pw", "ph"};
    float max_rel_error = 0.0f;
    int fail_count = 0;

    for (int i = 0; i < 4; i++) {
        float numer = numerical_gradient(px, py, pw, ph, tx, ty, tw, th, i);

        float diff = analytical_grad[i] - numer;
        float rel_error = std::abs(diff) / (std::abs(numer) + 1e-10f);
        max_rel_error = std::max(max_rel_error, rel_error);

        bool ok = rel_error < 0.01f && std::isfinite(analytical_grad[i]);
        if (!ok) fail_count++;

        std::cout << std::setw(10) << param_names[i]
                  << std::setw(15) << analytical_grad[i]
                  << std::setw(15) << numer
                  << std::setw(15) << diff
                  << std::setw(15) << rel_error
                  << (ok ? "" : "  ***") << std::endl;
    }

    std::cout << "\nMax relative error: " << max_rel_error << std::endl;
    if (fail_count > 0) {
        std::cout << "*** FAIL: " << fail_count << " gradient(s) mismatch or non-finite! ***" << std::endl;
    } else {
        std::cout << "PASS: Gradients match within tolerance." << std::endl;
    }
}

int main() {
    std::cout << "=== CIoU Loss Gradient Numerical Check ===" << std::endl;
    std::cout << "Using finite difference with h=1e-4" << std::endl;

    // 测试用例 1: 简单情况，框接近
    test_case("Test 1: Boxes close",
              50.0f, 50.0f, 40.0f, 30.0f,   // pred (cx, cy, w, h)
              55.0f, 55.0f, 42.0f, 32.0f);  // true (cx, cy, w, h)

    // 测试用例 2: 框完全重叠
    test_case("Test 2: Boxes identical",
              100.0f, 100.0f, 50.0f, 50.0f,
              100.0f, 100.0f, 50.0f, 50.0f);

    // 测试用例 3: 框相差较大
    test_case("Test 3: Boxes far apart",
              20.0f, 20.0f, 10.0f, 10.0f,
              80.0f, 80.0f, 30.0f, 30.0f);

    // 测试用例 4: 宽高比差异大
    test_case("Test 4: Different aspect ratio",
              50.0f, 50.0f, 100.0f, 20.0f,
              50.0f, 50.0f, 20.0f, 100.0f);

    // 测试用例 5: 小框
    test_case("Test 5: Small boxes",
              10.0f, 10.0f, 5.0f, 5.0f,
              12.0f, 12.0f, 6.0f, 6.0f);

    // 测试用例 6: 大框（可能触发 exp 溢出）
    test_case("Test 6: Large boxes (potential overflow)",
              200.0f, 200.0f, 150.0f, 150.0f,
              210.0f, 210.0f, 160.0f, 160.0f);

    return 0;
}
