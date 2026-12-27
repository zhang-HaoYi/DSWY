#pragma once

// ==============================================================================
// 头文件声明区（DSWY_* 规范名）
// ==============================================================================


/**
 * @file backend_registry.h
 * @brief 渲染后端显式注册中心与工厂模式
 *
 * 实现基于单例的渲染后端注册中心（backend_registry）。
 *
 * ## 工作流程（显式注册，唯一入口 force_register_all）
 *
 * 1. 各后端在自己的实现单元（gl_backend_register.cpp / dx12_backend_register.cpp）
 *    提供纯函数 rhi::opengl::register_backend() / rhi::directx12::register_backend()，
 *    直接向 backend_registry 登记工厂——不依赖静态对象构造时机。
 * 2. 防御注册：backend_registry::instance() 首次使用时调用
 *    ensure_backends_registered()，按编译期后端存在性宏显式触发各后端注册，
 *    即使调用方忘记 force_register_all() 也不会踩到"静态注册实例被链接器剥离"的空洞。
 * 3. context_factory 通过 backend_registry 查询并创建对应后端的 context 实例。
 *
 * ## 拓扑理由（防循环依赖 / 防剥离）
 *
 * - ensure_backends_registered() 对后端注册函数仅做前向声明，实现在各后端库：
 *   「声明在头、实现随库、最终 exe 解析」——dswy_rhi 不引入对
 *   dswy_rhi_opengl / dswy_rhi_dx12 的 CMake 链接依赖（合库前拓扑保持）。
 * - 符号引用本身（而非静态对象）把 register TU 拉进最终链接，
 *   因此不依赖 WHOLE_ARCHIVE、不依赖静态初始化顺序。
 * - DSWY_RHI_HAS_OPENGL / DSWY_RHI_HAS_DX12 / DSWY_RHI_HAS_VULKAN 为
 *   全局构建期存在性宏（顶层 CMake 按 OpenGL/GLEW 是否找到、WIN32 是否、
 *   DSWY_RHI_WITH_VULKAN 开关 + Vulkan 依赖是否找到定义），全部 TU 一致，
 *   避免"链接传播宏"导致同一 inline 函数在不同 TU 定义不同的 ODR 违规。
 *
 * @see rhi::backend_registry
 * @see rhi::force_register_all
 * @see rhi::context_factory
 */

#include "types.h"
#include "../config.hpp"
#include <atomic>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <functional>
#include <vector>

// ==============================================================================
// 变量别名向后兼容区（旧名由 include/debug/debug_config.hpp 与 include/config.hpp
// 的别名区集中映射；本头无本地别名时此区为空）
// ==============================================================================

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================
namespace rhi {

    class context; // 前向声明

    // ── 各后端显式注册入口（声明在头、实现随后端库、最终 exe 解析）──
    // 由 ensure_backends_registered() / force_register_all() 显式触发，
    // 不再依赖"静态自动注册对象被链接器保留"（已知剥离事故的根治）。
    namespace opengl { DSWY_API void register_backend(); }
#if defined(DSWY_RHI_HAS_DX12)
    namespace directx12 { DSWY_API void register_backend(); }
#endif
#if defined(DSWY_RHI_HAS_VULKAN)
    namespace vulkan { DSWY_API void register_backend(); }
#endif

    /**
     * @brief 防御性注册全部已编译进本构建的 RHI 后端（幂等）
     *
     * instance() 每次调用都会触达；由三重保护保证正确性：
     * - 快路径：done 原子 load，注册完成后所有后续调用直接返回（零锁开销）；
     * - 同线程重入：register_backend() 内部会经 instance() 重入本函数，
     *   thread_local 标记直接放行返回，避免自锁死锁；
     * - 跨线程并发首用：mutex 串行化，后到线程等注册完成后才读注册表，
     *   杜绝"读到半成品注册表"的数据竞争。
     *
     * - 重复调用不重复插入、不产生任何日志（register_backend 为 emplace 幂等，
     *   无告警刷屏）。
     * - 存在性宏（DSWY_RHI_HAS_*，顶层 CMake 按"本构建是否包含该后端"全局定义）
     *   剔除未构建的后端，不产生符号引用；宏与链接无关——触达本函数的 TU 须
     *   链接本构建全部已构建后端（符号声明在头、实现随库、最终 exe 解析）。
     * - 请求未构建/未注册的后端类型：create() 抛出明确的 rhi_error
     *   （"未注册的渲染后端类型"），不静默、不返回空。
     */
    inline void ensure_backends_registered() {
        static std::atomic<bool> done{false};   // 注册完成标志（release/acquire）
        static std::mutex reg_mutex;            // 仅首用线程进入
        static thread_local bool reentering = false; // 同线程重入标记

        if (done.load(std::memory_order_acquire)) return; // 快路径
        if (reentering) return;                           // 注册函数重入 instance()：放行

        // RAII 恢复重入标记：register_backend 若抛异常（如 bad_alloc），
        // 标志随析构复位，不残留为 true 导致该线程兜底注册永久失效。
        struct reenter_guard {
            bool& flag;
            explicit reenter_guard(bool& f) : flag(f) { flag = true; }
            ~reenter_guard() { flag = false; }
        } guard(reentering);

        {
            std::lock_guard<std::mutex> lock(reg_mutex);
            if (!done.load(std::memory_order_relaxed)) {
#ifdef DSWY_RHI_HAS_OPENGL
                opengl::register_backend();
#endif
#if defined(DSWY_RHI_HAS_DX12)
                directx12::register_backend();
#endif
#if defined(DSWY_RHI_HAS_VULKAN)
                vulkan::register_backend();
#endif
                done.store(true, std::memory_order_release);
            }
        }
    }

