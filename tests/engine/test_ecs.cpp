// ==============================================================================
// test_ecs.cpp —— ECS 核心数据层 + 查询/视图层 + 系统调度层 + 注册表条目测试
//                （r5.1 三用例 + r5.2 两用例 + r5.3 两用例 + r5.4 一用例）
//
// 覆盖金标用例（对照计划 §4 的 ①②③ + 第 4 条 view + 第 5 条 system + 第 6 条 loop + 第 7 条 registry + 第 8 条 bulk）：
//   ① ecs.entity_lifecycle_recycle_and_generation
//      create/destroy 计数闭环；槽位回收重用（自由链表 LIFO：复用槽 index
//      相同、generation+1）；销毁后旧句柄 is_valid==false（代数防悬挂）；
//      k_null_entity 恒 invalid；destroy_entity(null/过期句柄) 返回失败
//      （not_found）；invalid_handle_count 口径（判无效 +1、判有效不计）
//   ② ecs.component_add_get_remove_migration
//      add→get 值一致→重复 add 返回 already_exists→remove→get nullptr；
//      迁移正确性：实体在桶 {A,B} 加 C 后迁入 {A,B,C}，原桶行回填（尾元素
//      交换后其组件数据仍正确——多实体逐值钉死）；remove 回迁对称；无效句柄
//      的 add/remove → not_found、get → nullptr（口径一致）
//   ③ ecs.archetype_signature_grouping
//      同签名实体归同桶（archetype_count 可观测：新增同签名不涨桶数）；
//      不同签名分桶（涨桶数）；migration_count 随增删组件单调递增（逐步
//      金标钉死 1..7）；空桶不回收（桶数不因回迁下降）
//   ④ ecs.view_multi_component_query（计划 §4 第 4 条，r5.2）
//      view<A,B> 只产出同时含 A、B 的实体且**产出集逐名相等**（构造含/不含
//      各若干的实体，断言产出集 = 期望集、不多不少、无重复）；空匹配
//      （未登记组件 / 空世界）返回空集不崩；单组件 view<A>、三组件
//      view<A,B,C> 各一组集合断言；产出行裸值（句柄 + 指针）与
//      get_component 同址同值
//   ⑤ ecs.bulk_entities_smoke（计划 §4 第 8 条，r5.2）
//      N=100k 实体创建 + 4 组组件分组 + view 全遍历计数（size() 与实遍历
//      交叉核对）+ 销毁半数 → 计数金标精确断言（entity/archetype/migration/
//      invalid 四观测 + 各组 view 计数 + 回填后逐行值校验；**无耗时断言**）
//   ⑥ ecs.system_order_and_execute（计划 §4 第 5 条，r5.3）
//      三系统 order 乱序注册 → run_systems 按 order 执行（执行序记录数组
//      **逐位比对金标序**，含同 order 稳定性一组）；重名 already_exists
//      （假执行体不入表）；未注册 has_system 反例；空系统表 run_systems /
//      update 成功空转；空 fn invalid_argument（engineLoop 空回调同口径）
//   ⑦ ecs.loop_bridge_frame_advance（计划 §4 第 6 条，r5.3）
//      world::update 经 bind_loop 挂 engineLoop::register_update → loop.run(3)
//      帧号推进且**系统执行计数 == 3**（每帧恰一次、回调帧号 0/1/2）；loop
//      stop 后 world 状态不变。**不构造并发写场景**（仅单回调挂接，外部串行）
//   ⑧ ecs.registry_world_entry（计划 §4 第 7 条，r5.4）
//      register_engine_ecs_types() 幂等：两次调用均 ok；names() 首次恰新增
//      engine.ecs_world（含 contains + 大小差 1）、第二次无新增；has_engine_type
//      为真；create_typed<world>(kEcsWorldEntry) 创建即空世界（entity_count==0、
//      archetype_count==0）；两次 create 得到**独立世界**（w1 建实体后 w1=1、
//      w2 仍 0）；未登记名 create / create_typed 失败且错误码 not_found
//
// 口径（与 r2–r4 engine 测试一致）：
//   · DEBUG_TEST(snake_case, snake_case) / DEBUG_ASSERT_* / DEBUG_EXPECT_*；
//   · 纯 CPU、无 SDL/GUI/GPU 门禁，无环境依赖 ⇒ 不存在真空跑（预期 8/8
//     真跑），main 末尾打印自描述汇总行。
//   · 测试组件为本文件内定义的本地 POD 结构体（可拷贝/可移动、无多态）。
//   · 视图遍历口径：view 构造与遍历期间世界不得结构变更——凡先遍历计数、
//     后销毁、再**重建视图**遍历（不跨结构变更复用旧视图，view.h 头注）。
// ==============================================================================

#include <engine/core/engine_loop.h>
#include <engine/core/engine_registry.h>
#include <engine/ecs/world.h>
#include <runtime/registry/type_registry.hpp>

#include <debug/test.hpp>

#include <algorithm>
#include <cstdint>
#include <iostream>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace {

constexpr int k_case_total = 8;
/// 本套用例纯 CPU 无环境依赖 ⇒ 恒 0（保留口径变量以对齐 r2–r4 汇总行范式）
int g_vacuous_case_count = 0;

// ── 本地测试组件（POD-ish：可拷贝/可移动、无继承多态）────────────────────────
struct compA {
    int value = 0;
};

struct compB {
    double x = 0.0;
    double y = 0.0;
};

struct compC {
    uint32_t mask = 0;
};

/// ④ 专用：无任何实体持有的组件（查询必空匹配，验证空集不崩）
struct compD {
    uint8_t tag = 0;
};

using engine::core::engineLoop;
using engine::ecs::entity;
using engine::ecs::world;

/// 钉死实体仍持 A/B 且值逐字段一致（迁移/回填正确性的多实体判定器）
bool ab_ok(world& w, entity e, int a_value, double b_x, double b_y) {
    const auto* a = w.get_component<compA>(e);
    const auto* b = w.get_component<compB>(e);
    return a != nullptr && b != nullptr && a->value == a_value && b->x == b_x &&
           b->y == b_y;
}

/// ④ 辅助：遍历视图收集产出实体 index 集 + 产出条数（条数 ≠ 集大小即重复产出）
template <class V>
std::pair<std::set<uint32_t>, size_t> view_ids(const V& v) {
    std::set<uint32_t> ids;
    size_t n = 0;
    for (auto row : v) {
        ids.insert(std::get<0>(row).index);
        ++n;
    }
    return {ids, n};
}

