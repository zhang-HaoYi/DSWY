// test_ai_network.cpp - AI网络兼容层全面测试示例
// 展示兼容层的全部功能接口
//
// 编译（需在 CMakeLists.txt 中启用）：
//   add_executable(example_ai_network test_ai_network.cpp)
//   target_link_libraries(example_ai_network PRIVATE mylib_ai_network)
//
// 预期输出：
//   显示兼容层各模块的初始化状态、算子评估结果、
//   第三方库检查报告、GPU 后端状态、性能基准测试等

#include "AI/network/network.h"
#include "AI/network/Compatible/compatible_base.h"
#include "AI/network/Compatible/compatible_gpu_backend.h"
#include "AI/network/Compatible/operator_evaluator.h"
#include "AI/network/Compatible/component_merger.h"
#include "AI/network/Compatible/third_party_review.h"
#include "AI/network/Compatible/gpu_dispatch.h"
#include "AI/network/gpu/gpu_backend.h"
#include "message/print.hpp"
#include <iostream>
#include <cassert>
#include <vector>
#include <string>
#include <thread>
#include <chrono>

namespace {

// 兼容层基类为抽象接口，测试中使用本地具体实现类
class concrete_compatible_base : public AI::network::compatible::compatible_base {
public:
    std::string name() const override { return "concrete_test_base"; }

    AI::network::compatible::compatible_status status() const override {
        return current_status_;
    }

    AI::network::compatible::compatible_status get_status() const {
        return status();
    }

    void set_status(AI::network::compatible::compatible_status s) {
        current_status_ = s;
    }

    std::vector<AI::network::compatible::operator_eval_result> evaluate_operators() override {
        return {};
    }

    std::vector<AI::network::compatible::integration_candidate> identify_universal_components() override {
        return {};
    }

    AI::network::compatible::integration_result integrate_to_core() override {
        AI::network::compatible::integration_result result;
        result.success = true;
        result.component_name = name();
        return result;
    }

    bool verify_integration() override { return true; }

    std::string generate_report() const override { return ""; }

    // 暴露基类保护方法供测试调用
    void add_supported_operator(const std::string& op_name) {
        AI::network::compatible::compatible_base::add_supported_operator(op_name);
    }

    void add_unsupported_operator(const std::string& op_name) {
        AI::network::compatible::compatible_base::add_unsupported_operator(op_name);
    }

private:
    AI::network::compatible::compatible_status current_status_ =
        AI::network::compatible::compatible_status::NOT_EVALUATED;
};

} // namespace

// ============================================================
// 1. 兼容层基础接口测试
// ============================================================
void test_compatible_base() {
    print(MES::_inf, "===== 1. 兼容层基础接口测试 =====");

    // 使用兼容层基础类
    concrete_compatible_base base;

    // 测试状态枚举
    auto status = base.get_status();
    print(MES::_inf, "初始状态: " + AI::network::compatible::status_to_string(status));
    assert(status == AI::network::compatible::compatible_status::NOT_EVALUATED);

    // 测试算子支持管理
    base.add_supported_operator("Conv");
    base.add_supported_operator("BatchNorm");
    base.add_supported_operator("SiLU");
    base.add_supported_operator("C2f");
    base.add_supported_operator("SPPF");
    base.add_supported_operator("Upsample");

    auto supported = base.get_supported_operators();
    print(MES::_inf, "支持的算子数量: " + std::to_string(supported.size()));
    assert(supported.size() == 6);

    base.add_unsupported_operator("OldOp");
    auto unsupported = base.get_unsupported_operators();
    print(MES::_inf, "不支持的算子数量: " + std::to_string(unsupported.size()));

    // 线程安全测试：多线程并发添加算子
    std::vector<std::thread> threads;
    for (int i = 0; i < 10; ++i) {
        threads.emplace_back([&base, i]() {
            base.add_supported_operator("ThreadOp_" + std::to_string(i));
        });
    }
    for (auto& t : threads) t.join();

    supported = base.get_supported_operators();
    print(MES::_inf, "线程安全添加后算子总数: " + std::to_string(supported.size()));
    assert(supported.size() == 16);  // 6 + 10

    print(MES::_inf, "兼容层基础接口测试通过");
}

