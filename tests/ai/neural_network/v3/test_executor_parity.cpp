// test_executor_parity.cpp - T4 门 1：解释器 vs 并行执行器位级对拍
//
// 口径（方案 §6 T4 / §9.4，C2 位级、C18 提交即回退）：
//   office 配对资产 → V3 计划（37 节点未融合，budget=4）→ 权重按名回填；
//   - 解释器（T2 参考实现，顺序执行）给出每帧期望输出；
//   - 并行执行器在「在途 1/2/3 帧 × ordered/latest 两策略」下逐帧交付，
//     与解释器输出逐字节 memcmp（打印 diff 计数，无任何容差）；
//   - 另跑一档 use_block_kernels=false（整节点前向路径）证明两条执行路径同值；
//   - 每档断言 inline_waits==0（生产调用方不在池任务内等待）、
//     blocks_dispatched==blocks_completed、交付+丢弃==提交；
//   - stats() 的 plan_hash/rule_set_version/bitmap_version/每节点块数与 plan 对照。
//
// 资产缺失：返回 77（CTest 记 Skipped，asset_skip.h 口径）。

#include "debug/test.hpp"
#include "../asset_skip.h"

#include "AI/neural_network/config/config_parser.h"
#include "AI/neural_network/core/tensor.h"
#include "AI/neural_network/inference/inference_engine.h"
#include "AI/neural_network/registry/builtin_registry.h"
#include "AI/neural_network/runtime/dag_builder.h"
#include "AI/neural_network/versioning/checkpoint_io.h"

#include "AI/neural_network/v3/compile/compile.h"
#include "AI/neural_network/v3/compile/exec_plan.h"
#include "AI/neural_network/v3/compile/lower.h"
#include "AI/neural_network/v3/compile/weight_layout.h"
#include "AI/neural_network/v3/ir/ir.h"
#include "AI/neural_network/v3/run/executor.h"
#include "AI/neural_network/v3/run/interpreter.h"
#include "runtime/thread_pool.hpp"

#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <map>
#include <string>
#include <thread>
#include <vector>

using namespace AI::neural_network;
namespace nn_rt = AI::neural_network::runtime;
namespace v1eng = AI::neural_network::inference;
namespace v3c = AI::neural_network::v3::compile;
namespace v3ns = AI::neural_network::v3;
namespace v3run = AI::neural_network::v3::run;

