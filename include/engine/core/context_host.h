#pragma once

// ==============================================================================
// engine/core/context_host.h — RHI 上下文宿主层（游戏引擎基建 r2 定稿）
//
// 本文件是引擎内「上下文物理共享」的唯一权威入口。任何模块需要把多个逻辑
// 渲染上下文归并到一份物理 GPU 资源（DX12 单 device 多呈现目标 / GL 同适配器
// 共享组）时，一律经由 contextHost；外部创建路径（rhi::create_context /
// rhi::context_factory::create）无需任何改动即可透明接入。
//
// ── 物理共享模型 ──────────────────────────────────────────────────────────
//   · 多逻辑上下文 = 逻辑隔离：独立命令提交通道与同步边界（DX12 每逻辑上下文
//     自建 DIRECT/COMPUTE/COPY 三队列 + 独立 fence；GL 每逻辑上下文一个
//     share group 成员上下文，各自独立的绑定状态与提交流）。
//   · 物理共享 = 一份 GPU 资源：DX12 共享同一 ID3D12Device（按适配器归并，
//     LUID 记账）；GL 共享同一 share group（组内纹理/缓冲/程序对象共享）。
//   · 生命周期 = 引用计数：物理条目在最后一个逻辑上下文 shutdown（或析构）
//     时才真正销毁；销毁顺序安全（乱序析构不悬空）。
//
// ── 透明接入（钩子拓扑，r2 唯一 rhi 侵入点）──────────────────────────────
//   · include/rhi/context.h 的 context_provider_slot() 是唯一的 rhi 侧新增
//     钩子槽（纯新增：新类型 + 新自由函数 + context_factory::create 内 3 行
//     空判分支）；默认空 = 旧路径逐位一致。
//   · activate() 安装提供器 ⇒ 此后既有工厂创建路径自动归并；
//     deactivate() 卸载（或环境变量强制回滚）⇒ 后续创建回旧路径。
//   · 已创建的逻辑上下文不受回滚影响（其 shutdown/析构仍正确释放物理引用）。
//   · 调用方（ui、CV GpuBackend、AI compute_context、tests 等）一行不改；
//     返回对象仍 IS-A rhi::opengl::gl_context / rhi::directx12::dx12_context
//     （宿主类派生自具体后端），既有 dynamic_cast 与非虚方法照常可用。
//
// ── GL 单上下文线程独占纪律 ───────────────────────────────────────────────
//   · GLFW/WGL 规则：一个 GL 上下文同一时刻只能绑定一个线程。宿主在
//     make_current_on_thread() / initialize() 处登记绑定线程；他线程抢占时
//     返回 false 并累计违规计数（gl_thread_violation_count），不静默窃取。
//   · 线程交接经 release_gl_claim() 显式释放（上下文 shutdown 自动释放）。
//   · 纪律只覆盖经宿主的入口；调用方绕开宿主直接 glfwMakeContextCurrent
//     属于越过契约，宿主不追捕。
//
// ── 【重要】GL 共存约束（宿主激活期纪律，P1-②）────────────────────────────
//   · 宿主激活期间，禁止创建/销毁任何未走宿主（context_provider）的无窗口
//     GL 上下文（旧路径 rhi::opengl::gl_context 直造 / registry 直造）：
//     其析构在 m_owns_window 时调用 glfwTerminate()，会连坐销毁宿主 share
//     group 的全部窗口（组根 + 全部成员），此后宿主 GL 操作即 use-after-free
//     崩溃、共享对象全部丢失。
//   · 时序要求：旧路径 GL 上下文的创建与销毁必须整体落在 activate() 之前或
//     deactivate() 之后（进程级错峰）；激活成功时一次性打印本约束提示。
//   · 观测面（能力边界，累计于 coexist_warning_count()）：
//       ① 钩子 host_provide 内经工厂的 GL registry 直造（仅当本构建宿主未
//          接管 GL 时可达）⇒ 计数 + WAR；
//       ② 宿主 GL initialize 登记点检测到当前线程绑定非宿主窗口 ⇒ 计数 + WAR；
//       ③ 绕开工厂直造且不绑定当前线程的旧路径 GL 上下文（gl_context.h /
//          backend_registry.h 为禁改文件，无法挂钩）不可观测——仅受本段
//          约束约束，不在计数覆盖内。
//   · 计数只观测不阻断：出现非零即表示进程内已发生共存风险，须按上文时序
//     要求排查。
//
// ── 回滚开关（默认关闭归并）───────────────────────────────────────────────
//   · 默认：未 activate ⇒ 宿主不生效，一切与 r1 及更早行为一致。
//   · 显式：activate() / deactivate()（幂等；槽位为原子共享快照 P1-①，与并发
//     create 无数据竞争——仍建议启动/停机阶段调用，与 backend_registry::
//     clear() 同款语义口径）。
//   · 环境变量：MYLIB_RHI_CONTEXT_HOST=0/off/false/no ⇒ activate() 拒绝
//     激活并返回失败（部署级强制回滚，无需改代码）。
//
// ── 对外 API 口径 ─────────────────────────────────────────────────────────
//   · 操作类返回 mylib::result；谓词/查询类返回裸值（bool / size_t / id）。
//   · 类名 camelCase（contextHost），函数与变量 snake_case；中文注释密度
//     参照 include/rhi/scene 与 engine/core/coordinate.h。
// ==============================================================================