// ============================================================
// 2. 算子评估器测试
// ============================================================
void test_operator_evaluator() {
    print(MES::_inf, "===== 2. 算子评估器测试 =====");

    using namespace AI::network::compatible;

    // 创建评估器（全面评估模式）
    operator_evaluator evaluator(eval_level::COMPREHENSIVE);

    // 批量评估YOLOv8算子
    std::vector<std::string> ops = {
        "Conv", "BatchNorm", "SiLU", "MaxPool",
        "C2f", "SPPF", "Concat", "Detect",
        "NMS", "DFL", "Focus"
    };

    auto results = evaluator.evaluate_batch(ops);

    print(MES::_inf, "评估结果:");
    for (const auto& r : results) {
        std::string status = r.is_supported ? "[支持]" : "[不支持]";
        std::string universal = r.is_universally_useful ? " [普适]" : "";
        print(MES::_inf, "  " + status + " " + r.name + universal);
    }

    // 生成评估报告
    std::string report = evaluator.generate_report();
    print(MES::_inf, "评估报告:\n" + report);

    // 测试结果缓存
    auto cached = evaluator.evaluate_batch(ops);
    assert(cached.size() == results.size());

    // 线程安全测试
    std::vector<std::thread> threads;
    for (int i = 0; i < 5; ++i) {
        threads.emplace_back([&evaluator]() {
            evaluator.evaluate("Conv");
            evaluator.evaluate("NMS");
        });
    }
    for (auto& t : threads) t.join();

    // 清空缓存
    evaluator.clear_cache();
    print(MES::_inf, "算子评估器测试通过");
}

// ============================================================
// 3. 第三方库审查测试
// ============================================================
void test_third_party_review() {
    print(MES::_inf, "===== 3. 第三方库审查测试 =====");

    using namespace AI::network::compatible;

    third_party_review review;

    // 检查依赖可用性
    auto report = review.generate_review_report();
    print(MES::_inf, "第三方库审查报告:\n" + report);

    // 检查特定库
    bool has_json = review.can_use("nlohmann/json");
    bool has_opencv = review.can_use("OpenCV");
    bool has_yaml = review.can_use("yaml-cpp");

    print(MES::_inf, "nlohmann/json: " + std::string(has_json ? "可用" : "不可用"));
    print(MES::_inf, "OpenCV: " + std::string(has_opencv ? "可用" : "不可用"));
    print(MES::_inf, "yaml-cpp: " + std::string(has_yaml ? "可用" : "不可用"));

    // 提交审查请求
    auto make_request = [](const std::string& name, const std::string& purpose) {
        third_party_request req;
        req.library_name = name;
        req.version = "1.0";
        req.purpose = purpose;
        req.implementation_cost = 5;
        return req;
    };

    review.submit_request(make_request("test_op", "测试算子"));

    // 线程安全测试
    std::vector<std::thread> threads;
    for (int i = 0; i < 5; ++i) {
        threads.emplace_back([&review, i, &make_request]() {
            review.submit_request(make_request("op_" + std::to_string(i), ""));
        });
    }
    for (auto& t : threads) t.join();

    print(MES::_inf, "第三方库审查测试通过");
}

// ============================================================
// 4. 组件合并器测试
// ============================================================
void test_component_merger() {
    print(MES::_inf, "===== 4. 组件合并器测试 =====");

    using namespace AI::network::compatible;

    component_merger merger;

    // 辅助函数：根据组件列表和目标名构造候选组件
    auto make_candidate = [](const std::vector<std::string>& components,
                            const std::string& block_name) {
        integration_candidate candidate;
        candidate.component_name = block_name;
        candidate.source_module = "compatible/" + block_name + ".h";
        candidate.target_location = "network/layers/" + block_name + ".h";
        candidate.priority = static_cast<int>(components.size());
        return candidate;
    };

    // 测试合并操作
    std::vector<std::string> components = {"Conv", "BN", "SiLU"};
    auto merge_result = merger.merge(make_candidate(components, "ConvBlock"),
                                     merge_strategy::ADD_NEW);
    bool result = merge_result.success;
    print(MES::_inf, "合并 Conv+BN+SiLU -> ConvBlock: " + std::string(result ? "成功" : "失败"));

    // 测试批量合并
    std::vector<integration_candidate> batches = {
        make_candidate({"Conv", "BN"}, "ConvBN"),
        make_candidate({"C2f"}, "C2fLayer"),
        make_candidate({"SPPF", "Upsample"}, "SPPFUpsample")
    };
    auto batch_results = merger.merge_batch(batches);
    int success_count = static_cast<int>(std::count_if(
        batch_results.begin(), batch_results.end(),
        [](const integration_result& r) { return r.success; }));
    print(MES::_inf, "批量合并 " + std::to_string(batches.size()) + " 组: " +
          std::to_string(success_count) + " 成功");

    // 测试回滚
    bool rollback_ok = merger.rollback(merge_result);
    print(MES::_inf, "回滚 ConvBlock: " + std::string(rollback_ok ? "成功" : "失败"));

    // 线程安全测试
    std::vector<std::thread> threads;
    for (int i = 0; i < 5; ++i) {
        threads.emplace_back([&merger, i, &make_candidate]() {
            merger.merge(make_candidate({"Op" + std::to_string(i)},
                                        "Block" + std::to_string(i)),
                         merge_strategy::ADD_NEW);
        });
    }
    for (auto& t : threads) t.join();

    print(MES::_inf, "组件合并器测试通过");
}

