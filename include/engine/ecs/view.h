#pragma once

// ==============================================================================
// engine/ecs/view.h —— 组合查询视图：匹配 archetype 集的逐行迭代（r5.2 查询层）
//
// 模块用途（计划 §2.1 查询节）：
//   · world::view_of<Ts...>()（薄封装在 world.h）→ view<Ts...>：按「匹配签名
//     **包含**查询集」筛出 archetype 集合，chunk 内逐行产出「实体句柄 +
//     各查询组件指针」。多组件查询由**匹配桶集**驱动、不做逐实体交集——
//     Archetype 架构的天然收益（计划 §2.1 明确）。
//   · 头源分离（仓库硬口径）：模板（view<Ts...> / 迭代器 / 查询装填）全在
//     本头薄层；非模板筛选与计数核心落 src/engine/ecs/view.cpp
//     （collect_matching_archetypes / count_matched_rows）。「公共头变更须
//     至少一个真实 TU 包含编译」由 test_ecs 经 world.h 引入本头保障。
//
// ── 产出口径（仓库约定：查询/谓词恒裸值，不返回 result）─────────────────────
//   · 一行产出 std::tuple<entity, Ts*...>：实体句柄 + 各组件**指针**（与
//     world::get_component 同款裸值口径），顺序与 Ts... 一致。
//   · 产出指针与 get_component 同失效口径：add/remove 迁移换行、任意实体
//     destroy 尾行回填、world 析构后全部失效，须重新取（计划 §5 口径）。
//
// ── 线程与遍历口径（硬约束，计划 §2.1 外部串行）────────────────────────────
//   · world 外部串行；**view 构造与整轮遍历期间世界不得发生结构变更**——
//     增删实体/组件会触发迁移与尾行回填（行位移），使构造时快照的匹配桶集
//     与行定位过期。仅改写组件值不移动行，不受此限。本头不加锁。
//
// ── 后续增添（本轮只留签名/结构扩展点，不实现不消费——【后续增添】）──────────
//   · exclude<T>：排除修饰标签——下方仅前向声明占位（故意**不定义**：传入
//     view_of 将在 component_type_of 静态断言处编译失败，不会静默降级）；
//   · any<T...>：任意匹配修饰标签——同上仅占位；
//   · querySpec::excluded / any_groups：查询描述的修饰词位（结构扩展点），
//     本轮 collect_matching_archetypes 只消费 required、不读修饰词位。
// ==============================================================================

#include "entity.h"
#include "storage.h"

#include <cstddef>
#include <tuple>
#include <vector>

namespace engine::ecs {

/// 【后续增添】排除修饰标签 exclude<T>（签名占位：未定义，本轮不实现不消费）
template <class T>
struct exclude;

/// 【后续增添】任意匹配修饰标签 any<T...>（签名占位：未定义，本轮不实现不消费）
template <class... T>
struct any;

/// 查询描述（view_of 的类型擦除描述结构；类型 ID 装填于 view 构造、筛选落 view.cpp）
struct querySpec {
    std::vector<component_type_id> required;  ///< 必含组件集（签名包含匹配；本轮唯一消费字段）
    /// 【后续增添】exclude<T> 排除集——结构扩展点预留位，本轮不实现不消费
    std::vector<component_type_id> excluded;
    /// 【后续增添】any<T...> 任意匹配组（组内任一命中即算）——结构扩展点预留位，本轮不实现不消费
    std::vector<std::vector<component_type_id>> any_groups;
};

/// 非模板筛选核心（定义于 view.cpp）：从桶集筛出签名包含全部 required 的
/// 桶，并按桶签名升序稳定排序（桶表为 unordered_map、遍历序不稳定，排序后
/// 桶层迭代序确定）。【后续增添】excluded / any_groups 的过滤在此接入——
/// 本轮预留位不被读取（不实现不消费）。
std::vector<const archetype*> collect_matching_archetypes(const archetype_map& all,
                                                          const querySpec& spec);

/// 非模板计数核心（定义于 view.cpp）：匹配桶集的行数合计（view::size 口径）
size_t count_matched_rows(const std::vector<const archetype*>& matched);

// ==============================================================================
// view —— 匹配 archetype 集合的逐行迭代（world::view_of<Ts...> 产出）
// 迭代序：桶按签名升序 → 桶内 chunk 链序 → chunk 内行序；构造时快照匹配桶
// 指针（unordered_map 元素节点、chunk 经 unique_ptr 指针均恒稳——storage.h
// 口径），空桶/空 chunk 自动跳过。
// ==============================================================================
template <class... Ts>
class view {
public:
    /// 单行产出裸值：实体句柄 + 各查询组件指针（顺序同 Ts...；非 result）
    using row_type = std::tuple<entity, Ts*...>;

