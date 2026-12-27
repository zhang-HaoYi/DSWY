// test_v3_profile_layer.cpp - T2 硬门：profile on/off 同输入输出逐字节相等 + schema 自洽
//
// 方案：docs/compose/plans/2026-11-21-v3-executor-perf-profiling.md §6 T2 质量门。
//
// 本用例在**两种编译态都能编译并通过**（开关是编译期宏 MYLIB_V3_PROFILE，
// 定义点已迁至中立头 include/debug/debug_config.hpp，缺省 `_DEBUG ? 1 : 0` ——
// Debug 构型缺省开、Release 构型缺省关；文件内 `#if MYLIB_V3_PROFILE` 两态分支
// 兜底，两种缺省构型下本用例都能编译并通过）：
//   · MYLIB_V3_PROFILE == 0（Release 构型缺省）：验证关闭态执行器语义不变——同输入两帧
//     memcmp==0、节点/块计数自洽；并打印 OFF 态的输出指纹（供跨构建比对）。
//   · MYLIB_V3_PROFILE == 1：除上述外，还验证
//       ① 逐算子行数 == plan 节点数，且每行 node/op_key/backend 与 plan 一致；
//       ② 并发度字段能区分「零并发/单并发」与「块内核真并发」——
//          conv 块内核节点实测 peak_concurrency>1，内联节点恒 ==1；
//       ③ CSV 与 JSON 同名字段数值逐字符一致（交叉校验）；
//       ④ 打开调试层与不打开（无 layer 实例 = 采样全部 no-op）两态输出 memcmp==0
//          —— 即「插桩对数值零影响」的硬门。
//
// 跨构建的 on/off 位级比对由输出指纹给出：同一份代码在 MYLIB_V3_PROFILE=0 与 =1
// 两次构建下运行本用例，`[v3-profile][gate] outputs fnv1a64=...` 必须相同。

#include "debug/test.hpp"

#include "AI/neural_network/basic/parameter.h"
#include "AI/neural_network/core/operator.h"
#include "AI/neural_network/core/tensor.h"
#include "AI/neural_network/operators/conv2d_operator.h"
#include "AI/neural_network/v3/compile/exec_plan.h"
#include "AI/neural_network/v3/ir/ir.h"
#include "AI/neural_network/v3/run/executor.h"
#include "AI/neural_network/v3/run/profile_layer.h"
#include "AI/neural_network/v3/run/profile_switch.h"
#include "runtime/thread_pool.hpp"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <memory>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#if MYLIB_V3_PROFILE
#  include <nlohmann/json.hpp>
#endif

using namespace AI::neural_network;
namespace v3ns = AI::neural_network::v3;
namespace v3run = AI::neural_network::v3::run;
namespace v3prof = AI::neural_network::v3::profile;

