// ==============================================================================
// engine/core/engine_registry.cpp —— 引擎子系统类型注册表接线（游戏引擎基建 r4）
//
// 落地 include/engine/core/engine_registry.h 的设计：
//   · 宿主条目 = contextHostSubsystem 包装（静态门面不可构造 ⇒ 包装成可构造
//     视图，实例方法逐一委托 contextHost，语义真实可判定）；
//   · 渲染管线条目 = uiCanvasBridge 本体（可默认构造；创建即「未 create」
//     初始态）。SDL2 缺失构建不编入桥接源 ⇒ 条目不登记（编译期门禁，
//     避免引用未入库符号）；
//   · ECS 条目 = engine::ecs::world 本体（默认构造、非拷贝非移动）：登记为
//     engine.ecs_world，create_typed 每次得到**独立世界实例**（实例隔离，
//     与宿主条目「多实例操作同一静态门面」不同）；
//   · 坐标层不登记：纯头无状态约定，无可构造实例语义（如实留白）。
//
// 幂等：register_* 统一走 register_once 辅助——重名 already_exists 归一为
// 成功（不覆盖既有条目），因此 register_engine_types() 可任意次调用。
// ==============================================================================

#include "engine/core/engine_registry.h"

#include "engine/core/context_host.h"
#include "engine/ecs/world.h"
#include "runtime/registry/type_registry.hpp"

#ifdef MYLIB_ENGINE_HAS_UI_BRIDGE
#include "engine/core/ui_canvas_bridge.h"
#endif

namespace engine::core {

using runtime::registry::type_registry_index;

// ==============================================================================
// contextHostSubsystem —— 宿主静态门面的可构造视图（全部委托，零自有状态）
// ==============================================================================

mylib::result<void> contextHostSubsystem::activate() {
    return contextHost::activate();
}

mylib::result<void> contextHostSubsystem::deactivate() {
    return contextHost::deactivate();
}

bool contextHostSubsystem::is_active() const {
    return contextHost::is_active();
}

size_t contextHostSubsystem::logical_count() const {
    return contextHost::logical_count();
}

size_t contextHostSubsystem::physical_count() const {
    return contextHost::physical_count();
}

// ── 观测/判别面（【P2-4】委托 contextHost 静态门面，签名逐字对齐 context_host.h）──

uint64_t contextHostSubsystem::physical_id_of(const rhi::context* logical) const {
    return contextHost::physical_id_of(logical);
}

bool contextHostSubsystem::is_hosted(const rhi::context* logical) const {
    return contextHost::is_hosted(logical);
}

size_t contextHostSubsystem::ref_count_of(const rhi::context* logical) const {
    return contextHost::ref_count_of(logical);
}

bool contextHostSubsystem::is_thread_owner(const rhi::context* logical) const {
    return contextHost::is_thread_owner(logical);
}

uint64_t contextHostSubsystem::gl_thread_violation_count() const {
    return contextHost::gl_thread_violation_count();
}

uint64_t contextHostSubsystem::coexist_warning_count() const {
    return contextHost::coexist_warning_count();
}

mylib::result<void> contextHostSubsystem::release_gl_claim(const rhi::context* logical) {
    return contextHost::release_gl_claim(logical);
}

// ==============================================================================
// 注册辅助：重名（already_exists）归一为成功 ⇒ 分组与总入口全部幂等
// ==============================================================================

namespace {

template<typename T>
mylib::result<void> register_once(const std::string& name) {
    // 【口径与前提（P2-1 如实挂账）】条目名 `engine.` 前缀做命名空间隔离；
    // already_exists 视为他人同名注册、按幂等归一为成功，类型不符风险由
    // 命名前缀规避——runtime 侧 TypeRegistry 只存 creator_fn、无类型指纹，
    // 「同名不同类型」在本层不可识别（零侵入 runtime，不加类型核验，如实挂账）。
    auto r = type_registry_index().register_type<T>(name);
    if (r.ok()) {
        return mylib::result<void>::success();
    }
    if (r.error() == mylib::error_code::already_exists) {
        // 已登记同名条目 = 幂等成功（不覆盖既有条目，含本函数上次登记结果）
        return mylib::result<void>::success();
    }
    return mylib::result<void>::failure(r.error(), r.message());
}

} // namespace

// ==============================================================================
// 分组注册入口
// ==============================================================================

mylib::result<void> register_engine_host_types() {
    return register_once<contextHostSubsystem>(kContextHostEntry);
}

mylib::result<void> register_engine_render_types() {
#ifdef MYLIB_ENGINE_HAS_UI_BRIDGE
    // uiCanvasBridge 默认构造 ⇒ is_created()==false 初始态，条目语义可判定
    return register_once<uiCanvasBridge>(kUiCanvasBridgeEntry);
#else
    // 本构建未编入 r3 桥接源（SDL2 缺失）：无可登记条目，空成功如实返回
    return mylib::result<void>::success();
#endif
}

mylib::result<void> register_engine_ecs_types() {
    // world 默认构造（非拷贝非移动）⇒ register_type<world> 的 make_shared<world>()
    // 可直接登记；create_typed<world> 每次创建独立世界（条目实例即独立世界）。
    // 幂等口径同 register_once：重名 already_exists 归一为成功、不覆盖。
    return register_once<engine::ecs::world>(kEcsWorldEntry);
}

mylib::result<void> register_engine_types() {
    // 按子系统分组依次登记；任一组失败即停（分组内已幂等，重跑安全）
    auto r = register_engine_host_types();
    if (!r.ok()) {
        return mylib::result<void>::failure(r.error(), "宿主条目登记失败: " + r.message());
    }
    r = register_engine_render_types();
    if (!r.ok()) {
        return mylib::result<void>::failure(r.error(), "渲染管线条目登记失败: " + r.message());
    }
    return register_engine_ecs_types();
}

bool has_engine_type(const std::string& name) {
    return type_registry_index().has(name);
}

} // namespace engine::core