/// ⑤ 辅助：视图全遍历计数（与 view::size() 快照口径交叉核对）
template <class V>
size_t view_rows(const V& v) {
    size_t n = 0;
    for (auto&& row : v) {
        (void)row;
        ++n;
    }
    return n;
}

} // namespace

// ==============================================================================
// ① 实体生命周期：计数闭环 / 槽位回收 / 代数防悬挂 / 失败口径
// ==============================================================================
DEBUG_TEST(ecs, entity_lifecycle_recycle_and_generation) {
    world w;
    DEBUG_EXPECT_EQ(w.entity_count(), size_t{0});
    DEBUG_EXPECT_EQ(w.archetype_count(), size_t{0});
    DEBUG_EXPECT_EQ(w.invalid_handle_count(), uint64_t{0});

    // k_null_entity 恒 invalid（判无效 +1；判有效一律不计）
    DEBUG_EXPECT_FALSE(w.is_valid(engine::ecs::k_null_entity));
    DEBUG_EXPECT_EQ(w.invalid_handle_count(), uint64_t{1});

    // ── create：计数闭环 + index 非 0、互不重复 ────────────────────────────
    auto a = w.create_entity();
    auto b = w.create_entity();
    auto c = w.create_entity();
    DEBUG_ASSERT_TRUE(a.ok());
    DEBUG_ASSERT_TRUE(b.ok());
    DEBUG_ASSERT_TRUE(c.ok());
    DEBUG_EXPECT_EQ(w.entity_count(), size_t{3});
    DEBUG_EXPECT_EQ(w.archetype_count(), size_t{1});  // 空签名桶 {∅}（新实体落位）
    DEBUG_EXPECT_NE(a.value().index, 0u);             // index 0 永不产出
    DEBUG_EXPECT_NE(a.value().index, b.value().index);
    DEBUG_EXPECT_NE(b.value().index, c.value().index);
    DEBUG_EXPECT_EQ(a.value().generation, 0u);
    DEBUG_EXPECT_TRUE(w.is_valid(a.value()));   // 判有效不计数
    DEBUG_EXPECT_TRUE(w.is_valid(b.value()));
    DEBUG_EXPECT_TRUE(w.is_valid(c.value()));
    DEBUG_EXPECT_EQ(w.invalid_handle_count(), uint64_t{1});

    // ── destroy：计数闭环 + 旧句柄代数失效 + 重复销毁 not_found ───────────
    DEBUG_ASSERT_TRUE(w.destroy_entity(b.value()).ok());   // 判有效，不计数
    DEBUG_EXPECT_EQ(w.entity_count(), size_t{2});
    DEBUG_EXPECT_FALSE(w.is_valid(b.value()));             // 代数防悬挂：旧句柄失效（+1 → 2）
    DEBUG_EXPECT_EQ(w.invalid_handle_count(), uint64_t{2});
    auto again = w.destroy_entity(b.value());              // 过期句柄销毁 → not_found（+1 → 3）
    DEBUG_EXPECT_FALSE(again.ok());
    DEBUG_EXPECT_TRUE(again.error() == mylib::error_code::not_found);
    DEBUG_EXPECT_EQ(w.invalid_handle_count(), uint64_t{3});

    // ── 槽位回收重用：LIFO 自由链表，b 是唯一空槽 ⇒ 新实体必复用其槽 ──────
    auto d = w.create_entity();
    DEBUG_ASSERT_TRUE(d.ok());
    DEBUG_EXPECT_EQ(d.value().index, b.value().index);            // 同槽回收
    DEBUG_EXPECT_EQ(d.value().generation, b.value().generation + 1u);  // 代数 +1
    DEBUG_EXPECT_TRUE(w.is_valid(d.value()));
    DEBUG_EXPECT_FALSE(w.is_valid(b.value()));  // 复用后旧句柄仍失效（+1 → 4）
    DEBUG_EXPECT_EQ(w.entity_count(), size_t{3});
    DEBUG_EXPECT_EQ(w.invalid_handle_count(), uint64_t{4});

    // ── null 句柄销毁 → 失败 not_found（判无效 +1 → 5）────────────────────
    auto dnull = w.destroy_entity(engine::ecs::k_null_entity);
    DEBUG_EXPECT_FALSE(dnull.ok());
    DEBUG_EXPECT_TRUE(dnull.error() == mylib::error_code::not_found);
    DEBUG_EXPECT_EQ(w.entity_count(), size_t{3});
    DEBUG_EXPECT_EQ(w.invalid_handle_count(), uint64_t{5});

    // ── 全销毁 → 0；再创建全部复用回收槽（代数继续递增）───────────────────
    DEBUG_ASSERT_TRUE(w.destroy_entity(a.value()).ok());
    DEBUG_ASSERT_TRUE(w.destroy_entity(c.value()).ok());
    DEBUG_ASSERT_TRUE(w.destroy_entity(d.value()).ok());
    DEBUG_EXPECT_EQ(w.entity_count(), size_t{0});
    DEBUG_EXPECT_EQ(w.archetype_count(), size_t{1});  // 空桶保留（回收策略后续增添）

    auto e = w.create_entity();
    auto f = w.create_entity();
    auto g = w.create_entity();
    DEBUG_ASSERT_TRUE(e.ok());
    DEBUG_ASSERT_TRUE(f.ok());
    DEBUG_ASSERT_TRUE(g.ok());
    DEBUG_EXPECT_EQ(w.entity_count(), size_t{3});

    // 复用钉死：三者恰好复用 {a,c,d} 的槽位集合，且代数 ≥ 旧代数 + 1
    DEBUG_EXPECT_EQ(e.value().index, b.value().index);  // 链序：d→c→a（LIFO）
    DEBUG_EXPECT_EQ(e.value().generation, d.value().generation + 1u);
    DEBUG_EXPECT_EQ(f.value().index, c.value().index);
    DEBUG_EXPECT_EQ(f.value().generation, c.value().generation + 1u);
    DEBUG_EXPECT_EQ(g.value().index, a.value().index);
    DEBUG_EXPECT_EQ(g.value().generation, a.value().generation + 1u);
    DEBUG_EXPECT_TRUE(w.is_valid(e.value()));
    DEBUG_EXPECT_TRUE(w.is_valid(f.value()));
    DEBUG_EXPECT_TRUE(w.is_valid(g.value()));
    DEBUG_EXPECT_EQ(w.invalid_handle_count(), uint64_t{5});  // 判有效不计

    // 旧句柄全数判失效（每次判无效 +1：a→6、c→7、d→8、b→9）
    DEBUG_EXPECT_FALSE(w.is_valid(a.value()));
    DEBUG_EXPECT_FALSE(w.is_valid(c.value()));
    DEBUG_EXPECT_FALSE(w.is_valid(d.value()));
    DEBUG_EXPECT_FALSE(w.is_valid(b.value()));
    DEBUG_EXPECT_EQ(w.invalid_handle_count(), uint64_t{9});
}