namespace {

// ── 无状态缩放算子（内联节点用；单块、无块内核 ⇒ 走驱动线程内联路径）────────
class ScaleOp : public OperatorBase {
public:
    explicit ScaleOp(float s) : scale_(s) {}
    mylib::result<Tensor> forward(const Tensor& input) override {
        std::vector<float> v(input.size());
        for (std::size_t i = 0; i < v.size(); ++i) v[i] = input.data()[i] * scale_;
        return mylib::result<Tensor>::success(Tensor(input.shape(), v));
    }
    mylib::result<Tensor> backward(const Tensor&) override {
        return mylib::result<Tensor>::failure(mylib::error_code::unavailable,
                                              "ScaleOp 不支持反向");
    }
    const std::vector<Parameter*>& parameters() override { return params_; }
    std::string type() const override { return "t2_profile_scale_op"; }
    mylib::result<void> init_params(std::mt19937&) override {
        return mylib::result<void>::success();
    }
    mylib::result<std::string> serialize() const override {
        return mylib::result<std::string>::success(std::string());
    }
    mylib::result<void> deserialize(const std::string&) override {
        return mylib::result<void>::success();
    }

private:
    float scale_ = 1.0f;
    std::vector<Parameter*> params_;
};

constexpr int kInCh = 16;
constexpr int kOutCh = 32;
constexpr int kKernel = 3;
constexpr int kHW = 96;
constexpr int kConvBlocks = 8;  // 块内核节点块数（>1 ⇒ 池内应有真并发）

Tensor make_input(std::uint32_t seed) {
    std::uint32_t s = seed * 2654435761u + 11u;
    const std::size_t n =
        static_cast<std::size_t>(kInCh) * kHW * kHW;
    std::vector<float> data(n);
    for (std::size_t i = 0; i < n; ++i) {
        s = s * 1664525u + 1013904223u;
        data[i] = (static_cast<float>((s >> 8) & 0xFFFF) / 65535.0f - 0.5f) * 2.0f;
    }
    return Tensor({1, static_cast<std::size_t>(kInCh),
                   static_cast<std::size_t>(kHW), static_cast<std::size_t>(kHW)},
                  data);
}

// 计划：input --conv2d(块内核, kConvBlocks 块)--> v0 --scale(单块, 内联)--> v1
// max_inflight == 1 ⇒ 单块无块内核节点由驱动线程内联执行（peak_concurrency 恒 1），
// conv 块内核节点走池任务（peak_concurrency 应 > 1）。
v3ns::ExecPlan make_profile_plan() {
    v3ns::ExecPlan plan;
    plan.schema_version = 1;
    plan.ir_hash = "t2-profile-ir";
    plan.rule_set_version = "t2-profile-rules";
    plan.variant = v3ns::PlanVariant::infer;
    plan.input_values = {"input"};

    const int hout = (kHW + 0 - kKernel) / 1 + 1;  // stride=1, padding=0
    const std::size_t out_elems =
        static_cast<std::size_t>(kOutCh) * hout * hout;

    v3ns::Value in;
    in.name = "input";
    in.kind = v3ns::ValueKind::input;
    in.shape = {1, static_cast<std::size_t>(kInCh),
                static_cast<std::size_t>(kHW), static_cast<std::size_t>(kHW)};
    plan.values.push_back(in);

    // ── node0：conv2d（块内核）──
    v3ns::PlanNode cpn;
    cpn.name = "conv0";
    cpn.op_key = "conv2d";
    cpn.block_kernel_kind = "conv2d";
    cpn.inputs = {{"input_00", "input"}};
    cpn.outputs = {{"output_00", "v0"}};
    plan.nodes.push_back(cpn);

    v3ns::Value v0;
    v0.name = "v0";
    v0.kind = v3ns::ValueKind::activation;
    v0.shape = {static_cast<std::size_t>(kOutCh), static_cast<std::size_t>(hout),
                static_cast<std::size_t>(hout)};
    v0.producer = "conv0";
    plan.values.push_back(v0);

    v3ns::ScheduleEntry cse;
    cse.node = "conv0";
    cse.blocks = kConvBlocks;
    cse.width = kConvBlocks;
    cse.cost = 65536;
    plan.schedule.push_back(cse);
    plan.bitmap.entries.push_back(
        {"conv0", v3ns::BitmapSpace::none, kConvBlocks, kConvBlocks, 65536});

    auto conv = std::make_shared<operators::Conv2dOperator>(
        kInCh, kOutCh, kKernel, 1, 0);
    {
        // 确定性权重（不用 init_params 的随机源，保证跨运行同值）
        const std::size_t wcount =
            static_cast<std::size_t>(kOutCh) *
            static_cast<std::size_t>(kInCh * kKernel * kKernel);
        std::vector<float> w(wcount);
        std::uint32_t s = 12345u;
        for (std::size_t i = 0; i < wcount; ++i) {
            s = s * 1664525u + 1013904223u;
            w[i] = (static_cast<float>((s >> 9) & 0xFFFF) / 65535.0f - 0.5f) * 0.25f;
        }
        auto& params = conv->parameters();
        DEBUG_ASSERT_TRUE(params.size() >= 2);
        if (params.size() < 2) return plan;
        params[0]->value() = Tensor(
            {static_cast<std::size_t>(kOutCh),
             static_cast<std::size_t>(kInCh * kKernel * kKernel)},
            w);
        std::vector<float> b(static_cast<std::size_t>(kOutCh));
        for (std::size_t i = 0; i < b.size(); ++i) {
            b[i] = static_cast<float>(i) * 0.01f;
        }
        params[1]->value() = Tensor({static_cast<std::size_t>(kOutCh)}, b);
    }
    plan.operators.push_back(conv);

    // ── node1：scale（单块、无块内核 ⇒ 内联执行）──
    v3ns::PlanNode spn;
    spn.name = "scale1";
    spn.op_key = "t2_profile_scale_op";
    spn.inputs = {{"input_00", "v0"}};
    spn.outputs = {{"output_00", "v1"}};
    plan.nodes.push_back(spn);

    v3ns::Value v1;
    v1.name = "v1";
    v1.kind = v3ns::ValueKind::activation;
    v1.shape = v0.shape;
    v1.producer = "scale1";
    plan.values.push_back(v1);

    v3ns::ScheduleEntry sse;
    sse.node = "scale1";
    sse.blocks = 1;
    sse.width = 1;
    sse.cost = 4096;
    plan.schedule.push_back(sse);
    plan.bitmap.entries.push_back({"scale1", v3ns::BitmapSpace::none, 1, 1, 4096});
    plan.operators.push_back(std::make_shared<ScaleOp>(1.5f));

    plan.outputs = {"v1"};

    // ── 槽表 ──
    v3ns::MemorySlot s_in;
    s_in.slot = 0;
    s_in.value = "input";
    s_in.first_step = -1;
    s_in.last_step = 0;
    plan.memory.slots.push_back(s_in);

    v3ns::MemorySlot s_v0;
    s_v0.slot = 1;
    s_v0.value = "v0";
    s_v0.size_bytes = static_cast<std::int64_t>(out_elems * sizeof(float));
    s_v0.first_step = 0;
    s_v0.last_step = 1;
    plan.memory.slots.push_back(s_v0);

    v3ns::MemorySlot s_v1;
    s_v1.slot = 2;
    s_v1.value = "v1";
    s_v1.size_bytes = static_cast<std::int64_t>(out_elems * sizeof(float));
    s_v1.first_step = 1;
    s_v1.last_step = 1;
    plan.memory.slots.push_back(s_v1);

    plan.memory.peak_bytes = static_cast<std::int64_t>(out_elems * sizeof(float) * 2);
    plan.memory.arena_bytes = plan.memory.peak_bytes;

    plan.bitmap.thread_budget = kConvBlocks;
    plan.bitmap.version = v3ns::bitmap_version_of(plan.bitmap);
    plan.bitmap_version = plan.bitmap.version;
    return plan;
}

void ensure_pool() {
    auto& pool = ::runtime::get_pool();
    if (pool.is_initialized()) return;
    unsigned hw = std::thread::hardware_concurrency();
    if (hw == 0) hw = 4;
    // 至少 4 个工作者，块内核节点才有真并发可观测
    unsigned n = (hw >= 8) ? (hw / 2) : hw;
    if (n < 4) n = 4;
    pool.init(n, /*allow_expand=*/true, static_cast<std::size_t>(n) * 2);
}

// 跑一帧，返回输出（失败给空 vector 并由调用方断言）
std::vector<Tensor> run_one_frame(v3run::Session& session, const Tensor& input,
                                  bool* ok) {
    auto r = session.run_frame({input});
    if (ok) *ok = r.ok();
    if (!r.ok()) {
        std::cout << "[v3-profile] run_frame 失败: " << r.message() << std::endl;
        return {};
    }
    return std::move(r).value();
}

std::size_t diff_outputs(const std::vector<Tensor>& a, const std::vector<Tensor>& b) {
    if (a.size() != b.size()) return a.size() + b.size() + 1;
    std::size_t diff = 0;
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (a[i].size() != b[i].size()) {
            ++diff;
            continue;
        }
        if (a[i].size() > 0 &&
            std::memcmp(a[i].data(), b[i].data(), a[i].size() * sizeof(float)) != 0) {
            ++diff;
        }
    }
    return diff;
}

