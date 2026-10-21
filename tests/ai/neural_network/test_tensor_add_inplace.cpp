// test_tensor_add_inplace.cpp - P1-B merge 去深拷贝单测
// 覆盖（2026-10-20 Phase 1-P1-B）：
// - Tensor::add_inplace vs Tensor::add 逐元素位级相等（同序累加前提）
// - 形状不符拒绝：与 add 同条件（含同元数异形状 {2,3} vs {3,2}——旧守卫
//   「形状不同 且 元数不同」会误放行的回归锚），且失败后左值零变异
// - TensorRouter::get_cpu_mut 谓词与 get_as_cpu 的 CPU 命中分支对齐
//   （存在且 size()>0 才命中；空条目/缺失返回 nullptr 走旧值语义路径）

#include "debug/test.hpp"
#include "AI/neural_network/core/tensor.h"
#include "AI/neural_network/runtime/tensor_router.h"

#include <cstring>
#include <vector>

using AI::neural_network::Tensor;
using AI::neural_network::runtime::TensorRouter;

namespace {

// 位级比较（memcmp：NaN/±0/舍入差异全部可见，优于 ==）
bool bitwise_equal(const Tensor& a, const Tensor& b) {
    if (a.shape() != b.shape() || a.size() != b.size()) return false;
    if (a.size() == 0) return true;
    return std::memcmp(a.data(), b.data(), a.size() * sizeof(float)) == 0;
}

// 确定性伪随机位型浮点（LCG 填尾数位，含亚正规/精度损失敏感值）
Tensor make_pattern(const std::vector<size_t>& shape, uint32_t seed) {
    Tensor t(shape);
    uint32_t s = seed;
    for (size_t i = 0; i < t.size(); ++i) {
        s = s * 1664525u + 1013904223u;
        // 取高 24 位做 mantissa 扰动 + 交替符号 + 量纲缩放（触发舍入差）
        float mag = static_cast<float>(s >> 8) / 8388608.0f;  // [0,2)
        float v = (s & 1u) ? mag : -mag;
        if (i % 7 == 0) v *= 1.0e-8f;   // 亚精度量级：+ 后可能被吞
        if (i % 11 == 0) v = v * 1.0e8f + 1.0e7f;  // 大量纲：暴露顺序敏感
        t.data()[i] = v;
    }
    return t;
}

}  // namespace

class tensor_add_inplace_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {}
    void tear_down() override {}
};

// ==============================================================================
// add_inplace vs add：逐元素位级相等（多形状 / 多种子）
// ==============================================================================

DEBUG_TEST_F(tensor_add_inplace_fixture, add_inplace_vs_add_bitwise) {
    const std::vector<std::vector<size_t>> shapes = {
        {4, 5}, {37}, {2, 3, 4}, {128, 64},
    };
    for (size_t si = 0; si < shapes.size(); ++si) {
        Tensor a = make_pattern(shapes[si], 0x9E3779B9u + static_cast<uint32_t>(si));
        Tensor b = make_pattern(shapes[si], 0x85EBCA6Bu + static_cast<uint32_t>(si));
        const Tensor a0 = a;  // 拷贝基线（兼作 add 不改左值的对照）

        auto ref_r = a0.add(b);
        DEBUG_EXPECT_TRUE(ref_r.ok());
        DEBUG_EXPECT_TRUE(bitwise_equal(a0, a));  // add 不改左值

        auto ip_r = a.add_inplace(b);
        DEBUG_EXPECT_TRUE(ip_r.ok());
        DEBUG_EXPECT_TRUE(bitwise_equal(a, ref_r.value()));
    }
}

// ==============================================================================
// add_inplace vs add：连续多次累加位级相等（merge 点重复合并形态）
// ==============================================================================

DEBUG_TEST_F(tensor_add_inplace_fixture, sequential_accumulation_parity) {
    Tensor base = make_pattern({16, 16}, 12345u);
    Tensor via_add = base;
    Tensor via_inplace = base;
    for (uint32_t k = 0; k < 5; ++k) {
        Tensor part = make_pattern({16, 16}, 6789u + k);
        auto r = via_add.add(part);
        DEBUG_EXPECT_TRUE(r.ok());
        via_add = r.value();
        DEBUG_EXPECT_TRUE(via_inplace.add_inplace(part).ok());
        DEBUG_EXPECT_TRUE(bitwise_equal(via_add, via_inplace));
    }
}

