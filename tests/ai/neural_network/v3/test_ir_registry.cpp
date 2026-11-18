// test_ir_registry.cpp - V3 注册表契约（T1 质量门 2）
//
// 覆盖：
//   - 新增一条算子 + 一条融合规则：只经注册表 API 登记即生效，
//     查找 / 快照 / RuleSetVersion 全部可观察（执行器尚不存在 ⇒
//     「注册表新增不触碰任何既有文件」的对照由 git status 实录佐证）
//   - 重复注册确定性拒绝（already_exists）
//   - RuleSetVersion = 注册表快照哈希：内容变则变、顺序无关、
//     空注册表金标稳定、不含指针（C12）
//   - 六类登记项（算子/融合/子图模板/task kind/bridge/processor）全部可查

#include "debug/test.hpp"

#include "AI/neural_network/v3/ir/hash.h"
#include "AI/neural_network/v3/registry/registry.h"

#include <iostream>

using namespace AI::neural_network::v3;
using registry::Registry;

namespace {

registry::OperatorDesc make_conv_desc() {
    registry::OperatorDesc d;
    d.op_key = "test.conv2d";
    d.version = 1;
    d.ports = {{"input", registry::PortDir::input, true},
               {"output", registry::PortDir::output, true}};
    d.params_schema = {{"out_channels", registry::ParamType::int64, true},
                       {"kernel", registry::ParamType::int64, true}};
    d.backends = {"cpu"};
    d.block_rule.name = "conv_channel_block";
    d.block_rule.required_out_space = BitmapSpace::channel;
    d.onnx_expand.onnx_op_type = "Conv";
    d.onnx_expand.emits = {"test.conv2d"};
    d.parity = "test_conv2d_parity";
    d.setup = []() -> mylib::result<void> {
        return mylib::result<void>::success();
    };
    d.shape_fn = [](const std::map<std::string, std::vector<std::int64_t>>& ins,
                    const Params&) -> mylib::result<registry::ShapeResult> {
        auto it = ins.find("input");
        if (it == ins.end()) return mylib::result<registry::ShapeResult>::success({});
        return mylib::result<registry::ShapeResult>::success(
            {{"output", it->second}});
    };
    return d;
}

registry::FusionRule make_cbs_rule() {
    registry::FusionRule r;
    r.name = "fuse_conv_bn_silu";
    r.pattern = {"test.conv2d", "test.batch_norm", "test.silu"};
    r.replacement = "test.conv_bn_silu";
    r.weight_transform = [](const std::vector<Params>& in)
        -> mylib::result<Params> {
        if (in.empty()) return mylib::result<Params>::failure(
            mylib::error_code::invalid_argument, "empty pattern params");
        return mylib::result<Params>::success(in.front());
    };
    r.validate = [](const std::vector<Params>&)
        -> mylib::result<void> {
        return mylib::result<void>::success();
    };
    r.description = "CBS triad fold";
    return r;
}

}  // namespace

// ── 新增算子 + 新增融合规则：纯注册表路径（质量门 2 对照单测） ──────────────
DEBUG_TEST(ir_registry, register_new_op_and_fusion) {
    Registry reg;

    // 登记前：查不到、RuleSetVersion 为初始值
    DEBUG_EXPECT_TRUE(reg.find_operator("test.conv2d") == nullptr);
    DEBUG_EXPECT_TRUE(reg.find_fusion("fuse_conv_bn_silu") == nullptr);
    const std::string v_empty = reg.rule_set_version();
    DEBUG_EXPECT_EQ(v_empty.size(), static_cast<std::size_t>(16));
    // 空注册表金标 = fnv1a64("{}", ...)——确定性常量
    DEBUG_EXPECT_STREQ(v_empty.c_str(), fnv1a64_hex(reg.snapshot()).c_str());

    // 登记新算子（唯一入口：register_operator；执行器零改动）
    auto r1 = reg.register_operator(make_conv_desc());
    DEBUG_ASSERT_TRUE(r1.ok());
    const registry::OperatorDesc* op = reg.find_operator("test.conv2d");
    DEBUG_ASSERT_TRUE(op != nullptr);
    DEBUG_EXPECT_EQ(op->ports.size(), static_cast<std::size_t>(2));
    DEBUG_EXPECT_EQ(op->params_schema.size(), static_cast<std::size_t>(2));
    DEBUG_EXPECT_TRUE(op->block_rule.required_out_space.has_value());
    DEBUG_EXPECT_TRUE(*op->block_rule.required_out_space == BitmapSpace::channel);
    DEBUG_EXPECT_TRUE(static_cast<bool>(op->shape_fn));
    DEBUG_EXPECT_TRUE(static_cast<bool>(op->setup));
    DEBUG_EXPECT_STREQ(op->onnx_expand.onnx_op_type.c_str(), "Conv");

    const std::string v_after_op = reg.rule_set_version();
    DEBUG_EXPECT_TRUE(v_after_op != v_empty);

    // 登记新融合规则（唯一入口：register_fusion）
    auto r2 = reg.register_fusion(make_cbs_rule());
    DEBUG_ASSERT_TRUE(r2.ok());
    const registry::FusionRule* fr = reg.find_fusion("fuse_conv_bn_silu");
    DEBUG_ASSERT_TRUE(fr != nullptr);
    DEBUG_EXPECT_EQ(fr->pattern.size(), static_cast<std::size_t>(3));
    DEBUG_EXPECT_STREQ(fr->replacement.c_str(), "test.conv_bn_silu");
    DEBUG_EXPECT_TRUE(static_cast<bool>(fr->weight_transform));
    DEBUG_EXPECT_TRUE(static_cast<bool>(fr->validate));

    const std::string v_after_fusion = reg.rule_set_version();
    DEBUG_EXPECT_TRUE(v_after_fusion != v_after_op);

    // 快照含新条目
    DEBUG_EXPECT_TRUE(reg.snapshot().find("test.conv2d") != std::string::npos);
    DEBUG_EXPECT_TRUE(reg.snapshot().find("fuse_conv_bn_silu") != std::string::npos);
    std::cout << "[ruleset] empty=" << v_empty << " op=" << v_after_op
              << " fusion=" << v_after_fusion << std::endl;
}

