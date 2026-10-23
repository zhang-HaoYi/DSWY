#pragma once

// ==============================================================================
// engine/ecs/entity.h —— 实体句柄（游戏引擎基建 r5.1 ECS 核心数据层）
//
// 模块用途：
//   · 定义 ECS 的最小寻址单元 entity = { index 槽位 + generation 代数 }。
//   · 代数防悬挂：world 销毁实体时「槽位进自由链表 + generation++」，槽位
//     被复用后新句柄携带更高代数——旧句柄（复制/保存下来的 index+generation
//     对）经 world::is_valid 比对代数即判失效，天然挡住 use-after-destroy。
//   · index 0 保留为 null 槽：k_null_entity = entity{}（index 0）恒为无效
//     句柄，create_entity 永不产出 index 0，故「空句柄」与「任意真实实体」
//     在判别上天然可分。
//
// 语义要点（world.h 同口径）：
//   · 实体数量上限 2^32-1（uint32 index，基建阶段足够）；代数 uint32 满
//     回绕理论存在（同槽 2^32 次销毁后），基建阶段不设防、如实记录。
//   · 句柄是值语义 POD（可拷贝/比较），全序比较 <=> 默认生成，view 交集
//     排序、std::map/std::set 键均可直接使用。
//   · 句柄本身不携带「有效性」：有效性只由 world 判定（is_valid 谓词裸
//     bool），句柄判无效不抛异常。
//
// 线程口径：见 world.h——实体/组件变更外部串行，本头无任何共享态。
// ==============================================================================

#include <compare>
#include <cstdint>

namespace engine::ecs {

/// 实体句柄：index 槽位 + generation 代数（销毁重用时递增，防悬挂）
struct entity {
    uint32_t index = 0;       ///< 槽位下标（0 保留为 null，create_entity 不产出）
    uint32_t generation = 0;  ///< 代数：销毁→重用时 +1，旧句柄经代数判失效
    // 全序比较（view 交集排序、std::map 键均可用）——按 index 再按 generation
    auto operator<=>(const entity&) const = default;
};

/// 空实体（= entity{}，index 0；恒被 world::is_valid 判无效，销毁必失败）
inline constexpr entity k_null_entity{};

} // namespace engine::ecs
