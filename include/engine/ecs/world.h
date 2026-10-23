#pragma once

// ==============================================================================
// engine/ecs/world.h —— ECS 世界门面（r5.1 核心数据层 + r5.2 查询层 + r5.3 系统调度层）
//
// 模块用途：对外主入口（r5.1 核心数据层 + r5.2 查询/视图层 + r5.3 系统调度层）。承载
//   · 实体生命周期：create_entity（槽位分配，index 0 保留不产出）/
//     destroy_entity（级联移除全部组件 + 槽位进自由链表 + generation++）/
//     is_valid（代数比对谓词，裸 bool）。
//   · 组件存取（模板薄封装，非模板内核落 world.cpp、存储核心落 storage.*）：
//     add_component / remove_component / get_component / has_component。
//   · 查询/视图（r5.2，模板薄封装、语义见 view.h）：view_of<Ts...>() → 按
//     「签名包含查询集」筛匹配桶集逐行产出（实体 + 组件指针裸值）；非模板
//     筛选核心落 view.cpp。
//   · 系统调度（r5.3，系统表实现见 system.h）：register_system（重名
//     already_exists）/ run_systems（按稳定序**串行**执行）/ update
//     （= run_systems，对齐 engineLoop 每帧回调签名）/ bind_loop（薄辅助：
//     挂接 register_update 并处置返回值）/ has_system（谓词裸 bool）。
//   · 观测面：entity_count / archetype_count / migration_count /
//     invalid_handle_count。
//
// ── 返回口径（仓库约定）────────────────────────────────────────────────────
//   · 操作类返回 mylib::result<T>；谓词/查询返回裸值（bool / 指针）。
//   · 错误码：重复 add → already_exists；remove/get 目标组件不存在 →
//     not_found；**null / 过期（代数不符）等无效实体句柄上的全部操作一律
//     返回 not_found**（销毁、增、删组件均同口径；get 返回 nullptr、
//     has 返回 false），不引入单独的 invalid_argument 句柄错误码。
//
// ── invalid_handle_count 口径（写死并保持一致）────────────────────────────
//   · 计「句柄判别结果为无效」的次数：**每次 is_valid(e)==false 判别 +1**，
//     无论来自公共 is_valid 调用还是内部判别（destroy/add/remove/get/has
//     的前置校验，含内部判别——它们均经 is_valid 这唯一判别口径）；判别
//     结果为有效的调用一律不计。因此「同一次 API 调用」至多计 1 次
//     （模板层先判、判无效即返回，不再进入内核）。该计数是只读观测面
//     的一部分：const 成员内累加，计数器标 mutable（仅此计数器可变）。
//
// ── 线程口径（硬约束，见计划 §2.1）────────────────────────────────────────
//   · world 的实体/组件变更**外部串行**：同一时刻至多一个调用方写 world
//     （与 engineLoop::start/stop 外部串行口径一致）；查询只读同理，且
//     **view 构造与整轮遍历期间世界不得发生结构变更**（迁移/尾行回填移动
//     行，详见 view.h 头注）。
//   · 本类**不加锁**（保持轻量，r5 不引入同步原语）；违反口径的并发写
//     属调用方错误。
//   · **engineLoop 打通口径（r5.3，计划 §2.1 系统节）**：engineLoop 每个
//     更新回调是**独立并行 task**（每回调一个 task_token 并行进线程池、帧末
//     收齐），多个回调同时触达同一 world 时其变更**必须外部串行**（同一时刻
//     至多一个回调写 world）；查询只读同理。systems 本轮一律在 run_systems
//     内**串行**执行，**并行 system 调度不做**（读写声明预留于 system.h）。
//
// ── 数据一致性要点 ────────────────────────────────────────────────────────
//   · 每个存活实体恒有有效行定位（新实体直接落空签名桶 {∅}），销毁/迁移
//     经 swap-remove 回填保持行紧凑、回填后同步更新定位表。
//   · 迁移失败处置在 storage 层（先分配目标行再逐列 move；失败时目标行回滚
//     完备、行结构与定位表不动，源行已 move 列呈 moved-from、值丢失——同
//     storage.cpp/storage.h 详注口径）。
//   · 空桶与空 chunk 创建后保留不回收（回收策略为后续增添，避免指针悬空）。
//
// ── 查询、系统调度（r5.2/r5.3 已落地）与后续增添（接口预留不锁死）────────
//   · 查询/视图：world::view_of<Ts...>()（view.h；签名包含匹配驱动、匹配
//     桶集逐行产出）。修饰词 exclude / any 为**后续增添**——view.h 内标签
//     占位 + querySpec 修饰词位预留（本轮不实现不消费）；
//   · 系统调度（r5.3 已落地）：register_system(name, fn, order) /
//     run_systems(frame_index) / update(frame_index) / bind_loop(engineLoop&)
//     / has_system(name)（system.h；按稳定序串行执行、order 排序天然支持
//     后注册系统；并行 system 调度不做，读写声明仅注释预留）；
//   · 组件类型：component_type_of<T>() 自动分配 ID，新组件零改动接入；
//   · 注册表接线：engine.ecs_world 条目（r5.4，本头不含注册表概念）。
//
// world 非拷贝非移动（持有唯一桶表与实体定位表，无可移植语义）。
// ==============================================================================

