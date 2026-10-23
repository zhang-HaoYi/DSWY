// ==============================================================================
// engine/ecs/view.cpp —— archetype 集筛选与匹配行计数（r5.2 查询层，非模板）
//
// 落地 include/engine/ecs/view.h 的设计：
//   · 查询由「匹配桶集」驱动：逐 id 经 componentSignature::contains（升序
//     二分）判签名包含，**不落逐实体交集**（计划 §2.1 查询节的架构收益）；
//   · 匹配桶按桶签名升序稳定排序：桶表为 unordered_map（遍历序不稳定、且
//     随插入/重哈希漂移），排序后视图在桶层的迭代序确定（桶内恒为 chunk
//     链序 + 行序）；
//   · 修饰词位（querySpec::excluded / any_groups）为【后续增添】预留结构：
//     本文件**不读取不消费**，过滤接入点即下方注释标记处；
//   · 本文件不感知任何具体组件类型（模板薄层全在 view.h/world.h）。
// 线程口径：世界外部串行；view 构造与整轮遍历期间世界不得结构变更（view.h 头注）。
// ==============================================================================

#include "engine/ecs/view.h"

#include <algorithm>

namespace engine::ecs {

std::vector<const archetype*> collect_matching_archetypes(const archetype_map& all,
                                                          const querySpec& spec) {
    std::vector<const archetype*> matched;
    matched.reserve(all.size());
    for (const auto& [sig, arch] : all) {
        bool hit = true;
        for (component_type_id id : spec.required) {
            if (!sig.contains(id)) {  ///< 签名升序二分：任一必含组件缺失即不匹配
                hit = false;
                break;
            }
        }
        if (hit) {
            matched.push_back(&arch);
        }
    }
    // 【后续增添】excluded / any_groups 过滤在此接入（预留位本轮不实现不消费）

    // 桶签名升序：桶层迭代序确定（unordered_map 遍历序不稳定，排序消除漂移）
    std::sort(matched.begin(), matched.end(),
              [](const archetype* lhs, const archetype* rhs) {
                  return lhs->signature().ids < rhs->signature().ids;
              });
    return matched;
}

size_t count_matched_rows(const std::vector<const archetype*>& matched) {
    size_t total = 0;
    for (const archetype* arch : matched) {
        total += arch->entity_count();  ///< 全桶行数（各 chunk 之和；空桶为 0）
    }
    return total;
}

} // namespace engine::ecs
