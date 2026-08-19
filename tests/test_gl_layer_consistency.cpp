// test_gl_layer_consistency.cpp —— 逐层 GL vs CPU 数值一致性矩阵（最终验收测试）
//
// 依据 spec [S6]：逐层对拍各算子 forward/backward 数值（阈值 <1e-4），
// 替代 test_yolov8 作为最终验收；test_yolov8 降级为辅助冒烟测试。
//
// 本文件当前仅为测试基建（Task 1）：
//   - 数值比较工具：max abs diff + RMSE
//   - 随机输入生成（固定种子，可复现）
//   - 测试夹具：注册 RHI 后端 + 初始化兼容 GPU 管理器（无 GPU 时 SKIP 而非崩溃）
//   - 占位用例：activation backward（故意失败，驱动后续任务修复）
//
// 后续任务（P2-P7）将在此文件中逐个添加各算子的 GL vs CPU 对拍用例。

#include <debug/test.hpp>
#include "rhi/force_register_all.h"
#include "AI/network/Compatible/compatible_gpu_backend.h"
#include "AI/network/Compatible/yolov8/layers/c2f_layer.h"
#include "AI/network/Compatible/yolov8/layers/sppf_layer.h"
#include "message/print.hpp"
#include <vector>
#include <cmath>
#include <string>
#include <algorithm>
#include <cstdint>

// ── 一致性测试夹具：初始化 GL 上下文（无 GPU 时打印 SKIP 提示，不崩溃） ──
class consistency_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {
        // 初始化兼容 GPU 管理器（幂等；GPU 不可用时自动回退 CPU 并打警告）
        AI::network::compatible::compatible_gpu_manager::instance().initialize();
        gpu_ready_ = AI::network::compatible::compatible_gpu_manager::instance().is_gpu_available();
        if (!gpu_ready_) {
            print(MES::_war, "[consistency] GPU 不可用，GPU 对拍用例将 SKIP（当前仅骨架/占位用例）");
        }
    }

    bool gpu_ready_ = false;
};

namespace {
using namespace AI::network;

// 数值比较：max abs diff + 均方根误差，返回是否 < tolerance
bool gl_consistency_assert_close(const std::vector<float>& actual,
                                 const std::vector<float>& expected,
                                 float tolerance, const std::string& label) {
    if (actual.size() != expected.size()) {
        print(MES::_err, "[consistency] {} 尺寸不匹配: {} vs {}", label, actual.size(), expected.size());
        return false;
    }
    float max_diff = 0.0f, sum_sq = 0.0f;
    for (size_t i = 0; i < actual.size(); ++i) {
        float d = std::fabs(actual[i] - expected[i]);
        max_diff = std::max(max_diff, d);
        sum_sq += d * d;
    }
    float rmse = std::sqrt(sum_sq / static_cast<float>(actual.size()));
    print(MES::_log, "[consistency] {} max_diff={:.6e} rmse={:.6e} (tol={})", label, max_diff, rmse, tolerance);
    return max_diff < tolerance;
}

// 随机输入生成（固定种子，可复现）
std::vector<float> make_random(size_t n, float scale = 1.0f, uint32_t seed = 42) {
    std::vector<float> v(n);
    uint32_t s = seed;
    for (auto& x : v) {
        s = s * 1664525u + 1013904223u;
        x = scale * (static_cast<float>((s >> 8) & 0xFFFF) / 65535.0f - 0.5f);
    }
    return v;
}
} // namespace

// ── 占位用例：activation backward（当前预期失败 → 后续任务接入 GPU 实现后修复） ──
DEBUG_TEST_F(consistency_fixture, activation_backward_relu6) {
    // 输入含 x>=6 边界值，验证 ReLU6 上界语义
    std::vector<float> x = { -2.0f, -0.5f, 0.0f, 0.5f, 5.9f, 6.0f, 7.0f };
    std::vector<float> g = { 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f };
    // CPU 参考：activate.h 导数 (y>0 && y<6)?1:0
    std::vector<float> expected = { 0.0f, 0.0f, 0.0f, 1.0f, 1.0f, 0.0f, 0.0f };
    // 占位：等 activation backward GPU 实现接入后替换为真实对拍断言
    print(MES::_err, "[consistency] activation_backward_relu6 占位：等待 activation backward GPU 实现接入");
    DEBUG_EXPECT_TRUE(false);
}

// ── 主函数：解析框架参数并运行全部用例 ──
int main(int argc, char** argv) {
    // 统一注册所有可用 RHI 后端（OpenGL / DirectX12）
    int n = rhi::force_register_all();
    print(MES::_inf, "[consistency] 已注册 {} 个 GPU 后端", n);

    auto config = debug::test::init(&argc, argv);
    print(MES::_inf, "=== GL 逐层一致性测试矩阵（骨架） ===");
    return debug::test::run_all_tests(config);
}
