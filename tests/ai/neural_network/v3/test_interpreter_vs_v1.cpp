// test_interpreter_vs_v1.cpp - T2 质量门 1：V3 解释器 vs V1 同图位级对拍
//
// 口径（方案 §6 T2 质量门 1 / C2 位级）：
//   office 配对资产（yolov8n-office-old 的 config + onnx）→
//   V1 臂：InferenceEngine::build_dag + load（生产路径）→ forward_dag 取 raw 输出；
//   V3 臂：lower_network_config → compile（注册表只登记算子、无融合规则 ⇒
//          匹配 office config operator_fusion=false 的 37 节点未融合图）→
//          bind_weights（按算子名从 DAGBuilder 参照实例回填，决策 14）→
//          Interpreter::forward；
//   @96 / @160 / @640 三档同输入逐字节 memcmp（C2 位级口径：断言 memcmp==0
//   并打印 diff 计数，全程无任何容差参数），
//   断言 memcmp==0 且打印 diff 计数。
//
// 权重口径：参照 DAG 与 V1 臂各自从同一 onnx 回填（CheckpointIO 按索引校验
// op_type，两臂顺序同为 DAGBuilder Kahn 序），plan 侧按名字拷贝 ⇒ 顺序解耦。
//
// 资产缺失（res/ 被 .gitignore 忽略）：用例内直接返回不执行断言，
// main 统一返回 77 ⇒ CTest 记 Skipped（asset_skip.h 口径）。

#include "debug/test.hpp"
#include "../asset_skip.h"

#include "AI/neural_network/registry/operator_registry.h"
#include "AI/neural_network/registry/builtin_registry.h"
#include "AI/neural_network/core/tensor.h"
#include "AI/neural_network/config/config_parser.h"
#include "AI/neural_network/inference/inference_engine.h"
#include "AI/neural_network/runtime/dag_builder.h"
#include "AI/neural_network/versioning/checkpoint_io.h"

#include "AI/neural_network/v3/compile/compile.h"
#include "AI/neural_network/v3/compile/exec_plan.h"
#include "AI/neural_network/v3/compile/lower.h"
#include "AI/neural_network/v3/compile/weight_layout.h"
#include "AI/neural_network/v3/ir/ir.h"
#include "AI/neural_network/v3/ir/serialize.h"
#include "AI/neural_network/v3/registry/registry.h"
#include "AI/neural_network/v3/run/interpreter.h"

#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>
#include <vector>

using namespace AI::neural_network;
namespace nn_rt = AI::neural_network::runtime;
namespace v1eng = AI::neural_network::inference;
namespace v3c = AI::neural_network::v3::compile;
namespace v3ns = AI::neural_network::v3;

namespace {

// 仓内 office 配对资产（只读；SOURCE_DIR 由 CMake 提供）
const char* kOfficeDir =
    "examples/yolov8_demo/res/models/yolov8n-office-old";

std::string source_path(const std::string& rel) {
    return std::string(SOURCE_DIR) + "/" + rel;
}

std::string office_cfg_path() {
    return source_path(std::string(kOfficeDir) + "/yolov8n-office-old_config.json");
}
std::string office_onnx_path() {
    return source_path(std::string(kOfficeDir) + "/yolov8n-office-old.onnx");
}

std::vector<std::string> office_asset_paths() {
    return {office_cfg_path(), office_onnx_path()};
}

bool require_office() {
    return test_assets::missing_assets(office_asset_paths()).empty();
}

// UTF-8 路径 → 本机 ANSI 窄形态（同 bench to_native）：/utf-8 全局开关下
// SOURCE_DIR 字面量是 UTF-8，v1 的窄 ifstream（ConfigParser/CheckpointIO）
// 按 ACP 解释 ⇒ 必须先转成 ANSI 字节才能打开
std::string native_path(const std::string& utf8_path) {
    return std::filesystem::path(test_assets::fs_path_utf8(utf8_path)).string();
}

// 宽字符读 config 文本（避开窄 ifstream 的中文路径问题），再走 parse_json
mylib::result<NetworkConfig> parse_office_config() {
    std::ifstream f(test_assets::fs_path_utf8(office_cfg_path()),
                    std::ios::binary);
    if (!f) {
        return mylib::result<NetworkConfig>::failure(
            mylib::error_code::io_error,
            "无法打开配置文件(宽路径): " + office_cfg_path());
    }
    const std::string text((std::istreambuf_iterator<char>(f)),
                           std::istreambuf_iterator<char>());
    return ConfigParser::parse_json(text);
}

// 确定性输入（LCG，同 t9 口径）：1×3×hw×hw
Tensor make_input(int hw, std::uint32_t seed) {
    std::uint32_t s = seed * 2654435761u + 7u;
    const size_t n = 3u * static_cast<size_t>(hw) * static_cast<size_t>(hw);
    std::vector<float> data(n);
    for (size_t i = 0; i < n; ++i) {
        s = s * 1664525u + 1013904223u;
        data[i] = (static_cast<float>((s >> 8) & 0xFFFF) / 65535.0f - 0.5f) * 2.0f;
    }
    const std::vector<size_t> shape = {static_cast<size_t>(1),
                                       static_cast<size_t>(3),
                                       static_cast<size_t>(hw),
                                       static_cast<size_t>(hw)};
    return Tensor(shape, data);
}

}  // namespace

