// test_yolov8_e2e.cpp - YOLOv8 端到端测试
// 验证完整流水线：ConfigParser 解析配置（含 connections）→ DAGBuilder 构建 DAG →
// TensorRouter 路由验证 → DAGTrainer 构建 → InferenceEngine 前向验证
//
// 测试内容：
// 1. ConfigParser 解析 YOLOv8n 配置（含 connections）
// 2. DAGBuilder 构建 DAG 成功
// 3. TensorRouter 正确路由（stage4 输出同时给 stage5 和 neck_concat1）
// 4. DAGTrainer build 成功
// 5. 简单前向验证（不训练，只验证 DAG 可执行）

#include "debug/test.hpp"
#include "AI/neural_network/config/yolov8_presets.h"
#include "AI/neural_network/core/config.h"
// 关键：dag_trainer.h 必须在 dag_builder.h 之前，确保 loss_registry.h 先解析 ::runtime
#include "AI/neural_network/training/dag_trainer.h"
#include "AI/neural_network/runtime/dag_builder.h"
#include "AI/neural_network/runtime/tensor_router.h"
#include "AI/neural_network/runtime/runtime_scheduler.h"
#include "AI/neural_network/inference/inference_engine.h"
#include "AI/neural_network/core/tensor.h"

// 引入所有算子头文件，确保静态注册表初始化
#include "AI/neural_network/operators/conv2d_operator.h"
#include "AI/neural_network/operators/batch_norm_operator.h"
#include "AI/neural_network/operators/silu_operator.h"
#include "AI/neural_network/operators/concat_operator.h"
#include "AI/neural_network/operators/upsample_operator.h"
#include "AI/neural_network/operators/c2f_operator.h"
#include "AI/neural_network/operators/sppf_operator.h"
#include "AI/neural_network/operators/detect_head_operator.h"
#include "AI/neural_network/registry/loss_operators.h"
#include "AI/neural_network/registry/builtin_registry.h"
#include "message/print.hpp"   // 失败分支日志（MES::_err）

#include <string>
#include <vector>

// 命名空间别名，避免 runtime 歧义（top-level runtime vs AI::neural_network::runtime）
namespace nn = AI::neural_network;
namespace nnrt = AI::neural_network::runtime;

// ==============================================================================
// 强制链接器拉入算子翻译单元，确保静态注册表初始化
// ==============================================================================
[[maybe_unused]] static void* force_operator_registration = []() {
    nn::operators::Conv2dOperator c; (void)c;
    nn::operators::BatchNormOperator b; (void)b;
    nn::operators::SiluOperator s; (void)s;
    nn::operators::ConcatOperator cc; (void)cc;
    nn::operators::UpsampleOperator u; (void)u;
    nn::operators::C2fOperator c2f; (void)c2f;
    nn::operators::SPPFOperator sppf_op; (void)sppf_op;
    nn::operators::DetectHeadOperator d; (void)d;
    // 强制链接器拉入 loss_operators 翻译单元（触发 ciou 等损失函数的静态注册）
    nn::operators::CiouLoss ciou; (void)ciou;
    return nullptr;
}();

// ==============================================================================
// 测试夹具
// ==============================================================================
class yolov8_e2e_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {}
    void tear_down() override {}
};

// ==============================================================================
// 测试 1：ConfigParser 解析 YOLOv8n 配置（含 connections）
// ==============================================================================
DEBUG_TEST_F(yolov8_e2e_fixture, parse_config_with_connections) {
    auto result = nn::ConfigParser::parse_json(nn::yolov8::presets::YOLOV8N_JSON);
    DEBUG_EXPECT_TRUE(result.ok());

    auto& config = result.value();
    // 验证 connections 非空
    DEBUG_EXPECT_GT(config.connections.size(), static_cast<size_t>(0));

    // 新架构（3af14c5a 对齐官方 YAML 后）：37 个算子（手数 YOLOV8N_JSON operators 段）
    DEBUG_EXPECT_EQ(config.operators.size(), static_cast<size_t>(37));

    // 新架构 42 条连接（手数 YOLOV8N_JSON connections 段：
    // backbone 链 19 + head 上/下行 10 + conv_6/conv_7 段 12 + detect 入边 3 = 42）
    DEBUG_EXPECT_EQ(config.connections.size(), static_cast<size_t>(42));

    // 验证新架构关键连接存在
    bool found_silu1_to_conv2 = false;   // backbone 第一段 stem → 第二段
    bool found_c2f4_to_sppf = false;     // backbone 末端 C2f → SPPF
    bool found_up1_to_concat1 = false;   // neck 上采样支 → 拼接点
    bool found_c2f3_to_concat1 = false;  // backbone 跨层直连（skip）→ neck 拼接点
    size_t found_detect_inputs = 0;
    for (size_t i = 0; i < config.connections.size(); ++i) {
        const nn::Connection& conn = config.connections[i];
        if (conn.from == "silu_1" && conn.to == "conv_2")
            found_silu1_to_conv2 = true;
        if (conn.from == "c2f_4" && conn.to == "sppf")
            found_c2f4_to_sppf = true;
        if (conn.from == "up_1" && conn.to == "concat_1")
            found_up1_to_concat1 = true;
        if (conn.from == "c2f_3" && conn.to == "concat_1")
            found_c2f3_to_concat1 = true;
        if (conn.to == "detect")
            found_detect_inputs++;
    }
    DEBUG_EXPECT_TRUE(found_silu1_to_conv2);
    DEBUG_EXPECT_TRUE(found_c2f4_to_sppf);
    DEBUG_EXPECT_TRUE(found_up1_to_concat1);
    DEBUG_EXPECT_TRUE(found_c2f3_to_concat1);
    // detect 有 3 个输入：c2f_6(P3), c2f_7(P4), c2f_8(P5)
    DEBUG_EXPECT_EQ(found_detect_inputs, static_cast<size_t>(3));
}

