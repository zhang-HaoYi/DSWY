#pragma once

/**
 * @file context.h
 * @brief RHI 上下文和设备工厂
 * 
 * ## 所有权链
 * 
 * context 是最顶层的 RHI 对象，负责设备的创建和生命周期管理：
 * 
 * ```
 * context (渲染上下文)
 *   └── device (GPU 设备)
 *         ├── buffer (缓冲区)
 *         ├── texture (纹理)
 *         ├── shader (着色器)
 *         ├── pipeline (图形/计算管线)
 *         ├── command_pool → command_buffer (命令池 → 命令缓冲)
 *         ├── render_pass → framebuffer (渲染通道 → 帧缓冲区)
 *         ├── descriptor_pool → descriptor_set (描述符池 → 描述符集)
 *         ├── swapchain (交换链)
 *         ├── fence (围栏)
 *         └── semaphore (信号量)
 * ```
 * 
 * 关键规则：
 * - device 必须比其创建的所有资源存活更久
 * - context 必须比 device 存活更久
 * - 推荐销毁顺序：resources → device → context
 * 
 * @see rhi::device
 * @see rhi::backend_registry
 * @see rhi::context_factory
 */

#include "device.h"
#include "types.h"
#include "backend_registry.h"
#include <memory>

namespace rhi {

    /**
     * @brief RHI 渲染上下文（抽象基类）
     * 
     * 代表一个渲染上下文，负责设备初始化和窗口关联。
     * 通过 context_factory::create() 创建具体后端的实例。
     * 
     * 典型用法：
     * @code
     * auto ctx = context_factory::create(backend_type::opengl);
     * ctx->initialize();
     * auto dev = ctx->get_device();
     * // 使用 dev 创建资源...
     * ctx->shutdown();
     * @endcode
     */
    class context {
    public:
        context() = default;
        virtual ~context() = default;

        /// 初始化渲染上下文（创建 GPU 设备、加载后端）
        virtual bool initialize() = 0;

        /// 关闭渲染上下文（释放 GPU 资源）
        virtual void shutdown() = 0;

        /// 获取 GPU 设备（用于创建所有 GPU 资源）
        virtual std::unique_ptr<device> get_device() = 0;

        /// 获取后端类型
        virtual backend_type get_backend_type() const = 0;

        /// 检查上下文是否已初始化且有效
        virtual bool is_valid() const = 0;

        /// 将上下文关联到原生窗口（用于交换链输出）
        virtual bool attach_to_window(void* native_window_handle, uint32_t width, uint32_t height) {
            return false;
        }
    };

    /**
     * @brief 上下文工厂
     * 
     * 根据后端类型自动创建对应的 context 实例。
     * 所有后端通过 backend_auto_register 自动注册，
     * 无需手动管理后端实例化逻辑。
     */
    class context_factory {
    public:
        /// 创建指定类型的渲染上下文
        static std::unique_ptr<context> create(backend_type type) {
            if (!backend_registry::instance().is_backend_registered(type)) {
                throw rhi_error("后端未注册，请确保链接了对应后端的注册代码");
            }
            return backend_registry::instance().create_context(type);
        }
    };

}