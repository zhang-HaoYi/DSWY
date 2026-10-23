# view 开发手册

> 模块文件：`include/engine/ecs/view.h`（声明 + 模板视图/迭代器）+ `src/engine/ecs/view.cpp`（桶集筛选与计数核心，编入 `mylib_engine`）
> 职责：ECS 查询/视图层——按「桶签名**包含**查询组件集」筛出匹配 archetype 集合，chunk 内逐行产出 `std::tuple<entity, Ts*...>`；提供空匹配退化语义、桶层确定迭代序与枚举 `exclude` / `any` 的**占位**（不可用）。
> 交叉链接：[../README.md](../README.md)、[./storage.md](storage.md)（桶集/行扫描）、[./entity.md](entity.md)（行首句柄）、[./world.md](world.md)（`view_of` 门面入口）、[./system.md](system.md)（系统经 `view_of` 读组件）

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
| [./world.md](world.md) | 世界门面 | 对外入口是 **`world::view_of<Ts...>()`**（不是 `world::view<>()`）；`view` 本身不持有 world |
| [./storage.md](storage.md) | 桶/chunk 存储 | 经 `archetypeStore::archetypes()` 取桶集、`archetype::chunks()` 逐块扫描、`column_data` 取列地址 |
| [./entity.md](entity.md) | 实体句柄 | 每行产出首元素为 `entity` |
| [./system.md](system.md) | 系统调度 | 系统的读路径：`view_of` 遍历；写路径：组件 API。两者都不经内部桶容器直接操作 |
| ../core/engine_registry.md | 注册表 | 条目实例是 world；`view` 不单独登记 |

设计要点：

1. **匹配桶集驱动**：多组件查询不做逐实体交集，而是筛「签名包含全部 required」的桶，逐块逐行产出——Archetype 架构的天然收益。
2. **裸值口径**：查询不返回 `result`，行产出 `std::tuple<entity, Ts*...>`（句柄 + 各组件指针，顺序与 `Ts...` 一致）。
3. **头源分离**：模板（`view<Ts...>` / 迭代器 / 查询装填）在头；筛选与计数核心（`collect_matching_archetypes` / `count_matched_rows`）在 `view.cpp`，不感知具体组件类型。
4. **确定性遍历序**：匹配桶按**桶签名升序**排序（桶表是 `unordered_map`，遍历序不稳定），再按 chunk 链序、块内行序推进。

## 2. 引入方式与依赖

```cpp
#include <engine/ecs/view.h>   // 通常经 world.h 间接包含
```

头文件内部相对引入：

```text
view.h
├── entity.h               → entity（行首句柄）
├── storage.h              → archetype_map / archetype / chunk / component_type_id
├── <cstddef>              → size_t / ptrdiff_t
├── <tuple>                → std::tuple<entity, Ts*...>
└── <vector>               → matched_ / querySpec 字段
```

实现 TU（`src/engine/ecs/view.cpp`）另引入 `<algorithm>`（`std::sort`）。

| 依赖 | 来源 | 用途 |
|---|---|---|
| `mylib_engine` | 仓内 CMake target | 本模块编入该静态库（纯 CPU） |

编译标准 C++20。

## 3. 概念模型

```text
world::view_of<A,B>()                      （模板薄封装，在 world.h）
        │  view<A,B>(store().archetypes())
        ▼
build_spec(): required = {type_id<A>, type_id<B>}    （excluded / any_groups 恒空）
        │
        ▼
collect_matching_archetypes(all, spec)     （view.cpp）
        │  逐桶：signature.contains(每个 required) 全命中 ⇒ 匹配
        │  匹配桶按 signature.ids 升序排序（确定性）
        ▼
view<A,B>::matched_（桶指针快照）+ row_total_（行数合计）
        │
        ▼
iterator：桶 → chunk 链 → 行；operator* 产出 tuple<entity, A*, B*>
```

### 3.1 签名「包含」匹配

- 实体所在桶的签名 ⊇ 查询集 ⇒ 匹配。例如实体 `{A,B,C}` 同时被 `view_of<A>`、`view_of<A,B>`、`view_of<A,B,C>` 命中。
- 匹配单位是**桶**，不是实体：同一桶内所有实体签名相同，天然全部命中。
- 空桶参与匹配（`matched_archetype_count` 会计入），但 `size()` / 遍历不产出行。