namespace {

const char* kOfficeDir = "examples/yolov8_demo/res/models/yolov8n-office-old";

std::string source_path(const std::string& rel) {
    return std::string(SOURCE_DIR) + "/" + rel;
}
std::string office_cfg_path() {
    return source_path(std::string(kOfficeDir) + "/yolov8n-office-old_config.json");
}
std::string office_onnx_path() {
    return source_path(std::string(kOfficeDir) + "/yolov8n-office-old.onnx");
}
std::vector<std::string> asset_paths() { return {office_cfg_path(), office_onnx_path()}; }

std::string native_path(const std::string& utf8_path) {
    return std::filesystem::path(test_assets::fs_path_utf8(utf8_path)).string();
}

mylib::result<NetworkConfig> parse_office_config() {
    std::ifstream f(test_assets::fs_path_utf8(office_cfg_path()), std::ios::binary);
    if (!f) {
        return mylib::result<NetworkConfig>::failure(
            mylib::error_code::io_error, "无法打开配置文件(宽路径): " + office_cfg_path());
    }
    const std::string text((std::istreambuf_iterator<char>(f)),
                           std::istreambuf_iterator<char>());
    return ConfigParser::parse_json(text);
}

Tensor make_input(int hw, std::uint32_t seed) {
    std::uint32_t s = seed * 2654435761u + 7u;
    const size_t n = 3u * static_cast<size_t>(hw) * static_cast<size_t>(hw);
    std::vector<float> data(n);
    for (size_t i = 0; i < n; ++i) {
        s = s * 1664525u + 1013904223u;
        data[i] = (static_cast<float>((s >> 8) & 0xFFFF) / 65535.0f - 0.5f) * 2.0f;
    }
    return Tensor({1, 3, static_cast<size_t>(hw), static_cast<size_t>(hw)}, data);
}

// 输出逐字节比较；返回 (diff 张量数, 元素数)；同时记录最大绝对差（诊断用，
// 不参与断言：断言仍是 memcmp==0 的位级口径）
double g_max_abs_diff = 0.0;

void memcmp_outputs(const std::vector<Tensor>& a, const std::vector<Tensor>& b,
                    std::size_t& diff, std::size_t& elems) {
    diff = 0;
    elems = 0;
    g_max_abs_diff = 0.0;
    if (a.size() != b.size()) {
        diff += a.size() + b.size();
        return;
    }
    for (std::size_t o = 0; o < a.size(); ++o) {
        if (a[o].size() != b[o].size()) {
            ++diff;
            continue;
        }
        elems += a[o].size();
        if (a[o].size() == 0) continue;
        if (std::memcmp(a[o].data(), b[o].data(), a[o].size() * sizeof(float)) != 0) {
            ++diff;
            std::size_t shown = 0;
            for (std::size_t i = 0; i < a[o].size(); ++i) {
                const double d = std::fabs(static_cast<double>(a[o].data()[i]) -
                                           static_cast<double>(b[o].data()[i]));
                if (d > g_max_abs_diff) g_max_abs_diff = d;
                if (shown < 3 &&
                    std::memcmp(&a[o].data()[i], &b[o].data()[i], sizeof(float)) != 0) {
                    std::uint32_t ba = 0, bb = 0;
                    std::memcpy(&ba, &a[o].data()[i], sizeof(float));
                    std::memcpy(&bb, &b[o].data()[i], sizeof(float));
                    std::printf("[parity-diff] out[%zu] idx=%zu got=%.9g(0x%08x) "
                                "ref=%.9g(0x%08x)\n",
                                o, i, static_cast<double>(a[o].data()[i]), ba,
                                static_cast<double>(b[o].data()[i]), bb);
                    ++shown;
                }
            }
        }
    }
}

void ensure_pool() {
    auto& pool = ::runtime::get_pool();
    if (pool.is_initialized()) return;
    unsigned hw = std::thread::hardware_concurrency();
    if (hw == 0) hw = 4;
    unsigned n = (hw >= 8) ? (hw / 2) : hw;  // 物理核优先（本机 32 逻辑核 → 16）
    pool.init(n, /*allow_expand=*/true, static_cast<size_t>(n) * 2);
}

}  // namespace

class executor_parity_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {
        ensure_built_in_registered();
        ensure_pool();
    }
};

