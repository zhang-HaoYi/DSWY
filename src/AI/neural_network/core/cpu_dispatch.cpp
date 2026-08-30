// cpu_dispatch.cpp - CPU 能力检测和 GEMM 实现路由实现
//
// 集成 runtime::device::CpuProbe 进行 CPU 能力检测，
// 在 init() 时完成检测并缓存结果，供后续 GEMM 路由使用。

#include "AI/neural_network/core/cpu_dispatch.h"
#include "AI/neural_network/core/aligned_allocator.h"
#include "runtime/device/cpu_info.hpp"
#include "message/message.h"

#include <thread>

namespace AI::neural_network::core {

// ==============================================================================
// GemmImpl 转字符串
// ==============================================================================

const char* gemm_impl_to_string(GemmImpl impl) {
    switch (impl) {
        case GemmImpl::AUTO:   return "AUTO";
        case GemmImpl::AVX512: return "AVX-512";
        case GemmImpl::AVX2:   return "AVX2+FMA";
        case GemmImpl::SSE:    return "SSE";
        case GemmImpl::NAIVE:  return "NAIVE";
    }
    return "UNKNOWN";
}

// ==============================================================================
// CPUDispatch 单例
// ==============================================================================

CPUDispatch& CPUDispatch::instance() {
    static CPUDispatch s_instance;
    return s_instance;
}

// ==============================================================================
// 初始化
// ==============================================================================

void CPUDispatch::init() {
    if (initialized_) {
        return;  // 已初始化，跳过（保证只执行一次）
    }

    // 使用 runtime 模块的 CpuProbe 进行检测
    auto info = runtime::device::CpuProbe::query();

    // 缓存 CPU 品牌和核心数
    cpu_brand_ = info.brand.empty() ? info.vendor : info.brand;
    hw_threads_ = info.hw_threads;
    physical_cores_ = info.physical_cores;

    // 缓存指令集特性
    has_sse2_ = info.supports(runtime::device::cpu_feature::sse2);
    has_sse42_ = info.supports(runtime::device::cpu_feature::sse4_2);
    has_avx_ = info.supports(runtime::device::cpu_feature::avx);
    has_fma_ = info.supports(runtime::device::cpu_feature::fma);
    has_avx2_ = info.supports(runtime::device::cpu_feature::avx2);
    has_avx512_ = info.supports(runtime::device::cpu_feature::avx512f)
               && info.supports(runtime::device::cpu_feature::avx512vl)
               && info.supports(runtime::device::cpu_feature::avx512bw)
               && info.supports(runtime::device::cpu_feature::avx512dq);

    // 选择最佳实现
    select_best_impl();

    // 设置 SIMD 对齐值（供 aligned_allocator 使用）
    if (has_avx512_) {
        core::set_current_alignment(64);
    } else if (has_avx2_) {
        core::set_current_alignment(32);
    } else {
        core::set_current_alignment(16);
    }

    initialized_ = true;

    // 打印检测结果
    print(MES::_inf, "<CPUDispatch> 初始化完成: CPU={}, 核心={}, 线程={}",
          cpu_brand_, physical_cores_, hw_threads_);
    print(MES::_inf, "<CPUDispatch> 指令集: SSE2={}, SSE4.2={}, AVX={}, FMA={}, AVX2={}, AVX-512={}",
          has_sse2_, has_sse42_, has_avx_, has_fma_, has_avx2_, has_avx512_);
    print(MES::_inf, "<CPUDispatch> 最佳 GEMM 实现: {}, 对齐: {} 字节",
          gemm_impl_to_string(best_impl_), core::current_alignment());
}

// ==============================================================================
// 选择最佳实现
// ==============================================================================

void CPUDispatch::select_best_impl() {
    // 路由策略（优先级从高到低）：
    // 1. AVX-512（avx512f + avx512vl + avx512bw + avx512dq）
    // 2. AVX2 + FMA（avx2 + fma）
    // 3. SSE（sse2/sse4.2，x64 baseline）
    // 4. 朴素实现（理论 fallback，x64 平台不会到达）

    if (has_avx512_) {
        best_impl_ = GemmImpl::AVX512;
    } else if (has_avx2_ && has_fma_) {
        best_impl_ = GemmImpl::AVX2;
    } else if (has_sse2_) {
        best_impl_ = GemmImpl::SSE;
    } else {
        best_impl_ = GemmImpl::NAIVE;
    }
}

// ==============================================================================
// 查询接口
// ==============================================================================

GemmImpl CPUDispatch::best_gemm_impl() const {
    return best_impl_;
}

void CPUDispatch::set_gemm_impl(GemmImpl impl) {
    best_impl_ = impl;
}

bool CPUDispatch::has_avx512() const { return has_avx512_; }
bool CPUDispatch::has_avx2() const { return has_avx2_; }
bool CPUDispatch::has_avx() const { return has_avx_; }
bool CPUDispatch::has_sse42() const { return has_sse42_; }
bool CPUDispatch::has_sse2() const { return has_sse2_; }
bool CPUDispatch::has_fma() const { return has_fma_; }

std::string CPUDispatch::cpu_brand() const { return cpu_brand_; }
size_t CPUDispatch::hw_thread_count() const { return hw_threads_; }
size_t CPUDispatch::physical_core_count() const { return physical_cores_; }

} // namespace AI::neural_network::core