### 3.2 两套「预留」哲学（不要混为一谈）

| 预留点 | 形态 | 本轮行为 |
|---|---|---|
| `querySpec::excluded` / `any_groups` | **结构位预留**（真实结构成员） | 字段存在但 `build_spec()` 恒空、`collect_matching_archetypes` 不读取；未来在同一接入点过滤 |
| `exclude<T>` / `any<T...>` | **前向声明占位**（故意不定义） | 传入 `view_of` 会在 `component_type_of` 静态断言处**响亮编译失败**，不会静默降级 |
| `systemInfo` 的 read/write | **注释占位**（不落结构成员） | 仅注释说明并行调度预留，见 [./system.md §3](system.md) |

> 结论：`view` 的修饰词是「结构位 + 标签占位」，`systemInfo` 是「注释占位」；两者不是同一套机制，手册分开描述。

## 4. API 参考

### 4.1 `querySpec`

| 字段 | 类型 | 说明 |
|---|---|---|
| `required` | `std::vector<component_type_id>` | 必含组件集（签名包含匹配）；**本轮唯一被消费字段** |
| `excluded` | `std::vector<component_type_id>` | 【后续增添】排除集结构位，本轮不读取 |
| `any_groups` | `std::vector<std::vector<component_type_id>>` | 【后续增添】任意匹配组结构位，本轮不读取 |

### 4.2 非模板核心

| 函数 | 返回 | 说明 |
|---|---|---|
| `collect_matching_archetypes(const archetype_map&, const querySpec&)` | `std::vector<const archetype*>` | 筛出签名包含全部 required 的桶，按桶签名升序稳定排序 |
| `count_matched_rows(const std::vector<const archetype*>&)` | `size_t` | 匹配桶集行数合计（`view::size` 口径） |

### 4.3 `view<Ts...>`

| 成员 | 返回 | 说明 |
|---|---|---|
| `row_type` | `std::tuple<entity, Ts*...>` | 单行产出裸值 |
| `explicit view(const archetype_map&)` | — | 装填查询描述、快照匹配桶集与行数；通常经 `world::view_of` 构造 |
| `size()` / `empty()` | `size_t` / `bool` | 匹配行数合计（构造时快照） |
| `matched_archetype_count()` | `size_t` | 匹配桶数（含空桶） |
| `begin()` / `end()` | `iterator` | 首行（自动跳过空桶/空块）/ 末哨兵 |
| `iterator::operator*` | `row_type` | 当前行：句柄 + 各组件指针（列下标按桶签名二分定位） |
| `iterator::operator++` / `==` / `!=` | — | 行→块→桶推进；相等性含 `owner_` 比对 |

### 4.4 占位标签（不可用）

```cpp
template <class T>    struct exclude;      // 仅前向声明，未定义
template <class... T> struct any;          // 仅前向声明，未定义
```

- 它们**不是可用接口**：`view_of<exclude<X>>()` 会在 `component_type_of<exclude<X>>()` 的 `is_copy_constructible`/`is_destructible` 等静态断言处编译失败；
- 这是「响亮失败」而非静默忽略，避免把无效查询当成「匹配全部」。

## 5. 行为详解

### 5.1 构造与快照

- `view` 构造时把 `Ts...` 装填为 `required` 类型 ID，调用 `collect_matching_archetypes` 得到**桶指针快照**，并调用 `count_matched_rows` 预计算行数。
- 桶指针/块指针恒稳（`unordered_map` 节点 + `unique_ptr`），所以快照在「无结构变更」前提下长期有效。
- `size()` 是构造时快照，不随后续世界变化更新；结构变更后应**重建视图**。

### 5.2 遍历口径（硬约束）

- **`view` 构造与整轮遍历期间世界不得发生结构变更**：增删实体/组件会触发迁移与尾行回填（行位移），使快照的桶集/行定位过期。
- 仅改写组件值（`*ptr = ...`）不移动行，不受此限。
- 本层**不加锁**；外部串行责任在调用方（与 world 同口径）。
- 测试 ⑤ 的写法是先遍历计数、后销毁、再**重建视图**遍历，不跨结构变更复用旧视图。