// ==============================================================================
// ② 组件 add/get/remove + archetype 迁移（回填数据钉死）
// ==============================================================================
DEBUG_TEST(ecs, component_add_get_remove_migration) {
    world w;
    std::vector<entity> es;
    for (int i = 0; i < 4; ++i) {
        auto r = w.create_entity();
        DEBUG_ASSERT_TRUE(r.ok());
        es.push_back(r.value());
    }
    DEBUG_ASSERT_EQ(w.entity_count(), size_t{4});

    // ── 4 实体统一先进桶 {A}（同签名归同桶），再统一进 {A,B} ───────────────
    for (int i = 0; i < 4; ++i) {
        DEBUG_ASSERT_TRUE(w.add_component<compA>(es[static_cast<size_t>(i)],
                                                 compA{100 + i}).ok());
    }
    DEBUG_EXPECT_EQ(w.archetype_count(), size_t{2});  // {∅} + {A}
    DEBUG_EXPECT_EQ(w.migration_count(), uint64_t{4});
    for (int i = 0; i < 4; ++i) {
        DEBUG_ASSERT_TRUE(w.add_component<compB>(es[static_cast<size_t>(i)],
                                                 compB{static_cast<double>(i),
                                                       i * 1.5}).ok());
    }
    DEBUG_EXPECT_EQ(w.archetype_count(), size_t{3});  // {∅} + {A} + {A,B}
    DEBUG_EXPECT_EQ(w.migration_count(), uint64_t{8});

    // ── add → get 值一致（迁移后各列数据逐字段钉死，多实体）────────────────
    DEBUG_EXPECT_TRUE(ab_ok(w, es[0], 100, 0.0, 0.0));
    DEBUG_EXPECT_TRUE(ab_ok(w, es[1], 101, 1.0, 1.5));
    DEBUG_EXPECT_TRUE(ab_ok(w, es[2], 102, 2.0, 3.0));
    DEBUG_EXPECT_TRUE(ab_ok(w, es[3], 103, 3.0, 4.5));

    // ── 重复 add → already_exists（不改桶数、不计迁移）─────────────────────
    auto dup = w.add_component<compA>(es[0]);
    DEBUG_EXPECT_FALSE(dup.ok());
    DEBUG_EXPECT_TRUE(dup.error() == mylib::error_code::already_exists);
    DEBUG_EXPECT_EQ(w.migration_count(), uint64_t{8});

    // ── 未添加组件：get → nullptr、has → false ─────────────────────────────
    DEBUG_EXPECT_TRUE(w.get_component<compC>(es[0]) == nullptr);
    DEBUG_EXPECT_FALSE(w.has_component<compC>(es[0]));

    // ── 迁移①：es[0] 加 C → 迁入 {A,B,C}，原桶尾行 es[0] 空位由尾元素 es[3] 回填 ──
    DEBUG_ASSERT_TRUE(w.add_component<compC>(es[0], compC{0xA11CEu}).ok());
    DEBUG_EXPECT_EQ(w.archetype_count(), size_t{4});  // 新桶 {A,B,C} 可观测
    DEBUG_EXPECT_EQ(w.migration_count(), uint64_t{9});
    const auto* c0 = w.get_component<compC>(es[0]);
    DEBUG_ASSERT_TRUE(c0 != nullptr);
    DEBUG_EXPECT_EQ(c0->mask, 0xA11CEu);
    DEBUG_EXPECT_TRUE(ab_ok(w, es[0], 100, 0.0, 0.0));   // 迁移列数据完好
    DEBUG_EXPECT_TRUE(ab_ok(w, es[3], 103, 3.0, 4.5));   // 回填实体（尾交换）数据仍正确
    DEBUG_EXPECT_TRUE(ab_ok(w, es[1], 101, 1.0, 1.5));   // 未动实体不受回填影响
    DEBUG_EXPECT_TRUE(ab_ok(w, es[2], 102, 2.0, 3.0));

    // ── 迁移②：es[1] 加 C → 原桶 [e3,e1,e2] 的行1 被尾元素 es[2] 回填 ──────
    DEBUG_ASSERT_TRUE(w.add_component<compC>(es[1], compC{0xB0B0u}).ok());
    DEBUG_EXPECT_EQ(w.migration_count(), uint64_t{10});
    DEBUG_EXPECT_TRUE(ab_ok(w, es[2], 102, 2.0, 3.0));   // 二次回填实体数据仍正确
    DEBUG_EXPECT_TRUE(ab_ok(w, es[3], 103, 3.0, 4.5));
    const auto* c1 = w.get_component<compC>(es[1]);
    DEBUG_ASSERT_TRUE(c1 != nullptr);
    DEBUG_EXPECT_EQ(c1->mask, 0xB0B0u);

    // ── remove 回迁对称①：es[0] 去 C → 回 {A,B}；{A,B,C} 内 es[1] 回填行0 ──
    DEBUG_ASSERT_TRUE(w.remove_component<compC>(es[0]).ok());
    DEBUG_EXPECT_EQ(w.migration_count(), uint64_t{11});
    DEBUG_EXPECT_TRUE(w.get_component<compC>(es[0]) == nullptr);
    DEBUG_EXPECT_TRUE(ab_ok(w, es[0], 100, 0.0, 0.0));
    DEBUG_EXPECT_TRUE(ab_ok(w, es[1], 101, 1.0, 1.5));
    DEBUG_EXPECT_EQ(w.get_component<compC>(es[1])->mask, 0xB0B0u);  // 回填后 C 仍在
    DEBUG_EXPECT_TRUE(ab_ok(w, es[2], 102, 2.0, 3.0));
    DEBUG_EXPECT_TRUE(ab_ok(w, es[3], 103, 3.0, 4.5));

    // ── remove 回迁对称②：es[1] 去 C → 4 实体回齐 {A,B}；{A,B,C} 空但保留 ──
    DEBUG_ASSERT_TRUE(w.remove_component<compC>(es[1]).ok());
    DEBUG_EXPECT_EQ(w.migration_count(), uint64_t{12});
    DEBUG_EXPECT_EQ(w.archetype_count(), size_t{4});  // 空桶不回收
    DEBUG_EXPECT_TRUE(w.get_component<compC>(es[1]) == nullptr);
    DEBUG_EXPECT_TRUE(ab_ok(w, es[0], 100, 0.0, 0.0));
    DEBUG_EXPECT_TRUE(ab_ok(w, es[1], 101, 1.0, 1.5));
    DEBUG_EXPECT_TRUE(ab_ok(w, es[2], 102, 2.0, 3.0));
    DEBUG_EXPECT_TRUE(ab_ok(w, es[3], 103, 3.0, 4.5));

    // ── remove 不存在的组件 → not_found（不计迁移）────────────────────────
    auto rm = w.remove_component<compC>(es[1]);
    DEBUG_EXPECT_FALSE(rm.ok());
    DEBUG_EXPECT_TRUE(rm.error() == mylib::error_code::not_found);
    DEBUG_EXPECT_EQ(w.migration_count(), uint64_t{12});

    // ── 无效句柄口径一致：add/remove → not_found、get → nullptr，且各计 1 次 ──
    DEBUG_EXPECT_EQ(w.invalid_handle_count(), uint64_t{0});  // 此前全部判别有效
    auto bad_add = w.add_component<compC>(engine::ecs::k_null_entity);
    DEBUG_EXPECT_FALSE(bad_add.ok());
    DEBUG_EXPECT_TRUE(bad_add.error() == mylib::error_code::not_found);
    DEBUG_EXPECT_EQ(w.invalid_handle_count(), uint64_t{1});
    auto bad_rm = w.remove_component<compA>(engine::ecs::k_null_entity);
    DEBUG_EXPECT_FALSE(bad_rm.ok());
    DEBUG_EXPECT_TRUE(bad_rm.error() == mylib::error_code::not_found);
    DEBUG_EXPECT_EQ(w.invalid_handle_count(), uint64_t{2});
    DEBUG_EXPECT_TRUE(w.get_component<compA>(engine::ecs::k_null_entity) == nullptr);
    DEBUG_EXPECT_EQ(w.invalid_handle_count(), uint64_t{3});
    DEBUG_EXPECT_FALSE(w.has_component<compA>(engine::ecs::k_null_entity));
    DEBUG_EXPECT_EQ(w.invalid_handle_count(), uint64_t{4});
    DEBUG_EXPECT_EQ(w.entity_count(), size_t{4});  // 失败操作不改实体数
}