// ==============================================================================
// 测试 2（已移除）：原「所有 5 个规模都能正确解析 connections」依赖
// presets::get_preset 与 SIZES_COUNT——2026-08-30 提交 3af14c5a 重写
// yolov8_presets.h（对齐官方 YAML）时删除了 get_preset/SIZES_COUNT 与
// s/m/l/x 预设，仅保留 YOLOV8N_JSON；connections 解析覆盖由上方
// parse_config_with_connections（断言 ==42 与关键连接）承担。
// 若未来恢复多规模预设，本用例应随 get_preset 一并恢复。
// ==============================================================================

// ==============================================================================
// 测试 3：DAGBuilder 构建 DAG 成功
// ==============================================================================
DEBUG_TEST_F(yolov8_e2e_fixture, build_dag_success) {
    auto config_result = nn::ConfigParser::parse_json(nn::yolov8::presets::YOLOV8N_JSON);
    DEBUG_EXPECT_TRUE(config_result.ok());
    if (!config_result.ok()) {
        print(MES::_err, "配置解析失败: {}", config_result.message());
        return;
    }

    // detect_head.num_classes 预设为 "auto"（设计上由 DAGTrainer 携 DetectDataset 推断，
    // 见 dag_trainer.cpp build），直接 DAGBuilder::build 无数据集可解析 →
    // DetectHeadOperator::setup 拒绝（num_classes 必须 > 0）。此处显式指定为 1
    // （与 test_yolov8_batch_train 同款先例），使 build 可走通。
    for (auto& op : config_result.value().operators) {
        if (op.type == "detect_head") {
            op.params["num_classes"] = 1;
        }
    }

    auto dag_result = nnrt::DAGBuilder::build(config_result.value());
    DEBUG_EXPECT_TRUE(dag_result.ok());
    // 守卫：失败时 value() 抛 bad_optional_access（result.hpp:126），未处理即崩溃
    if (!dag_result.ok()) {
        print(MES::_err, "DAGBuilder::build 失败: {}", dag_result.message());
        return;
    }

    auto& dag = dag_result.value();
    DEBUG_EXPECT_TRUE(dag != nullptr);

    // 原始配置 37 算子；operator_fusion 默认开（config.h），
    // 7 组 conv→bn→silu 三连各折叠掉 2 个原子算子 ⇒ 37 − 7×2 = 23
    DEBUG_EXPECT_EQ(dag->operators.size(), static_cast<size_t>(23));
    DEBUG_EXPECT_EQ(dag->operator_names.size(), static_cast<size_t>(23));

    // 调度器已初始化
    DEBUG_EXPECT_TRUE(dag->scheduler != nullptr);
    DEBUG_EXPECT_TRUE(dag->scheduler->is_initialized());
    DEBUG_EXPECT_EQ(dag->scheduler->node_count(), static_cast<size_t>(23));
}

