// test_plan_repro.cpp - T2 ExecPlan 复现与缓存键测试（C10/C12）
//
// 覆盖（方案 §6 T2 质量门 2、3）：
//   ① 删缓存重建：同 IR 编译两次 + 从规范化 JSON 文本回解析再编译 ⇒ plan_hash 一致
//   ② 跨进程复现：`--emit-plan-hash` 模式由本 exe 自派子进程两次独立编译，
//      与父进程 plan_hash 三方比对（同 IR + 同规则集版本 + 同位图版本）
//   ③ 线程预算区分：不同 thread_budget ⇒ bitmap_version 与 plan_hash 可区分，
//      位图删除重建哈希一致（C10）
//   ④ 规则集版本敏感：注册表内容变化 ⇒ rule_set_version / cache_key 变化
//      （缓存失效重编译的键面证据，C12）
//   ⑤ 缓存键组成：ir_hash|rule_set_version|bitmap_version 三元组
//
// 全部使用合成确定性数据（不依赖 res/ 资产）⇒ 不需要 SKIP_RETURN_CODE。

#include "debug/test.hpp"

#include "AI/neural_network/registry/builtin_registry.h"
#include "AI/neural_network/registry/operator_registry.h"

#include "AI/neural_network/v3/compile/compile.h"
#include "AI/neural_network/v3/compile/exec_plan.h"
#include "AI/neural_network/v3/compile/lower.h"
#include "AI/neural_network/v3/ir/ir.h"
#include "AI/neural_network/v3/ir/serialize.h"
#include "AI/neural_network/v3/registry/registry.h"

#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

using namespace AI::neural_network;
using namespace AI::neural_network::v3;
namespace v3c = AI::neural_network::v3::compile;
// 同时 using 了 AI::neural_network 与 v3 ⇒ 裸 registry:: 有二义，统一走别名
namespace v3reg = AI::neural_network::v3::registry;

namespace {

constexpr int kEmitBudget = 4;  // 跨进程取证的固定预算（不依赖硬件）

ParamValue I(std::int64_t v) { return v; }
ParamValue S(std::string v) { return v; }

v3reg::Registry make_reg() {
    v3reg::Registry reg;
    v3c::ensure_builtin_registered(reg);
    return reg;
}

// 确定性合成图：input → conv_1 → bn_1 → silu_1 → conv_2(大) → silu_2
Ir make_repro_ir() {
    Ir ir;
    ir.name = "repro_synth";
    auto val = [](const std::string& n, const std::string& prod) {
        Value v;
        v.name = n;
        v.kind = (prod.empty() ? ValueKind::input : ValueKind::activation);
        v.dtype = DType::f32;
        v.layout = Layout::nchw;
        v.bitmap_space = BitmapSpace::none;
        v.producer = prod;
        return v;
    };
    ir.values.push_back(val("input", ""));
    ir.values.push_back(val("v_conv_1", "conv_1"));
    ir.values.push_back(val("v_bn_1", "bn_1"));
    ir.values.push_back(val("v_silu_1", "silu_1"));
    ir.values.push_back(val("v_conv_2", "conv_2"));
    ir.values.push_back(val("v_silu_2", "silu_2"));

    Node c1;
    c1.name = "conv_1";
    c1.op_key = "conv2d";
    c1.params = {{"in_channels", I(3)},   {"out_channels", I(16)},
                 {"kernel_size", I(3)},   {"stride", I(2)},
                 {"padding", I(1)}};
    c1.inputs = {{"input_00", "input"}};
    c1.outputs = {{"output_00", "v_conv_1"}};

    Node bn;
    bn.name = "bn_1";
    bn.op_key = "batch_norm";
    bn.params = {{"num_features", I(16)}};
    bn.inputs = {{"input_00", "v_conv_1"}};
    bn.outputs = {{"output_00", "v_bn_1"}};

    Node s1;
    s1.name = "silu_1";
    s1.op_key = "silu";
    s1.inputs = {{"input_00", "v_bn_1"}};
    s1.outputs = {{"output_00", "v_silu_1"}};

    Node c2;  // 大卷积：成本 256*256*9 ≈ 590k ⇒ 块数随预算变化
    c2.name = "conv_2";
    c2.op_key = "conv2d";
    c2.params = {{"in_channels", I(256)}, {"out_channels", I(256)},
                 {"kernel_size", I(3)},   {"stride", I(1)},
                 {"padding", I(1)}};
    c2.inputs = {{"input_00", "v_silu_1"}};
    c2.outputs = {{"output_00", "v_conv_2"}};

    Node s2;
    s2.name = "silu_2";
    s2.op_key = "silu";
    s2.inputs = {{"input_00", "v_conv_2"}};
    s2.outputs = {{"output_00", "v_silu_2"}};

    ir.nodes = {c1, bn, s1, c2, s2};
    ir.outputs = {"v_silu_2"};
    ir.rebuild_connectivity();
    return ir;
}

v3c::CompileOptions base_opts() {
    v3c::CompileOptions o;
    o.thread_budget = kEmitBudget;
    return o;
}

std::string read_file(const std::filesystem::path& p) {
    std::ifstream f(p, std::ios::binary);
    if (!f) return std::string();
    std::ostringstream oss;
    oss << f.rdbuf();
    return oss.str();
}

// 从子进程输出提取 "PLAN_HASH <hex>" 行
std::string extract_hash(const std::string& text) {
    std::istringstream iss(text);
    std::string line;
    while (std::getline(iss, line)) {
        const std::string key = "PLAN_HASH ";
        auto pos = line.find(key);
        if (pos != std::string::npos) {
            std::string h = line.substr(pos + key.size());
            while (!h.empty() && (h.back() == '\r' || h.back() == '\n' ||
                                  h.back() == ' ')) {
                h.pop_back();
            }
            return h;
        }
    }
    return std::string();
}

}  // namespace