// ==============================================================================
// ③ 桶分组可观测：同签名归同桶 / 不同签名分桶 / 迁移单调递增
// ==============================================================================
DEBUG_TEST(ecs, archetype_signature_grouping) {
    world w;
    DEBUG_EXPECT_EQ(w.entity_count(), size_t{0});
    DEBUG_EXPECT_EQ(w.archetype_count(), size_t{0});
    DEBUG_EXPECT_EQ(w.migration_count(), uint64_t{0});
    DEBUG_EXPECT_EQ(w.invalid_handle_count(), uint64_t{0});

    auto e0 = w.create_entity();
    auto e1 = w.create_entity();
    auto e2 = w.create_entity();
    DEBUG_ASSERT_TRUE(e0.ok());
    DEBUG_ASSERT_TRUE(e1.ok());
    DEBUG_ASSERT_TRUE(e2.ok());
    DEBUG_EXPECT_EQ(w.entity_count(), size_t{3});
    DEBUG_EXPECT_EQ(w.archetype_count(), size_t{1});  // 仅空签名桶 {∅}

    // ── add A ×3：首建 {A} 桶，随后同签名归同桶（桶数不再涨）──────────────
    DEBUG_ASSERT_TRUE(w.add_component<compA>(e0.value(), compA{10}).ok());
    DEBUG_EXPECT_EQ(w.migration_count(), uint64_t{1});
    DEBUG_EXPECT_EQ(w.archetype_count(), size_t{2});  // {∅} + {A}
    DEBUG_ASSERT_TRUE(w.add_component<compA>(e1.value(), compA{11}).ok());
    DEBUG_EXPECT_EQ(w.migration_count(), uint64_t{2});
    DEBUG_EXPECT_EQ(w.archetype_count(), size_t{2});  // 同签名归同桶（不新建）
    DEBUG_ASSERT_TRUE(w.add_component<compA>(e2.value(), compA{12}).ok());
    DEBUG_EXPECT_EQ(w.migration_count(), uint64_t{3});
    DEBUG_EXPECT_EQ(w.archetype_count(), size_t{2});  // 再次钉死：同签名不涨桶数

    // ── add B：{A,B} 首建 + 同签名归同桶 ───────────────────────────────────
    DEBUG_ASSERT_TRUE(w.add_component<compB>(e0.value(), compB{1.0, 2.0}).ok());
    DEBUG_EXPECT_EQ(w.migration_count(), uint64_t{4});
    DEBUG_EXPECT_EQ(w.archetype_count(), size_t{3});  // 不同签名分桶
    DEBUG_ASSERT_TRUE(w.add_component<compB>(e1.value(), compB{3.0, 4.0}).ok());
    DEBUG_EXPECT_EQ(w.migration_count(), uint64_t{5});
    DEBUG_EXPECT_EQ(w.archetype_count(), size_t{3});  // 同签名归同桶

    // ── remove：回迁归并既有桶（{A,B} 仍含 e1 ⇒ 不新建、也不回收）──────────
    DEBUG_ASSERT_TRUE(w.remove_component<compB>(e0.value()).ok());
    DEBUG_EXPECT_EQ(w.migration_count(), uint64_t{6});
    DEBUG_EXPECT_EQ(w.archetype_count(), size_t{3});  // 回 {A}（既有桶）
    DEBUG_ASSERT_TRUE(w.remove_component<compA>(e0.value()).ok());
    DEBUG_EXPECT_EQ(w.migration_count(), uint64_t{7});
    DEBUG_EXPECT_EQ(w.archetype_count(), size_t{3});  // 回 {∅}（既有桶）

    // 迁移单调性：逐步金标 1..7 已于上方逐步钉死，此处收口断言终值
    DEBUG_EXPECT_EQ(w.migration_count(), uint64_t{7});
    DEBUG_EXPECT_EQ(w.entity_count(), size_t{3});

    // ── invalid_handle_count 口径（判无效 +1、判有效不计、内部判别同源）────
    DEBUG_EXPECT_EQ(w.invalid_handle_count(), uint64_t{0});  // 前序操作全为有效判别
    DEBUG_EXPECT_FALSE(w.is_valid(engine::ecs::k_null_entity));
    DEBUG_EXPECT_EQ(w.invalid_handle_count(), uint64_t{1});
    DEBUG_EXPECT_TRUE(w.is_valid(e0.value()));
    DEBUG_EXPECT_EQ(w.invalid_handle_count(), uint64_t{1});  // 判有效不计

    // 带组件实体销毁：级联移除 + 槽位回收 + 计数闭环
    DEBUG_ASSERT_TRUE(w.destroy_entity(e2.value()).ok());  // e2 持 A（判有效不计）
    DEBUG_EXPECT_EQ(w.entity_count(), size_t{2});
    DEBUG_EXPECT_FALSE(w.is_valid(e2.value()));            // 过期判别 +1 → 2
    auto stale_add = w.add_component<compA>(e2.value(), compA{99});
    DEBUG_EXPECT_FALSE(stale_add.ok());                    // 模板层判句柄 +1 → 3
    DEBUG_EXPECT_TRUE(stale_add.error() == mylib::error_code::not_found);
    DEBUG_EXPECT_EQ(w.invalid_handle_count(), uint64_t{3});
    DEBUG_EXPECT_EQ(w.entity_count(), size_t{2});
}

