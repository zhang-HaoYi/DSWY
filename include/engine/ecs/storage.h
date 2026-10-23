#pragma once

// ==============================================================================
// engine/ecs/storage.h —— 组件存储核心：类型 ID / 签名 / chunk / archetype（r5.1）
//
// 模块用途（Archetype/Chunk 方案 B，计划 §2.1）：
//   · 组件类型 ID：component_type_id = uint32_t，由 component_type_of<T>()
//     模板静态局部变量在**首次实例化**时分配（进程内单调递增，0 保留为
//     无效）。未来增添：新组件类型 = 新 T 首次使用即自动获得 ID，**无需改
//     ECS 核心**（增添接口第一落点）。
//   · 组件签名 componentSignature：升序去重的 id 列表（sorted vector），是
//     archetype 的键；相等比较按完整列表逐个比对。
//   · chunk：固定 512 行的 SoA 列存储——每组件类型一列（连续原始字节），
//     行号 = 实体在本桶内的下标；另设恒存在的 entity 列（行→句柄，非签名
//     组成）。列经**类型擦除函数表**（componentTypeOps：stride/construct/
//     move/destroy，首次登记组件类型时填充）操作——**archetype 核心不
//     include 任何具体组件类型**。
//   · archetype：签名 → chunk 链（桶内签名恒定）；行 swap-remove 回填保持
//     行紧凑（尾行交换进空位，数据随行迁移）。
//   · archetypeStore：签名 → archetype 映射（unordered_map，哈希键 = 签名
//     哈希；**哈希碰撞在桶内用完整 sorted id 列表逐个比对**消解，对齐仓库
//     descriptor cache 口径），并承载 archetype 迁移（add/remove 组件的行
//     迁移：先分配目标行再逐列 move；失败时目标行回滚完备（行结构与定位表
//     不动），源行已 move 列呈 moved-from、值丢失——同 storage.cpp 详注口径）。
//
// 头源分离（硬要求）：模板只出现在本头的薄封装（component_type_of<T>），
// 非模板逻辑全部落 src/engine/ecs/storage.cpp——archetype 核心不感知任何
// 具体组件类型；「公共头变更须至少一个真实 TU 包含编译」由 test_ecs 保障。
//
// 组件要求：可拷贝/可移动、无继承多态（POD-ish），存储层按值构造+迁移；
// 对齐不得超过 alignof(std::max_align_t)（列缓冲按 operator new 对齐，
// component_type_of<T> 内 static_assert 钉死）。
//
// 线程口径：存储层不加锁；world 的实体/组件变更外部串行（见 world.h）。
//
// 扩展点（已落地 / 后续增添，不锁死设计）：
//   · t2 view（r5.2 已落地）：经 archetypeStore::archetypes() 只读遍历桶集 + chunk 行扫描；
//   · t3 system（r5.3 已落地）：系统 = world 门面上注册/按序执行的函数，组件读写
//     经 view_of / get_component（本头不预留任何执行概念）；
//   · 存储策略：列操作表 type-erased 已就位，未来可并存第二种池实现；
//   · 桶/chunk 回收：空桶与空 chunk 当前保留不回收（策略后续增添）。
// ==============================================================================

#include "../../mylib/result.hpp"
#include "entity.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <new>
#include <type_traits>
#include <unordered_map>
#include <utility>
#include <vector>

