#pragma once

// ==============================================================================
// 头文件声明区（DSWY_* 规范名）
// ==============================================================================


// ============================================================================
// R2 接线钩子（方案 section 6 R2 任务 1）
//
// 用途：把「调试上下文包装」插到 context 创建的唯一收敛点
// （rhi::context_factory::create，include/rhi/context.h）上，而不必改任何
// 消费方调用点（CV/AI/ui_rhi/tests/examples 全部经它创建）。
//
// 为什么是「钩子槽 + 显式开启」而不是无条件包装：
//   调试层一旦无条件包装 context，所有 dynamic_cast<dx12_context*> /
//   dynamic_cast<gl_context*> 都会失败（实测调用点：
//   src/CV/gpu/gpu_backend.cpp:98、src/ai_network_gpu/gpu_backend.cpp:98、
//   src/AI/neural_network/compute/compute_context_vram.cpp:96、
//   tests/rhi/test_dx12_buffer_pool.cpp:52、test_copy_isolate.cpp:71、
//   test_command_queue_triple.cpp:54、tests/engine/test_context_host.cpp 多处），
//   DX12 缓冲池会退化成「直接创建」分支 ⇒ 行为改变，违反 C4。
//   故包装必须显式开启（rhi::debug::debug_layer::enable()），默认透明。
//
// 关闭态（DSWY_RHI_DEBUG_ENABLE == 0）：本头整体为空 —— 不产生槽位、不产生符号、
// 不产生字符串（C3）。context.h 的调用点同样整段在 #if 内，关闭构型的
// create() 与基线逐位一致（C4）。
// ============================================================================
#include "rhi_debug_config.h"

#if DSWY_RHI_DEBUG_ENABLE // whole-head wrap: closed state => this header is empty

#include <atomic>
#include <memory>

// ==============================================================================
// 变量别名向后兼容区（旧名由 include/debug/debug_config.hpp 与 include/config.hpp
// 的别名区集中映射；本头无本地别名时此区为空）
// ==============================================================================

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================
namespace rhi {

class context;   // 前向声明：本头不依赖 context.h（避免循环包含）

namespace debug {

/// 上下文包装函数形态：吃进后端原生 context，吐出（可能被包装的）context
using context_wrap_fn = std::unique_ptr<context> (*)(std::unique_ptr<context>);

/// 进程级包装槽位（inline 函数局部静态 = 全程序唯一，无需新增 .cpp）
inline std::atomic<context_wrap_fn>& context_wrap_slot() {
    static std::atomic<context_wrap_fn> slot{nullptr};
    return slot;
}

/// 安装包装函数（传 nullptr 卸载）。线程安全原子换槽。
inline void install_context_wrapper(context_wrap_fn fn) noexcept {
    context_wrap_slot().store(fn, std::memory_order_release);
}

/// 快照读取当前包装函数；空 = 未开启（走原生路径，零行为变化）
inline context_wrap_fn get_context_wrapper() noexcept {
    return context_wrap_slot().load(std::memory_order_acquire);
}

} // namespace debug
} // namespace rhi

#endif // DSWY_RHI_DEBUG_ENABLE -- whole-head wrap end