// ==============================================================================
// ④ 组合查询视图：匹配桶集驱动 / 产出集逐名相等 / 空匹配不崩（r5.2）
// ==============================================================================
DEBUG_TEST(ecs, view_multi_component_query) {
    world w;
    std::vector<entity> e;
    for (int i = 0; i < 6; ++i) {
        auto r = w.create_entity();
        DEBUG_ASSERT_TRUE(r.ok());
        e.push_back(r.value());
    }

    // ── 签名构造（含/不含各若干）：e0={} e1={A} e2={B} e3={A,B} e4={A,B,C} e5={A,C}
    DEBUG_ASSERT_TRUE(w.add_component<compA>(e[1], compA{1001}).ok());
    DEBUG_ASSERT_TRUE(w.add_component<compB>(e[2], compB{2.0, -2.0}).ok());
    DEBUG_ASSERT_TRUE(w.add_component<compA>(e[3], compA{1003}).ok());
    DEBUG_ASSERT_TRUE(w.add_component<compB>(e[3], compB{3.0, -3.0}).ok());
    DEBUG_ASSERT_TRUE(w.add_component<compA>(e[4], compA{1004}).ok());
    DEBUG_ASSERT_TRUE(w.add_component<compB>(e[4], compB{4.0, -4.0}).ok());
    DEBUG_ASSERT_TRUE(w.add_component<compC>(e[4], compC{0xC0DE4u}).ok());
    DEBUG_ASSERT_TRUE(w.add_component<compA>(e[5], compA{1005}).ok());
    DEBUG_ASSERT_TRUE(w.add_component<compC>(e[5], compC{0xC0DE5u}).ok());
    DEBUG_EXPECT_EQ(w.entity_count(), size_t{6});
    DEBUG_EXPECT_EQ(w.archetype_count(), size_t{6});   // {∅}{A}{B}{A,B}{A,C}{A,B,C}
    DEBUG_EXPECT_EQ(w.migration_count(), uint64_t{9}); // 1+1+2+3+2

    // ── 金标核心：view<A,B> 产出集 = 同含 A、B 的实体，逐名相等、不多不少 ───
    const auto ab = view_ids(w.view_of<compA, compB>());
    DEBUG_EXPECT_TRUE(ab.first == (std::set<uint32_t>{e[3].index, e[4].index}));
    DEBUG_EXPECT_EQ(ab.second, size_t{2});
    DEBUG_EXPECT_EQ(ab.first.size(), ab.second);  // 无重复产出
    const auto ab_view = w.view_of<compA, compB>();
    DEBUG_EXPECT_EQ(ab_view.matched_archetype_count(), size_t{2}); // {A,B}{A,B,C}

    // ── 单组件 view<A>：全部含 A 实体（集合断言 + 逐行值校验）─────────────────
    const auto only_a = view_ids(w.view_of<compA>());
    DEBUG_EXPECT_TRUE(only_a.first == (std::set<uint32_t>{e[1].index, e[3].index,
                                                          e[4].index, e[5].index}));
    DEBUG_EXPECT_EQ(only_a.second, size_t{4});
    DEBUG_EXPECT_EQ(w.view_of<compA>().matched_archetype_count(), size_t{4}); // {A}{A,B}{A,C}{A,B,C}
    int a_sum = 0;
    for (auto [ev, av] : w.view_of<compA>()) {
        DEBUG_EXPECT_TRUE(av != nullptr);
        a_sum += av->value;
    }
    DEBUG_EXPECT_EQ(a_sum, 1001 + 1003 + 1004 + 1005);

    // ── 三组件 view<A,B,C> 与其余组合 ────────────────────────────────────────
    const auto abc = view_ids(w.view_of<compA, compB, compC>());
    DEBUG_EXPECT_TRUE(abc.first == (std::set<uint32_t>{e[4].index}));
    DEBUG_EXPECT_EQ(abc.second, size_t{1});
    const auto bc = view_ids(w.view_of<compB, compC>());
    DEBUG_EXPECT_TRUE(bc.first == (std::set<uint32_t>{e[4].index}));
    DEBUG_EXPECT_EQ(bc.second, size_t{1});
    const auto ac = view_ids(w.view_of<compA, compC>());
    DEBUG_EXPECT_TRUE(ac.first == (std::set<uint32_t>{e[4].index, e[5].index}));
    DEBUG_EXPECT_EQ(ac.second, size_t{2});
    const auto only_b = view_ids(w.view_of<compB>());
    DEBUG_EXPECT_TRUE(only_b.first == (std::set<uint32_t>{e[2].index, e[3].index,
                                                          e[4].index}));
    DEBUG_EXPECT_EQ(only_b.second, size_t{3});

    // ── 空匹配：未登记组件（零匹配桶）/ 空世界（零桶）→ 空集不崩 ─────────────
    const auto none = view_ids(w.view_of<compD>());  // compD 无任何实体持有
    DEBUG_EXPECT_TRUE(none.first.empty());
    DEBUG_EXPECT_EQ(none.second, size_t{0});
    DEBUG_EXPECT_EQ(w.view_of<compD>().matched_archetype_count(), size_t{0});
    DEBUG_EXPECT_EQ(w.view_of<compD>().size(), size_t{0});
    world w_empty;  // 空世界：archetype_count==0 ⇒ 必然零匹配
    const auto fresh = view_ids(w_empty.view_of<compA, compB>());
    DEBUG_EXPECT_TRUE(fresh.first.empty());
    DEBUG_EXPECT_EQ(fresh.second, size_t{0});
    DEBUG_EXPECT_TRUE(w_empty.view_of<compA>().empty());

    // ── 产出口径：行产裸值（句柄 + 组件指针），与 get_component 同址同值 ─────
    size_t seen = 0;
    bool pointers_ok = true;
    for (auto [ev, av, bv] : w.view_of<compA, compB>()) {
        const auto* ga = w.get_component<compA>(ev);
        const auto* gb = w.get_component<compB>(ev);
        pointers_ok = pointers_ok && av != nullptr && bv != nullptr;
        pointers_ok = pointers_ok && av == ga && bv == gb;  ///< 同址：同一桶行同一列
        pointers_ok = pointers_ok && ga != nullptr && gb != nullptr;
        pointers_ok = pointers_ok && (av->value == 1003 || av->value == 1004);
        ++seen;
    }
    DEBUG_EXPECT_TRUE(pointers_ok);
    DEBUG_EXPECT_EQ(seen, size_t{2});

    // 视图只读不改世界：四观测与遍历前一致
    DEBUG_EXPECT_EQ(w.entity_count(), size_t{6});
    DEBUG_EXPECT_EQ(w.archetype_count(), size_t{6});
    DEBUG_EXPECT_EQ(w.migration_count(), uint64_t{9});
    DEBUG_EXPECT_EQ(w.invalid_handle_count(), uint64_t{0});
}