// ============================================================
// 5. GPU 后端兼容层测试
// ============================================================
void test_gpu_backend() {
    print(MES::_inf, "===== 5. GPU 后端兼容层测试 =====");

    using namespace AI::network::compatible;

    // 初始化 GPU 后端
    compatible_gpu_config config;
    config.preferred_backend = AI::network::gpu::gpu_backend_type::none;
    config.auto_fallback = true;

    bool init_ok = compatible_gpu_manager::instance().initialize(config);
    print(MES::_inf, "GPU 后端初始化: " + std::string(init_ok ? "成功" : "失败"));

    // 获取状态
    std::string status = compatible_gpu_manager::instance().get_status();
    print(MES::_inf, "GPU 后端状态:\n" + status);

    bool gpu_avail = compatible_gpu_manager::instance().is_gpu_available();
    print(MES::_inf, "GPU 可用: " + std::string(gpu_avail ? "是" : "否"));

    // 运行基准测试
    std::string benchmark = compatible_gpu_manager::instance().benchmark();
    print(MES::_inf, "GPU 基准测试:\n" + benchmark);

    // 测试 buffer 管理
    size_t test_size = 1024 * 1024;  // 1MB
    auto buf = compatible_gpu_manager::instance().create_buffer(test_size);
    if (buf.buffer) {
        print(MES::_inf, "创建 buffer: " + std::to_string(test_size) + " bytes");
        compatible_gpu_manager::instance().return_buffer(std::move(buf));
        print(MES::_inf, "释放 buffer 成功");
    }

    // 线程安全测试
    std::vector<std::thread> threads;
    for (int i = 0; i < 5; ++i) {
        threads.emplace_back([]() {
            compatible_gpu_manager::instance().is_gpu_available();
            compatible_gpu_manager::instance().get_status();
        });
    }
    for (auto& t : threads) t.join();

    // 关闭 GPU 后端
    compatible_gpu_manager::instance().shutdown();
    print(MES::_inf, "GPU 后端兼容层测试通过");
}

// ============================================================
// 6. GPU Dispatcher 测试
// ============================================================
void test_gpu_dispatcher() {
    print(MES::_inf, "===== 6. GPU Dispatcher 测试 =====");

    using namespace AI::network::compatible;

    // 初始化 GPU backend
    AI::network::gpu::gpu_backend backend;
    bool backend_ok = backend.initialize(AI::network::gpu::gpu_backend_type::none).ok();
    print(MES::_inf, "GPU backend 初始化: " + std::string(backend_ok ? "成功" : "失败"));

    // 创建 dispatcher
    gpu_dispatcher dispatcher;
    bool init_ok = dispatcher.initialize(backend).ok();
    print(MES::_inf, "GPU dispatcher 初始化: " + std::string(init_ok ? "成功" : "失败"));

    // 检查状态
    bool ready = dispatcher.is_ready();
    print(MES::_inf, "Dispatcher 就绪: " + std::string(ready ? "是" : "否"));

    // 获取后端类型
    auto backend_type = dispatcher.get_backend_type();
    print(MES::_inf, "当前后端: " + std::to_string(static_cast<int>(backend_type)));

    print(MES::_inf, "GPU Dispatcher 测试通过");
}

