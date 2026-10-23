#pragma once

// ==============================================================================
// engine/core/engine_registry.h —— 引擎子系统类型注册表接线（游戏引擎基建 r4）
//
// 本文件是引擎子系统进入 runtime 通用类型注册表（runtime::registry::
// type_registry_index()）的唯一权威入口。宿主、渲染管线等子系统不再各自
// 暴露散装工厂，一律经 register_engine_types() 统一登记，外部按名创建：
//     auto& reg = runtime::registry::type_registry_index();
//     auto host = reg.create_typed<engine::core::contextHostSubsystem>(
//                     engine::core::kContextHostEntry);
//
// ── 条目清单 ─────────────────────────────────────────────────────────────
//   · engine.context_host —— 上下文宿主子系统：r2 contextHost 是纯静态
//     门面（无实例状态、不可构造），故登记其可构造包装 contextHostSubsystem
//     ——创建实例后可激活/去激活/查询宿主，语义真实指向 r2 静态门面。
//   · engine.ui_canvas_bridge —— 渲染管线承接条目：r3 uiCanvasBridge 可
//     默认构造，create_typed 创建即得「未 create」初始态（is_created()
//     == false），语义为可创建的渲染承接通路句柄。SDL2 缺失的构建不编入
//     桥接源 ⇒ 本条目不登记（MYLIB_ENGINE_HAS_UI_BRIDGE 门禁）。
//   · engine.ecs_world —— ECS 世界条目（r5 实况）：登记 `engine::ecs::world`
//     实例型条目，create_typed 每次创建**独立世界**（有状态实例，互不干扰；
//     与 contextHostSubsystem 操作同一静态门面不同）。登记入口 =
//     register_engine_ecs_types()（幂等，register_once 口径）。
//   · 坐标层（r1 coordinate.h）不登记：纯头无状态常量/函数约定，无可判定
//     的实例语义，按「无意义就不注册」口径如实留白（引用一律 include 头文件）。
//
// ── 命名口径 ─────────────────────────────────────────────────────────────
//   · 全局注册表进程内共享 ⇒ 引擎条目一律带 "engine." 前缀防跨模块撞名；
//     前缀内小写下划线对齐子系统文件名（context_host / ui_canvas_bridge）。
//
// ── 幂等口径 ─────────────────────────────────────────────────────────────
//   · register_*_types() 可任意次调用：重名（含本函数上次登记的结果）按
//     already_exists 归一为成功返回，不覆盖既有条目。
//   · 【口径与前提（P2-1 如实挂账）】条目名 `engine.` 前缀做命名空间隔离；
//     already_exists 视为他人同名注册、按幂等归一为成功——类型不符的风险
//     由命名前缀规避：runtime 侧 TypeRegistry 只存 creator_fn、无类型指纹，
//     「同名不同类型」在本入口不可识别（若他人强占 engine.* 同名异类型条目，
//     本层不察觉、按已登记处理；本轮零侵入 runtime，如实挂账不做类型核验）。
//
// ── 对外 API 口径 ────────────────────────────────────────────────────────
//   · 操作类返回 mylib::result；谓词/查询返回裸 bool。类名 camelCase，
//     函数与变量 snake_case；中文注释密度参照 context_host.h。
// ==============================================================================

#include "../../mylib/result.hpp"

#include <cstddef>
#include <cstdint>
#include <string>

namespace rhi { class context; }   // 仅需指针参数，完整类型由实现与调用方按需包含（同 context_host.h）

