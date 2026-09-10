// test_layout_adaptor.cpp - 布局转换算子数值正确性与 DAG 自动插入测试
// 验证：
//   - image→seq：NCHW [B,C,H,W] → [B,T,C] 转置正确性（手算对拍）
//   - seq→image：与 image→seq 互逆
//   - 前向/反向形状正确
//   - DAG 在布局不兼容的边上自动插入适配器并可前向

#include "debug/test.hpp"
#include "AI/neural_network/core/tensor.h"
#include "AI/neural_network/core/layout.h"
#include "AI/neural_network/operators/layout_adaptor_operator.h"
#include "AI/neural_network/runtime/dag_builder.h"
#include "AI/neural_network/registry/builtin_registry.h"

#include <vector>
#include <iostream>
#include <cmath>
#include <queue>

using namespace AI::neural_network;

class layout_adaptor_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {}
    void tear_down() override {}
};

// ==============================================================================
// 测试 1：image→seq 数值正确（[1,2,2,3] → [1,6,2]，NCHW→[B,T,C] 转置）
// ==============================================================================
DEBUG_TEST_F(layout_adaptor_fixture, image_to_seq_transpose) {
    // 输入 NCHW [B=1,C=2,H=2,W=3]，扁平值 0..11
    std::vector<float> x(12);
    for (size_t i = 0; i < x.size(); ++i) x[i] = static_cast<float>(i);
    Tensor input({1, 2, 2, 3}, x);   // [1,2,2,3]

    operators::LayoutAdaptorOperator op(operators::LayoutAdaptorKind::IMAGE_TO_SEQ);
    auto fwd = op.forward(input);
    DEBUG_EXPECT_TRUE(fwd.ok());
    auto& out = fwd.value();

    // 输出形状 [1, T=6, C=2]
    DEBUG_EXPECT_EQ(out.ndim(), static_cast<size_t>(3));
    DEBUG_EXPECT_EQ(out.dim(0), static_cast<size_t>(1));
    DEBUG_EXPECT_EQ(out.dim(1), static_cast<size_t>(6));
    DEBUG_EXPECT_EQ(out.dim(2), static_cast<size_t>(2));

    // 期望 out[b][t][c] = in[b*C*H*W + c*H*W + t]（C=2,H*W=6）
    // 逐一校验
    const float* o = out.data();
    for (int t = 0; t < 6; ++t) {
        for (int c = 0; c < 2; ++c) {
            float expected = x[static_cast<size_t>(c) * 6 + t];
            DEBUG_EXPECT_FLOAT_EQ(expected, o[t * 2 + c], 1e-5f);
        }
    }
}

// ==============================================================================
// 测试 2：seq→image 与 image→seq 互逆
// ==============================================================================
DEBUG_TEST_F(layout_adaptor_fixture, seq_to_image_inverse) {
    std::vector<float> x(12);
    for (size_t i = 0; i < x.size(); ++i) x[i] = static_cast<float>(i);
    Tensor input({1, 2, 2, 3}, x);

    operators::LayoutAdaptorOperator i2s(operators::LayoutAdaptorKind::IMAGE_TO_SEQ);
    auto seq = i2s.forward(input);
    DEBUG_EXPECT_TRUE(seq.ok());

    // seq→image，spatial={H=2,W=3}
    operators::LayoutAdaptorOperator s2i(operators::LayoutAdaptorKind::SEQ_TO_IMAGE);
    OperatorConfig cfg;
    cfg.type = "_layout_adaptor_seq_to_image";
    cfg.params["spatial"] = std::vector<int>{2, 3};
    auto setup_r = s2i.setup(cfg);
    DEBUG_EXPECT_TRUE(setup_r.ok());

    auto back = s2i.forward(seq.value());
    DEBUG_EXPECT_TRUE(back.ok());
    auto& out = back.value();

    DEBUG_EXPECT_EQ(out.ndim(), static_cast<size_t>(4));
    DEBUG_EXPECT_EQ(out.dim(0), static_cast<size_t>(1));
    DEBUG_EXPECT_EQ(out.dim(1), static_cast<size_t>(2));
    DEBUG_EXPECT_EQ(out.dim(2), static_cast<size_t>(2));
    DEBUG_EXPECT_EQ(out.dim(3), static_cast<size_t>(3));

    // 应与原始输入一致（逐元素）
    for (size_t i = 0; i < x.size(); ++i) {
        DEBUG_EXPECT_FLOAT_EQ(x[i], out.data()[i], 1e-5f);
    }
}