#include "../../mylib/result.hpp"

#include <cstdint>
#include <cstddef>

namespace rhi { class context; }   // 仅需指针参数，完整类型由实现与调用方按需包含

namespace engine::core {

/// RHI 上下文宿主（物理共享池 + 透明接入开关 + GL 线程纪律；静态门面）
class contextHost {
public:
    // ── 激活 / 去激活（透明钩子开关，幂等）────────────────────────────────

    /**
     * @brief 激活宿主：向 rhi::context_factory::create 安装归并提供器
     * @return 成功 = 后续既有创建路径自动获得物理共享；失败 = 见 message()
     *         （典型失败：环境变量 MYLIB_RHI_CONTEXT_HOST 强制回滚）
     *
     * 已激活时重复调用为幂等成功（不重复安装、不重置物理池）。
     * 激活只影响「此后创建」的上下文；不迁移既有上下文。
     */
    static mylib::result<void> activate();

    /**
     * @brief 去激活（运行时回滚开关）：卸载提供器，后续创建回旧路径
     *
     * 幂等：未激活时调用为成功空操作。已创建的宿主逻辑上下文不受影响
     * （仍持有物理引用，shutdown/析构照常归还）。槽位卸载为原子换槽
     * （P1-①），与并发 create 无数据竞争；语义上仍建议启动/停机阶段调用。
     */
    static mylib::result<void> deactivate();

    /// 宿主当前是否处于激活状态（提供器已安装）
    static bool is_active();

    // ── 查询（测试与诊断面）───────────────────────────────────────────────

    /// 已初始化（加入物理池）的宿主逻辑上下文数量（activate 前 / 全部归还后恒 0）
    static size_t logical_count();

    /// 物理池条目数量（GL 共享组 / DX12 共享设备各计一；空池 = 0）
    static size_t physical_count();

    /**
     * @brief 逻辑上下文 → 物理条目标识
     * @param logical 宿主创建的逻辑上下文指针（非宿主对象/空指针返回 0）
     * @return 物理条目 id（同 id ⇒ 归并到同一份物理 GPU 资源；0 = 非宿主对象）
     *
     * 注意：id 在逻辑上下文 initialize 成功（加入物理池）后才存在；
     * 仅 create 未 initialize 的宿主对象同样返回 0——需要不依赖 GPU 的
     * 「宿主对象 / 旧路径对象」判别请用 is_hosted()。
     */
    static uint64_t physical_id_of(const rhi::context* logical);

    /**
     * @brief 对象级判别：该上下文是否宿主创建（与 GPU/初始化状态无关）
     * @return true = activate 后经提供器返回的宿主逻辑上下文（含未 initialize）
     *         false = 旧路径（registry 直造）对象或空指针
     */
    static bool is_hosted(const rhi::context* logical);

    /// 逻辑上下文所在物理条目的引用计数（非宿主对象返回 0）
    static size_t ref_count_of(const rhi::context* logical);

    /**
     * @brief 当前线程是否持有该 GL 逻辑上下文的绑定声明
     *
     * 仅对 GL 宿主上下文有意义（DX12 无上下文亲和约束，恒 false）。
     * 覆盖经宿主入口的登记面；未登记且未绑定也返回 false。
     */
    static bool is_thread_owner(const rhi::context* logical);

    /// GL 线程独占违规累计次数（他线程在持有时抢占 make_current_on_thread）
    static uint64_t gl_thread_violation_count();

    /**
     * @brief 宿主激活期 GL 共存观测累计次数（P1-②）
     *
     * 观测到「未走宿主的 GL 上下文」创建的次数：钩子内经工厂的 GL registry
     * 直造（宿主未接管 GL 的构建）+ 宿主 GL initialize 登记点检测到当前线程
     * 绑定非宿主窗口。绕开工厂直造且不绑当前线程的旧路径 GL 上下文不可观测
     * （能力边界见头注释【重要】段）。只观测不阻断；0 = 未观测到共存事件。
     */
    static uint64_t coexist_warning_count();

    /**
     * @brief 显式释放当前线程对该 GL 逻辑上下文的绑定声明（线程交接）
     * @return 成功 = 声明已释放（其他线程可再绑定）；失败 = 非持有者 /
     *         非宿主 GL 上下文 / 未持有（见 message()）
     */
    static mylib::result<void> release_gl_claim(const rhi::context* logical);
};

} // namespace engine::core