// ── 重复注册 / 空键确定性拒绝 ───────────────────────────────────────────────
DEBUG_TEST(ir_registry, duplicate_registration_rejected) {
    Registry reg;
    DEBUG_ASSERT_TRUE(reg.register_operator(make_conv_desc()).ok());

    auto dup = reg.register_operator(make_conv_desc());
    DEBUG_EXPECT_FALSE(dup.ok());
    DEBUG_EXPECT_EQ(static_cast<int>(dup.error()),
                    static_cast<int>(mylib::error_code::already_exists));

    auto empty_key = reg.register_fusion(registry::FusionRule{});
    DEBUG_EXPECT_FALSE(empty_key.ok());
    DEBUG_EXPECT_EQ(static_cast<int>(empty_key.error()),
                    static_cast<int>(mylib::error_code::invalid_argument));

    auto dup_bridge = reg.register_bridge({"br_x", "d"});
    DEBUG_ASSERT_TRUE(dup_bridge.ok());
    auto dup_bridge2 = reg.register_bridge({"br_x", "d2"});
    DEBUG_EXPECT_FALSE(dup_bridge2.ok());
}

// ── RuleSetVersion：内容变则变、顺序无关、同内容同版本（C12） ──────────────
DEBUG_TEST(ir_registry, ruleset_version_deterministic) {
    // 顺序 A：op → fusion → task kind
    Registry a;
    DEBUG_ASSERT_TRUE(a.register_operator(make_conv_desc()).ok());
    DEBUG_ASSERT_TRUE(a.register_fusion(make_cbs_rule()).ok());
    DEBUG_ASSERT_TRUE(a.register_task_kind({"detect", "detection"}).ok());

    // 顺序 B：task kind → fusion → op（登记顺序不同，内容相同）
    Registry b;
    DEBUG_ASSERT_TRUE(b.register_task_kind({"detect", "detection"}).ok());
    DEBUG_ASSERT_TRUE(b.register_fusion(make_cbs_rule()).ok());
    DEBUG_ASSERT_TRUE(b.register_operator(make_conv_desc()).ok());

    DEBUG_EXPECT_TRUE(a.rule_set_version() == b.rule_set_version());
    DEBUG_EXPECT_TRUE(a.snapshot() == b.snapshot());

    // 内容变化（改一个字段）⇒ 版本变化
    Registry c;
    auto desc = make_conv_desc();
    desc.version = 2;
    DEBUG_ASSERT_TRUE(c.register_operator(desc).ok());
    DEBUG_EXPECT_TRUE(c.rule_set_version() != a.rule_set_version());

    // 快照不含指针样式（C12：只覆盖确定性字段）
    DEBUG_EXPECT_TRUE(a.snapshot().find("0x") == std::string::npos);
    std::cout << "[ruleset] A=" << a.rule_set_version()
              << " B=" << b.rule_set_version()
              << " C=" << c.rule_set_version() << std::endl;
}