DEBUG_TEST_F(executor_parity_fixture, interpreter_vs_executor_memcmp) {
    if (!test_assets::missing_assets(asset_paths(), false).empty()) return;

    auto cfg_r = parse_office_config();
    DEBUG_ASSERT_TRUE(cfg_r.ok());
    if (!cfg_r.ok()) {
        std::cout << "[office] config 解析失败: " << cfg_r.message() << std::endl;
        return;
    }
    const NetworkConfig cfg = std::move(cfg_r).value();

    // 参照 DAG + 权重（按名回填的来源；与 T2 位级对拍同口径）
    auto dag_r = nn_rt::DAGBuilder::build(cfg);
    DEBUG_ASSERT_TRUE(dag_r.ok());
    if (!dag_r.ok()) return;
    auto ref = std::move(dag_r).value();
    auto load_r = CheckpointIO::load_into(native_path(office_onnx_path()), ref->operators);
    DEBUG_ASSERT_TRUE(load_r.ok());
    if (!load_r.ok()) return;

    // V3 计划：37 节点未融合 + budget=4 + 按名回填
    v3ns::registry::Registry reg;
    v3c::ensure_builtin_registered(reg);
    auto ir_r = v3c::lower_network_config(cfg);
    DEBUG_ASSERT_TRUE(ir_r.ok());
    if (!ir_r.ok()) return;
    v3c::CompileOptions opts;
    opts.thread_budget = 4;
    auto plan_r = v3c::compile(ir_r.value(), reg, opts);
    DEBUG_ASSERT_TRUE(plan_r.ok());
    if (!plan_r.ok()) {
        std::cout << "[office] compile 失败: " << plan_r.message() << std::endl;
        return;
    }
    auto bind_r = v3c::bind_weights(plan_r.value(), ref->operator_names, ref->operators);
    DEBUG_ASSERT_TRUE(bind_r.ok());
    if (!bind_r.ok()) {
        std::cout << "[office] 权重回填失败: " << bind_r.message() << std::endl;
        return;
    }
    v3ns::ExecPlan& plan = plan_r.value();
    std::cout << "[plan] nodes=" << plan.nodes.size() << " hash=" << plan.plan_hash()
              << " bitmap=" << plan.bitmap_version << " budget=" << plan.bitmap.thread_budget
              << " bound_elems=" << bind_r.value().elements_copied << std::endl;

    // 位图块数分布（执行期直接消费，不在执行期计算宽度）
    int multi_block_nodes = 0;
    for (const auto& s : plan.schedule) {
        if (s.blocks > 1) ++multi_block_nodes;
    }
    std::cout << "[plan] multi_block_nodes=" << multi_block_nodes
              << " conv_nodes=" << [&] {
                     int n = 0;
                     for (const auto& pn : plan.nodes) {
                         if (pn.op_key == "conv2d") ++n;
                     }
                     return n;
                 }()
              << std::endl;

    // 解释器给期望输出（固定种子 4 帧）
    constexpr int kHw = 96;
    constexpr std::size_t kFrames = 4;
    std::vector<Tensor> inputs;
    inputs.reserve(kFrames);
    for (std::size_t i = 0; i < kFrames; ++i) {
        inputs.push_back(make_input(kHw, static_cast<std::uint32_t>(i + 1)));
    }
    v3run::Interpreter interp(plan);
    std::vector<std::vector<Tensor>> expected;
    expected.reserve(kFrames);
    for (const auto& in : inputs) {
        auto r = interp.forward({in});
        DEBUG_ASSERT_TRUE(r.ok());
        if (!r.ok()) {
            std::cout << "[interp] forward 失败: " << r.message() << std::endl;
            return;
        }
        expected.push_back(std::move(r).value());
    }

    struct Cfg {
        const char* name;
        int inflight;
        v3run::DeliveryPolicy policy;
        bool kernels;
        v3run::InlinePolicy inline_policy = v3run::InlinePolicy::auto_single_frame;
    };
    const Cfg cfgs[] = {
        {"ordered_i1", 1, v3run::DeliveryPolicy::ordered, true},
        {"ordered_i2", 2, v3run::DeliveryPolicy::ordered, true},
        {"ordered_i3", 3, v3run::DeliveryPolicy::ordered, true},
        {"latest_i1", 1, v3run::DeliveryPolicy::latest, true},
        {"latest_i2", 2, v3run::DeliveryPolicy::latest, true},
        {"latest_i3", 3, v3run::DeliveryPolicy::latest, true},
        {"ordered_i2_whole_node", 2, v3run::DeliveryPolicy::ordered, false},
        // 用户 2026-11-15 裁定：驱动线程内联执行单块复合节点（复用 AI 层 intraop）。
        // 对照档：在途 1 但强制不内联（节点走池任务）⇒ 与内联档位级一致证明
        // 「内联只改何时/在哪算，不改数值」；always 档强制内联（含多块节点不内联）。
        {"ordered_i1_pool_only", 1, v3run::DeliveryPolicy::ordered, true,
         v3run::InlinePolicy::never},
        {"ordered_i3_inline_always", 3, v3run::DeliveryPolicy::ordered, true,
         v3run::InlinePolicy::always},
    };

    std::size_t total_diff = 0;
    std::size_t total_elems = 0;
    for (const Cfg& c : cfgs) {
        v3run::SessionOptions so;
        so.max_inflight = c.inflight;
        so.policy = c.policy;
        so.use_block_kernels = c.kernels;
        so.inline_policy = c.inline_policy;
        v3run::Session session(plan, so);
        DEBUG_ASSERT_TRUE(session.valid());
        if (!session.valid()) {
            std::cout << "[session] 无效: " << session.error() << std::endl;
            return;
        }
        std::map<std::uint64_t, std::size_t> seq_to_frame;
        std::size_t next = 0;
        std::size_t delivered = 0;
        std::size_t diff = 0;
        std::size_t elems = 0;
        bool failed = false;
        while (next < kFrames || session.inflight() > 0) {
            while (next < kFrames &&
                   static_cast<int>(session.inflight()) < c.inflight) {
                auto s = session.submit({inputs[next]});
                DEBUG_ASSERT_TRUE(s.ok());
                if (!s.ok()) {
                    std::cout << "[" << c.name << "] submit 失败: " << s.message()
                              << std::endl;
                    failed = true;
                    break;
                }
                seq_to_frame[s.value()] = next;
                ++next;
            }
            if (failed) break;
            auto d = session.wait_take(std::chrono::milliseconds(60000));
            if (!d.has_value()) break;
            ++delivered;
            auto fit = seq_to_frame.find(d->seq);
            DEBUG_ASSERT_TRUE(fit != seq_to_frame.end());
            if (!d->ok) {
                std::cout << "[" << c.name << "] 帧失败 seq=" << d->seq
                          << " err=" << d->error << std::endl;
                failed = true;
                break;
            }
            if (fit == seq_to_frame.end()) {
                failed = true;
                break;
            }
            std::size_t d1 = 0, e1 = 0;
            memcmp_outputs(d->outputs, expected[fit->second], d1, e1);
            diff += d1;
            elems += e1;
        }
        const v3run::SessionStats st = session.stats();
        DEBUG_EXPECT_FALSE(failed);
        DEBUG_EXPECT_EQ(diff, static_cast<std::size_t>(0));
        DEBUG_EXPECT_GT(elems, static_cast<std::size_t>(0));
        DEBUG_EXPECT_EQ(st.inline_waits, static_cast<std::uint64_t>(0));
        DEBUG_EXPECT_EQ(st.blocks_dispatched, st.blocks_completed);
        DEBUG_EXPECT_EQ(st.frames_submitted, static_cast<std::uint64_t>(kFrames));
        DEBUG_EXPECT_EQ(st.frames_delivered + st.frames_dropped,
                        static_cast<std::uint64_t>(kFrames));
        // stats 与 plan 对照
        DEBUG_EXPECT_STREQ(st.plan_hash.c_str(), plan.plan_hash().c_str());
        DEBUG_EXPECT_STREQ(st.rule_set_version.c_str(), plan.rule_set_version.c_str());
        DEBUG_EXPECT_STREQ(st.bitmap_version.c_str(), plan.bitmap_version.c_str());
        DEBUG_EXPECT_EQ(st.node_blocks.size(), plan.schedule.size());
        DEBUG_EXPECT_STREQ(st.delivery_policy.c_str(),
                           v3run::delivery_policy_name(c.policy));
        DEBUG_EXPECT_EQ(st.frames_failed, static_cast<std::uint64_t>(0));
        std::cout << "[" << c.name << "] inflight=" << c.inflight
                  << " kernels=" << (c.kernels ? 1 : 0) << " delivered=" << delivered
                  << " dropped=" << st.frames_dropped << " diff=" << diff
                  << " elems=" << elems << " max_abs=" << g_max_abs_diff
                  << " blocks=" << st.blocks_dispatched << "/"
                  << st.blocks_completed << " inline_waits=" << st.inline_waits
                  << " inline_policy=" << st.inline_policy
                  << " nodes_inlined=" << st.nodes_inlined << std::endl;
        total_diff += diff;
        total_elems += elems;
    }
    std::cout << "[TOTAL] diff=" << total_diff << " elems=" << total_elems << std::endl;
    DEBUG_EXPECT_EQ(total_diff, static_cast<std::size_t>(0));

    // 重复运行位级一致（同输入同帧两次；执行期无跨帧缓冲踩踏）
    {
        v3run::SessionOptions so;
        so.max_inflight = 2;
        so.policy = v3run::DeliveryPolicy::ordered;
        v3run::Session session(plan, so);
        auto first = session.run_frame({inputs[0]});
        auto second = session.run_frame({inputs[0]});
        DEBUG_ASSERT_TRUE(first.ok() && second.ok());
        if (first.ok() && second.ok()) {
            std::size_t d1 = 0, e1 = 0;
            memcmp_outputs(first.value(), second.value(), d1, e1);
            DEBUG_EXPECT_EQ(d1, static_cast<std::size_t>(0));
            DEBUG_EXPECT_GT(e1, static_cast<std::size_t>(0));
            std::cout << "[repeat] diff=" << d1 << " elems=" << e1 << std::endl;
            std::size_t d2 = 0, e2 = 0;
            memcmp_outputs(first.value(), expected[0], d2, e2);
            DEBUG_EXPECT_EQ(d2, static_cast<std::size_t>(0));
        }
    }
}

int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    const int rc = debug::test::run_all_tests();
    if (rc != 0) return rc;
    return test_assets::missing_assets_exit_code(
        test_assets::missing_assets(asset_paths(), /*verbose=*/false));
}