    /// 构造：把 Ts... 装填进查询描述并按「签名包含」筛出匹配桶集（快照）
    explicit view(const archetype_map& archetypes)
        : matched_(collect_matching_archetypes(archetypes, build_spec())),
          row_total_(count_matched_rows(matched_)) {}

    /// 匹配桶集的行数合计（构造时快照口径，与本视图的遍历计数一致）
    size_t size() const noexcept { return row_total_; }
    bool empty() const noexcept { return row_total_ == 0; }
    size_t matched_archetype_count() const noexcept { return matched_.size(); }

    /// 迭代器：chunk 内逐行推进（行 → 下一行；块尽 → 下一块；桶尽 → 下一桶）
    class iterator {
    public:
        using value_type = row_type;
        using difference_type = std::ptrdiff_t;

        /// 构造并定位到首个有效行（无有效行 ⇒ arch_ 落在 matched_.size()，即 end）
        iterator(const view* owner, size_t arch, size_t chunk, size_t row) noexcept
            : owner_(owner), arch_(arch), chunk_(chunk), row_(row) {
            settle();
        }

        /// 当前行产出：实体句柄 + 各组件指针（列下标按桶签名二分定位，
        /// 匹配桶必含全部查询列——column_of 未命中时 column_data 防御返 nullptr）
        row_type operator*() const {
            const archetype* arch = owner_->matched_[arch_];
            chunk* block = arch->chunks()[chunk_].get();
            return row_type(block->entity_at(row_),
                            static_cast<Ts*>(block->column_data(
                                arch->column_of(component_type_of<Ts>()), row_))...);
        }

        iterator& operator++() {
            ++row_;
            settle();
            return *this;
        }
        iterator operator++(int) {
            iterator old = *this;
            ++(*this);
            return old;
        }

        bool operator==(const iterator& other) const noexcept {
            return owner_ == other.owner_ && arch_ == other.arch_ &&
                   chunk_ == other.chunk_ && row_ == other.row_;
        }
        bool operator!=(const iterator& other) const noexcept { return !(*this == other); }

    private:
        /// 定位首个「桶内有效行」；无有效行则停在 end（arch_ == matched_.size()）
        void settle() noexcept {
            for (;;) {
                if (arch_ >= owner_->matched_.size()) {
                    chunk_ = 0;
                    row_ = 0;
                    return;  ///< end 哨兵（arch_ 恒为 matched_.size()）
                }
                const auto& chunks = owner_->matched_[arch_]->chunks();
                while (chunk_ < chunks.size() && row_ >= chunks[chunk_]->row_count()) {
                    ++chunk_;  ///< 行尽或空块 → 下一块
                    row_ = 0;
                }
                if (chunk_ < chunks.size()) {
                    return;  ///< 当前桶内有效行
                }
                ++arch_;  ///< 桶内无有效行 → 下一桶
                chunk_ = 0;
                row_ = 0;
            }
        }

        const view* owner_;  ///< 所属视图（end 亦携带，相等性含 owner 比对）
        size_t arch_;        ///< matched_ 下标（== matched_.size() 即 end）
        size_t chunk_;       ///< 桶内 chunk 链下标
        size_t row_;         ///< chunk 内行号
    };

    /// 首行（自动跳过空桶/空块）与末哨兵
    iterator begin() const { return iterator(this, 0, 0, 0); }
    iterator end() const { return iterator(this, matched_.size(), 0, 0); }

private:
    /// 查询描述构造（模板薄层：Ts... → 类型 ID 装填 required；修饰词位恒空——
    /// 【后续增添】excluded / any_groups 在此装填，过滤语义属后续轮次）
    static querySpec build_spec() {
        querySpec spec;
        spec.required = {component_type_of<Ts>()...};  ///< 空包 ⇒ required 空 ⇒ 全桶匹配
        return spec;
    }

    std::vector<const archetype*> matched_;  ///< 匹配桶集快照（签名升序）
    size_t row_total_ = 0;                   ///< 匹配桶集行数合计（构造时计算）
};

} // namespace engine::ecs
