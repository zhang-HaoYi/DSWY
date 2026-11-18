// test_op_parity_common.h - T9 对拍框架公共件（用例私有头，不单独成 target）
//
// 方案 §6 T9 / 2026-11-15 用户裁定（C2 位级口径 + 融合容差例外）：
// - 参考实现 = v3 解释器（顺序、逐算子整节点 forward）；
// - 优化实现 = v3 并行执行器（块内核开/关、inline_policy、块划分与线程预算变化）；
// - 除「conv(+bn)(+silu) 折叠类融合」的显式容差例外外，断言一律 `memcmp==0`
//   （逐张量、逐字节；同时打印 diff 元素数 / max_abs / max ULP 供取证）；
// - 每个用例把结果登记进统一报告表（算子 / 是否位级 / max_abs / max_ulp /
//   用例数 / 结论），测试结束打印整表，任一行 FAIL ⇒ 进程非 0。
//
// 本头只放与具体算子无关的机械件：ULP 距离、输出比较、报告表、线程池初始化。
// 用例的文件名规范：test_op_parity_*.cpp。

#pragma once

#include "AI/neural_network/core/tensor.h"
#include "runtime/thread_pool.hpp"

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

namespace op_parity {

using AI::neural_network::Tensor;

// ── float 的 ULP 距离（单调整型映射：跨 0 / 负数正确） ─────────────────────
inline std::uint32_t ulp_bits(float x) {
    std::uint32_t u = 0;
    std::memcpy(&u, &x, sizeof(u));
    return (u & 0x80000000u) ? (~u + 1u) : (u | 0x80000000u);
}

inline std::uint32_t ulp_diff(float a, float b) {
    const std::uint32_t x = ulp_bits(a);
    const std::uint32_t y = ulp_bits(b);
    return x > y ? x - y : y - x;
}

struct CompareResult {
    bool bit_equal = false;        // 全部张量逐字节相等（C2 位级口径）
    std::size_t diff_elems = 0;    // 位模式不同的元素数（跨张量累加）
    std::size_t elems = 0;         // 比较元素总数
    double max_abs = 0.0;          // 最大绝对差（诊断，不参与位级断言）
    std::uint32_t max_ulp = 0;     // 最大 ULP 距离（诊断）
    bool shape_mismatch = false;
};

// 多输出逐张量逐字节比较 + 差异统计（元素数/形状不一致 ⇒ shape_mismatch）
inline CompareResult compare_outputs(const std::vector<Tensor>& got,
                                     const std::vector<Tensor>& ref) {
    CompareResult r;
    if (got.size() != ref.size()) {
        r.shape_mismatch = true;
        return r;
    }
    for (std::size_t o = 0; o < got.size(); ++o) {
        if (got[o].size() != ref[o].size()) {
            r.shape_mismatch = true;
            continue;
        }
        r.elems += got[o].size();
        if (got[o].size() == 0) continue;
        for (std::size_t i = 0; i < got[o].size(); ++i) {
            const float a = got[o].data()[i];
            const float b = ref[o].data()[i];
            if (std::memcmp(&a, &b, sizeof(float)) == 0) continue;
            ++r.diff_elems;
            const std::uint32_t u = ulp_diff(a, b);
            if (u > r.max_ulp) r.max_ulp = u;
            const double d = std::fabs(static_cast<double>(a) - static_cast<double>(b));
            if (d > r.max_abs) r.max_abs = d;
        }
    }
    r.bit_equal = !r.shape_mismatch && r.diff_elems == 0;
    return r;
}

// ── 统一报告表 ──────────────────────────────────────────────────────────────
struct Row {
    std::string op;         // 算子键（或用例类别，如 "cbs_fusion"）
    std::string case_name;  // 子档：执行配置 / 预算 / 配置类别
    bool bit_level = false; // 是否位级（memcmp 全等）
    double max_abs = 0.0;
    std::uint32_t max_ulp = 0;
    std::size_t diff_elems = 0;
    std::size_t elems = 0;
    std::size_t cases = 0;   // 本行覆盖的配置数（解释器 1 + 执行器各档）
    std::string verdict;     // PASS / FAIL / 记录（诊断档）
};

inline bool row_failed(const Row& r) {
    // 「记录」档是显式登记的非位级诊断（in-line intraop 通道 / 整网融合口径），
    // 不参与 PASS/FAIL；其余行 verdict 由用例写入。
    return r.verdict == "FAIL";
}

// 打印统一表；返回 FAIL 行数（调用方据此决定退出码）。
inline int print_report(const std::vector<Row>& rows, const char* title) {
    std::printf("\n[T9-REPORT] %s\n", title);
    std::printf(
        "[T9-REPORT] %-18s %-30s %-8s %-12s %-8s %-10s %-6s %s\n", "算子", "case",
        "位级", "max_abs", "max_ulp", "diff_elems", "用例数", "结论");
    int failed = 0;
    std::size_t total_cases = 0;
    for (const Row& r : rows) {
        if (row_failed(r)) ++failed;
        total_cases += r.cases;
        std::printf("[T9-REPORT] %-18s %-30s %-8s %-12.6g %-8u %-10llu %-6llu %s\n",
                    r.op.c_str(), r.case_name.c_str(), r.bit_level ? "YES" : "NO",
                    r.max_abs, r.max_ulp,
                    static_cast<unsigned long long>(r.diff_elems),
                    static_cast<unsigned long long>(r.cases), r.verdict.c_str());
    }
    std::printf("[T9-REPORT] rows=%llu cases=%llu failed=%d\n",
                static_cast<unsigned long long>(rows.size()),
                static_cast<unsigned long long>(total_cases), failed);
    std::fflush(stdout);
    return failed;
}

// ── 线程池（执行器复用 runtime::get_pool；不新建池、不改 init 口径） ────────
inline void ensure_pool() {
    auto& pool = ::runtime::get_pool();
    if (pool.is_initialized()) return;
    unsigned hw = std::thread::hardware_concurrency();
    if (hw == 0) hw = 4;
    // 物理核优先（与 test_executor_parity 同口径：本机 32 逻辑核 → 16）
    unsigned n = (hw >= 8) ? (hw / 2) : hw;
    pool.init(n, /*allow_expand=*/true, static_cast<std::size_t>(n) * 2);
}

}  // namespace op_parity