// ==============================================================================
// ⑤ 规模冒烟：N=100k 创建 + 分组 + view 全遍历计数 + 销毁半数（金标精确断言）
// ==============================================================================
DEBUG_TEST(ecs, bulk_entities_smoke) {
    constexpr int kN = 100000;
    constexpr int kGroup = 4;  // i%4：0=无组件 1={A} 2={A,B} 3={A,B,C}
    constexpr int kPerGroup = kN / kGroup;  // 每组 25000

    world w;
    std::vector<entity> es;
    es.reserve(static_cast<size_t>(kN));
    for (int i = 0; i < kN; ++i) {
        auto r = w.create_entity();
        DEBUG_ASSERT_TRUE(r.ok());
        es.push_back(r.value());
    }
    DEBUG_EXPECT_EQ(w.entity_count(), size_t{kN});
    DEBUG_EXPECT_EQ(w.archetype_count(), size_t{1});  // 未加组件前仅空签名桶 {∅}

    // ── 组件分组（值取创建序 i：销毁半数后仍可反推校验回填正确性）────────────
    for (int i = 0; i < kN; ++i) {
        const entity e = es[static_cast<size_t>(i)];
        const int g = i % kGroup;
        if (g >= 1) {
            DEBUG_ASSERT_TRUE(w.add_component<compA>(e, compA{i}).ok());
        }
        if (g >= 2) {
            DEBUG_ASSERT_TRUE(w.add_component<compB>(e, compB{static_cast<double>(i),
                                                               -static_cast<double>(i)}).ok());
        }
        if (g >= 3) {
            DEBUG_ASSERT_TRUE(w.add_component<compC>(e, compC{static_cast<uint32_t>(i)}).ok());
        }
    }
    DEBUG_EXPECT_EQ(w.entity_count(), size_t{kN});
    DEBUG_EXPECT_EQ(w.archetype_count(), size_t{4});  // {∅}{A}{A,B}{A,B,C}
    DEBUG_EXPECT_EQ(w.migration_count(), uint64_t{kPerGroup * (1 + 2 + 3)});  // 150000

    // ── view 全遍历计数金标（size() 快照 与 实遍历 交叉核对，不多不少）────────
    auto v_a = w.view_of<compA>();
    DEBUG_EXPECT_EQ(v_a.size(), size_t{kPerGroup * 3});
    DEBUG_EXPECT_EQ(view_rows(v_a), size_t{kPerGroup * 3});
    auto v_b = w.view_of<compB>();
    DEBUG_EXPECT_EQ(v_b.size(), size_t{kPerGroup * 2});
    DEBUG_EXPECT_EQ(view_rows(v_b), size_t{kPerGroup * 2});
    auto v_c = w.view_of<compC>();
    DEBUG_EXPECT_EQ(v_c.size(), size_t{kPerGroup});
    DEBUG_EXPECT_EQ(view_rows(v_c), size_t{kPerGroup});
    auto v_ab = w.view_of<compA, compB>();
    DEBUG_EXPECT_EQ(v_ab.size(), size_t{kPerGroup * 2});
    DEBUG_EXPECT_EQ(v_ab.matched_archetype_count(), size_t{2});  // {A,B}{A,B,C}
    DEBUG_EXPECT_EQ(view_rows(v_ab), size_t{kPerGroup * 2});
    auto v_abc = w.view_of<compA, compB, compC>();
    DEBUG_EXPECT_EQ(v_abc.size(), size_t{kPerGroup});
    DEBUG_EXPECT_EQ(v_abc.matched_archetype_count(), size_t{1});  // 仅 {A,B,C}
    DEBUG_EXPECT_EQ(view_rows(v_abc), size_t{kPerGroup});

    // ── 销毁半数（i=0..49999：每组恰 12500 个）──────────────────────────────
    for (int i = 0; i < kN / 2; ++i) {
        DEBUG_ASSERT_TRUE(w.destroy_entity(es[static_cast<size_t>(i)]).ok());
    }
    DEBUG_EXPECT_EQ(w.entity_count(), size_t{kN / 2});            // 50000
    DEBUG_EXPECT_EQ(w.archetype_count(), size_t{4});              // 桶不回收（且无桶空置）
    DEBUG_EXPECT_EQ(w.migration_count(), uint64_t{kPerGroup * 6}); // 销毁不迁移：150000 不变
    DEBUG_EXPECT_EQ(w.invalid_handle_count(), uint64_t{0});        // 全程句柄判别有效

    // ── 结构变更后重建视图（不跨变更复用旧视图，view.h 口径）+ 计数金标 ──────
    auto v_a2 = w.view_of<compA>();
    DEBUG_EXPECT_EQ(v_a2.size(), size_t{12500 * 3});
    DEBUG_EXPECT_EQ(view_rows(v_a2), size_t{12500 * 3});  // 37500
    auto v_b2 = w.view_of<compB>();
    DEBUG_EXPECT_EQ(view_rows(v_b2), size_t{12500 * 2});  // 25000
    auto v_c2 = w.view_of<compC>();
    DEBUG_EXPECT_EQ(v_c2.size(), size_t{12500});  // C 组销毁后直接计数（不经 A∩B∩C 传递）
    auto v_ab2 = w.view_of<compA, compB>();
    DEBUG_EXPECT_EQ(view_rows(v_ab2), size_t{12500 * 2});  // 25000
    auto v_abc2 = w.view_of<compA, compB, compC>();
    DEBUG_EXPECT_EQ(view_rows(v_abc2), size_t{12500});

    // ── 回填后逐行值校验（销毁半数触发大量 swap-remove 回填）──────────────────
    size_t g3_seen = 0;
    bool values_ok = true;
    for (auto [ev, av, bv, cv] : w.view_of<compA, compB, compC>()) {
        const int i = static_cast<int>(ev.index) - 1;  // index 恒 = 创建序+1（创建期零回收）
        values_ok = values_ok && (i % kGroup == 3) && i >= kN / 2;
        values_ok = values_ok && av->value == i;
        values_ok = values_ok && bv->x == static_cast<double>(i);
        values_ok = values_ok && bv->y == -static_cast<double>(i);
        values_ok = values_ok && cv->mask == static_cast<uint32_t>(i);
        ++g3_seen;
    }
    DEBUG_EXPECT_TRUE(values_ok);
    DEBUG_EXPECT_EQ(g3_seen, size_t{12500});

    // ── 终态观测收口 ────────────────────────────────────────────────────────
    DEBUG_EXPECT_EQ(w.entity_count(), size_t{kN / 2});
    DEBUG_EXPECT_EQ(w.archetype_count(), size_t{4});
    DEBUG_EXPECT_EQ(w.migration_count(), uint64_t{150000});
    DEBUG_EXPECT_EQ(w.invalid_handle_count(), uint64_t{0});
}