// ==============================================================================
// 形状不符拒绝：与 add 同条件（含同元数异形状），且失败零变异
// ==============================================================================

DEBUG_TEST_F(tensor_add_inplace_fixture, shape_mismatch_rejected_no_mutation) {
    // ① 同元数异形状 {2,3} vs {3,2}——旧守卫（形状不同 AND 元数不同）会放行，
    //    收紧后必须拒绝（与 add 一致；P1-B 位级正确前提的回归锚）
    {
        Tensor a = make_pattern({2, 3}, 1u);
        Tensor b = make_pattern({3, 2}, 2u);
        const Tensor a0 = a;
        DEBUG_EXPECT_FALSE(a.add(b).ok());
        auto r = a.add_inplace(b);
        DEBUG_EXPECT_FALSE(r.ok());
        DEBUG_EXPECT_TRUE(bitwise_equal(a, a0));  // 失败零变异
    }
    // ② 异元数异形状 {4} vs {2,2}
    {
        Tensor a = make_pattern({4}, 3u);
        Tensor b = make_pattern({2, 2}, 4u);
        const Tensor a0 = a;
        DEBUG_EXPECT_FALSE(a.add(b).ok());
        DEBUG_EXPECT_FALSE(a.add_inplace(b).ok());
        DEBUG_EXPECT_TRUE(bitwise_equal(a, a0));
    }
    // ③ 空张量 vs 非空（左空）
    {
        Tensor a;  // shape {} / size 0
        Tensor b = make_pattern({3}, 5u);
        DEBUG_EXPECT_FALSE(a.add(b).ok());
        DEBUG_EXPECT_FALSE(a.add_inplace(b).ok());
        DEBUG_EXPECT_EQ(a.size(), size_t{0});
    }
    // ④ 形状相同必然放行（守卫不误伤）
    {
        Tensor a = make_pattern({2, 2}, 6u);
        Tensor b = make_pattern({2, 2}, 7u);
        DEBUG_EXPECT_TRUE(a.add_inplace(b).ok());
    }
}

// ==============================================================================
// get_cpu_mut 谓词与 get_as_cpu 的 CPU 命中分支对齐（生产 merge 分支选择锚）
// ==============================================================================

DEBUG_TEST_F(tensor_add_inplace_fixture, get_cpu_mut_predicate_parity) {
    TensorRouter router;

    // ① 缺失 → nullptr，get_as_cpu 返回空
    DEBUG_EXPECT_TRUE(router.get_cpu_mut("ghost") == nullptr);
    DEBUG_EXPECT_EQ(router.get_as_cpu("ghost").size(), size_t{0});

    // ② 非空条目 → 命中；经指针原地累加后 get/get_as_cpu 同步可见（位级）
    Tensor grad = make_pattern({2, 3}, 42u);
    router.store("up", grad);
    Tensor* mut = router.get_cpu_mut("up");
    DEBUG_EXPECT_TRUE(mut != nullptr);
    Tensor part = make_pattern({2, 3}, 43u);
    DEBUG_EXPECT_TRUE(mut->add_inplace(part).ok());
    auto ref = router.get_as_cpu("up");  // 命中 CPU 分支（非下载）
    DEBUG_EXPECT_TRUE(bitwise_equal(ref, grad.add(part).value()));
    DEBUG_EXPECT_TRUE(bitwise_equal(router.get("up"), ref));

    // ③ size()==0 空条目 → nullptr（与 get_as_cpu 跳过空条目的谓词一致）
    router.store("empty", Tensor{});
    DEBUG_EXPECT_TRUE(router.get_cpu_mut("empty") == nullptr);
    DEBUG_EXPECT_EQ(router.get_as_cpu("empty").size(), size_t{0});

    // ④ 空条目存在不影响 has（反向路径「已有梯度」门语义不变）
    DEBUG_EXPECT_TRUE(router.has("empty"));
    DEBUG_EXPECT_TRUE(router.has("up"));
}

// ==============================================================================
// main 入口
// ==============================================================================

int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}