namespace engine::ecs {

class chunk;
class archetype;

/// 组件类型 ID（0 保留为无效；由 component_type_of<T>() 首次实例化分配）
using component_type_id = uint32_t;

/// 类型擦除列操作表（首次登记组件类型时填充；archetype 核心只认此表）
struct componentTypeOps {
    size_t stride = 0;                                     ///< 元素字节宽（列内行距）
    void (*construct)(void* dst, const void* src) = nullptr;  ///< 拷贝构造（预留：实体复制/克隆）
    void (*move)(void* dst, void* src) = nullptr;             ///< 移动构造（迁移逐列 move）
    void (*destroy)(void* slot) = nullptr;                    ///< 析构（销毁行/桶级联）
};

namespace detail {

/// 分配下一个组件类型 ID（0 保留；进程内单调递增）——component_type_of<T>() 内部调用
component_type_id next_component_type_id();

/// 登记类型擦除列操作表（同一 id 重复登记以首登记为准，幂等）
void register_component_type_ops(component_type_id id, const componentTypeOps& ops);

/// 查询列操作表；未登记返回 nullptr（防御：正常路径 id 必先经 component_type_of<T>()）
const componentTypeOps* component_type_ops(component_type_id id) noexcept;

} // namespace detail

/// 组件类型 ID 分配 + 操作表登记（模板薄封装；非模板逻辑在 storage.cpp）
/// 静态局部变量首次实例化时：分配 ID → 填充并登记 T 的操作表。幂等、线程
/// 安全（magic static），同一 T 恒得同一 ID。
/// component_type_of 注册路径：OOM/异常口径（实况）：bad_alloc 沿调用链向上传播——不会被转换为
/// mylib::result 错误码，也未在内部 terminate；小分配 OOM 逃出 result 接口属理论级。
template <class T>
component_type_id component_type_of() {
    static_assert(std::is_copy_constructible_v<T>,
                  "组件类型须可拷贝（存储层按值构造 + 迁移，POD-ish struct）");
    static_assert(std::is_move_constructible_v<T>,
                  "组件类型须可移动（archetype 迁移逐列 move）");
    static_assert(std::is_destructible_v<T>, "组件类型须可析构（行/桶销毁级联）");
    static_assert(!std::is_polymorphic_v<T>,
                  "组件类型无继承多态需求（与 DOTS 口径一致，存储层按值布局）");
    static_assert(alignof(T) <= alignof(std::max_align_t),
                  "组件类型对齐不得超过 max_align_t（列缓冲按 operator new 对齐）");

    static const component_type_id id = [] {
        const component_type_id assigned = detail::next_component_type_id();
        componentTypeOps ops;
        ops.stride = sizeof(T);
        ops.construct = [](void* dst, const void* src) {
            ::new (dst) T(*static_cast<const T*>(src));
        };
        ops.move = [](void* dst, void* src) {
            ::new (dst) T(std::move(*static_cast<T*>(src)));
        };
        ops.destroy = [](void* slot) { static_cast<T*>(slot)->~T(); };
        detail::register_component_type_ops(assigned, ops);
        return assigned;
    }();
    return id;
}

/// 组件签名：升序去重的组件类型 ID 列表（archetype 键）
struct componentSignature {
    std::vector<component_type_id> ids;  ///< 升序且去重

    /// 相等 = 完整 sorted id 列表逐个比对（哈希碰撞桶内消解口径；定义在 storage.cpp）
    bool operator==(const componentSignature& other) const;

    /// 是否包含某组件类型（二分查找，签名升序；定义在 storage.cpp）
    bool contains(component_type_id id) const;
};

/// 签名哈希（componentSignature 的 unordered_map 键哈希；定义在 storage.cpp）
/// 顺序敏感组合哈希（FNV-1a 风格）；碰撞由 key_equal 完整列表比对消解。
struct componentSignatureHash {
    size_t operator()(const componentSignature& sig) const noexcept;
};

/// 由签名追加组件类型（升序插入；已包含则原样返回）——add 迁移目标签名
componentSignature signature_with_added(const componentSignature& sig, component_type_id id);

/// 由签名移除组件类型（不存在则原样返回）——remove 迁移目标签名
componentSignature signature_with_removed(const componentSignature& sig, component_type_id id);

/// 实体行定位：所在桶 / chunk / 行号（world 槽位表持有）
/// chunk* 经 std::unique_ptr 恒稳、archetype* 经 unordered_map 节点恒稳，
/// 重哈希/扩容均不使已有定位悬空。
struct rowLocation {
    archetype* arch = nullptr;   ///< 所在桶（nullptr = 无效定位）
    chunk* in_chunk = nullptr;   ///< 所在 chunk
    size_t row = 0;              ///< chunk 内行号
};

/// 行回填信息（swap-remove：桶尾行实体交换进被移除行，保持行紧凑）
struct rowRelease {
    bool backfilled = false;         ///< 是否发生尾行回填
    entity backfill_entity{};        ///< 被回填的实体（backfilled 时有效）
    rowLocation backfill_location;   ///< 其新定位（backfilled 时有效）
};

/// archetype 迁移结果：实体新位置 + 源桶回填信息（world 据此更新定位表）
struct migrationOutcome {
    rowLocation location;  ///< 实体迁移后的定位
    rowRelease release;    ///< 源桶的尾行回填（若有）
};

// ==============================================================================
// chunk —— 固定 512 行的 SoA 列存储（type-erased，不感知具体组件类型）
// ==============================================================================
class chunk {
public:
    static constexpr size_t kRows = 512;  ///< 固定行数（计划 §2.1：512 行/块）