// 输出指纹（跨构建比对用；不依赖调试层，关闭态也算得出来）
std::string outputs_fingerprint(const std::vector<Tensor>& outs) {
    std::uint64_t h = 1469598103934665603ull;  // fnv1a64 offset basis
    const auto mix = [&h](const void* p, std::size_t n) {
        const auto* b = static_cast<const unsigned char*>(p);
        for (std::size_t i = 0; i < n; ++i) {
            h ^= static_cast<std::uint64_t>(b[i]);
            h *= 1099511628211ull;
        }
    };
    for (const Tensor& t : outs) {
        const std::uint64_t n = static_cast<std::uint64_t>(t.size());
        mix(&n, sizeof(n));
        if (t.size() > 0) mix(t.data(), t.size() * sizeof(float));
    }
    char buf[24];
    std::snprintf(buf, sizeof(buf), "%016llx",
                  static_cast<unsigned long long>(h));
    return std::string(buf);
}

#if MYLIB_V3_PROFILE
// ── CSV / JSON 交叉校验 ─────────────────────────────────────────────────────
std::vector<std::string> split_csv_line(const std::string& line) {
    std::vector<std::string> out;
    std::string cur;
    for (const char c : line) {
        if (c == '\r') continue;
        if (c == ',') {
            out.push_back(cur);
            cur.clear();
            continue;
        }
        cur.push_back(c);
    }
    out.push_back(cur);
    return out;
}

