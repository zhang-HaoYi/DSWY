// test_ir_hash.cpp - V3 IR 规范化序列化确定性 / 跨进程同 hash（T1 质量门 1）
//
// 覆盖：
//   - 同一逻辑 IR（构造顺序不同）⇒ 同 dump、同 hash
//   - 任一确定性字段改动 ⇒ hash 改变
//   - 跨进程：本 exe 支持 `--emit-hash` 打印固定 fixture IR 的规范化 hash；
//     由两次独立进程运行比对（见 t1_v3_logs 下的运行实录），并在用例内
//     以「重新构造 + 重新序列化」等价证明覆盖进程内路径
//   - C12：dump 不含时间戳/指针样式内容（0x 前缀十六进制地址串）

#include "debug/test.hpp"

#include "AI/neural_network/v3/ir/hash.h"
#include "AI/neural_network/v3/ir/ir.h"
#include "AI/neural_network/v3/ir/serialize.h"

#include <cstdint>
#include <iostream>
#include <limits>
#include <string>

using namespace AI::neural_network::v3;

namespace {

// 与 test_ir_model 相同结构的最小确定性 fixture（独立构造 ⇒ 不共享状态）
Ir build_fixture() {
    Value v_input;
    v_input.name = "input0";
    v_input.kind = ValueKind::input;
    v_input.dtype = DType::f32;
    v_input.shape = {1, 3, 32, 32};
    v_input.layout = Layout::nchw;

    Value v_conv;
    v_conv.name = "conv_out";
    v_conv.kind = ValueKind::activation;
    v_conv.dtype = DType::f32;
    v_conv.shape = {1, 8, 32, 32};
    v_conv.layout = Layout::nchw;
    v_conv.bitmap_space = BitmapSpace::channel;

    Value v_out;
    v_out.name = "out0";
    v_out.kind = ValueKind::activation;
    v_out.dtype = DType::f32;
    v_out.shape = {1, 80, 100};
    v_out.layout = Layout::nchw;
    v_out.bitmap_space = BitmapSpace::channel;

    Node n_conv;
    n_conv.name = "conv1";
    n_conv.op_key = "test.conv2d";
    n_conv.inputs = {{"input", "input0"}};
    n_conv.outputs = {{"output", "conv_out"}};
    n_conv.params = {{"out_channels", std::int64_t{8}},
                     {"kernel", std::int64_t{3}},
                     {"stride", std::int64_t{1}},
                     {"pad", std::int64_t{1}},
                     {"alpha", 0.25},                       // double
                     {"act", std::string("silu")},          // string
                     {"bias", true},                        // bool
                     {"layers", std::vector<std::int64_t>{1, 2, 3}},
                     {"scales", std::vector<double>{0.5, 1.5}}};

    Node n_head;
    n_head.name = "head1";
    n_head.op_key = "test.head";
    n_head.inputs = {{"input", "conv_out"}};
    n_head.outputs = {{"output", "out0"}};
    n_head.params = {{"nc", std::int64_t{80}}};

    Task task;
    task.name = "detect";
    task.kind = "detect";
    task.outputs = {"out0"};
    task.head_spec = {{"nc", std::int64_t{80}}};
    task.post_processor = "test.nms";
    task.metrics = {"map", "f1"};

    Ir ir;
    ir.name = "t1_hash_fixture";
    ir.values = {std::move(v_input), std::move(v_conv), std::move(v_out)};
    ir.nodes = {std::move(n_conv), std::move(n_head)};
    ir.tasks.push_back(std::move(task));
    ir.outputs = {"out0"};
    ir.rebuild_connectivity();
    return ir;
}

// 逆序构造同一逻辑 IR：集合字段顺序不同 ⇒ 规范化后必须同 hash
Ir build_fixture_reversed() {
    Ir ir = build_fixture();
    // 逆序 values / nodes / tasks（outputs 语义序不动）
    std::vector<Value> vs;
    for (auto it = ir.values.rbegin(); it != ir.values.rend(); ++it) {
        vs.push_back(std::move(*it));
    }
    ir.values = std::move(vs);
    std::vector<Node> ns;
    for (auto it = ir.nodes.rbegin(); it != ir.nodes.rend(); ++it) {
        ns.push_back(std::move(*it));
    }
    ir.nodes = std::move(ns);
    std::vector<Task> ts;
    for (auto it = ir.tasks.rbegin(); it != ir.tasks.rend(); ++it) {
        ts.push_back(std::move(*it));
    }
    ir.tasks = std::move(ts);
    ir.rebuild_connectivity();
    return ir;
}

}  // namespace

// ── 规范化：构造顺序不同 ⇒ 同 dump 同 hash ─────────────────────────────────
DEBUG_TEST(ir_hash, canonical_order_independent) {
    Ir a = build_fixture();
    Ir b = build_fixture_reversed();

    auto da = dump_json(a, false);
    auto db = dump_json(b, false);
    DEBUG_ASSERT_TRUE(da.ok());
    DEBUG_ASSERT_TRUE(db.ok());
    DEBUG_EXPECT_TRUE(da.value() == db.value());
    DEBUG_EXPECT_TRUE(ir_hash(a) == ir_hash(b));
    DEBUG_EXPECT_EQ(ir_hash(a).size(), static_cast<std::size_t>(16));
    std::cout << "[ir-hash] " << ir_hash(a) << std::endl;
}