    /**
     * @brief 后端注册中心（单例）
     * 
     * 管理渲染后端的注册与创建。各后端（OpenGL、DX12 等）经显式注册入口
     * 登记到此类：推荐调用 force_register_all()；忘记调用时 instance()
     * 首用会经 ensure_backends_registered() 防御性兜底（先调用后可用）。
     * 
     * @warning clear() 方法会移除所有已注册的后端工厂。运行时调用 clear()
     * 将导致所有后端创建失败：防御路径的 ensure 闸门只执行一次、不会自动
     * 重注册，需显式调用 force_register_all() 恢复（register_backend 为
     * emplace 幂等，可安全重复调用）。
     */
    class backend_registry {
    public:
        using context_creator = std::function<std::unique_ptr<context>()>;

        static backend_registry& instance() {
            static backend_registry registry;
            // 防御性注册（兜底口径）：registry 构造完成后再触发，即使调用方
            // 忘记 force_register_all() 也能在此补齐——注册符号引用本身把
            // 各后端 register TU 拉进最终链接，不依赖静态对象/WHOLE_ARCHIVE。
            // 幂等：ensure 内部 atomic 闸门 + register_backend 忽略重复插入。
            ensure_backends_registered();
            return registry;
        }

        /**
         * @brief 注册一个渲染后端工厂（幂等）
         * @param type    后端类型（opengl、dx12、vulkan 等）
         * @param creator 该后端的 context 工厂函数
         *
         * 同一后端类型只注册一次：已存在则直接忽略（不覆盖、不产生任何日志，
         * 防止防御性路径反复触发时告警刷屏）。通常由各后端的
         * register_backend() 纯函数或 force_register_all() 显式调用。
         */
        void register_backend(backend_type type, context_creator creator) {
            // emplace：键已存在时不插入新元素，天然幂等
            m_creators.emplace(type, std::move(creator));
        }

        /**
         * @brief 检查指定后端是否已注册
         * @param type 后端类型
         * @return true 已注册；false 未注册
         */
        bool is_backend_registered(backend_type type) const {
            return m_creators.find(type) != m_creators.end();
        }

        /**
         * @brief 创建指定后端的渲染上下文
         * @param type 后端类型
         * @return 新创建的 context 实例
         * @throws rhi_error 若指定后端未注册
         */
        std::unique_ptr<context> create_context(backend_type type) {
            auto it = m_creators.find(type);
            if (it != m_creators.end()) {
                return it->second();
            }
            throw rhi_error("未注册的渲染后端类型");
        }

        /**
         * @brief 获取所有已注册的后端类型列表
         * @return 包含所有已注册后端类型的 vector
         */
        std::vector<backend_type> get_registered_types() const {
            std::vector<backend_type> types;
            types.reserve(m_creators.size());
            for (const auto& pair : m_creators) {
                types.push_back(pair.first);
            }
            return types;
        }

        /**
         * @brief 清空所有已注册的后端工厂
         * @warning 此操作会销毁所有已注册的后端工厂，此后所有
         *          create_context() 调用将抛异常，除非重新注册。
         *          通常在进程退出时由静态析构调用，不建议在运行时调用。
         */
        void clear() {
            m_creators.clear();
        }

    private:
        backend_registry() = default;
        ~backend_registry() = default;
        backend_registry(const backend_registry&) = delete;
        backend_registry& operator=(const backend_registry&) = delete;

        std::unordered_map<backend_type, context_creator> m_creators;
    };

    /**
     * @brief 后端自动注册辅助类（遗留兼容，非 RHI 后端注册路径）
     * 
     * @deprecated RHI 后端已收敛为显式注册（force_register_all /
     * register_backend 纯函数 + instance() 首用防御）：静态全局实例可能
     * 被链接器剥离（已知事故），且与"先调用后可用"语义冲突。本类仅为
     * 既有调用方保留，勿在新代码中使用；类定义保持不变（对外接口零变化）。
     *
     * 历史用法（静态实例，已从 RHI 各后端移除）：
     * @code
     * // gl_context.cpp
     * static backend_auto_register gl_reg(backend_type::opengl, 
     *     []() -> std::unique_ptr<context> { return std::make_unique<gl_context>(); });
     * @endcode
     */
    class backend_auto_register {
    public:
        backend_auto_register(backend_type type, backend_registry::context_creator creator) {
            backend_registry::instance().register_backend(type, std::move(creator));
        }
    };

}