struct csv_table {
    std::vector<std::string> header;
    std::vector<std::vector<std::string>> rows;
};

csv_table read_csv(const std::string& path, bool* ok) {
    csv_table t;
    std::ifstream f(path, std::ios::binary);
    if (!f) {
        if (ok) *ok = false;
        return t;
    }
    std::string line;
    bool first = true;
    while (std::getline(f, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty()) continue;
        if (first) {
            t.header = split_csv_line(line);
            first = false;
            continue;
        }
        t.rows.push_back(split_csv_line(line));
    }
    if (ok) *ok = true;
    return t;
}

// 数值的规范化文本：与调试层侧**同一张字段口径表**（整数列按整数、毫秒列按
// %.6f）⇒ 与 CSV 单元格逐字符可比。字段下标与 k_row_fields 同序：
//   0 frame(u64) 1 node(int) 2 op_key 3 backend 4 path 5..10 ms 11,12 bytes
enum class cell_kind { u64_int, int_num, ms_num, text };

cell_kind kind_of_row_field(std::size_t k) {
    if (k == 0 || k == 11 || k == 12) return cell_kind::u64_int;
    if (k == 1 || k == 6 || k == 7) return cell_kind::int_num;
    if (k >= 5) return cell_kind::ms_num;
    return cell_kind::text;
}

std::string canon_cell(const nlohmann::ordered_json& v, std::size_t k) {
    char buf[48];
    switch (kind_of_row_field(k)) {
        case cell_kind::u64_int:
            std::snprintf(buf, sizeof(buf), "%llu",
                          static_cast<unsigned long long>(v.get<std::uint64_t>()));
            return std::string(buf);
        case cell_kind::int_num:
            std::snprintf(buf, sizeof(buf), "%d", v.get<int>());
            return std::string(buf);
        case cell_kind::ms_num:
            std::snprintf(buf, sizeof(buf), "%.6f", v.get<double>());
            return std::string(buf);
        case cell_kind::text:
        default:
            return v.get<std::string>();
    }
}
#endif  // MYLIB_V3_PROFILE

}  // namespace

class profile_layer_fixture : public debug::test::test_fixture {
protected:
    void set_up() override { ensure_pool(); }
};

