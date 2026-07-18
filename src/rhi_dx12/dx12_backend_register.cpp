// DirectX12 后端注册模块
// 此文件负责自动注册 DirectX12 后端到 RHI 后端注册表

#include "rhi/backend_registry.h"
#include "rhi/directx12/dx12_context.h"
#include "rhi/directx12/dx12_device.h"

namespace rhi {
namespace directx12 {

// 后端自动注册类
// 使用静态初始化在程序启动时自动注册 DirectX12 后端
class dx12_backend_register {
public:
    dx12_backend_register() {
        backend_registry::instance().register_backend(
            backend_type::directx12,
            []() -> std::unique_ptr<context> {
                return std::make_unique<dx12_context>();
            }
        );
    }
};

// 静态实例，程序启动时自动注册
static dx12_backend_register s_dx12_register;

// 强制链接函数，确保静态注册对象被包含
void force_register() {
    (void)s_dx12_register;
}

} // namespace directx12
} // namespace rhi