class plan_repro_fixture : public debug::test::test_fixture {
protected:
    void set_up() override { ensure_built_in_registered(); }
};

// ── 删缓存重建 + 规范化文本回解析 ⇒ plan_hash 一致 ─────────────────────────
DEBUG_TEST_F(plan_repro_fixture, rebuild_same_hash) {
    auto reg = make_reg();
    const Ir ir = make_repro_ir();

    auto r1 = v3c::compile(ir, reg, base_opts());
    DEBUG_ASSERT_TRUE(r1.ok());
    if (!r1.ok()) {
        std::cout << "[repro] compile 失败: " << r1.message() << std::endl;
        return;
    }
    auto r2 = v3c::compile(ir, reg, base_opts());
    DEBUG_ASSERT_TRUE(r2.ok());
    if (!r2.ok()) return;

    DEBUG_EXPECT_STREQ(r1.value().plan_hash().c_str(),
                       r2.value().plan_hash().c_str());
    DEBUG_EXPECT_STREQ(r1.value().canonical_json().c_str(),
                       r2.value().canonical_json().c_str());
    DEBUG_EXPECT_STREQ(r1.value().cache_key().c_str(),
                       r2.value().cache_key().c_str());

    // 哲学修复轮 R1：块内核种类来自注册表声明并写进 plan（执行器只按 plan 字段选择，
    // 不再硬编码 op_key=="conv2d"）。这里同时验证「字段参与执行但不改 plan_hash」：
    // 字段不进 canonical_json（规则集段已进 hash），保 T2 基线逐字节不变。
    bool saw_conv_kind = false;
    std::string kinds;
    for (const auto& pn : r1.value().nodes) {
        kinds += (kinds.empty() ? "" : ",") + pn.name + ":" +
                 (pn.block_kernel_kind.empty() ? std::string("-") : pn.block_kernel_kind);
        if (pn.op_key == "conv2d") {
            DEBUG_EXPECT_STREQ(pn.block_kernel_kind.c_str(), "conv2d");
            saw_conv_kind = true;
        } else {
            DEBUG_EXPECT_TRUE(pn.block_kernel_kind.empty());
        }
    }
    DEBUG_EXPECT_TRUE(saw_conv_kind);
    {
        // 改字段值不得改 plan_hash（hash 中性：与 PlanFusion 同口径）
        ExecPlan mutated = r1.value();
        for (auto& pn : mutated.nodes) pn.block_kernel_kind = "not_a_real_kernel";
        DEBUG_EXPECT_STREQ(mutated.plan_hash().c_str(), r1.value().plan_hash().c_str());
        DEBUG_EXPECT_STREQ(mutated.canonical_json().c_str(),
                           r1.value().canonical_json().c_str());
    }
    std::cout << "[repro] block_kernel_kind=" << kinds << std::endl;

    // 规范化 JSON 文本 → 回解析 → 再编译（等价「删缓存后从 IR 重建」，C3）
    auto text = dump_json(ir);
    DEBUG_ASSERT_TRUE(text.ok());
    if (!text.ok()) return;
    auto ir2 = parse_json(text.value());
    DEBUG_ASSERT_TRUE(ir2.ok());
    if (!ir2.ok()) {
        std::cout << "[repro] 回解析失败: " << ir2.message() << std::endl;
        return;
    }
    auto r3 = v3c::compile(ir2.value(), reg, base_opts());
    DEBUG_ASSERT_TRUE(r3.ok());
    if (!r3.ok()) return;
    DEBUG_EXPECT_STREQ(r3.value().plan_hash().c_str(),
                       r1.value().plan_hash().c_str());

    // 参数敏感：改一个结构参数 ⇒ hash 必变
    Ir ir3 = ir;
    ir3.nodes[0].params["stride"] = I(3);
    auto r4 = v3c::compile(ir3, reg, base_opts());
    DEBUG_ASSERT_TRUE(r4.ok());
    if (r4.ok()) {
        DEBUG_EXPECT_TRUE(r4.value().plan_hash() != r1.value().plan_hash());
    }

    // 缓存键组成（C12 三元组）
    DEBUG_EXPECT_STREQ(r1.value().cache_key().c_str(),
                       (r1.value().ir_hash + "|" + r1.value().rule_set_version +
                        "|" + r1.value().bitmap_version)
                           .c_str());
    std::cout << "[repro] plan_hash=" << r1.value().plan_hash()
              << " cache_key=" << r1.value().cache_key() << std::endl;
}