// ── 硬门：插桩开/关（ON 构建里「有 layer」与「无 layer」）输出逐字节相等 ──────
// 关闭态构建里两侧都无 layer，断言退化为「同输入两帧确定」——同样是位级门。
DEBUG_TEST_F(profile_layer_fixture, profile_on_off_bit_equal) {
    const v3ns::ExecPlan plan = make_profile_plan();
    const Tensor input = make_input(7u);

    v3run::SessionOptions so;
    so.max_inflight = 1;  // 单帧延迟模式 ⇒ 单块无块内核节点走内联路径
    so.policy = v3run::DeliveryPolicy::ordered;

    // ── 第 1 态：无调试层（= OFF 语义：采样全部 no-op）──
    std::vector<Tensor> without;
    {
        v3run::Session session(plan, so);
        DEBUG_ASSERT_TRUE(session.valid());
        if (!session.valid()) {
            std::cout << "[v3-profile] session 无效: " << session.error() << std::endl;
            return;
        }
        bool ok = false;
        without = run_one_frame(session, input, &ok);
        DEBUG_ASSERT_TRUE(ok);
        if (!ok) return;
        const v3run::SessionStats st = session.stats();
        DEBUG_EXPECT_EQ(st.node_count, static_cast<int>(plan.nodes.size()));
        DEBUG_EXPECT_EQ(st.blocks_dispatched, st.blocks_completed);
        std::cout << "[v3-profile] without-layer blocks=" << st.blocks_dispatched
                  << "/" << st.blocks_completed
                  << " kernel_nodes=" << st.block_kernel_nodes
                  << " fallback=" << st.block_kernel_fallback_nodes
                  << " inlined=" << st.nodes_inlined << std::endl;
        // conv 走块内核、scale 走内联：两条路径都必须真的被走到
        DEBUG_EXPECT_EQ(st.block_kernel_nodes, 1);
        DEBUG_EXPECT_EQ(st.block_kernel_fallback_nodes, 0);
        DEBUG_EXPECT_EQ(st.nodes_inlined, static_cast<std::uint64_t>(1));
    }

    // ── 第 2 态：带调试层（= ON 语义）──
    std::vector<Tensor> with;
#if MYLIB_V3_PROFILE
    {
        const auto dir =
            (std::filesystem::temp_directory_path() / "mylib_v3_profile_on").string();
        std::error_code ec;
        std::filesystem::create_directories(dir, ec);
        v3prof::layer active_layer(dir.c_str());
        v3run::Session session(plan, so);
        DEBUG_ASSERT_TRUE(session.valid());
        if (!session.valid()) return;
        bool ok = false;
        with = run_one_frame(session, input, &ok);
        DEBUG_ASSERT_TRUE(ok);
        if (!ok) return;
        DEBUG_EXPECT_EQ(active_layer.flush_now(), 0);

        // ① 逐算子行数 == plan 节点数
        const std::string json_path = dir + "/v3_profile.json";
        const std::string csv_path = dir + "/v3_profile.csv";
        std::ifstream jf(json_path, std::ios::binary);
        DEBUG_ASSERT_TRUE(static_cast<bool>(jf));
        if (!jf) return;
        const nlohmann::json doc = nlohmann::json::parse(jf, nullptr, false);
        DEBUG_ASSERT_TRUE(!doc.is_discarded());
        if (doc.is_discarded()) return;

        const auto& rows = doc.at("rows");
        std::cout << "[v3-profile] rows=" << rows.size()
                  << " plan_nodes=" << plan.nodes.size() << std::endl;
        DEBUG_EXPECT_EQ(rows.size(), plan.nodes.size());

        // ② 每行 node/op_key/backend 与 plan 一致；并发度能区分两条路径
        int peak_gt1 = 0;
        int peak_eq1 = 0;
        std::map<int, int> peak_by_node;
        for (const auto& r : rows) {
            const int node = r.at("node").get<int>();
            DEBUG_ASSERT_TRUE(node >= 0 &&
                              node < static_cast<int>(plan.nodes.size()));
            if (node < 0 || node >= static_cast<int>(plan.nodes.size())) return;
            const v3ns::PlanNode& pn = plan.nodes[static_cast<std::size_t>(node)];
            DEBUG_EXPECT_STREQ(r.at("op_key").get<std::string>().c_str(),
                               pn.op_key.c_str());
            DEBUG_EXPECT_STREQ(r.at("backend").get<std::string>().c_str(), "cpu");
            const std::string path = r.at("path").get<std::string>();
            const int peak = r.at("peak_concurrency").get<int>();
            peak_by_node[node] = peak;
            if (peak > 1) ++peak_gt1;
            if (peak == 1) ++peak_eq1;
            std::cout << "[v3-profile][row] node=" << node << " op=" << pn.op_key
                      << " path=" << path << " peak=" << peak
                      << " tasks=" << r.at("dispatched_tasks").get<int>()
                      << " wall_ms=" << r.at("wall_ms").get<double>()
                      << " p50=" << r.at("task_ms_p50").get<double>()
                      << " p90=" << r.at("task_ms_p90").get<double>() << std::endl;
            // 块内核节点必须是 pool 路径、内联节点必须是 inline 路径
            DEBUG_EXPECT_STREQ(path.c_str(),
                               node == 0 ? "pool" : "inline");
        }
        // 硬门 ②：至少 1 个节点 peak>1（conv 块内核），至少 1 个 ==1（内联节点）
        DEBUG_EXPECT_GE(peak_gt1, 1);
        DEBUG_EXPECT_GE(peak_eq1, 1);
        DEBUG_EXPECT_GT(peak_by_node[0], 1);  // conv 块内核真并发
        DEBUG_EXPECT_EQ(peak_by_node[1], 1);  // 内联节点恒单并发
        DEBUG_EXPECT_EQ(rows.at(0).at("dispatched_tasks").get<int>(), kConvBlocks);
        DEBUG_EXPECT_EQ(rows.at(1).at("dispatched_tasks").get<int>(), 1);

        // ③ CSV 与 JSON 同名字段逐字符一致（交叉校验；两份输出同源同序）
        bool csv_ok = false;
        const csv_table csv = read_csv(csv_path, &csv_ok);
        DEBUG_ASSERT_TRUE(csv_ok);
        if (!csv_ok) return;
        DEBUG_EXPECT_EQ(csv.header.size(),
                        std::size_t(v3prof::k_row_field_count));
        DEBUG_EXPECT_EQ(csv.rows.size(), rows.size());
        const char* const* fields = v3prof::k_row_fields;
        // ordered_json：保留文档中的键序（顶层键序与行内字段序都要与冻结表一致）
        std::ifstream jf2(json_path, std::ios::binary);
        DEBUG_ASSERT_TRUE(static_cast<bool>(jf2));
        if (!jf2) return;
        const nlohmann::ordered_json odoc =
            nlohmann::ordered_json::parse(jf2, nullptr, false);
        DEBUG_ASSERT_TRUE(!odoc.is_discarded());
        if (odoc.is_discarded()) return;
        const auto& orows = odoc.at("rows");
        std::size_t mismatches = 0;
        for (std::size_t i = 0; i < csv.rows.size() && i < orows.size(); ++i) {
            DEBUG_EXPECT_EQ(csv.rows[i].size(), csv.header.size());
            if (csv.rows[i].size() != csv.header.size()) continue;
            for (std::size_t k = 0; k < csv.header.size(); ++k) {
                const std::string& cell = csv.rows[i][k];
                // 表头必须与冻结 schema 同序
                DEBUG_EXPECT_STREQ(csv.header[k].c_str(), fields[k]);
                const std::string json_text = canon_cell(orows.at(i).at(fields[k]), k);
                if (cell != json_text) {
                    ++mismatches;
                    if (mismatches <= 5) {
                        std::cout << "[v3-profile][csv-json-mismatch] row=" << i
                                  << " field=" << fields[k] << " csv=" << cell
                                  << " json=" << json_text << std::endl;
                    }
                }
            }
        }
        DEBUG_EXPECT_EQ(mismatches, std::size_t(0));
        std::cout << "[v3-profile] csv-json cross-check rows=" << csv.rows.size()
                  << " fields=" << csv.header.size() << " mismatches=" << mismatches
                  << std::endl;

        // 帧级行：nodes / dispatched_tasks 与逐算子行聚合一致
        const auto& frames = doc.at("frames");
        DEBUG_EXPECT_EQ(frames.size(), std::size_t(1));
        if (!frames.empty()) {
            DEBUG_EXPECT_EQ(frames.at(0).at("nodes").get<int>(),
                            static_cast<int>(plan.nodes.size()));
            DEBUG_EXPECT_EQ(frames.at(0).at("dispatched_tasks").get<int>(),
                            kConvBlocks + 1);
            DEBUG_EXPECT_GT(frames.at(0).at("frame_ms").get<double>(), 0.0);
            std::cout << "[v3-profile][frame] frame_ms="
                      << frames.at(0).at("frame_ms").get<double>()
                      << " nodes=" << frames.at(0).at("nodes").get<int>()
                      << " tasks="
                      << frames.at(0).at("dispatched_tasks").get<int>() << std::endl;
        }

        // 冻结的顶层键：JSON 顶层键序必须与 k_json_top_keys 完全一致
        std::size_t top = 0;
        for (auto it = odoc.begin(); it != odoc.end(); ++it) {
            DEBUG_ASSERT_TRUE(top < v3prof::k_json_top_key_count);
            if (top >= v3prof::k_json_top_key_count) break;
            DEBUG_EXPECT_STREQ(it.key().c_str(), v3prof::k_json_top_keys[top]);
            ++top;
        }
        DEBUG_EXPECT_EQ(top, v3prof::k_json_top_key_count);
        // 行内字段序也必须与 k_row_fields 同序（冻结，不看 JSON 对象的默认排序）
        if (!orows.empty()) {
            std::size_t f = 0;
            for (auto it = orows.at(0).begin(); it != orows.at(0).end(); ++it) {
                DEBUG_ASSERT_TRUE(f < v3prof::k_row_field_count);
                if (f >= v3prof::k_row_field_count) break;
                DEBUG_EXPECT_STREQ(it.key().c_str(), v3prof::k_row_fields[f]);
                ++f;
            }
            DEBUG_EXPECT_EQ(f, v3prof::k_row_field_count);
        }
    }
    // layer 已析构（退出期路径在本次测试里也走了一遍：flush 幂等 + fclose）
#else
    {
        v3run::Session session(plan, so);
        DEBUG_ASSERT_TRUE(session.valid());
        if (!session.valid()) return;
        bool ok = false;
        with = run_one_frame(session, input, &ok);
        DEBUG_ASSERT_TRUE(ok);
        if (!ok) return;
    }
    std::cout << "[v3-profile] MYLIB_V3_PROFILE=0：关闭态只做位级门"
                 "（schema/CSV/JSON 检查仅在 =1 构建里执行）"
              << std::endl;
#endif

    // ── 硬门 C2：两态输出逐字节相等 ──
    const std::size_t diff = diff_outputs(without, with);
    DEBUG_EXPECT_EQ(diff, std::size_t(0));
    DEBUG_EXPECT_GT(without.size(), std::size_t(0));
    // 输出指纹（跨构建比对：MYLIB_V3_PROFILE=0 与 =1 两次构建必须相同）
    std::cout << "[v3-profile][gate] diff=" << diff
              << " outputs=" << without.size()
              << " fnv1a64=" << outputs_fingerprint(without) << std::endl;
}