// ==============================================================================
// ⑥ 系统调度：order 乱序注册 → 按序串行执行（金标逐位）/ 重名 / 反例 / 空表
// ==============================================================================
DEBUG_TEST(ecs, system_order_and_execute) {
    // ── 空系统表：run_systems / update 成功空转；未注册 has_system 反例 ────────
    world w0;
    DEBUG_ASSERT_TRUE(w0.run_systems(0).ok());
    DEBUG_ASSERT_TRUE(w0.update(0).ok());
    DEBUG_EXPECT_FALSE(w0.has_system("ghost"));
    DEBUG_EXPECT_EQ(w0.entity_count(), size_t{0});

    world w;
    std::vector<std::string> exec;  ///< 执行序记录（逐位比对金标序）
    std::vector<uint64_t> frames;   ///< 每次执行收到的帧号
    bool world_ok = true;           ///< 系统内经 world& 触达门面（create_entity 可用）

    // 注册辅助：执行体记录「名 + 帧号」并创建 1 个实体（证明 world& 有效）
    auto reg = [&](const char* tag, int order) {
        return w.register_system(
            tag,
            [tag, &exec, &frames, &world_ok](world& ww, uint64_t frame) {
                exec.emplace_back(tag);
                frames.push_back(frame);
                auto cr = ww.create_entity();
                world_ok = world_ok && cr.ok();
            },
            order);
    };

    // 三系统 order 乱序注册（注册序 b→a→c）+ 同 order 稳定性一组（d 与 c 同
    // order=3、注册在后 ⇒ 金标序 a(-5) → c(3) → d(3) → b(10)，同 order 按注册序）
    DEBUG_ASSERT_TRUE(reg("b", 10).ok());
    DEBUG_ASSERT_TRUE(reg("a", -5).ok());
    DEBUG_ASSERT_TRUE(reg("c", 3).ok());
    DEBUG_ASSERT_TRUE(reg("d", 3).ok());

    // ── 已注册正例 / 未注册反例 / 重名 already_exists / 空 fn invalid_argument ──
    DEBUG_EXPECT_TRUE(w.has_system("b"));
    DEBUG_EXPECT_TRUE(w.has_system("d"));
    DEBUG_EXPECT_FALSE(w.has_system("nope"));
    bool dup_ran = false;
    auto dup = w.register_system("c", [&dup_ran](world&, uint64_t) { dup_ran = true; }, 99);
    DEBUG_EXPECT_FALSE(dup.ok());
    DEBUG_EXPECT_TRUE(dup.error() == mylib::error_code::already_exists);
    auto nullfn = w.register_system("null", nullptr, 0);
    DEBUG_EXPECT_FALSE(nullfn.ok());
    DEBUG_EXPECT_TRUE(nullfn.error() == mylib::error_code::invalid_argument);

    // ── run_systems(42)：按序串行执行，执行序逐位比对金标 ─────────────────────
    const std::vector<std::string> golden{"a", "c", "d", "b"};
    DEBUG_ASSERT_TRUE(w.run_systems(42).ok());
    DEBUG_ASSERT_EQ(exec.size(), golden.size());
    for (size_t i = 0; i < golden.size(); ++i) {
        DEBUG_EXPECT_EQ(exec[i], golden[i]);        ///< 执行序逐位比对金标序
        DEBUG_EXPECT_EQ(frames[i], uint64_t{42});   ///< 帧号透传给每个系统
    }
    DEBUG_EXPECT_TRUE(world_ok);
    DEBUG_EXPECT_EQ(w.entity_count(), size_t{4});   ///< 每轮 4 系统 × 每系统 1 实体
    DEBUG_EXPECT_FALSE(dup_ran);                    ///< 重名执行体从未入表
    DEBUG_EXPECT_FALSE(w.has_system("null"));       ///< 失败注册不改表

    // ── 重复执行：金标序不变（稳定）、计数线性增长 ────────────────────────────
    DEBUG_ASSERT_TRUE(w.run_systems(43).ok());
    DEBUG_ASSERT_EQ(exec.size(), golden.size() * 2);
    for (size_t i = 0; i < golden.size(); ++i) {
        DEBUG_EXPECT_EQ(exec[golden.size() + i], golden[i]);  ///< 第二轮序不变
        DEBUG_EXPECT_EQ(frames[golden.size() + i], uint64_t{43});
    }
    DEBUG_EXPECT_EQ(w.entity_count(), size_t{8});   ///< 第二轮累计 8 实体
}