// ==============================================================================
// 测试 4：拓扑排序正确（stage4 在 stage5 和 neck_concat1 之前）
// ==============================================================================
DEBUG_TEST_F(yolov8_e2e_fixture, topological_sort_correct_order) {
    auto config_result = nn::ConfigParser::parse_json(nn::yolov8::presets::YOLOV8N_JSON);
    DEBUG_EXPECT_TRUE(config_result.ok());

    auto sorted = nnrt::DAGBuilder::topological_sort(
        config_result.value().operators, config_result.value().connections);
    DEBUG_EXPECT_TRUE(sorted.ok());
    if (!sorted.ok()) {
        print(MES::_err, "拓扑排序失败: {}", sorted.message());
        return;
    }

    // 找到关键算子的位置（新架构命名，等价于旧 stage4/stage5/neck_concat1 断言）
    int conv_1_idx = -1, c2f_1_idx = -1, c2f_3_idx = -1;
    int concat_1_idx = -1, concat_3_idx = -1;
    int sppf_idx = -1, detect_idx = -1;
    const std::vector<std::string>& order = sorted.value();
    for (size_t i = 0; i < order.size(); ++i) {
        if (order[i] == "conv_1") conv_1_idx = static_cast<int>(i);
        if (order[i] == "c2f_1") c2f_1_idx = static_cast<int>(i);
        if (order[i] == "c2f_3") c2f_3_idx = static_cast<int>(i);
        if (order[i] == "concat_1") concat_1_idx = static_cast<int>(i);
        if (order[i] == "concat_3") concat_3_idx = static_cast<int>(i);
        if (order[i] == "sppf") sppf_idx = static_cast<int>(i);
        if (order[i] == "detect") detect_idx = static_cast<int>(i);
    }

    // backbone 链：conv_1（stem）必须在 c2f_1 之前
    DEBUG_EXPECT_TRUE(conv_1_idx >= 0);
    DEBUG_EXPECT_TRUE(c2f_1_idx >= 0);
    DEBUG_EXPECT_TRUE(conv_1_idx < c2f_1_idx);

    // 跨层直连（等价旧 stage4→neck_concat1/stage5）：
    // c2f_3 必须在 neck 拼接点 concat_1 与下行 concat_3 之前
    DEBUG_EXPECT_TRUE(c2f_3_idx >= 0);
    DEBUG_EXPECT_TRUE(concat_1_idx >= 0);
    DEBUG_EXPECT_TRUE(concat_3_idx >= 0);
    DEBUG_EXPECT_TRUE(c2f_3_idx < concat_1_idx);
    DEBUG_EXPECT_TRUE(c2f_3_idx < concat_3_idx);

    // sppf 在 detect 之前
    DEBUG_EXPECT_TRUE(sppf_idx >= 0);
    DEBUG_EXPECT_TRUE(detect_idx >= 0);
    DEBUG_EXPECT_TRUE(sppf_idx < detect_idx);

    // detect 必须是最后一个
    DEBUG_EXPECT_EQ(detect_idx, static_cast<int>(order.size() - 1));
}

// ==============================================================================
// 测试 5：TensorRouter 正确路由（stage4 同时输出给 stage5 和 neck_concat1）
// ==============================================================================
DEBUG_TEST_F(yolov8_e2e_fixture, tensor_router_fanout) {
    // 模拟 DAG 执行中的路由：stage4 的输出应可同时被 stage5 和 neck_concat1 读取
    nnrt::TensorRouter router;

    // 创建一个模拟的 stage4 输出 tensor（32 通道，4x4 空间）
    nn::Tensor stage4_output({32, 4, 4});
    router.store("stage4", stage4_output);

    // 验证 stage4 可被读取
    DEBUG_EXPECT_TRUE(router.has("stage4"));
    const nn::Tensor& fetched = router.get("stage4");
    DEBUG_EXPECT_EQ(fetched.dim(0), static_cast<size_t>(32));
    DEBUG_EXPECT_EQ(fetched.dim(1), static_cast<size_t>(4));
    DEBUG_EXPECT_EQ(fetched.dim(2), static_cast<size_t>(4));

    // 模拟 stage5 输出后，neck_concat1 可以同时获取 upsample1 和 stage4 的输出
    nn::Tensor upsample1_output({64, 8, 8});
    nn::Tensor stage5_output_for_detect({128, 2, 2});
    router.store("upsample1", upsample1_output);
    router.store("stage5", stage5_output_for_detect);

    // neck_concat1 需要两个输入：upsample1 和 stage4
    std::vector<std::string> concat_inputs = {"upsample1", "stage4"};
    std::vector<nn::Tensor> multi = router.get_multi(concat_inputs);
    DEBUG_EXPECT_EQ(multi.size(), static_cast<size_t>(2));
    // upsample1: [64, 8, 8]
    DEBUG_EXPECT_EQ(multi[0].dim(0), static_cast<size_t>(64));
    // stage4: [32, 4, 4]
    DEBUG_EXPECT_EQ(multi[1].dim(0), static_cast<size_t>(32));
}

