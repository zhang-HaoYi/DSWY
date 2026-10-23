// ==============================================================================
// engine/ecs/world.cpp —— 世界门面非模板内核（r5.1 核心数据层）
//
// 落地 include/engine/ecs/world.h 的设计：
//   · 实体生命周期：槽位表（下标 0 保留 null 槽）+ 槽位自由链表（头插/头取
//     O(1)，index 0 永不入链故 0 兼任链尾哨兵）+ 销毁即 generation++；
//     create_entity 先备空签名桶再落行，任一步失败即回退，不留半状态；
//   · 句柄校验唯一走 world::is_valid（invalid_handle_count 计数口径的
//     唯一发生点：判别结果为无效 +1，有效不计）；
//   · 组件存取内核：校验 → 桶签名判重/判定 → 委托 archetypeStore 迁移 →
//     消费迁移结果更新定位表（实体 + 源桶回填实体）→ 累计迁移计数；
//   · 模板薄封装在 world.h（add 的组件值先栈上构造再移交，构造抛出时
//     world 状态未动）；
//   · 系统调度薄门面（r5.3）：register_system / run_systems / update /
//     has_system 全部委托 systemTable（system.cpp）；update = run_systems；
//     bind_loop 把 update 挂进 engineLoop 的更新回调表——回调签名为
//     void(uint64_t)，result 在回调内吞掉（口径与未来失败路径处置见 world.h）。
// ==============================================================================

#include "engine/ecs/world.h"

#include "engine/core/engine_loop.h"

#include <new>
#include <string>
#include <utility>