// ==============================================================================
// ⑦ loop 打通：world::update 挂 engineLoop → run(3) 帧推进 + 系统计数 = 3
// ==============================================================================
DEBUG_TEST(ecs, loop_bridge_frame_advance) {
    world w;
    int runs = 0;
    std::vector<uint64_t> frames;
    bool sys_ok = true;

    // 单系统每帧恰执行一次（**仅单回调挂接**：每帧恰一个 task 触达 world，
    // 不构造并发写场景——外部串行硬约束见 world.h 线程口径）
    DEBUG_ASSERT_TRUE(
        w.register_system("tick",
                          [&runs, &frames, &sys_ok](world& ww, uint64_t f) {
                              ++runs;
                              frames.push_back(f);
                              auto cr = ww.create_entity();
                              sys_ok = sys_ok && cr.ok();
                          },
                          0)
            .ok());
    DEBUG_EXPECT_TRUE(w.has_system("tick"));

    engineLoop loop;
    DEBUG_ASSERT_TRUE(loop.start().ok());
    DEBUG_ASSERT_TRUE(w.bind_loop(loop).ok());  ///< update 挂 register_update
    DEBUG_ASSERT_EQ(loop.update_count(), size_t{1});

    // ── run(3)：帧号推进 + 系统执行计数 == 3（每帧恰一次）─────────────────────
    auto rr = loop.run(3);
    DEBUG_ASSERT_TRUE(rr.ok());
    DEBUG_EXPECT_EQ(rr.value(), uint64_t{3});        ///< 完成帧数
    DEBUG_EXPECT_EQ(loop.frame_index(), uint64_t{3}); ///< 帧号 0 → 3 推进
    DEBUG_EXPECT_EQ(runs, 3);                        ///< 系统执行计数 == 3
    DEBUG_EXPECT_TRUE(sys_ok);
    DEBUG_EXPECT_EQ(w.entity_count(), size_t{3});    ///< 3 帧 × 每帧 1 实体
    DEBUG_ASSERT_EQ(frames.size(), size_t{3});
    DEBUG_EXPECT_EQ(frames[0], uint64_t{0});         ///< 回调帧号 = 0/1/2（帧内序号）
    DEBUG_EXPECT_EQ(frames[1], uint64_t{1});
    DEBUG_EXPECT_EQ(frames[2], uint64_t{2});

    // ── loop stop 后 world 状态不变（world 与 loop 生命周期解耦）──────────────
    DEBUG_ASSERT_TRUE(loop.stop().ok());
    DEBUG_EXPECT_EQ(runs, 3);
    DEBUG_EXPECT_EQ(w.entity_count(), size_t{3});
}

// ==============================================================================
// ⑧ 注册表条目：engine.ecs_world 幂等登记 / 独立世界 / 未登记名 not_found（r5.4）
// ==============================================================================
DEBUG_TEST(ecs, registry_world_entry) {
    using engine::core::has_engine_type;
    using engine::core::kEcsWorldEntry;
    using engine::core::register_engine_ecs_types;
    using runtime::registry::type_registry_index;

    auto has_name = [](const std::vector<std::string>& names, const std::string& key) {
        return std::find(names.begin(), names.end(), key) != names.end();
    };

    // ── 首次登记：names() 恰新增 engine.ecs_world（contains + 大小差 1）──────
    const auto before = type_registry_index().names();
    DEBUG_EXPECT_FALSE(has_name(before, kEcsWorldEntry));  // 本二进制此前未登记
    DEBUG_ASSERT_TRUE(register_engine_ecs_types().ok());
    const auto after = type_registry_index().names();
    DEBUG_EXPECT_TRUE(has_name(after, kEcsWorldEntry));
    DEBUG_EXPECT_EQ(after.size(), before.size() + 1);  // 恰新增该条目，不多不少
    DEBUG_EXPECT_TRUE(has_engine_type(kEcsWorldEntry));

    // ── 第二次登记：幂等（均 ok 且 names 无新增无丢失）────────────────────────
    DEBUG_ASSERT_TRUE(register_engine_ecs_types().ok());
    const auto again = type_registry_index().names();
    DEBUG_EXPECT_EQ(again.size(), after.size());
    DEBUG_EXPECT_TRUE(has_name(again, kEcsWorldEntry));

    // ── create_typed：创建即空世界（entity_count / archetype_count 均 0）────
    auto w1r = type_registry_index().create_typed<world>(kEcsWorldEntry);
    DEBUG_ASSERT_TRUE(w1r.ok());
    auto w1 = w1r.value();
    DEBUG_ASSERT_TRUE(w1 != nullptr);
    DEBUG_EXPECT_EQ(w1->entity_count(), size_t{0});
    DEBUG_EXPECT_EQ(w1->archetype_count(), size_t{0});
    auto w2r = type_registry_index().create_typed<world>(kEcsWorldEntry);
    DEBUG_ASSERT_TRUE(w2r.ok());
    auto w2 = w2r.value();
    DEBUG_ASSERT_TRUE(w2 != nullptr);
    DEBUG_EXPECT_TRUE(w1.get() != w2.get());  // 每次 create 得到新实例

    // ── 实例隔离：w1 建实体后 w1=1、w2 仍 0（每个条目实例是独立世界）────────
    auto ce = w1->create_entity();
    DEBUG_ASSERT_TRUE(ce.ok());
    DEBUG_EXPECT_EQ(w1->entity_count(), size_t{1});
    DEBUG_EXPECT_EQ(w2->entity_count(), size_t{0});
    DEBUG_EXPECT_EQ(w2->archetype_count(), size_t{0});

    // ── 未登记名：create / create_typed 失败且错误码 not_found ───────────────
    const std::string missing = "engine.ecs_missing";
    auto miss = type_registry_index().create(missing);
    DEBUG_EXPECT_FALSE(miss.ok());
    DEBUG_EXPECT_TRUE(miss.error() == mylib::error_code::not_found);
    auto miss_typed = type_registry_index().create_typed<world>(missing);
    DEBUG_EXPECT_FALSE(miss_typed.ok());
    DEBUG_EXPECT_TRUE(miss_typed.error() == mylib::error_code::not_found);
    DEBUG_EXPECT_FALSE(has_engine_type(missing));
}

// ==============================================================================
// main
// ==============================================================================
int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    const int rc = debug::test::run_all_tests();
    std::cout << "[ecs] 真空跑 " << g_vacuous_case_count << "/" << k_case_total
              << "（本套纯 CPU 无环境依赖：N=0 ⇒ 用例真跑，预期 8/8）" << std::endl;
    return rc;
}