#include "../../mylib/result.hpp"
#include "entity.h"
#include "storage.h"
#include "system.h"
#include "view.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <utility>
#include <vector>

namespace engine::core {
class engineLoop;  ///< bind_loop 入参前向声明（engine/core/engine_loop.h；本头不引入）
} // namespace engine::core

namespace engine::ecs {

class world {
public:
    world();
    ~world();

    world(const world&) = delete;
    world& operator=(const world&) = delete;
    world(world&&) = delete;
    world& operator=(world&&) = delete;

    // ── 实体生命周期 ─────────────────────────────────────────────────────
    /// 创建实体（落空签名桶；index 0 永不产出，代数从 0 起随销毁递增）
    mylib::result<entity> create_entity();

    /// 销毁实体：级联移除全部组件（桶内 swap-remove 行回填）+ 槽位进自由
    /// 链表 + generation++（代数防悬挂）。null/过期句柄 → not_found。
    mylib::result<void> destroy_entity(entity e);

    /// 谓词：句柄是否指向存活实体（index/代数/存活三重比对；裸 bool）
    bool is_valid(entity e) const;

    // ── 组件存取（模板薄封装；非模板内核在 world.cpp，存储核心在 storage.*）──

    /// 为实体添加组件（就地构造 Args...）。重复添加 → already_exists；
    /// 无效实体 → not_found。组件值先在栈上构造、再移动进列——构造抛出时
    /// world 状态未动（存储层迁移同样先分配目标行再逐列 move）。
    template <class T, class... Args>
    mylib::result<void> add_component(entity e, Args&&... args) {
        if (!is_valid(e)) {
            return mylib::result<void>::failure(
                mylib::error_code::not_found, "add_component: 实体句柄无效（null/过期）");
        }
        T value(std::forward<Args>(args)...);  ///< 临时对象：抛出时 world 未动
        return add_component_erased(e, component_type_of<T>(), &value);
    }

    /// 移除组件（不存在 / 实体无效 → not_found；成功触发桶回迁迁移）
    template <class T>
    mylib::result<void> remove_component(entity e) {
        return remove_component_erased(e, component_type_of<T>());
    }

    /// 取组件可变指针（实体无效 / 无该组件 → nullptr——谓词裸值口径）
    /// 指针失效：add/remove 迁移换行、destroy_entity 尾元素回填、world 析构后，
    /// 此前取得的组件指针/引用全部失效，须重新 get（计划 §5 回填/迁移口径）。
    template <class T>
    T* get_component(entity e) {
        return const_cast<T*>(static_cast<const T*>(
            get_component_erased(e, component_type_of<T>())));
    }

    /// 取组件只读指针（同 nullptr 口径与指针失效语义）
    template <class T>
    const T* get_component(entity e) const {
        return static_cast<const T*>(get_component_erased(e, component_type_of<T>()));
    }

    /// 谓词：实体是否含该组件（实体无效 → false，且计 invalid_handle_count）
    template <class T>
    bool has_component(entity e) const {
        return has_component_erased(e, component_type_of<T>());
    }

    // ── 查询（r5.2，见 view.h；谓词/查询裸值口径：不返回 result）──────────────

    /// 组合查询视图：筛出「签名包含 Ts...」的桶集，chunk 内逐行产出
    /// std::tuple<entity, Ts*...> 裸值（句柄 + 组件指针）。匹配由桶集驱动、
    /// 不做逐实体交集；exclude / any 修饰词为后续增添（view.h 内占位）。
    /// 空查询 view_of<> 的 required 为空 ⇒ 匹配全部桶、只产句柄（自然退化）。
    /// 遍历口径：**构造与整轮遍历期间世界不得发生结构变更**（外部串行，
    /// 见 view.h 头注）；产出指针与 get_component 同失效口径。
    template <class... Ts>
    view<Ts...> view_of() {
        return view<Ts...>(store().archetypes());
    }

    // ── 系统调度（r5.3，系统表实现见 system.h）──────────────────────────────

    /// 注册系统：name 在 world 内唯一（重名 → already_exists，失败不改表）；
    /// order = 执行序（小者先；同 order 按注册序稳定，天然支持后注册系统）。
    /// 空 fn → invalid_argument（对齐 engineLoop::register_update 空回调口径）。
    mylib::result<void> register_system(std::string name,
                                        std::function<void(world&, uint64_t)> fn,
                                        int order = 0);

    /// 按执行序**串行**执行全部系统（空表成功空转）。系统 fn 异常不经本层
    /// 捕获：直接调用时传播给调用方；经 bind_loop 挂 engineLoop 时沿 future
    /// 收齐传播为本帧失败（对齐 engineLoop::update 口径）。并行 system 调度
    /// 不做（读写声明预留于 system.h）。
    mylib::result<void> run_systems(uint64_t frame_index);

