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
#include "../message/print.hpp"
#include <atomic>
#include <functional>
#include <memory>
#include <vector>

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

        /**
         * @brief 配置上下文帧数（T5：帧槽/交换链回缓冲数量；DX12 原硬编码 2 改可配）
         * @param n 请求帧数（DX12 侧会 clamp 到 ≥1；调用方应给 ≥ 自身 max_inflight）
         * @return true  已生效
         * @return false 后端不支持 / 时机不合适（如交换链已创建）——调用方按旧值继续
         *
         * 默认实现返回 false（无帧槪念的后端），既有后端行为零变化。
         */
        virtual bool set_frame_count(unsigned /*n*/) { return false; }

        /// 当前帧数（无帧槪念的后端返回 0）
        virtual unsigned frame_count() const { return 0; }
    };

    /**
     * @brief 上下文宿主提供器（r2 透明钩子，默认空 = 旧行为）
     *
     * 宿主层（engine::core::contextHost）激活时把本提供器安装到
     * context_provider_slot()；此后 context_factory::create 先经注册检查
     * （语义与旧路径逐字一致），再把创建交给提供器——由宿主返回归并/共享后
     * 的逻辑上下文（物理 GPU 资源一份、逻辑句柄多个）。提供器对不接管的
     * 后端自行回退 backend_registry 旧路径，调用方（rhi::create_context /
     * context_factory::create 及其上层 ui、CV、AI、tests）一行不改。
     *
     * 未安装（默认）/ 已卸载 ⇒ create 内快照读得到空指针，走原 registry
     * 路径——这同时是回滚开关：deactivate() 即回旧行为。
     *
     * @warning 槽位为原子共享快照（std::atomic<std::shared_ptr<...>>，P1-①）：
     *          写侧原子换槽、读侧先取快照再调用——读到的恒为完整构造的函数
     *          对象，卸载/替换后旧读者仍持有旧对象直至调用结束，与并发
     *          set/清空无数据竞争。提供器内容侧（宿主物理池等）仍建议
     *          activate/deactivate 在启动/停机阶段调用（与 backend_registry::
     *          clear() 同款语义口径）。
     */
    using context_provider = std::function<std::unique_ptr<context>(backend_type)>;

    /**
     * @brief 上下文宿主提供器槽位（全进程唯一；原子共享快照）
     *
     * inline 函数局部静态：跨 TU 同址、无静态初始化顺序问题、无 ODR 分裂
     * （与 backend_registry::ensure_backends_registered 的闸门静态量同款手法）。
     * 槽体为 std::atomic<std::shared_ptr<const context_provider>>：安装/卸载
     * 与 context_factory::create 的读取并发安全（写侧换指针、读侧取快照）。
     */
    inline std::atomic<std::shared_ptr<const context_provider>>& context_provider_slot() {
        static std::atomic<std::shared_ptr<const context_provider>> slot{};
        return slot;
    }

    /**
     * @brief 快照读取当前提供器（线程安全）
     * @return 共享指针副本：非空 = 已安装（调用方持强引用直至用完）；空 = 未安装
     *
     * context_factory::create 用本函数取快照后解引用调用——与 set_context_provider
     * 并发时读到的要么是完整构造的旧对象（仍存活）、要么是新对象，无撕裂读。
     */
    inline std::shared_ptr<const context_provider> get_context_provider() {
        return context_provider_slot().load(std::memory_order_acquire);
    }

    /// 安装宿主提供器（传空函数即卸载 = 回滚到旧创建路径）；线程安全原子换槽
    inline void set_context_provider(context_provider provider) {
        std::shared_ptr<context_provider> next;
        if (provider) {
            next = std::make_shared<context_provider>(std::move(provider));
        }
        context_provider_slot().store(
            std::shared_ptr<const context_provider>(std::move(next)),
            std::memory_order_release);
    }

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
         * 宿主提供器已安装时改经提供器创建（透明接入归并/共享）；
         * 未安装时本函数与旧路径逐位一致。
         */
        static std::unique_ptr<context> create(backend_type type) {
            if (!backend_registry::instance().is_backend_registered(type)) {
                throw rhi_error("后端未注册，请确保链接了对应后端的注册代码");
            }
            // r2 宿主透明钩子：仅当 contextHost::activate() 安装了提供器才生效
            // （P1-① 原子快照读：持强引用调用，与并发安装/卸载无数据竞争）
            if (auto provider = get_context_provider(); provider) {
                return (*provider)(type);
            }
            return backend_registry::instance().create_context(type);
        }

        /**
         * @brief 自动后端选择：preferred 非 none 原样返回；none 时按平台优先级选第一个已注册后端
         * @param preferred 期望的后端类型；默认 none 表示由本函数决定
         * @return 建议使用的后端类型；全未注册时返回 backend_type::none
         *
         * 平台优先级（只查注册表，不试 initialize）：
         * - Win：directx12 → opengl
         * - 其他平台：opengl
         * 全部未注册时返回 none。
         */
        static backend_type select_backend(backend_type preferred = backend_type::none) {
            if (preferred != backend_type::none) return preferred;
            const auto& reg = backend_registry::instance();
#if defined(_WIN32) || defined(_WIN64)
            const backend_type priority[] = { backend_type::directx12, backend_type::opengl };
#else
            const backend_type priority[] = { backend_type::opengl };
#endif
            for (auto bt : priority) {
                if (reg.is_backend_registered(bt)) return bt;
            }
            return backend_type::none;
        }

        /**
         * @brief 带回退的上下文创建（不抛异常）
         * @param preferred 期望后端；默认 none 表示 auto
         * @return 成功时返回已 initialize() 的 context；全部候选失败时返回 nullptr
         *
         * 候选列表构造规则：
         * - preferred == directx12：候选 = {directx12, opengl}（GL 不在注册表时第二项自然跳过）
         * - preferred == opengl：候选 = {opengl}（不回退——回退语义仅限「指定 DX12 失败 → GL」与 auto）
         * - preferred == none：候选 = select_backend 展开的平台优先级列表
         *   （Win: {dx12, gl}；其他: {gl}），再把平台优先级里未覆盖但已注册的其他后端
         *   按注册顺序追加在尾部（保守：先试主流，再试其余）
         * - preferred 是其他未注册类型（如 vulkan）：候选 = {preferred}（不回退）
         *
         * 每个候选依次：①未注册跳过；②create 包 try/catch；③成功后 initialize()
         * ——false 则释放并继续下一个。失败路径只记日志不抛出。
         */
        static std::unique_ptr<context> create_with_fallback(
            backend_type preferred = backend_type::none) {
            const auto& reg = backend_registry::instance();
            std::vector<backend_type> candidates;
            candidates.reserve(8);

            if (preferred == backend_type::none) {
                // auto：先按平台优先级展开，再把其余已注册类型按注册顺序追加尾部
                //（平台优先级里未注册的项在下方循环中自然跳过）
#if defined(_WIN32) || defined(_WIN64)
                candidates = { backend_type::directx12, backend_type::opengl };
#else
                candidates = { backend_type::opengl };
#endif
                for (auto bt : reg.get_registered_types()) {
                    bool covered = false;
                    for (auto c : candidates) {
                        if (c == bt) { covered = true; break; }
                    }
                    if (!covered) candidates.push_back(bt);
                }
            } else if (preferred == backend_type::directx12) {
                // 指定 DX12：失败（未注册/create 抛/initialize 失败）时回退 GL
                candidates = { backend_type::directx12, backend_type::opengl };
            } else {
                // 指定 opengl 或其他未注册类型：只试 preferred 本身，不回退
                candidates = { preferred };
            }

            for (auto bt : candidates) {
                if (!reg.is_backend_registered(bt)) {
                    // 未注册：静默跳过（例如 DX12 已请求但 GL 不在本构建中，或反之）
                    continue;
                }
                std::unique_ptr<context> ctx;
                try {
                    ctx = create(bt);
                } catch (const std::exception& e) {
                    print(MES::_war, "<RHI> 后端 ", backend_name(bt),
                          " 创建失败，继续尝试下一个候选: ", e.what());
                    continue;
                }
                if (!ctx) {
                    print(MES::_war, "<RHI> 后端 ", backend_name(bt),
                          " 返回空上下文，继续尝试下一个候选");
                    continue;
                }
                if (!ctx->initialize()) {
                    print(MES::_war, "<RHI> 后端 ", backend_name(bt),
                          " initialize 失败，继续尝试下一个候选");
                    ctx->shutdown();  // 释放已创建但未初始化成功的资源
                    ctx.reset();
                    continue;
                }
                return ctx;  // 成功路径：已 initialize，交由调用方管理生命周期
            }
            return nullptr;  // 全部候选失败
        }

    private:
        /// 后端类型转中文名（仅用于日志，避免调用方各自硬编码）
        static const char* backend_name(backend_type bt) {
            switch (bt) {
                case backend_type::opengl:    return "OpenGL";
                case backend_type::directx12: return "DirectX12";
                case backend_type::vulkan:    return "Vulkan";
                case backend_type::metal:     return "Metal";
                case backend_type::webui:     return "WebUI";
                default:                      return "none";
            }
        }
    };

}