// ── 不同线程预算：bitmap_version 与 plan_hash 可区分 + 位图重建一致 ──────────
DEBUG_TEST_F(plan_repro_fixture, budget_distinguishes_bitmap) {
    auto reg = make_reg();
    const Ir ir = make_repro_ir();

    v3c::CompileOptions o3 = base_opts();
    o3.thread_budget = 3;
    auto r3 = v3c::compile(ir, reg, o3);
    DEBUG_ASSERT_TRUE(r3.ok());
    if (!r3.ok()) return;

    v3c::CompileOptions o7 = base_opts();
    o7.thread_budget = 7;
    auto r7 = v3c::compile(ir, reg, o7);
    DEBUG_ASSERT_TRUE(r7.ok());
    if (!r7.ok()) return;

    DEBUG_EXPECT_TRUE(r3.value().bitmap_version != r7.value().bitmap_version);
    DEBUG_EXPECT_TRUE(r3.value().plan_hash() != r7.value().plan_hash());
    DEBUG_EXPECT_TRUE(r3.value().cache_key() != r7.value().cache_key());

    // 至少一个节点的块数随预算变化（大卷积 589824/4096 = 144 → clamp 预算）
    bool blocks_differ = false;
    for (size_t i = 0; i < r3.value().bitmap.entries.size(); ++i) {
        if (r3.value().bitmap.entries[i].blocks !=
            r7.value().bitmap.entries[i].blocks) {
            blocks_differ = true;
        }
        DEBUG_EXPECT_TRUE(r3.value().bitmap.entries[i].blocks <= 3);
        DEBUG_EXPECT_TRUE(r7.value().bitmap.entries[i].blocks <= 7);
    }
    DEBUG_EXPECT_TRUE(blocks_differ);

    // C10 位图删除重建：同预算重派生 ⇒ 同版本
    Bitmap rebuilt = derive_bitmap(r3.value().nodes, r3.value().values, 3);
    DEBUG_EXPECT_STREQ(rebuilt.version.c_str(), r3.value().bitmap_version.c_str());
    std::cout << "[budget] b3=" << r3.value().bitmap_version
              << " b7=" << r7.value().bitmap_version << std::endl;
}