    /// 每帧入口：**= run_systems**（签名对齐 engineLoop 的 update_callback
    /// void(uint64_t)；返回值处置见 bind_loop 注与文件头注线程口径）
    mylib::result<void> update(uint64_t frame_index);

    /// 薄辅助：把 update 注册进 loop 的更新回调表（计划 §2.1「或」选项）。
    /// **生命周期**：注册的回调捕获本 world 的 this ⇒ **world 必须比 loop 长寿**
    /// （loop 仍在跑帧时销毁 world = use-after-free）。
    /// **单次绑定**：**每个 world 至多 bind_loop 一次**——重复调用会注册多个回调，
    /// 每帧对同一 world 执行两遍，且各回调为独立并行 task、会并发触达 world
    /// （违反本类外部串行硬约束）。
    /// **运行期注册禁令**：系统执行期间（run_systems 遍历系统表时）禁止
    /// register_system（vector 插入使迭代器失效）。
    /// **返回值处置**：回调签名为 void(uint64_t)，update 的 result 在此吞掉——
    /// run_systems 当前无失败路径（空表/逐系统执行恒成功；系统异常不被吞、
    /// 仍经 future 传播为帧失败）。若未来给 run_systems 扩展失败路径，须改为
    /// 抛出以经 future 传播，不得静默（届时同步本注释与文件头注）。
    mylib::result<void> bind_loop(engine::core::engineLoop& loop);

    /// 谓词：系统是否已注册（裸 bool；与执行序无关）
    bool has_system(const std::string& name) const;

    // ── 观测面 ───────────────────────────────────────────────────────────
    size_t entity_count() const;        ///< 存活实体数
    size_t archetype_count() const;     ///< 当前桶数（含空桶；迁移建桶可观测）
    uint64_t migration_count() const;   ///< 累计 archetype 迁移次数（成功的 add/remove 各件 +1）
    uint64_t invalid_handle_count() const;  ///< 句柄判别为无效的次数（口径见文件头注）

    // ── 后续增添（见文件头注「查询、系统调度与后续增添」）────────────────────
    // 系统调度 r5.3、注册表接线 r5.4 均已落地（engine.ecs_world 见
    // engine/core/engine_registry.h；本头不含注册表概念）。余下：exclude/any
    // 查询修饰词、并行 system 调度、空桶回收等后续增添（接口/结构位预留，
    // 见文件头注相关段落，不构成新承诺）。

private:
    /// 实体槽位表项（slots_[0] 恒为保留 null 槽，永不分配/存活）
    struct entitySlot {
        uint32_t generation = 0;  ///< 当前代数（销毁即 ++，复用句柄取此代数）
        bool alive = false;       ///< 是否存活
        uint32_t next_free = 0;   ///< 仅 !alive：自由链表下一槽（0 = 链尾哨兵）
        rowLocation loc;          ///< 仅 alive：桶内行定位
    };

    // ── 模板薄封装依赖的非模板内核（定义于 world.cpp；含全部句柄校验）─────
    mylib::result<void> add_component_erased(entity e, component_type_id id, void* value);
    mylib::result<void> remove_component_erased(entity e, component_type_id id);
    const void* get_component_erased(entity e, component_type_id id) const;
    bool has_component_erased(entity e, component_type_id id) const;

    /// 句柄校验（**唯一判别口径**：经 is_valid，判无效即计
    /// invalid_handle_count）；有效时经 out 回传槽位指针
    bool validate(entity e, const entitySlot** out) const;

    /// 迁移落地：更新实体定位 + 源桶回填实体的定位（storage 迁移结果消费）
    void apply_migration(const entity& e, const migrationOutcome& outcome);

    // ── 数据成员 ─────────────────────────────────────────────────────────
    std::vector<entitySlot> slots_;  ///< 槽位表（下标 0 = 保留 null 槽）
    uint32_t free_head_ = 0;         ///< 槽位自由链表头（0 = 空链；index 0 永不入链）
    size_t alive_count_ = 0;         ///< 存活实体数（entity_count 缓存）
    archetypeStore store_;           ///< 签名 → archetype 桶表
    uint64_t migration_count_ = 0;   ///< 累计迁移次数
    /// 【口径见文件头注】句柄判别为无效的累计次数；is_valid/校验为 const
    /// 观测面，故该计数器为 mutable（唯一可变的观测计数）
    mutable uint64_t invalid_handle_count_ = 0;
    systemTable systems_;  ///< 系统表（r5.3；表内恒为执行序，语义见 system.h）

    // ── 内部访问层（view_of 经 store() 取桶集；系统调度不经此层）────────────
    // world 成员模板直接访问私有层（成员可触私有层，无需公开桶容器形态、
    // 不锁死存储细节；如需跨类访问届时再改 friend，本轮不定死）。系统即
    // 函数（system.h）：读经 view_of、写经组件 API，不新增跨类接缝。
    archetypeStore& store() noexcept { return store_; }
    const archetypeStore& store() const noexcept { return store_; }
};

} // namespace engine::ecs
