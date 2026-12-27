// Vulkan 后端显式注册模块（T3 骨架 → T4 真实工厂）
// 此文件提供 rhi::vulkan::register_backend() 纯函数，将 Vulkan 后端工厂
// 登记到 RHI 后端注册表；T4 起同时提供 detail::create_vk_context_instance()
// ——vk_backend.h 保持「不包含 Vulkan SDK 头」的 T3 不变量，真实 vk_context
// 创建以「头文件声明 + 本 TU 实现」的转发方式落地。
//
// 设计（与 src/rhi_dx12/dx12_backend_register.cpp 同款，显式注册唯一入口）：
// - 不定义静态自动注册实例：静态对象可能被链接器剥离（已知事故），
//   且"启动即注册"与"先调用后可用"语义冲突。
// - 注册由调用方显式触发（force_register_all / backend_registry::instance()
//   首用防御）；符号引用本身把本 TU 拉进最终链接，不依赖 WHOLE_ARCHIVE。
// - 幂等：backend_registry::register_backend 为 emplace，重复调用无副作用。
//
// 注册 ≠ 可用（C9）：工厂返回真实 vk_context（尚未经 initialize——初始化由
// 调用方触发；create_with_fallback 对 vulkan 的创建/初始化失败不回退、直接
// 抛错，见 context.h）。骨架期 backend_not_implemented 抛出路径已由 T4 移除，
// 文案常量在 vk_backend.h 保留作历史语义记录。

#include "rhi/backend_registry.h"
#include "rhi/vulkan/vk_backend.h"
#include "rhi/vulkan/vk_context.h"   // 真实 vk_context（需要 Vulkan SDK 头，本库已链 loader）

namespace rhi {
namespace vulkan {

// 显式注册 Vulkan 后端到 RHI 后端注册表（幂等，可任意次序重复调用）
// 实现收敛到头文件内联 register_vulkan_backend()——注册逻辑单一事实源，
// 头文件场景（直接 include vk_backend.h）与库场景行为完全一致。
void register_backend() {
    register_vulkan_backend();
}

// 兼容旧名称：等价于 register_backend()（历史调用方保留，与 gl/dx12 同款）
void force_register() {
    register_backend();
}

namespace detail {

// 真实 vk_context 工厂（vk_backend.h 声明的唯一实现点；T4 起工厂语义）
std::unique_ptr<context> create_vk_context_instance() {
    return std::make_unique<vk_context>();
}

} // namespace detail

} // namespace vulkan
} // namespace rhi