    /// 构建列：按签名序逐列分配 kRows*stride 原始字节 + entity 列（行→句柄）。
    /// ops 由 archetypeStore 预检非空后传入；分配失败抛 bad_alloc（调用方捕获回滚）。
    chunk(const componentSignature& sig, const std::vector<const componentTypeOps*>& ops);
    chunk(const chunk&) = delete;
    chunk& operator=(const chunk&) = delete;
    ~chunk();  ///< 级联析构全部在用行的组件对象（world/桶销毁时）

    size_t row_count() const noexcept;   ///< 本块在用行数
    size_t column_count() const noexcept;  ///< 组件列数（= 签名组件数）
    bool has_room() const noexcept;      ///< 是否有空行（row_count < kRows）

    /// 追加一行（不构造组件对象：迁移先分配目标行，再逐列 move/构造）
    bool reserve_row(entity e, size_t& out_row);

    /// 行号 → 实体句柄
    const entity& entity_at(size_t row) const;

    /// 列内行数据指针（列下标 = 签名中的位置；返回原始字节地址，行的
    /// 构造状态由调用方负责）。越界返回 nullptr（防御）。
    void* column_data(size_t column_index, size_t row);
    const void* column_data(size_t column_index, size_t row) const;

    /// 析构该行全部组件列（不移动、不回填；行号须有效——防御性判界）
    void destroy_row_components(size_t row);

    /// 把 src 的 src_row 行（实体 + 全部组件列）移动构造进本块 dst_row，
    /// 随后析构 src_row 的组件（移动后对象）；返回被移动实体。
    /// 前置：&src 与本块同签名（同 archetype 内交换），dst_row 已是原始字节。
    entity move_row_from(chunk& src, size_t src_row, size_t dst_row);

    /// 尾行出栈（行组件须已析构/移动毕）
    void pop_row();

private:
    /// 单列存储（type-erased）：连续原始字节，每行 stride 字节
    struct columnStorage {
        component_type_id type = 0;
        const componentTypeOps* ops = nullptr;
        std::vector<std::byte> bytes;  ///< kRows * stride 原始字节
    };

    componentSignature sig_;              ///< 本块签名（= 桶签名副本）
    std::vector<columnStorage> columns_;  ///< 组件列（签名序，与桶列下标一致）
    std::vector<entity> entities_;        ///< 行 → 实体句柄（恒存在，非签名组成）
    size_t row_count_ = 0;
};

// ==============================================================================
// archetype —— 桶：组件签名 → chunk 链（桶内签名恒定）
// ==============================================================================
class archetype {
public:
    static constexpr size_t kInvalidColumn = static_cast<size_t>(-1);  ///< 列不存在哨兵

    /// 构桶：签名 + 各列操作表（与签名一一对应、已预检非空）
    archetype(componentSignature sig, std::vector<const componentTypeOps*> ops);
    archetype(const archetype&) = delete;
    archetype& operator=(const archetype&) = delete;