// ── 任一确定性字段改动 ⇒ hash 改变（区分度） ────────────────────────────────
DEBUG_TEST(ir_hash, field_change_changes_hash) {
    const std::string base = ir_hash(build_fixture());
    DEBUG_ASSERT_EQ(base.size(), static_cast<std::size_t>(16));

    {  // 改 int 参数
        Ir ir = build_fixture();
        ir.nodes[0].params["kernel"] = std::int64_t{5};
        DEBUG_EXPECT_TRUE(ir_hash(ir) != base);
    }
    {  // 改形状
        Ir ir = build_fixture();
        ir.values[1].shape = {1, 16, 32, 32};
        DEBUG_EXPECT_TRUE(ir_hash(ir) != base);
    }
    {  // 改 bitmap space
        Ir ir = build_fixture();
        ir.values[1].bitmap_space = BitmapSpace::spatial;
        DEBUG_EXPECT_TRUE(ir_hash(ir) != base);
    }
    {  // 改 schema_version
        Ir ir = build_fixture();
        ir.schema_version = kIrSchemaVersion + 1;
        DEBUG_EXPECT_TRUE(ir_hash(ir) != base);
    }
    {  // 改 outputs 声明序（语义字段）
        Ir ir = build_fixture();
        ir.outputs.push_back("conv_out");
        DEBUG_EXPECT_TRUE(ir_hash(ir) != base);
    }
    {  // 改 task metrics
        Ir ir = build_fixture();
        ir.tasks[0].metrics.push_back("recall");
        DEBUG_EXPECT_TRUE(ir_hash(ir) != base);
    }
    {  // 改 double 参数
        Ir ir = build_fixture();
        ir.nodes[0].params["alpha"] = 0.75;
        DEBUG_EXPECT_TRUE(ir_hash(ir) != base);
    }
    {  // 改字符串参数
        Ir ir = build_fixture();
        ir.nodes[0].params["act"] = std::string("relu");
        DEBUG_EXPECT_TRUE(ir_hash(ir) != base);
    }
}

// ── 进程内等价证明：独立构造 + 独立序列化 ⇒ 同 hash（跨进程的进程内镜像） ──
DEBUG_TEST(ir_hash, independent_rebuild_same_hash) {
    std::string h1;
    std::string h2;
    for (int i = 0; i < 2; ++i) {
        Ir ir = build_fixture();
        auto d = dump_json(ir, false);
        DEBUG_ASSERT_TRUE(d.ok());
        // dump 再解析再 dump：往返稳定
        auto p = parse_json(d.value());
        DEBUG_ASSERT_TRUE(p.ok());
        auto d2 = dump_json(p.value(), false);
        DEBUG_ASSERT_TRUE(d2.ok());
        DEBUG_EXPECT_TRUE(d.value() == d2.value());
        (i == 0 ? h1 : h2) = ir_hash(p.value());
    }
    DEBUG_EXPECT_TRUE(h1 == h2);
    DEBUG_EXPECT_TRUE(h1 == ir_hash(build_fixture()));
}

// ── C12：dump 无时间戳 / 无指针地址样式 ────────────────────────────────────
DEBUG_TEST(ir_hash, no_nondeterministic_content) {
    Ir ir = build_fixture();
    auto d = dump_json(ir, true);
    DEBUG_ASSERT_TRUE(d.ok());
    // 指针样式：0x 后跟十六进制（地址泄漏会命中）
    DEBUG_EXPECT_TRUE(d.value().find("0x") == std::string::npos);
    // 时间戳样式（ISO8601 或 unix 秒级数字出现在字符串里不作断言，
    // 但 key 名里不得出现 time / timestamp）
    DEBUG_EXPECT_TRUE(d.value().find("timestamp") == std::string::npos);
    DEBUG_EXPECT_TRUE(d.value().find("\"time") == std::string::npos);
}

// ── 非有限浮点：序列化确定性拒绝 ────────────────────────────────────────────
DEBUG_TEST(ir_hash, nonfinite_param_rejected) {
    Ir ir = build_fixture();
    ir.nodes[0].params["alpha"] = std::numeric_limits<double>::quiet_NaN();
    auto d = dump_json(ir, false);
    DEBUG_EXPECT_FALSE(d.ok());
    DEBUG_EXPECT_EQ(static_cast<int>(d.error()),
                    static_cast<int>(mylib::error_code::serialization_error));
    // ir_hash 对不可序列化 IR 返回空串
    DEBUG_EXPECT_TRUE(ir_hash(ir).empty());
}

// ── fnv1a64 自身确定性金标 ──────────────────────────────────────────────────
DEBUG_TEST(ir_hash, fnv1a64_golden) {
    // 标准 FNV-1a 64 位测试向量（空串 / "a"）
    DEBUG_EXPECT_EQ(fnv1a64(""), 14695981039346656037ULL);
    DEBUG_EXPECT_EQ(fnv1a64("a"), 0xaf63dc4c8601ec8cULL);
    DEBUG_EXPECT_STREQ(fnv1a64_hex("").c_str(), "cbf29ce484222325");
}

// ── 跨进程模式入口：`--emit-hash` 打印 fixture hash 后退出 ──────────────────
// 用法：test_ir_hash --emit-hash > file1；再开独立进程跑一次 > file2；
//       比对两文件（实录见 t1_v3_logs\hash_crossproc_*.txt）。
int main(int argc, char** argv) {
    for (int i = 1; i < argc; ++i) {
        if (std::string(argv[i]) == "--emit-hash") {
            Ir ir = build_fixture();
            std::cout << "IR_HASH=" << ir_hash(ir) << std::endl;
            auto d = dump_json(ir, false);
            std::cout << "DUMP_OK=" << (d.ok() ? 1 : 0) << std::endl;
            return 0;
        }
    }
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}