// ==============================================================================
// 测试 3：前向/反向形状保持（image↔seq 双向，含 seq→image 反向）
// ==============================================================================
DEBUG_TEST_F(layout_adaptor_fixture, forward_backward_shapes) {
    std::vector<float> x(24);
    for (size_t i = 0; i < x.size(); ++i) x[i] = static_cast<float>(i) * 0.1f;
    Tensor input({2, 3, 2, 2}, x);   // [B=2,C=3,H=2,W=2]

    // image→seq 反向
    operators::LayoutAdaptorOperator i2s(operators::LayoutAdaptorKind::IMAGE_TO_SEQ);
    auto fwd = i2s.forward(input);
    DEBUG_EXPECT_TRUE(fwd.ok());
    std::vector<float> g(fwd.value().size(), 1.0f);
    Tensor grad(fwd.value().shape(), g);
    auto bwd = i2s.backward(grad);
    DEBUG_EXPECT_TRUE(bwd.ok());
    DEBUG_EXPECT_EQ(bwd.value().ndim(), static_cast<size_t>(4));
    DEBUG_EXPECT_EQ(bwd.value().dim(0), static_cast<size_t>(2));
    DEBUG_EXPECT_EQ(bwd.value().dim(1), static_cast<size_t>(3));
    DEBUG_EXPECT_EQ(bwd.value().dim(2), static_cast<size_t>(2));
    DEBUG_EXPECT_EQ(bwd.value().dim(3), static_cast<size_t>(2));

    // seq→image 反向：input [B=1,T=4,C=3]
    std::vector<float> xs({1.0f, 2.0f, 3.0f, 4.0f, 5.0f, 6.0f,
                           7.0f, 8.0f, 9.0f, 10.0f, 11.0f, 12.0f});
    Tensor seq_in({1, 4, 3}, xs);
    operators::LayoutAdaptorOperator s2i(operators::LayoutAdaptorKind::SEQ_TO_IMAGE);
    OperatorConfig scfg;
    scfg.type = "_layout_adaptor_seq_to_image";
    scfg.params["spatial"] = std::vector<int>{2, 2};
    DEBUG_EXPECT_TRUE(s2i.setup(scfg).ok());
    auto sf = s2i.forward(seq_in);
    DEBUG_EXPECT_TRUE(sf.ok());
    std::vector<float> sg(sf.value().size(), 1.0f);
    Tensor sgrad(sf.value().shape(), sg);
    auto sb = s2i.backward(sgrad);
    DEBUG_EXPECT_TRUE(sb.ok());
    DEBUG_EXPECT_EQ(sb.value().ndim(), static_cast<size_t>(3));
    DEBUG_EXPECT_EQ(sb.value().dim(0), static_cast<size_t>(1));
    DEBUG_EXPECT_EQ(sb.value().dim(1), static_cast<size_t>(4));
    DEBUG_EXPECT_EQ(sb.value().dim(2), static_cast<size_t>(3));
}

// ==============================================================================
// 测试 4：seq→image 缺少 spatial 应失败
// ==============================================================================
DEBUG_TEST_F(layout_adaptor_fixture, seq_to_image_missing_spatial_fails) {
    std::vector<float> x(12, 1.0f);
    Tensor seq_in({1, 4, 3}, x);
    operators::LayoutAdaptorOperator s2i(operators::LayoutAdaptorKind::SEQ_TO_IMAGE);
    auto f = s2i.forward(seq_in);
    DEBUG_EXPECT_FALSE(f.ok());
}