// ── 六类登记项全部可查（算子/融合/子图模板/task kind/bridge/processor） ─────
DEBUG_TEST(ir_registry, all_entry_kinds_registered) {
    Registry reg;

    DEBUG_ASSERT_TRUE(reg.register_operator(make_conv_desc()).ok());
    DEBUG_ASSERT_TRUE(reg.register_fusion(make_cbs_rule()).ok());

    registry::SubgraphTemplate tmpl;
    tmpl.name = "c2f_block";
    tmpl.pattern = {"test.conv2d", "test.c2f_inner"};
    tmpl.expansion = {"test.conv2d", "test.bottleneck", "test.concat"};
    tmpl.description = "c2f expansion";
    DEBUG_ASSERT_TRUE(reg.register_subgraph(std::move(tmpl)).ok());

    DEBUG_ASSERT_TRUE(reg.register_task_kind({"kpt", "keypoint task"}).ok());

    registry::BridgeDesc br;
    br.key = "layout.image_to_sequence";
    br.description = "nchw -> sequence";
    br.from_layout = Layout::nchw;
    br.to_layout = Layout::sequence;
    br.from_space = BitmapSpace::channel;
    br.to_space = BitmapSpace::gemm;
    DEBUG_ASSERT_TRUE(reg.register_bridge(std::move(br)).ok());

    DEBUG_ASSERT_TRUE(
        reg.register_processor({"test.nms", false, "greedy nms"}).ok());

    // 查找
    DEBUG_EXPECT_TRUE(reg.find_operator("test.conv2d") != nullptr);
    DEBUG_EXPECT_TRUE(reg.find_fusion("fuse_conv_bn_silu") != nullptr);
    DEBUG_EXPECT_TRUE(reg.find_subgraph("c2f_block") != nullptr);
    DEBUG_EXPECT_TRUE(reg.find_task_kind("kpt") != nullptr);
    DEBUG_EXPECT_TRUE(reg.find_bridge("layout.image_to_sequence") != nullptr);
    DEBUG_EXPECT_TRUE(reg.find_processor("test.nms") != nullptr);

    // 未命中为 nullptr
    DEBUG_EXPECT_TRUE(reg.find_operator("nope") == nullptr);
    DEBUG_EXPECT_TRUE(reg.find_bridge("nope") == nullptr);

    // operator_keys 按名升序
    auto keys = reg.operator_keys();
    DEBUG_EXPECT_EQ(keys.size(), static_cast<std::size_t>(1));

    // 快照覆盖六类
    const std::string snap = reg.snapshot();
    DEBUG_EXPECT_TRUE(snap.find("c2f_block") != std::string::npos);
    DEBUG_EXPECT_TRUE(snap.find("\"kpt\"") != std::string::npos);
    DEBUG_EXPECT_TRUE(snap.find("layout.image_to_sequence") != std::string::npos);
    DEBUG_EXPECT_TRUE(snap.find("test.nms") != std::string::npos);

    // 全局注册表不被局部实例污染（实例隔离）
    DEBUG_EXPECT_TRUE(Registry::global().find_operator("test.conv2d") == nullptr);
}

// ── 哲学修复轮 R2（方案 §9.3）：shared_state 契约 + 快照中性 ─────────────────
// ① 缺省 shared_state=false；② 声明 true 但无 shared_state_contract ⇒ 注册期
// 确定性拒绝 V3C1024；③ 声明 true 带契约 ⇒ 通过注册校验且字段可查；
// ④ R1/R2 新增字段（block_kernel_kind / shared_state*）不进 RuleSetVersion 快照
// （否则规则集段会进 plan_hash，破坏 T2 基线 dc1972e3b1876bbb）。
DEBUG_TEST(ir_registry, shared_state_contract_required) {
    // ① 缺省 false
    const registry::OperatorDesc def = make_conv_desc();
    DEBUG_EXPECT_FALSE(def.shared_state);
    DEBUG_EXPECT_TRUE(def.shared_state_contract.empty());
    DEBUG_EXPECT_TRUE(def.block_kernel_kind.empty());

    // ② 声明 true 无契约 ⇒ 拒绝（且不落库）
    Registry reg;
    auto bad = make_conv_desc();
    bad.shared_state = true;
    auto r = reg.register_operator(bad);
    DEBUG_EXPECT_FALSE(r.ok());
    if (!r.ok()) {
        std::cout << "[shared_state] rejected: " << r.message() << std::endl;
        DEBUG_EXPECT_TRUE(r.message().find("V3C1024") != std::string::npos);
    }
    DEBUG_EXPECT_TRUE(reg.find_operator("test.conv2d") == nullptr);

    // ③ 声明 true 带契约 ⇒ 通过注册校验
    Registry reg2;
    auto good = make_conv_desc();
    good.shared_state = true;
    good.shared_state_contract = "每实例单飞行；跨实例只读权重，不共享可变缓存";
    DEBUG_ASSERT_TRUE(reg2.register_operator(good).ok());
    const registry::OperatorDesc* op = reg2.find_operator("test.conv2d");
    DEBUG_ASSERT_TRUE(op != nullptr);
    if (op) {
        DEBUG_EXPECT_TRUE(op->shared_state);
        DEBUG_EXPECT_STREQ(op->shared_state_contract.c_str(),
                           "每实例单飞行；跨实例只读权重，不共享可变缓存");
    }

    // ④ 新字段不进快照 ⇒ RuleSetVersion 与未声明时逐字节相同
    Registry base;
    DEBUG_ASSERT_TRUE(base.register_operator(make_conv_desc()).ok());
    Registry with_new;
    auto d = make_conv_desc();
    d.block_kernel_kind = "conv2d";
    d.shared_state = true;
    d.shared_state_contract = "契约文本";
    DEBUG_ASSERT_TRUE(with_new.register_operator(d).ok());
    DEBUG_EXPECT_STREQ(with_new.rule_set_version().c_str(),
                       base.rule_set_version().c_str());
    DEBUG_EXPECT_STREQ(with_new.snapshot().c_str(), base.snapshot().c_str());
    std::cout << "[shared_state] base=" << base.rule_set_version()
              << " with_new=" << with_new.rule_set_version() << std::endl;
}

int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}