// ── 规则集版本敏感：注册表内容变化 ⇒ 缓存键变化（C12 失效重编译） ──────────
DEBUG_TEST_F(plan_repro_fixture, ruleset_version_invalidates_cache_key) {
    const Ir ir = make_repro_ir();

    auto reg_a = make_reg();
    auto r_a = v3c::compile(ir, reg_a, base_opts());
    DEBUG_ASSERT_TRUE(r_a.ok());
    if (!r_a.ok()) return;

    auto reg_b = make_reg();
    v3reg::OperatorDesc extra;
    extra.op_key = "test.extra_op";
    extra.version = 1;
    extra.ports = {{"input_00", v3reg::PortDir::input, true},
                   {"output_00", v3reg::PortDir::output, true}};
    DEBUG_ASSERT_TRUE(reg_b.register_operator(std::move(extra)).ok());
    auto r_b = v3c::compile(ir, reg_b, base_opts());
    DEBUG_ASSERT_TRUE(r_b.ok());
    if (!r_b.ok()) return;

    DEBUG_EXPECT_TRUE(r_a.value().rule_set_version !=
                      r_b.value().rule_set_version);
    DEBUG_EXPECT_TRUE(r_a.value().cache_key() != r_b.value().cache_key());
    DEBUG_EXPECT_TRUE(r_a.value().plan_hash() != r_b.value().plan_hash());
    // ir_hash 与 bitmap_version 不受注册表影响（缓存键只有规则集段变化）
    DEBUG_EXPECT_STREQ(r_a.value().ir_hash.c_str(), r_b.value().ir_hash.c_str());
    DEBUG_EXPECT_STREQ(r_a.value().bitmap_version.c_str(),
                       r_b.value().bitmap_version.c_str());
    std::cout << "[ruleset] A=" << r_a.value().rule_set_version
              << " B=" << r_b.value().rule_set_version << std::endl;
}

// ── 跨进程：本 exe 自派子进程两次独立编译，与父进程三方比对 ──────────────────
DEBUG_TEST_F(plan_repro_fixture, cross_process_plan_hash) {
    auto reg = make_reg();
    const Ir ir = make_repro_ir();
    auto r = v3c::compile(ir, reg, base_opts());
    DEBUG_ASSERT_TRUE(r.ok());
    if (!r.ok()) return;
    const std::string in_process = r.value().plan_hash();
    DEBUG_EXPECT_EQ(in_process.size(), static_cast<size_t>(16));

    extern std::string g_self_exe;  // main 注入
    // 子进程自写结果文件（不用 cmd 重定向：本进程树下 cmd `>` 重定向实测不稳，
    // 且 %TEMP% 建文件被拒；CWD 可写由探针证实）。跑完即删，不留残迹。
    std::string hashes[2];
    for (int run = 0; run < 2; ++run) {
        const std::string out =
            "t2_plan_hash_run" + std::to_string(run + 1) + ".txt";
        std::error_code ec;
        std::filesystem::remove(out, ec);
        const std::string cmd = "\"" + g_self_exe +
                                "\" --emit-plan-hash " + out;
        const int rc = std::system(cmd.c_str());
        DEBUG_EXPECT_EQ(rc, 0);
        const std::string text = read_file(out);
        hashes[run] = extract_hash(text);
        if (hashes[run].empty()) {
            std::cout << "[cross-proc] 子进程结果文件无 PLAN_HASH(rc=" << rc
                      << "): [" << text << "]" << std::endl;
        }
        std::filesystem::remove(out, ec);
    }
    DEBUG_EXPECT_EQ(hashes[0].size(), static_cast<size_t>(16));
    DEBUG_EXPECT_EQ(hashes[1].size(), static_cast<size_t>(16));
    DEBUG_EXPECT_STREQ(hashes[0].c_str(), hashes[1].c_str());
    DEBUG_EXPECT_STREQ(hashes[0].c_str(), in_process.c_str());
    std::cout << "[cross-proc] parent=" << in_process
              << " child1=" << hashes[0] << " child2=" << hashes[1]
              << std::endl;
}

// 父进程 main 注入的自身路径（跨进程用例消费）
std::string g_self_exe;

int main(int argc, char** argv) {
    g_self_exe = (argc > 0 && argv[0]) ? std::string(argv[0]) : std::string();
    if (argc >= 2 && std::string(argv[1]) == "--emit-plan-hash") {
        // 独立取证模式：不进测试框架，只在固定预算下编译并把 plan_hash
        // 写入 argv[2] 指定的结果文件（缺省打印到 stdout）
        ensure_built_in_registered();
        auto reg = make_reg();
        const Ir ir = make_repro_ir();
        auto r = v3c::compile(ir, reg, base_opts());
        if (!r.ok()) {
            std::cout << "PLAN_HASH_ERROR " << r.message() << std::endl;
            return 2;
        }
        if (argc >= 3 && argv[2] && argv[2][0] != '\0') {
            std::ofstream ofs(argv[2], std::ios::binary | std::ios::trunc);
            if (!ofs) {
                std::cout << "PLAN_HASH_ERROR 无法写结果文件" << std::endl;
                return 3;
            }
            ofs << "PLAN_HASH " << r.value().plan_hash() << "\n";
            ofs.flush();
            if (!ofs) return 3;
            return 0;
        }
        std::cout << "PLAN_HASH " << r.value().plan_hash() << std::endl;
        return 0;
    }
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}