namespace engine::ecs {

// ==============================================================================
// 构造 / 析构（非拷贝非移动；桶表级联析构在用组件）
// ==============================================================================
world::world() {
    slots_.resize(1);  ///< 下标 0 = 保留 null 槽（alive=false，永不分配）
}

world::~world() = default;  ///< store_ → archetype → chunk 析构时级联析构组件

// ==============================================================================
// 实体生命周期
// ==============================================================================
mylib::result<entity> world::create_entity() {
    // ── 1) 备空签名桶（失败则不产生任何槽位变更）────────────────────────────
    auto arch = store_.find_or_create(componentSignature{});
    if (!arch.ok()) {
        return mylib::result<entity>::failure(arch.error(), arch.message());
    }
    archetype* empty_arch = arch.value();

    // ── 2) 取句柄：自由链表头（代数 = 销毁时已 ++ 的当前代数）或新槽（首代 0）─
    entity e;
    bool recycled = false;
    if (free_head_ != 0) {
        e.index = free_head_;
        e.generation = slots_[free_head_].generation;
        free_head_ = slots_[free_head_].next_free;  ///< 链表头取出
        recycled = true;
    } else {
        try {
            slots_.emplace_back();  ///< 新槽：generation=0 / alive=false / next_free=0
        } catch (const std::bad_alloc&) {
            return mylib::result<entity>::failure(
                mylib::error_code::internal_error, "create_entity: 槽位表扩容失败（内存不足）");
        }
        e.index = static_cast<uint32_t>(slots_.size() - 1);
        e.generation = 0;  ///< 首代句柄；销毁后 ++、复用即代数防悬挂
    }

    // ── 3) 落桶行：失败则句柄归还（链表复原 / 新槽弹出），不留半状态 ────────
    auto row = empty_arch->allocate_row(e);
    if (!row.ok()) {
        if (recycled) {
            slots_[e.index].next_free = free_head_;
            free_head_ = e.index;  ///< 归还自由链表头
        } else {
            slots_.pop_back();
        }
        return mylib::result<entity>::failure(row.error(), row.message());
    }

    // ── 4) 落槽：存活 + 定位，计数闭环 ────────────────────────────────────
    entitySlot& slot = slots_[e.index];
    slot.alive = true;
    slot.next_free = 0;
    slot.loc = row.value();
    ++alive_count_;
    return mylib::result<entity>::success(e);
}

mylib::result<void> world::destroy_entity(entity e) {
    const entitySlot* s = nullptr;
    if (!validate(e, &s)) {
        return mylib::result<void>::failure(
            mylib::error_code::not_found, "destroy_entity: 实体句柄无效（null/过期）");
    }
    const rowLocation loc = s->loc;

    // ── 级联移除全部组件：桶内 swap-remove 行回填（析构本行全列）────────────
    rowRelease rel;
    auto released = loc.arch->release_row(loc, rel);
    if (!released.ok()) {
        return mylib::result<void>::failure(released.error(), released.message());  ///< 防御
    }
    if (rel.backfilled) {
        // 尾行实体被换进被删行：同步其定位（该实体在本 world 内必然存活）
        slots_[rel.backfill_entity.index].loc = rel.backfill_location;
    }

    // ── 槽位回收：generation++（代数防悬挂）→ 头插进自由链表 ────────────────
    entitySlot& slot = slots_[e.index];
    slot.alive = false;
    slot.loc = rowLocation{};
    ++slot.generation;            ///< 旧句柄（同 index 旧代数）即刻判失效
    slot.next_free = free_head_;  ///< 头插 O(1)；index 0 永不入链（0 = 链尾哨兵）
    free_head_ = e.index;
    --alive_count_;
    return mylib::result<void>::success();
}

bool world::is_valid(entity e) const {
    const bool valid = e.index != 0 && static_cast<size_t>(e.index) < slots_.size() &&
                       slots_[e.index].alive && slots_[e.index].generation == e.generation;
    if (!valid) {
        ++invalid_handle_count_;  ///< 口径：判别结果为无效即 +1（含内部判别）
    }
    return valid;
}

// ==============================================================================
// 组件存取内核（模板薄封装 → 此处；全部操作类错误在此落 result）
// ==============================================================================
mylib::result<void> world::add_component_erased(entity e, component_type_id id, void* value) {
    const entitySlot* s = nullptr;
    if (!validate(e, &s)) {  ///< 走 is_valid 唯一判别口径（模板层已先判、此处不可再为假）
        return mylib::result<void>::failure(
            mylib::error_code::not_found, "add_component: 实体句柄无效（null/过期）");
    }
    if (value == nullptr) {
        return mylib::result<void>::failure(mylib::error_code::invalid_argument,
                                            "add_component: 组件值为空");
    }
    if (s->loc.arch->has_component(id)) {
        return mylib::result<void>::failure(mylib::error_code::already_exists,
                                            "add_component: 实体已含该组件");
    }
    auto migrated = store_.add_component(e, s->loc, id, value);
    if (!migrated.ok()) {
        return mylib::result<void>::failure(migrated.error(), migrated.message());
    }
    apply_migration(e, migrated.value());
    ++migration_count_;  ///< 累计迁移次数（成功迁移才计）
    return mylib::result<void>::success();
}

mylib::result<void> world::remove_component_erased(entity e, component_type_id id) {
    const entitySlot* s = nullptr;
    if (!validate(e, &s)) {
        return mylib::result<void>::failure(
            mylib::error_code::not_found, "remove_component: 实体句柄无效（null/过期）");
    }
    if (!s->loc.arch->has_component(id)) {
        return mylib::result<void>::failure(mylib::error_code::not_found,
                                            "remove_component: 实体不含该组件");
    }
    auto migrated = store_.remove_component(e, s->loc, id);
    if (!migrated.ok()) {
        return mylib::result<void>::failure(migrated.error(), migrated.message());
    }
    apply_migration(e, migrated.value());
    ++migration_count_;
    return mylib::result<void>::success();
}

const void* world::get_component_erased(entity e, component_type_id id) const {
    const entitySlot* s = nullptr;
    if (!validate(e, &s)) {
        return nullptr;  ///< 谓词/查询裸值口径：无效句柄不抛、不返回 result
    }
    const archetype* arch = s->loc.arch;
    if (!arch->has_component(id)) {
        return nullptr;
    }
    const chunk* block = s->loc.in_chunk;
    return block->column_data(arch->column_of(id), s->loc.row);
}

bool world::has_component_erased(entity e, component_type_id id) const {
    const entitySlot* s = nullptr;
    if (!validate(e, &s)) {
        return false;
    }
    return s->loc.arch->has_component(id);
}

// ==============================================================================
// 校验与迁移落地
// ==============================================================================
bool world::validate(entity e, const entitySlot** out) const {
    if (!is_valid(e)) {  ///< 唯一判别口径：无效即在此计 invalid_handle_count
        if (out != nullptr) {
            *out = nullptr;
        }
        return false;
    }
    if (out != nullptr) {
        *out = &slots_[e.index];
    }
    return true;
}

void world::apply_migration(const entity& e, const migrationOutcome& outcome) {
    slots_[e.index].loc = outcome.location;
    if (outcome.release.backfilled) {
        // 源桶尾行回填实体换位：同步其定位（swap-remove 保持行紧凑的关键记账）
        slots_[outcome.release.backfill_entity.index].loc = outcome.release.backfill_location;
    }
}

// ==============================================================================
// 观测面
// ==============================================================================
size_t world::entity_count() const {
    return alive_count_;
}

size_t world::archetype_count() const {
    return store_.size();  ///< 含空桶（空桶/空 chunk 保留，回收策略后续增添）
}

uint64_t world::migration_count() const {
    return migration_count_;
}

uint64_t world::invalid_handle_count() const {
    return invalid_handle_count_;
}

// ==============================================================================
// 系统调度（r5.3）—— 薄门面委托 systemTable（实现于 system.cpp）
// ==============================================================================
mylib::result<void> world::register_system(std::string name,
                                           std::function<void(world&, uint64_t)> fn,
                                           int order) {
    return systems_.add(std::move(name), std::move(fn), order);
}

mylib::result<void> world::run_systems(uint64_t frame_index) {
    return systems_.run(*this, frame_index);  ///< 按稳定序串行执行（system.h）
}

mylib::result<void> world::update(uint64_t frame_index) {
    return run_systems(frame_index);  ///< = run_systems（engineLoop 每帧回调口径）
}

mylib::result<void> world::bind_loop(engine::core::engineLoop& loop) {
    // 返回值处置：回调签名为 void(uint64_t)，update 的 result 在此吞掉——
    // run_systems 当前无失败路径（恒成功）；系统 fn 异常不经此捕获、向 engineLoop
    // 抛出后经 future 收齐传播为本帧失败（详见 world.h bind_loop 注释）。
    return loop.register_update([this](uint64_t frame_index) {
        (void)update(frame_index);
    });
}

bool world::has_system(const std::string& name) const {
    return systems_.has(name);  ///< 谓词裸 bool（与执行序无关）
}

} // namespace engine::ecs
