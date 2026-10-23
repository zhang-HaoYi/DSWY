# entity 开发手册

> 模块文件：`include/engine/ecs/entity.h`（纯头，无 .cpp）
> 职责：定义 ECS 的最小寻址单元——实体句柄 `engine::ecs::entity`（`index` 槽位 + `generation` 代数）与空实体常量 `k_null_entity`；代数防悬挂与 index 0 保留口径在此定稿。
> 交叉链接：[../README.md](../README.md)（engine 分支总览）、[./storage.md](storage.md)（句柄落行/定位）、[./world.md](world.md)（生命周期的唯一判定者）、[../core/engine_registry.md](../core/engine_registry.md)（ECS 条目接线）

目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [概念模型](#3-概念模型)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [测试清单](#6-测试清单)
7. [常见问题](#7-常见问题)

## 1. 模块定位

| 相邻模块 | 分工 | 与本模块的关系 |
|---|---|---|
| [./storage.md](storage.md) | chunk/archetype 行存储与迁移 | 行内 `entity` 列存本句柄；`rowLocation` 由 world 槽位表持有 |
| [./world.md](world.md) | 实体生命周期、组件存取、查询、系统 | **唯一有效性判定者**：句柄本身不携带「是否存活」，`world::is_valid` 比对槽位代数 |
| [./view.md](view.md) | 组合查询 | 每行产出 `std::tuple<entity, Ts*...>`，句柄作为首元素 |
| [../core/engine_registry.md](../core/engine_registry.md) | 注册表条目 | `engine.ecs_world` 条目实例是 `world`，不是 `entity`（句柄不单独登记） |

设计要点：

1. **值语义 POD**：`entity` 可拷贝、可比较，`operator<=>` 默认生成全序（先 `index` 再 `generation`），可直接作 `std::map` / `std::set` 键或参与排序。
2. **index 0 保留**：`k_null_entity` = `entity{}`（`index == 0`）；`world::create_entity()` **永不产出 index 0**，因此「空句柄」与「任意真实实体」在判别上天然可分。
3. **代数防悬挂**：销毁实体时槽位 `generation++` 并进自由链表，槽位复用后新句柄携带更高代数；复制/保存下来的旧句柄（index 相同、generation 较低）经 `world::is_valid` 即判失效。
4. **轻依赖**：仅 `<compare>` / `<cstdint>`，不引入 `result.hpp`、不引入 storage/world——句柄层无运行时状态、无错误返回。

## 2. 引入方式与依赖

```cpp
#include <engine/ecs/entity.h>
```

头文件内部引入（全部为标准库，无仓内依赖）：

```text
entity.h
├── <compare>  → std::strong_ordering（operator<=> 默认生成）
└── <cstdint>  → uint32_t（index / generation）
```

| 依赖 | 用途 |
|---|---|
| `<compare>` / `<cstdint>` | 三路比较返回类型、32 位槽位与代数 |
| `mylib_engine` | 不需要：纯头类型；但通常与 [./world.md](world.md) 一起使用而链接该库 |

编译标准 C++20（`operator<=>` 默认比较需要）。

## 3. 概念模型

```text
entity { uint32_t index; uint32_t generation; }
          │                  │
          │                  └─ 代数：销毁 → ++；复用句柄取槽位当前代数
          └─ 槽位下标：0 保留为 null；create_entity 从 1 起分配/复用

world::slots_[index] {
    generation,  // 当前代数
    alive,       // 是否存活
    next_free,   // 仅 !alive：自由链表下一槽（0 = 链尾哨兵）
    loc          // 仅 alive：{archetype*, chunk*, row}
}
```

- **有效性判据**（`world::is_valid`）：`index != 0` **且** `index < slots_.size()` **且** 槽位 `alive` **且** `slots_[index].generation == e.generation`。四条同时成立才有效。
- **判别计数**：每次 `is_valid` 判为无效即 `invalid_handle_count + 1`（含 world 内部前置校验）；判有效不计。详见 [./world.md §5](world.md)。
- **句柄失效不等于指针**：句柄是值；实体销毁/槽位复用后旧句柄「仍然存在」但 `is_valid == false`。组件**指针**是另一回事——迁移/回填/销毁会让此前取得的 `T*` 失效，须重新 `get_component`。
- **上限与回绕**：`index` 为 `uint32_t`，实体数量上限约 2^32-1；同一槽位经 2^32 次销毁后 `generation` 理论回绕，基建阶段不设防、如实记录（见头注）。

## 4. API 参考

### 4.1 `struct entity`

| 成员 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `index` | `uint32_t` | `0` | 槽位下标；0 保留为 null，`create_entity` 不产出 |
| `generation` | `uint32_t` | `0` | 代数；销毁 → 复用时递增，旧句柄经代数判失效 |
| `operator<=>` | 默认 | — | 全序比较（先 index 再 generation），支持 `==` / `<` / `>` 等 |

### 4.2 常量

| 常量 | 值 | 说明 |
|---|---|---|
| `k_null_entity` | `entity{}`（index 0） | 空实体；`world::is_valid` 恒 false，`destroy_entity` 必失败（`not_found`） |

> 语义口径：句柄本身**不校验**、不抛异常、不返回错误码；「是否有效」只由 world 判定（谓词裸 `bool`）。

## 5. 行为详解

### 5.1 创建与代数起点

- `create_entity()` 分配新槽时 `generation = 0`（首代句柄）；复用自由链表槽时取该槽**当前**代数（销毁瞬间已 `++`）。
- 自由链表为**头插/头取（LIFO）**：最近销毁的槽最先被复用——测试 ① 以「同 index、generation+1」钉死该行为。
- index 0 永不进入自由链表，因此 `free_head_ == 0` 是「链空」哨兵，不会与真实槽位冲突。

### 5.2 销毁与旧句柄失效

`destroy_entity(e)` 成功时：

1. 级联移除实体全部组件行（桶内 swap-remove，尾行回填）；
2. 槽位 `alive = false`、`loc = {}`、`generation++`；
3. 槽位头插自由链表、存活计数 `--`。

此后：
- 旧句柄 `is_valid == false`（代数不匹配）；
- 再次 `destroy_entity(旧句柄)` → `not_found`；
- 该槽被复用后，旧句柄**依然**失效（代数已落后一代）。

### 5.3 迁移与指针失效

句柄在组件 add/remove 的 archetype 迁移中**保持不变**（world 更新槽位定位，不改变 index/generation）；但**组件指针会换行失效**：

| 触发 | 影响 |
|---|---|
| `add_component` / `remove_component`（迁移换行） | 该实体及源桶尾回填实体的旧组件指针失效 |
| `destroy_entity`（尾行回填） | 回填实体的组件指针换行失效 |
| `world` 析构 | 全部指针失效 |

句柄值本身不受迁移影响，重新 `get_component(e)` 即可取到新地址。

### 5.4 invalid_handle_count 与 entity 的关系

计数发生在 `world::is_valid`（唯一判别口径），不在本头：

- 公共 `is_valid` 判 false → +1；
- `destroy/add/remove/get/has` 内部前置校验判 false → 同样 +1；
- 模板层（如 `add_component`）先判后进内核，因此**同一次 API 调用至多计 1 次**。

口径细节见 [./world.md §5](world.md)。

## 6. 测试清单

验收测试：`tests/engine/test_ecs.cpp`（目标 `test_ecs`，8 用例；2026-10-22 实测 **8/8 全过**、真空跑 **0/8**，ctest 编号 **#251**）。本模块由以下用例覆盖：

| 用例 | 贡献 |
|---|---|
| ① `ecs.entity_lifecycle_recycle_and_generation` | `k_null_entity` 恒 invalid；create 不产出 index 0；销毁后旧句柄 `is_valid==false`；槽位 LIFO 复用同 index + generation+1；null/过期句柄销毁 `not_found`；invalid_handle_count 逐步金标（1→9） |
| ② `ecs.component_add_get_remove_migration` | 无效句柄 add/remove → `not_found`、get → `nullptr`、has → `false`，各计 1 次无效判别（0→4） |
| ③ `ecs.archetype_signature_grouping` | 带组件实体销毁后旧句柄失效；过期句柄 add 的 `not_found` 口径 |
| ⑤ `ecs.bulk_entities_smoke` | 10 万实体创建（index = 创建序+1、创建期零回收）与销毁半数后的代数/计数闭环；全程有效判别 ⇒ `invalid_handle_count == 0` |

## 7. 常见问题

**为什么实体不用 `uint64_t` 直接编码？** 本设计拆成 `{index, generation}` 两字段：`index` 直接索引槽位表（O(1) 定位），`generation` 独立递增处理回收复用。两者分离使 `rowLocation` 查找无需解包位域，也便于调试观察。

**销毁实体后还能用旧句柄 get 组件吗？** 不能。旧句柄 `is_valid == false`，`get_component` 返回 `nullptr`、`has_component` 返回 `false`、`add/remove/destroy` 返回 `not_found`。若槽位已被复用，旧句柄仍失效（代数不符）。

**句柄有效就保证组件指针一直有效吗？** 不保证。句柄只保证「实体存活/代数匹配」；组件指针会因该实体或同桶其他实体的 add/remove/销毁回填而换行失效。取用窗口内不要做结构变更（[./view.md §5](view.md)）。

**generation 回绕会怎样？** 同一槽位销毁 2^32 次后代数回绕，理论上旧句柄可能重新「有效」。基建阶段如实记录、不设防；如未来需要严格防悬挂，可扩大代数位宽或引入批量代际方案（接口不预占）。