int main(int argc, char** argv) {
    debug::test::init(&argc, argv);

    // ── 退出期路径的实跑形态（C3 举证）──────────────────────────────────────
    // `--exit-smoke`：**不用**栈上 layer，而是声明一个**静态**实例（与 demo/bench 的
    // 真实用法一致）跑一帧，然后正常返回 main —— 输出由该静态实例的析构函数在进程
    // 退出期完成（fopen/fwrite/fclose + stderr，绝不碰 message 模块）。
    // 用法：test_v3_profile_layer --exit-smoke <输出目录>；退出码 0 = 退出期无崩、
    // 无可疑竞态（历史 0xC0000409 / 0xC00005 会在这里直接暴露为非 0）。
    for (int i = 1; i + 1 < argc; ++i) {
        if (std::strcmp(argv[i], "--exit-smoke") == 0) {
            const std::string dir = argv[i + 1];
#if MYLIB_V3_PROFILE
            // 进程级静态实例：析构发生在 main 返回之后（退出期）。
            static v3prof::layer g_exit_smoke_layer(dir.c_str());
            ensure_pool();
            const v3ns::ExecPlan plan = make_profile_plan();
            v3run::SessionOptions so;
            so.max_inflight = 1;
            v3run::Session session(plan, so);
            if (!session.valid()) {
                std::fprintf(stderr, "[v3-profile][exit-smoke] session 无效\n");
                return 2;
            }
            auto r = session.run_frame({make_input(7u)});
            if (!r.ok()) {
                std::fprintf(stderr, "[v3-profile][exit-smoke] run_frame 失败\n");
                return 3;
            }
            std::fprintf(stdout,
                         "[v3-profile][exit-smoke] 帧完成，准备在退出期由静态实例析构"
                         "写出（dir=%s）\n",
                         dir.c_str());
            std::fflush(stdout);
            // 故意**不**调 flush_now()：验证析构路径本身（退出期直接 I/O）。
            return 0;
#else
            // 关闭态：静态实例宏展开为空，没有任何退出期输出与 I/O。
            std::fprintf(stdout,
                         "[v3-profile][exit-smoke] MYLIB_V3_PROFILE=0：无调试层实例，"
                         "退出期零 I/O\n");
            std::fflush(stdout);
            return 0;
#endif
        }
    }

    return debug::test::run_all_tests();
}