### 5.3 产出指针失效

产出的 `Ts*` 与 `world::get_component` 同失效口径：

| 触发 | 影响 |
|---|---|
| 该实体 add/remove 组件（迁移换行） | 该实体旧指针失效 |
| 同桶任意实体销毁/迁移（尾行回填） | 被回填实体的旧指针失效 |
| world 析构 | 全部失效 |

句柄 `entity` 本身稳定（迁移不改 index/generation），可保存后重新查询。

### 5.4 空查询与空匹配退化

- `view_of<>()`：`required` 为空 ⇒ **匹配全部桶**（包括空签名桶 `{∅}`），只产出 `std::tuple<entity>`（句柄）——自然退化，不特判。
- 未登记组件 / 空世界：零匹配桶，`begin() == end()`、`size() == 0`、`matched_archetype_count() == 0`，不崩。
- 空桶/空块：`matched_` 可包含它们（桶数计入），但迭代器 `settle()` 会跳过零行块。

### 5.5 遍历序

1. 桶：按 `signature.ids` 字典序升序（排序消除 `unordered_map` 漂移）；
2. 桶内：chunk 链序（创建序）；
3. 块内：行号升序。

该顺序在无结构变更前提下确定；不承诺跨进程稳定（组件 ID 分配顺序决定签名序，而 ID 是进程内分配）。

## 6. 测试清单

验收测试：`tests/engine/test_ecs.cpp`（目标 `test_ecs`，**实测 8/8、真空 0/8，ctest #251**）。本模块覆盖：

| 用例 | 覆盖点与实测金标 |
|---|---|
| ④ `ecs.view_multi_component_query` | 6 实体构造 `{∅}{A}{B}{A,B}{A,C}{A,B,C}` → `view<A,B>` 产出集逐名相等且无重复；`matched_archetype_count` 分别 **2 / 4 / 1 / 2 / 3**；空匹配（未登记 compD、空世界）不崩；产出行指针与 `get_component` **同址同值** |
| ⑤ `ecs.bulk_entities_smoke` | 10 万实体 4 组签名：`view<A>` size/遍历 **75000**、`view<B>` **50000**、`view<C>` **25000**、`view<A,B>` **50000**（匹配 2 桶）、`view<A,B,C>` **25000**（匹配 1 桶）；销毁半数后重建视图：`view<A>` **37500**、`view<B>` **25000**、`view<A,B>` **25000**、`view<A,B,C>` **12500** |
| ⑧ `ecs.registry_world_entry` | 经注册表创建的 world 上 `entity_count()==0` / `archetype_count()==0`（空世界查询前提） |

## 7. 常见问题

**为什么 API 是 `view_of<Ts...>()` 而不是 `view<Ts...>()`？** 本仓库门面头 `world.h` 的定稿拼写是 `world::view_of<Ts...>()`。计划正文早期写作 `view<>()` 是历史写法；手册与代码统一以门面头为准。

**`view_of<A>` 会匹配 `{A,B}`、`{A,B,C}` 的实体吗？** 会。匹配是「桶签名包含查询集」，多余组件不影响命中。若只要「恰好等于 `{A}`」，当前接口不提供精确签名查询（未来可加，非本轮范围）。

**`exclude` / `any` 能用吗？** 不能。它们只有前向声明，实例化即编译失败（故意设计）；`querySpec` 里的字段也只是结构位预留，本轮不读取。别把「字段存在」误当「功能可用」。

**遍历时加组件会怎样？** 未定义行为：迁移导致行位移，迭代器快照过期。规则是「构造与整轮遍历期间世界不得结构变更」；需要边遍历边改时，先收集句柄、结束遍历后再改，或重建视图。

**`view::size()` 为什么和实际遍历数不一致？** 正常情况下构造时快照与实际遍历一致；若期间发生结构变更就会不一致（违反口径）。测试用「`size()` 与实遍历交叉核对」来钉死快照一致性。

**`view_of<>()` 有什么用？** 空查询匹配全部桶、只产句柄，可用于枚举全部实体（含 `{∅}` 桶）。这是自然退化语义，不是特判。