class interpreter_v1_fixture : public debug::test::test_fixture {
protected:
    void set_up() override { ensure_built_in_registered(); }
};

DEBUG_TEST_F(interpreter_v1_fixture, office_v1_vs_v3_interpreter_memcmp) {
    if (!require_office()) return;  // 资产缺失 ⇒ 本用例不执行断言（main 出口 77）

    // ── 配置（宽路径读文本 + parse_json，规避窄 ifstream 中文路径问题） ──
    auto cfg_r = parse_office_config();
    if (!cfg_r.ok()) {
        std::cout << "[office] config 解析失败: path=[" << office_cfg_path()
                  << "] msg=" << cfg_r.message() << std::endl;
    }
    DEBUG_EXPECT_TRUE(cfg_r.ok());
    if (!cfg_r.ok()) return;
    const NetworkConfig cfg = std::move(cfg_r).value();
    std::cout << "[office] operators=" << cfg.operators.size()
              << " connections=" << cfg.connections.size()
              << " operator_fusion=" << (cfg.operator_fusion ? "true" : "false")
              << std::endl;

    // ── V1 臂（生产路径） ──
    v1eng::InferenceEngine v1;
    auto bd = v1.build_dag(cfg);
    if (!bd.ok()) {
        std::cout << "[office] V1 build_dag 失败: " << bd.message()
                  << std::endl;
    }
    DEBUG_EXPECT_TRUE(bd.ok());
    if (!bd.ok()) return;
    auto v1load = v1.load(native_path(office_onnx_path()));
    if (!v1load.ok()) {
        std::cout << "[office] V1 load 失败: " << v1load.message()
                  << std::endl;
    }
    DEBUG_EXPECT_TRUE(v1load.ok());
    if (!v1load.ok()) return;

    // V1 生产推理路径由调用方切推理态（examples/yolov8_demo/run_yolov8.cpp:1570、
    // tests/ai/neural_network/bench_inference_v1v2.cpp:830/838）；V3 infer 计划已在
    // 编译期统一置 eval（compile.cpp 的「infer⇒eval」段），两臂必须同口径（C4）。
    v1.set_training(false);

    // ── 参照 DAG（权重按名回填的来源） ──
    auto dag_r = nn_rt::DAGBuilder::build(cfg);
    DEBUG_ASSERT_TRUE(dag_r.ok());
    if (!dag_r.ok()) {
        std::cout << "[office] 参照 DAG 构建失败: " << dag_r.message()
                  << std::endl;
        return;
    }
    auto ref = std::move(dag_r).value();
    auto load_r = CheckpointIO::load_into(native_path(office_onnx_path()),
                                          ref->operators);
    DEBUG_ASSERT_TRUE(load_r.ok());
    if (!load_r.ok()) {
        std::cout << "[office] 参照权重加载失败: " << load_r.message()
                  << std::endl;
        return;
    }

    // ── V3 臂：lower → compile → bind → 解释器 ──
    v3ns::registry::Registry reg;
    v3c::ensure_builtin_registered(reg);  // 只登记算子、无融合规则（决策 18）
    auto ir_r = v3c::lower_network_config(cfg);
    DEBUG_ASSERT_TRUE(ir_r.ok());
    if (!ir_r.ok()) {
        std::cout << "[office] lowering 失败: " << ir_r.message() << std::endl;
        return;
    }
    const v3ns::Ir& ir = ir_r.value();
    std::cout << "[office] IR nodes=" << ir.nodes.size()
              << " values=" << ir.values.size()
              << " outputs=" << ir.outputs.size()
              << " ir_hash=" << v3ns::ir_hash(ir) << std::endl;
    // 37 节点未融合图（office operator_fusion=false ⇒ 注册表无融合规则时同构）
    DEBUG_EXPECT_EQ(ir.nodes.size(), static_cast<size_t>(37));

    v3c::CompileOptions opts;
    opts.thread_budget = 4;
    auto plan_r = v3c::compile(ir, reg, opts);
    DEBUG_ASSERT_TRUE(plan_r.ok());
    if (!plan_r.ok()) {
        std::cout << "[office] compile 失败: " << plan_r.message() << std::endl;
        return;
    }
    const std::string hash_before = plan_r.value().plan_hash();

    auto bind_r = v3c::bind_weights(plan_r.value(), ref->operator_names,
                                    ref->operators);
    DEBUG_ASSERT_TRUE(bind_r.ok());
    if (!bind_r.ok()) {
        std::cout << "[office] 权重回填失败: " << bind_r.message() << std::endl;
        return;
    }
    std::cout << "[office] plan nodes=" << plan_r.value().nodes.size()
              << " plan_hash=" << hash_before
              << " cache_key=" << plan_r.value().cache_key()
              << " bound=" << bind_r.value().nodes_bound
              << " elems=" << bind_r.value().elements_copied << std::endl;

    v3ns::run::Interpreter interp(plan_r.value());

    // ── 三档同输入位级对拍 ──
    const int tiers[] = {96, 160, 640};
    std::size_t total_fail = 0;
    std::size_t total_elems = 0;
    std::vector<std::vector<Tensor>> v1_runs;   // 供重复性复核
    std::vector<std::vector<Tensor>> v3_runs;
    for (int hw : tiers) {
        const Tensor input = make_input(hw, static_cast<std::uint32_t>(hw));
        auto r1 = v1.forward_dag({input});
        DEBUG_ASSERT_TRUE(r1.ok());
        if (!r1.ok()) {
            std::cout << "[@" << hw << "] V1 forward_dag 失败: "
                      << r1.message() << std::endl;
            return;
        }
        auto r2 = interp.forward({input});
        DEBUG_ASSERT_TRUE(r2.ok());
        if (!r2.ok()) {
            std::cout << "[@" << hw << "] V3 interpreter forward 失败: "
                      << r2.message() << std::endl;
            return;
        }
        const std::vector<Tensor>& a = r1.value();
        const std::vector<Tensor>& b = r2.value();
        DEBUG_EXPECT_EQ(a.size(), b.size());
        std::size_t elems = 0;
        std::size_t fail = 0;
        for (size_t o = 0; o < a.size() && o < b.size(); ++o) {
            if (a[o].size() != b[o].size()) { ++fail; continue; }
            elems += a[o].size();
            if (a[o].size() == 0) continue;
            if (std::memcmp(a[o].data(), b[o].data(),
                            a[o].size() * sizeof(float)) != 0) {
                ++fail;
            }
        }
        total_fail += fail;
        total_elems += elems;
        DEBUG_EXPECT_GT(elems, static_cast<size_t>(0));
        std::cout << "[@" << hw << "] memcmp_fail=" << fail
                  << " elems=" << elems
                  << " outputs=" << a.size() << std::endl;
        v1_runs.push_back(a);
        v3_runs.push_back(b);
    }
    DEBUG_EXPECT_EQ(total_fail, static_cast<size_t>(0));
    std::cout << "[office] TOTAL memcmp_fail=" << total_fail
              << " elems=" << total_elems << std::endl;

    // ── 重复前向确定性（@160 双跑位级一致） ──
    {
        const Tensor input = make_input(160, 160u);
        auto r1 = v1.forward_dag({input});
        auto r2 = interp.forward({input});
        DEBUG_ASSERT_TRUE(r1.ok() && r2.ok());
        if (r1.ok() && r2.ok()) {
            std::size_t fail = 0;
            for (size_t o = 0; o < r1.value().size() && o < r2.value().size();
                 ++o) {
                const Tensor& x = r1.value()[o];
                const Tensor& y = r2.value()[o];
                if (x.size() != y.size() || x.size() == 0) { ++fail; continue; }
                if (std::memcmp(x.data(), y.data(),
                                x.size() * sizeof(float)) != 0) {
                    ++fail;
                }
            }
            DEBUG_EXPECT_EQ(fail, static_cast<size_t>(0));
            // 与该档首跑逐位一致（算子状态不污染输出）
            const std::vector<Tensor>& first = v1_runs[1];
            for (size_t o = 0; o < first.size() && o < r1.value().size(); ++o) {
                const Tensor& x = first[o];
                const Tensor& y = r1.value()[o];
                if (x.size() != y.size() || x.size() == 0) continue;
                DEBUG_EXPECT_EQ(std::memcmp(x.data(), y.data(),
                                            x.size() * sizeof(float)),
                                0);
            }
            const std::vector<Tensor>& first3 = v3_runs[1];
            for (size_t o = 0; o < first3.size() && o < r2.value().size();
                 ++o) {
                const Tensor& x = first3[o];
                const Tensor& y = r2.value()[o];
                if (x.size() != y.size() || x.size() == 0) continue;
                DEBUG_EXPECT_EQ(std::memcmp(x.data(), y.data(),
                                            x.size() * sizeof(float)),
                                0);
            }
        }
        std::cout << "[repeat] @160 双跑位级一致" << std::endl;
    }

    // ── plan 只读：前向后 plan_hash 不变；重编译同 hash（C5/C12） ──
    DEBUG_EXPECT_STREQ(plan_r.value().plan_hash().c_str(),
                       hash_before.c_str());
    auto plan_r2 = v3c::compile(ir, reg, opts);
    DEBUG_ASSERT_TRUE(plan_r2.ok());
    if (plan_r2.ok()) {
        DEBUG_EXPECT_STREQ(plan_r2.value().plan_hash().c_str(),
                           hash_before.c_str());
    }
}

int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    const int rc = debug::test::run_all_tests();
    if (rc != 0) return rc;  // 真实断言失败优先，绝不被资产跳过码掩盖
    return test_assets::missing_assets_exit_code(
        test_assets::missing_assets(office_asset_paths(), /*verbose=*/false));
}