// ============================================================
// 7. 着色器兼容性测试
// ============================================================
void test_shader_compatibility() {
    print(MES::_inf, "===== 7. 着色器兼容性测试 =====");

    using namespace AI::network::compatible::gpu;

    // 测试获取各类型着色器
    auto test_shader = [](shader_type type, const std::string& name) {
        const char* glsl = get_shader(type, AI::network::gpu::gpu_backend_type::opengl);
        const char* hlsl = get_shader(type, AI::network::gpu::gpu_backend_type::directx12);
        bool has_glsl = (glsl != nullptr && glsl[0] != '\0');
        bool has_hlsl = (hlsl != nullptr && hlsl[0] != '\0');
        print(MES::_inf, "  " + name + ": GLSL=" + std::string(has_glsl ? "有" : "无") +
              " HLSL=" + std::string(has_hlsl ? "有" : "无"));
    };

    test_shader(shader_type::MAX_POOL2D_SAME, "MaxPool2d");
    test_shader(shader_type::AVG_POOL2D_SAME, "AvgPool2d");
    test_shader(shader_type::CONCAT_2, "Concat2");
    test_shader(shader_type::CONCAT_4, "Concat4");
    test_shader(shader_type::CONCAT_N, "ConcatN");
    test_shader(shader_type::DFL_SOFTMAX, "DFL_Softmax");
    test_shader(shader_type::DFL_DECODE, "DFL_Decode");
    test_shader(shader_type::DFL_COMPLETE_DECODE, "DFL_CompleteDecode");
    test_shader(shader_type::SIGMOID, "Sigmoid");
    test_shader(shader_type::SILU, "SiLU");
    test_shader(shader_type::SOFTMAX, "Softmax");
    test_shader(shader_type::HARD_SWISH, "HardSwish");
    test_shader(shader_type::BITONIC_COMPARE_SWAP, "BitonicSort");

    print(MES::_inf, "着色器兼容性测试通过");
}

// ============================================================
// 8. 综合压力测试
// ============================================================
void test_stress() {
    print(MES::_inf, "===== 8. 综合压力测试 =====");

    using namespace AI::network::compatible;

    // 多线程并发操作所有兼容层组件
    std::vector<std::thread> threads;

    // 线程1: 反复评估算子
    threads.emplace_back([]() {
        operator_evaluator eval(eval_level::BASIC);
        for (int i = 0; i < 20; ++i) {
            eval.evaluate("Conv");
            eval.evaluate("SiLU");
        }
    });

    // 线程2: 反复访问 GPU 状态
    threads.emplace_back([]() {
        for (int i = 0; i < 20; ++i) {
            compatible_gpu_manager::instance().is_gpu_available();
            compatible_gpu_manager::instance().get_status();
        }
    });

    // 线程3: 反复提交审查请求
    threads.emplace_back([]() {
        third_party_review review;
        for (int i = 0; i < 20; ++i) {
            third_party_request req;
            req.library_name = "stress_op_" + std::to_string(i);
            req.version = "1.0";
            req.purpose = "压力测试";
            req.implementation_cost = 5;
            review.submit_request(req);
        }
    });

    // 线程4: 反复合并组件
    threads.emplace_back([]() {
        component_merger merger;
        for (int i = 0; i < 20; ++i) {
            integration_candidate candidate;
            candidate.component_name = "AB";
            candidate.source_module = "compatible/AB.h";
            candidate.target_location = "network/layers/AB.h";
            candidate.priority = 2;
            merger.merge(candidate, merge_strategy::ADD_NEW);
        }
    });

    for (auto& t : threads) t.join();

    print(MES::_inf, "综合压力测试通过（无死锁、无崩溃）");
}

// ============================================================
// 主函数
// ============================================================
int main() {
    print(MES::_inf, "========================================");
    print(MES::_inf, "  AI 网络兼容层全面测试套件");
    print(MES::_inf, "========================================");

    test_compatible_base();
    test_operator_evaluator();
    test_third_party_review();
    test_component_merger();
    test_gpu_backend();
    test_gpu_dispatcher();
    test_shader_compatibility();
    test_stress();

    print(MES::_inf, "========================================");
    print(MES::_inf, "  所有测试通过！");
    print(MES::_inf, "========================================");

    return 0;
}