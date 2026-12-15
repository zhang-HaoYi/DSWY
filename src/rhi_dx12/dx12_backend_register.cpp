// DirectX12 后端显式注册模块
// 此文件提供 rhi::directx12::register_backend() 纯函数，将 DX12 后端工厂
// 登记到 RHI 后端注册表。
//
// 设计（显式注册，唯一入口 force_register_all / instance() 首用防御）：
// - 不再定义静态自动注册实例：静态对象可能被链接器剥离（已知事故），
//   且"启动即注册"与"先调用后可用"语义冲突。
// - 注册由调用方显式触发；符号引用本身把本 TU 拉进最终链接，
//   不依赖 WHOLE_ARCHIVE、不依赖静态初始化顺序。
// - 幂等：backend_registry::register_backend 为 emplace，重复调用无副作用。

#include "rhi/backend_registry.h"
#include "rhi/fp16_env.h"
#include "rhi/active_device.h"
#include "rhi/directx12/dx12_context.h"
#include "rhi/directx12/dx12_device.h"
#include "rhi/directx12/dx12_shader.h"  // 【P6-B R2】probe_dx12_native_fp16（DXC 预检）
#include "rhi/directx12/dx12_perf_timeline.h"  // 【T1】DX12 时间戳实现

namespace rhi {
namespace directx12 {

#if MYLIB_PERF_TIMELINE
namespace {

// 【T1】惰性解析：注册期拿不到设备（上下文尚未创建），故 register_backend() 只装
// 钩子，真正取设备/队列推迟到 perf_timeline 首次被使用（get_perf_timeline() 的
// 消费方调 available() 时）。解析顺序：
//   ① 全局活跃设备（rhi::set_active_device 由宿主/引擎在上下文就绪后设置）——
//      这是「设备侧」最可靠的进程级入口，和 fp16_env.h 的惰性钩子同型；
//   ② 兜底为空 ⇒ 不绑定 ⇒ available()==false（安全方向，绝不伪造数据）。
bool resolve_active_dx12_target(dx12_timeline_target& target) {
    auto* dev = rhi::get_active_device();
    if (!dev) return false;
    if (dev->get_backend_type() != backend_type::directx12) return false;
    auto* dx12_dev = dynamic_cast<dx12_device*>(dev);
    if (!dx12_dev) return false;
    auto* ctx = dx12_dev->get_context();
    if (!ctx) return false;
    ID3D12Device* d3d12_device = ctx->get_dx12_device();
    ID3D12CommandQueue* queue = ctx->get_command_queue();  // DIRECT：与 submit_and_wait 同队列
    if (!d3d12_device || !queue) return false;
    target.device = d3d12_device;
    target.queue = queue;
    return true;
}

}  // namespace
#endif  // MYLIB_PERF_TIMELINE

// 显式注册 DirectX12 后端到 RHI 后端注册表（幂等，可任意次序重复调用）
void register_backend() {
    backend_registry::instance().register_backend(
        backend_type::directx12,
        []() -> std::unique_ptr<context> {
            return std::make_unique<dx12_context>();
        }
    );

    // 【P6-B R2】安装 DX12 native fp16 惰性探测钩子（幂等覆盖；探测本体 =
    // probe_dx12_native_fp16——一次性 call_once + DXC cs_6_2 预检，延迟到
    // pick_shader ON 轨首次需要时执行，OFF 轨零 LoadLibrary）。
    rhi::dx12_native_fp16_probe_hook().store(+[]() -> bool {
        return rhi::probe_dx12_native_fp16();
    }, std::memory_order_relaxed);

#if MYLIB_PERF_TIMELINE
    // 【T1】性能时间戳总体抽象的后端挂载（幂等，多次 register_backend 无害）。
    // 两步：① 装惰性解析钩子（注册期还没有设备，不能在此时建设备/建 query heap）；
    //       ② 把进程级单例登记进抽象层槽位，使 debug::get_perf_timeline() 立刻
    //          拿得到对象；对象在首次 available()/begin_frame() 时才解析并建资源，
    //          解析失败则如实报不可用（backend_name 带原因）。
    dx12_perf_timeline::set_resolver(+[](dx12_timeline_target& target) -> bool {
        return resolve_active_dx12_target(target);
    });
    debug::install_perf_timeline(&dx12_perf_timeline::instance());
#endif
}

// 兼容旧名称：等价于 register_backend()（历史调用方保留）
void force_register() {
    register_backend();
}

} // namespace directx12
} // namespace rhi
