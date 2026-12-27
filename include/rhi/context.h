#pragma once

// ==============================================================================
// 头文件声明区（DSWY_* 规范名）
// ==============================================================================


/**
 * @file context.h
 * @brief RHI 上下文和设备工厂
 * 
 * ## 所有权链
 * 
 * context 是最顶层的 RHI 对象，负责设备的创建和生命周期管理：
 * 
 * 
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
 * 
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
// R2 接线钩子槽（方案 section 6 R2 任务 1）。关闭态本头整体为空（C3），
// 下方 create() 的包装调用同样整段在 #if DSWY_RHI_DEBUG_ENABLE 内（C4）。
#include "debug/debug_hook.h"
#include "../message/print.hpp"
#include <atomic>
#include <functional>
#include <memory>
#include <vector>

// ==============================================================================
// 变量别名向后兼容区（旧名由 include/debug/debug_config.hpp 与 include/config.hpp
// 的别名区集中映射；本头无本地别名时此区为空）
// ==============================================================================

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================
namespace rhi {

    class window_attachment;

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

        /// 以窗口附件初始化上下文（T4 反哺：UI 窗口适配器仅依赖抽象 context）
        /// GL 后端覆写以绑定外部窗口的 GL 上下文；其余后端默认返回 false。
        virtual bool initialize_with_attachment(const window_attachment& /*attachment*/) {
            return false;
        }

        /// 将上下文切绑到当前线程（GL 上下文线程亲和；其余后端默认空操作）
        virtual bool make_current() { return true; }

        /// 解除当前线程的上下文绑定（GL 上下文线程亲和；其余后端默认空操作）
        virtual bool done_current() { return true; }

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

    // ===== T10.2（C9/G8）：设备选择的逐候选结果与整体结果 =====
    // registered  = 在本构建注册表中（"编进来了"）
    // created     = 工厂返回非空上下文
    // initialized = initialize() 成功（= 可用；"注册≠可用"的判定点）
    // excluded    = 被调用方显式排除（仍记录，日志可见）
    // reason      = 失败/排除原因；成功时为空
    struct backend_attempt {
        backend_type type = backend_type::none;
        const char* name = "none";
        bool registered = false;
        bool created = false;
        bool initialized = false;
        bool excluded = false;
        std::string reason;

        bool available() const { return registered && created && initialized; }
    };

    /// 一次设备选择的完整结果：ctx 非空 = 选中的已 initialize 上下文
    struct backend_selection {
        std::unique_ptr<context> ctx;
        backend_type selected = backend_type::none;
        std::vector<backend_type> candidates;
        std::vector<backend_attempt> attempts;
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
         * @throws rhi_error 若指定后端尚未注册（如该后端未构建进本工程）——文案含"未注册"
         * @throws rhi_error 若指定后端已注册但未实现（骨架期 Vulkan 抛
         *         backend_not_implemented 文案，不含"未注册"）——注册≠可用（C9），
         *         两类信号可由文案区分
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
            std::unique_ptr<context> made;
            if (auto provider = get_context_provider(); provider) {
                made = (*provider)(type);
            } else {
                made = backend_registry::instance().create_context(type);
            }
#if DSWY_RHI_DEBUG_ENABLE
            // R2 接线点（唯一收敛点）：调试层显式开启后，这里把原生 context 包成
            // debug_context。默认槽位为空 ⇒ 直接返回原生对象，与基线逐位一致（C4）。
            // P4 纪律：本调用点属重头实体（debug_hook.h 的包装槽），必须 #if 门控。
            if (auto* wrap = debug::get_context_wrapper(); wrap != nullptr) {
                return wrap(std::move(made));
            }
#endif
            return made;
        }

        /**
         * @brief 自动后端选择：preferred 非 none 原样返回；none 时按平台优先级选第一个已注册后端
         * @param preferred 期望的后端类型；默认 none 表示由本函数决定
         * @return 建议使用的后端类型；全未注册时返回 backend_type::none
         *
         * 平台优先级（只查注册表，不试 initialize；未注册的后端在下方循环中
         * 自动跳过——宏未定义/依赖缺失的后端根本不会进注册表）：
         * - Win：directx12 → vulkan → opengl
         * - 其他平台：vulkan → opengl
         * 全部未注册时返回 none。
         */
        static backend_type select_backend(backend_type preferred = backend_type::none) {
            if (preferred != backend_type::none) return preferred;
            const auto& reg = backend_registry::instance();
#if defined(_WIN32) || defined(_WIN64)
            const backend_type priority[] = { backend_type::directx12, backend_type::vulkan,
                                              backend_type::opengl };
#else
            const backend_type priority[] = { backend_type::vulkan, backend_type::opengl };
#endif
            for (auto bt : priority) {
                if (reg.is_backend_registered(bt)) return bt;
            }
            return backend_type::none;
        }

        /**
         * @brief 后端可用性判定（注册≠可用）：create + initialize + shutdown
         * @param type 后端类型
         * @return 逐候选判定结果；available() = 已注册且 initialize 成功
         *
         * 语义：注册表里有工厂（is_backend_registered）只说明"编进来了"，不说明
         * "能初始化"。本函数真实走一遍 create → initialize → shutdown，因此有副作用
         * 与耗时（DX12 会建设备、GL 会建隐藏窗口上下文），仅供诊断/用例/启动自检，
         * 不得用作热路径查询；重复调用会重复建/销。
         */
        static backend_attempt probe_backend(backend_type type) {
            backend_attempt result;
            result.type = type;
            result.name = backend_name(type);

            // 只用该类型本身（不展开回退候选：探测要如实回答"这个后端能否 initialize"）
            const auto& reg = backend_registry::instance();
            if (!reg.is_backend_registered(type)) {
                result.reason = "未注册";
                return result;
            }
            result.registered = true;

            std::unique_ptr<context> ctx;
            try {
                ctx = create(type);
            } catch (const std::exception& e) {
                result.reason = std::string("创建异常: ") + e.what();
                return result;
            } catch (...) {
                result.reason = "创建异常: 未知异常";
                return result;
            }
            if (!ctx) {
                result.reason = "创建返回空上下文";
                return result;
            }
            result.created = true;

            bool init_ok = false;
            try {
                init_ok = ctx->initialize();
            } catch (const std::exception& e) {
                result.reason = std::string("initialize 异常: ") + e.what();
                init_ok = false;
            } catch (...) {
                result.reason = "initialize 异常: 未知异常";
                init_ok = false;
            }
            if (!init_ok) {
                if (result.reason.empty()) result.reason = "initialize 失败";
                try {
                    ctx->shutdown();
                } catch (...) {
                }
                return result;
            }

            result.initialized = true;
            try {
                ctx->shutdown();
            } catch (...) {
            }
            return result;
        }

        /// 逐候选探测平台候选链（auto 顺序）里每个后端的可用性（代价见 probe_backend）
        static std::vector<backend_attempt> probe_backends() {
            std::vector<backend_attempt> out;
            for (auto bt : build_candidates(backend_type::none)) {
                out.push_back(probe_backend(bt));
            }
            return out;
        }

        /**
         * @brief 带回退的上下文创建（不抛异常；逐候选结果见 select_with_report）
         * @param preferred 期望后端；默认 none 表示 auto
         * @param excluded  调用方显式排除的后端（如 AI compute 排除 vulkan 占位）
         * @return 成功时返回已 initialize() 的 context；全部候选失败时返回 nullptr
         *
         * 候选列表构造规则（T10.2 修正后）：
         * - preferred == directx12：候选 = {directx12, opengl}（天然不含 vk）
         * - preferred == opengl：候选 = {opengl}（不回退——回退语义仅限「指定 DX12
         *   失败 → GL」与 auto）
         * - preferred == none：候选 = select_backend 展开的平台优先级列表
         *   （Win: {dx12, vulkan, gl}；其他: {vulkan, gl}），再把平台优先级里未覆盖
         *   但已注册的其他后端按注册顺序追加尾部
         * - preferred 是其他类型（如 vulkan）：候选 = {preferred}（不回退）
         * - excluded 里的候选仍出现在候选链里并记录为 excluded（日志可见），但不尝试
         *
         * 每个候选依次：①被排除 ⇒ 记录并跳过；②未注册 ⇒ 记录并跳过；
         * ③create 包 try/catch；④initialize() 包 try/catch——失败则 shutdown 并
         * 继续尝试后续候选。失败路径只记日志不抛出（旧 C9「vulkan 失败即抛、
         * 不回退」已移除：vk 不再挡路，也不再把异常抛穿 compute_context::initialize）。
         *
         * 成功路径打印一行结构化日志：最终 backend、候选链、每个候选的失败原因、
         * 能力摘要（adapter / feature_level / fp16 / compute_queue / ssbo / vram）。
         */
        static std::unique_ptr<context> create_with_fallback(
            backend_type preferred = backend_type::none,
            const std::vector<backend_type>& excluded = {}) {
            return select_with_report(preferred, excluded).ctx;
        }

        /**
         * @brief 同 create_with_fallback，但全部候选失败时抛 rhi_error
         * @throws rhi_error 文案含每个候选的失败原因（供调用方记录/降级）
         *
         * 保留 create_with_fallback 的旧契约（不抛、返回 nullptr）不动；需要
         * 「失败带原因」的调用方（如 compute_context 初始化）用本重载并在边界
         * try/catch 降级为 available()==false。
         */
        static std::unique_ptr<context> create_with_fallback_or_throw(
            backend_type preferred = backend_type::none,
            const std::vector<backend_type>& excluded = {}) {
            backend_selection sel = select_with_report(preferred, excluded);
            if (sel.ctx) return std::move(sel.ctx);
            throw rhi_error(build_failure_message("无可用 RHI 后端", sel));
        }

        /**
         * @brief 候选链探测 + 回退（T10.2 单一实现，上面三个入口共用）
         * @param preferred 期望后端；none = auto
         * @param excluded  显式排除的后端
         * @param log       是否打印结构化选择日志（诊断/用例可关）
         * @return 完整结果：候选链、逐候选判定、选中上下文
         */
        static backend_selection select_with_report(
            backend_type preferred = backend_type::none,
            const std::vector<backend_type>& excluded = {},
            bool log = true) {
            backend_selection sel;
            sel.candidates = build_candidates(preferred);

            for (auto bt : sel.candidates) {
                backend_attempt attempt;
                attempt.type = bt;
                attempt.name = backend_name(bt);

                bool is_excluded = false;
                for (auto e : excluded) {
                    if (e == bt) { is_excluded = true; break; }
                }
                if (is_excluded) {
                    attempt.excluded = true;
                    attempt.reason = "excluded by caller";
                    sel.attempts.push_back(std::move(attempt));
                    continue;
                }

                if (!backend_registry::instance().is_backend_registered(bt)) {
                    attempt.reason = "未注册";
                    sel.attempts.push_back(std::move(attempt));
                    continue;
                }
                attempt.registered = true;

                std::unique_ptr<context> ctx;
                try {
                    ctx = create(bt);
                } catch (const std::exception& e) {
                    attempt.reason = std::string("创建异常: ") + e.what();
                    sel.attempts.push_back(std::move(attempt));
                    continue;
                } catch (...) {
                    attempt.reason = "创建异常: 未知异常";
                    sel.attempts.push_back(std::move(attempt));
                    continue;
                }
                if (!ctx) {
                    attempt.reason = "创建返回空上下文";
                    sel.attempts.push_back(std::move(attempt));
                    continue;
                }
                attempt.created = true;

                bool init_ok = false;
                try {
                    init_ok = ctx->initialize();
                } catch (const std::exception& e) {
                    attempt.reason = std::string("initialize 异常: ") + e.what();
                    init_ok = false;
                } catch (...) {
                    attempt.reason = "initialize 异常: 未知异常";
                    init_ok = false;
                }
                if (!init_ok) {
                    if (attempt.reason.empty()) attempt.reason = "initialize 失败";
                    try {
                        ctx->shutdown();   // 释放已创建但未初始化成功的资源
                    } catch (...) {
                    }
                    ctx.reset();
                    sel.attempts.push_back(std::move(attempt));
                    continue;              // C9 修复：继续尝试后续候选，不再抛穿
                }

                attempt.initialized = true;
                sel.attempts.push_back(std::move(attempt));
                sel.selected = bt;
                sel.ctx = std::move(ctx);
                break;
            }

            if (log) log_selection(sel);
            return sel;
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

        /// 候选链构造（规则见 create_with_fallback 注释；纯函数，便于测试与探测复用）
        static std::vector<backend_type> build_candidates(backend_type preferred) {
            const auto& reg = backend_registry::instance();
            std::vector<backend_type> candidates;
            candidates.reserve(8);

            if (preferred == backend_type::none) {
#if defined(_WIN32) || defined(_WIN64)
                candidates = { backend_type::directx12, backend_type::vulkan,
                               backend_type::opengl };
#else
                candidates = { backend_type::vulkan, backend_type::opengl };
#endif
                for (auto bt : reg.get_registered_types()) {
                    bool covered = false;
                    for (auto c : candidates) {
                        if (c == bt) { covered = true; break; }
                    }
                    if (!covered) candidates.push_back(bt);
                }
            } else if (preferred == backend_type::directx12) {
                // 指定 DX12：失败（未注册/create 抛/initialize 失败）时回退 GL；
                // 候选里不含 vk（与 T10「vk 不做 AI compute」口径同构）
                candidates = { backend_type::directx12, backend_type::opengl };
            } else {
                candidates = { preferred };
            }
            return candidates;
        }

        /// 失败文案：带每个候选的失败/排除原因（create_with_fallback_or_throw 用）
        static std::string build_failure_message(const char* what,
                                                 const backend_selection& sel) {
            std::string msg = what;
            msg += "（候选链: ";
            for (size_t i = 0; i < sel.candidates.size(); ++i) {
                if (i) msg += ",";
                msg += backend_name(sel.candidates[i]);
            }
            msg += "）";
            for (const auto& a : sel.attempts) {
                msg += "; ";
                msg += a.name;
                msg += "=";
                msg += a.reason.empty() ? "ok" : a.reason;
            }
            return msg;
        }

        /// 成功/失败路径的结构化选择日志（G4/G8：backend + 候选链 + 逐候选原因 + 能力摘要）
        static void log_selection(const backend_selection& sel) {
            std::string chain;
            for (auto c : sel.candidates) {
                if (!chain.empty()) chain += ",";
                chain += backend_name(c);
            }
            std::string failures;
            for (const auto& a : sel.attempts) {
                if (a.available()) continue;
                if (!failures.empty()) failures += "; ";
                failures += a.name;
                failures += ":";
                failures += a.reason;
            }
            if (sel.ctx) {
                print(MES::_inf, "<RHI> 设备选择: backend={} candidates=[{}] failures=[{}] caps={}",
                      backend_name(sel.selected), chain, failures, capability_summary(*sel.ctx));
            } else {
                print(MES::_war, "<RHI> 设备选择失败: backend=none candidates=[{}] failures=[{}]",
                      chain, failures);
            }
        }

        /// 设备能力摘要（失败一律降级为占位串，不影响选择结果）
        static std::string capability_summary(context& ctx) {
            try {
                std::unique_ptr<device> dev = ctx.get_device();
                if (!dev) return "<no-device>";
                const device_info info = dev->get_device_info();
                std::string s = "adapter=\"" + info.device_name + "\"";
                s += " feature_level=";
                s += info.feature_level_name.empty()
                         ? std::string("unknown")
                         : info.feature_level_name;
                s += " fp16_native=";
                s += info.fp16_native_available ? "1" : "0";
                s += "(dev=";
                s += info.fp16_device_support ? "1" : "0";
                s += ",compiler=";
                s += info.fp16_shader_compiler_available ? "1" : "0";
                s += ") compute_queue=";
                s += std::to_string(info.compute_queue_count);
                s += " ssbo=";
                s += std::to_string(info.max_storage_buffer_size);
                s += " vram=";
                s += std::to_string(info.dedicated_video_memory);
                return s;
            } catch (...) {
                return "<caps-unavailable>";
            }
        }
    };

}