    const componentSignature& signature() const noexcept;  ///< 桶签名
    size_t entity_count() const noexcept;                 ///< 全桶行数（各 chunk 之和）
    bool has_component(component_type_id id) const noexcept;  ///< 桶签名是否含该组件（二分）

    /// 分配新行：追加到末尾有空位的 chunk（无则新建 chunk）
    mylib::result<rowLocation> allocate_row(entity e);

    /// 释放行：析构本行组件 → swap-remove（桶尾行回填空位保持紧凑）。
    /// 回填发生时经 out 回传（实体 + 新定位）。行定位须属本桶且有效。
    mylib::result<void> release_row(const rowLocation& at, rowRelease& out);

    /// 回退刚分配、未使用的尾行（迁移失败原子性用；**不析构组件**——
    /// 调用方负责已构造列的回滚）。非尾行定位时为防御性空操作。
    void discard_last_row(const rowLocation& at);

    /// 列下标（签名升序位置）；未包含返回 kInvalidColumn
    size_t column_of(component_type_id id) const noexcept;

    /// 【view 入口（r5.2 起消费）】chunk 链只读遍历（view 逐块扫描入口；块指针恒稳）
    const std::vector<std::unique_ptr<chunk>>& chunks() const noexcept;

private:
    chunk* tail_chunk() const noexcept;  ///< 末尾非空 chunk（回填源；空桶返回 nullptr）

    componentSignature sig_;                              ///< 桶签名
    std::vector<const componentTypeOps*> ops_;            ///< 各列操作表（签名序）
    std::vector<std::unique_ptr<chunk>> chunks_;          ///< chunk 链（指针恒稳）
    size_t total_rows_ = 0;                               ///< 全桶行数缓存
};

// ==============================================================================
// archetypeStore —— 签名 → archetype 映射 + 迁移核心
// ==============================================================================

/// 桶表类型（哈希键 = 签名；碰撞桶内 key_equal 按完整 sorted id 列表逐个比对）
using archetype_map = std::unordered_map<componentSignature, archetype,
                                         componentSignatureHash,
                                         std::equal_to<componentSignature>>;

class archetypeStore {
public:
    archetypeStore() = default;
    archetypeStore(const archetypeStore&) = delete;
    archetypeStore& operator=(const archetypeStore&) = delete;

    /// 查找或创建桶（签名匹配则复用）；任一组件类型未登记操作表返回
    /// internal_error（防御：正常路径 id 必先经 component_type_of<T>()）
    mylib::result<archetype*> find_or_create(const componentSignature& sig);

    /// 迁移：把 e 的行从 from 桶迁入「签名 + added」桶，value（已构造的
    /// 组件值）移动进新列，共享列逐列 move。失败时目标行回滚完备（先查/建
    /// 目标桶 + 先分配目标行，逐列 move 中途异常则逆序析构已构造目标列并
    /// 回退目标行，行结构与定位表不动），源行已 move 列呈 moved-from、值丢失。
    /// 成功后源行 swap-remove（尾行回填经返回值回传）。
    mylib::result<migrationOutcome> add_component(entity e, const rowLocation& from,
                                                  component_type_id added, void* value);

    /// 迁移：把 e 的行从 from 桶迁入「签名 - removed」桶（removed 列随源行
    /// 析构，共享列逐列 move）。失败处置同 add_component（目标行回滚完备、
    /// 源行已 move 列呈 moved-from、值丢失）。
    mylib::result<migrationOutcome> remove_component(entity e, const rowLocation& from,
                                                     component_type_id removed);

    size_t size() const noexcept;  ///< 当前桶数（含空桶；回收策略后续增添）

    /// 【view 入口（r5.2 起消费）】桶集只读遍历入口（view 轮次经 world 内部访问层取得本对象
    /// 再遍历；system 读写组件经 world::view_of / get_component，不经此入口；
    /// unordered_map 元素节点恒稳，指针/引用跨重哈希有效）
    const archetype_map& archetypes() const noexcept;

private:
    archetype_map archetypes_;
};

} // namespace engine::ecs