namespace engine::core {

/// 宿主子系统条目名（全局 TypeRegistry 键）
inline constexpr const char* kContextHostEntry = "engine.context_host";
/// 渲染管线（ui 画布承接桥）条目名（SDL2 缺失的构建不登记）
inline constexpr const char* kUiCanvasBridgeEntry = "engine.ui_canvas_bridge";
/// ECS 世界条目名（实例型：每个条目实例是独立世界，r5.4 起登记）
inline constexpr const char* kEcsWorldEntry = "engine.ecs_world";

// ==============================================================================
// contextHostSubsystem —— 上下文宿主子系统的可构造注册表条目
//
// contextHost 本体是静态门面（物理池为进程级匿名空间状态），不能直接作为
// 「按名创建」的条目对象；本包装提供无参构造，实例方法逐一委托静态门面
// （【P2-4】生命周期 + 查询 + 观测面共 12 个公开方法全量委托，签名逐字对齐
// context_host.h 的静态门面，无自有逻辑）：
//   · create_typed<kContextHostEntry>() 每次得到独立句柄，操作同一宿主；
//   · 语义可判定：is_active() / logical_count() / physical_count() /
//     physical_id_of() / is_hosted() / ref_count_of() / is_thread_owner() /
//     gl_thread_violation_count() / coexist_warning_count() / release_gl_claim()。
// 条目实例不持有任何宿主状态，析构无副作用（不隐式 deactivate）。
// ==============================================================================
class contextHostSubsystem {
public:
    contextHostSubsystem() = default;

    /// 激活宿主（委托 contextHost::activate；幂等，失败见 message()）
    mylib::result<void> activate();

    /// 去激活宿主（委托 contextHost::deactivate；幂等）
    mylib::result<void> deactivate();

    /// 宿主当前是否处于激活状态
    bool is_active() const;

    /// 已初始化的宿主逻辑上下文数量（activate 前 / 全部归还后恒 0）
    size_t logical_count() const;

    /// 物理池条目数量（空池 = 0）
    size_t physical_count() const;

    // ── 观测/判别面（委托 contextHost 静态门面，签名逐字对齐）────────────────

    /// 逻辑上下文 → 物理条目标识（非宿主对象/空指针/未 initialize 返回 0）
    uint64_t physical_id_of(const rhi::context* logical) const;

    /// 对象级判别：该上下文是否宿主创建（与 GPU/初始化状态无关；空指针 false）
    bool is_hosted(const rhi::context* logical) const;

    /// 逻辑上下文所在物理条目的引用计数（非宿主对象返回 0）
    size_t ref_count_of(const rhi::context* logical) const;

    /// 当前线程是否持有该 GL 逻辑上下文的绑定声明（空指针/非宿主 false）
    bool is_thread_owner(const rhi::context* logical) const;

    /// GL 线程独占违规累计次数（他线程在持有时抢占 make_current_on_thread）
    uint64_t gl_thread_violation_count() const;

    /// 宿主激活期 GL 共存观测累计次数（只观测不阻断，见 context_host.h）
    uint64_t coexist_warning_count() const;

    /// 显式释放当前线程对该 GL 逻辑上下文的绑定声明（线程交接；失败见 message()）
    mylib::result<void> release_gl_claim(const rhi::context* logical);
};

// ==============================================================================
// 注册入口（按子系统分组；均可重复调用，幂等）
// ==============================================================================

/// 登记宿主子系统条目（engine.context_host）
mylib::result<void> register_engine_host_types();

/// 登记渲染管线条目（engine.ui_canvas_bridge；无 SDL2 构建为空成功）
mylib::result<void> register_engine_render_types();

/**
 * @brief 登记 ECS 子系统条目（engine.ecs_world）
 *
 * 实现为 `register_once<engine::ecs::world>(kEcsWorldEntry)`：幂等
 * （already_exists 归一为成功、不覆盖既有条目），登记类型 =
 * `engine::ecs::world`（默认构造、非拷贝非移动）。create_typed 每次创建
 * **独立世界实例**——条目实例彼此隔离，与 contextHostSubsystem 操作同一
 * 静态门面的语义不同。头文件不引入 world.h（常量只是字符串，保持轻头）。
 */
mylib::result<void> register_engine_ecs_types();

/// 一站式登记全部引擎子系统条目（宿主 + 渲染管线 + ECS；幂等）
mylib::result<void> register_engine_types();

/// 查询引擎条目是否存在（薄封装 type_registry_index().has()，不重复造轮子）
bool has_engine_type(const std::string& name);

} // namespace engine::core