// ==============================================================================
// 测试 5：DAG 自动插入适配器并可前向（image→image_to_seq→attention→seq_to_image→conv2d）
// ==============================================================================
DEBUG_TEST_F(layout_adaptor_fixture, dag_auto_insert_adaptors) {
    // 构建 config：input(image)→attention(seq)→conv2d(image)
    NetworkConfig cfg;
    cfg.name = "layout_adapt";
    cfg.version = "1.0";
    // conv2d 携带 "spatial" 供自动插入的 seq→image 适配器使用
    cfg.operators = {
        {"attention", {{"embed_dim", 4}, {"num_heads", 2}}, "attn"},
        {"conv2d",    {{"in_channels", 4}, {"out_channels", 4},
                       {"kernel_size", 1}, {"stride", 1}, {"padding", 0},
                       {"spatial", std::vector<int>{2, 2}}}, "conv"}
    };
    cfg.connections = {
        {"input", "attn"},
        {"attn", "conv"}
    };

    auto build = runtime::DAGBuilder::build(cfg);
    if (!build.ok()) {
        std::cerr << "DAGBuilder::build 失败: " << build.message() << std::endl;
    }
    DEBUG_EXPECT_TRUE(build.ok());
    auto& dag = build.value();

    // 原始 2 算子 + 2 个适配器
    DEBUG_EXPECT_EQ(dag->operators.size(), static_cast<size_t>(4));
    // 校验适配器类型存在
    bool has_i2s = false, has_s2i = false;
    for (const auto& nm : dag->operator_names) {
        if (nm.find("_layout_adaptor_image_to_seq") != std::string::npos) has_i2s = true;
        if (nm.find("_layout_adaptor_seq_to_image") != std::string::npos) has_s2i = true;
    }
    DEBUG_EXPECT_TRUE(has_i2s);
    DEBUG_EXPECT_TRUE(has_s2i);

    // 注入 image 输入并手动按依赖拓扑执行前向
    Tensor img({1, 4, 2, 2});
    int idx = 0;
    for (auto& v : img.values()) v = static_cast<float>((idx++ % 5)) * 0.1f;
    dag->router.store("input", img);

    // 手动 Kahn 拓扑执行（含并发未就绪场景下依赖驱动）
    const size_t n = dag->scheduler->node_count();
    std::vector<size_t> indeg(n, 0);
    std::vector<std::vector<size_t>> adj(n);
    for (size_t i = 0; i < n; ++i) {
        for (int d : dag->scheduler->node(static_cast<int>(i))->dependencies()) {
            indeg[i]++;
            adj[static_cast<size_t>(d)].push_back(i);
        }
    }
    std::queue<size_t> q;
    for (size_t i = 0; i < n; ++i) if (indeg[i] == 0) q.push(i);
    while (!q.empty()) {
        size_t i = q.front(); q.pop();
        auto node = dag->scheduler->node(static_cast<int>(i));
        if (node->prepare_fn()) node->prepare_fn()(static_cast<int>(i));
        for (size_t j : adj[i]) if (--indeg[j] == 0) q.push(j);
    }

    // 读取最终算子输出（conv，[B=1,C=4,H=2,W=2]），应存在且尺寸正确
    DEBUG_EXPECT_TRUE(dag->router.has("conv"));
    const auto& final_out = dag->router.get("conv");
    DEBUG_EXPECT_EQ(final_out.size(), static_cast<size_t>(1 * 4 * 2 * 2));
}

// ==============================================================================
// 测试 6：配置默认值（DatasetConfig）
// ==============================================================================
DEBUG_TEST_F(layout_adaptor_fixture, config_default_values) {
    NetworkConfig cfg;
    DEBUG_EXPECT_TRUE(cfg.dataset.type == "ndjson");            // type 默认 ndjson
    DEBUG_EXPECT_TRUE(cfg.dataset.download_images);            // download_images 默认 true
}

// ==============================================================================
// main 入口
// ==============================================================================
int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    AI::neural_network::ensure_built_in_registered();
    return debug::test::run_all_tests();
}