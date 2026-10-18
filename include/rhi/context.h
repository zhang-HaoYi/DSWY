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

        /**
         * @brief 初始化渲染上下文
         * @return true  初始化成功，GPU 设备已创建
         * @return false 初始化失败（如后端加载失败、驱动不支持等）
         *
         * 创建底层 GPU 设备并加载对应后端的渲染接口。
         * 必须在调用 get_device() 之前调用此方法。
         */
        virtual bool initialize() = 0;

        /**
         * @brief 关闭渲染上下文，释放 GPU 资源
         *
         * 析构 GPU 设备并释放所有后端资源。
         * 调用后 get_device() 将返回空指针，is_valid() 返回 false。
         * 调用此方法前必须确保所有由 device 创建的资源已被销毁。
         */
        virtual void shutdown() = 0;

        /**
         * @brief 获取 GPU 设备对象
         * @return 指向 device 的 unique_ptr，用于创建所有 GPU 资源
         *         （缓冲区、纹理、着色器、管线等）
         *
         * 仅在 initialize() 成功后方可调用。
         * device 必须比其创建的所有资源存活更久。
         */
        virtual std::unique_ptr<device> get_device() = 0;

        /**
         * @brief 获取当前上下文的后端类型
         * @return 后端类型枚举值（opengl、dx12、vulkan 等）
         */
        virtual backend_type get_backend_type() const = 0;

        /**
         * @brief 检查上下文是否已初始化且有效
         * @return true  上下文已初始化，可正常使用
         * @return false 上下文未初始化或已 shutdown
         */
        virtual bool is_valid() const = 0;

        /**
         * @brief 将上下文关联到原生窗口
         * @param native_window_handle 原生窗口句柄（HWND、NSWindow* 等）
         * @param width                窗口宽度（像素）
         * @param height               窗口高度（像素）
         * @return true  关联成功
         * @return false 不支持窗口关联或关联失败
         *
         * 用于实现交换链输出到指定窗口。
         * 默认实现返回 false，表示不支持窗口关联。
         */
        virtual bool attach_to_window(void* native_window_handle, uint32_t width, uint32_t height) {
            return false;
        }

        /**
         * @brief 将 GPU 上下文 make_current 到当前线程（GL 上下文线程亲和）
         * @return true  切绑成功（或后端无上下文亲和约束）
         * @return false 切绑失败（上下文未初始化 / 无窗口可绑）
         *
         * OpenGL 上下文同一时刻只能绑定一个线程；跨线程使用（如推理 worker
         * 线程消费主线程 initialize 的上下文）前须在目标线程调用一次本方法。
         * DX12/Vulkan 无上下文亲和约束，基类默认实现直接返回 true。
         */
        virtual bool make_current_on_thread() { return true; }
    };

    /**
     * @brief 上下文工厂
     * 
     * 根据后端类型自动创建对应的 context 实例。
     * 后端经显式注册（force_register_all / register_backend）登记；忘记
     * 调用时 backend_registry::instance() 首用会防御性兜底补齐。
     */
    class context_factory {
    public:
        /**
         * @brief 创建指定类型的渲染上下文
         * @param type 后端类型（opengl、dx12、vulkan 等）
         * @return 新创建的 context 实例
         * @throws rhi_error 若指定后端尚未注册（如该后端未构建进本工程）
         *
         * 使用 backend_registry 查找已注册的后端工厂并创建实例；
         * instance() 首用时已确保全部已构建后端完成注册（防御性兜底）。
         */
        static std::unique_ptr<context> create(backend_type type) {
            if (!backend_registry::instance().is_backend_registered(type)) {
                throw rhi_error("后端未注册，请确保链接了对应后端的注册代码");
            }
            return backend_registry::instance().create_context(type);
        }
    };

}