// ==============================================================================
// 测试 6：DAGTrainer build 成功
// ==============================================================================
DEBUG_TEST_F(yolov8_e2e_fixture, dag_trainer_build_success) {
    auto config_result = nn::ConfigParser::parse_json(nn::yolov8::presets::YOLOV8N_JSON);
    DEBUG_EXPECT_TRUE(config_result.ok());

    nn::training::DAGTrainer trainer;
    auto build_result = trainer.build(config_result.value());
    DEBUG_EXPECT_TRUE(build_result.ok());
}

// ==============================================================================
// 测试 7：InferenceEngine DAG 构建验证
// 验证 InferenceEngine 能从 YOLOv8n 配置成功构建 DAG
// ==============================================================================
DEBUG_TEST_F(yolov8_e2e_fixture, inference_engine_build_dag) {
    auto config_result = nn::ConfigParser::parse_json(nn::yolov8::presets::YOLOV8N_JSON);
    DEBUG_EXPECT_TRUE(config_result.ok());
    if (!config_result.ok()) {
        print(MES::_err, "配置解析失败: {}", config_result.message());
        return;
    }

    // 同 build_dag_success：num_classes="auto" 直接 build 无数据集可解析 → 显式指定
    for (auto& op : config_result.value().operators) {
        if (op.type == "detect_head") {
            op.params["num_classes"] = 1;
        }
    }

    nn::inference::InferenceEngine engine;
    auto build_result = engine.build_dag(config_result.value());
    DEBUG_EXPECT_TRUE(build_result.ok());
    if (!build_result.ok()) {
        // 守卫：失败时后续若访问 value() 会抛 bad_optional_access 致崩溃
        print(MES::_err, "InferenceEngine::build_dag 失败: {}", build_result.message());
    }
}

// ==============================================================================
// main 入口
// ==============================================================================
// ── 退出阶段间歇 AV（0xC0000005）取证 ──（2026-10-05 已定位，VEH 保留供未来复现）
// 结论（负载复现 3/3，llvm-symbolizer 符号化 PDB 崩溃帧）：
//   worker_loop → print → LogFileManager::add_log → initialize
//   → archive_all_logs_on_startup → archive_log_by_type → AV
// 即：程序尾部线程池 worker 未先于日志模块停止，主线程静态析构进行中时
// worker 仍调用 print，访问已析构的 LogFileManager 成员 ⇒ 访问越界。
// 属尾部竞态（测试结果已全部输出后才崩，内容无害）；根因在库侧
// （runtime 线程池 / message 日志析构顺序），修复与否待用户裁决。
// 本 VEH 仅在 AV/栈溢出时打印异常码与帧地址（零运行时开销），供后续取证。
#include <windows.h>
#include "debug/stacktrace.hpp"

// VEH 先于 UnhandledExceptionFilter 触发（框架 run_all_tests :205 会重装其
// GlobalExceptionFilter，main 里装的 UEF 会被覆盖，故用向量异常处理器取证）。
// 打印后返回 CONTINUE_SEARCH，不干扰框架自身的兜底处理。
static LONG WINAPI e2e_crash_vh(EXCEPTION_POINTERS* info) {
    const DWORD code = info->ExceptionRecord->ExceptionCode;
    if (code != EXCEPTION_ACCESS_VIOLATION &&
        code != EXCEPTION_STACK_OVERFLOW &&
        code != EXCEPTION_ILLEGAL_INSTRUCTION)
        return EXCEPTION_CONTINUE_SEARCH;
    debug::detail::crash_safe_vprintf("[CRASH] code=0x%08X addr=%p\n", code,
                                      info->ExceptionRecord->ExceptionAddress);
    debug::detail::crash_safe_vprintf("[CRASH] exe_base=%p\n",
                                      (void*)GetModuleHandleA(nullptr));
    void* raw[32];
    USHORT n = CaptureStackBackTrace(1, 32, raw, nullptr);
    debug::detail::crash_safe_vprintf("[CRASH] frames=%u\n", (unsigned)n);
    for (USHORT i = 0; i < n; ++i)
        debug::detail::crash_safe_vprintf("[CRASH]   #%u %p\n", (unsigned)i, raw[i]);
    debug::stack_trace st(/*skip_frames=*/2);
    st.print();
    return EXCEPTION_CONTINUE_SEARCH;
}

int main(int argc, char** argv) {
    AddVectoredExceptionHandler(1, e2e_crash_vh);
    debug::test::init(&argc, argv);
    // 算子/损失注册收敛为显式惰性注册（builtin_registry）；InferenceEngine::build
    // 等路径不自带触发——缺此调用致 DAG build 静默失败（与 test_inference 同款修复）
    AI::neural_network::ensure_built_in_registered();
    return debug::test::run_all_tests();
}
