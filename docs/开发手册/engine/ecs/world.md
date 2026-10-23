# world 开发手册

> 模块文件：`include/engine/ecs/world.h`（门面声明 + 组件模板薄封装）+ `src/engine/ecs/world.cpp`（实体槽位/生命周期/观测面/系统委托，编入 `mylib_engine`）
> 职责：ECS 对外主入口——实体生命周期、组件增删查、组合查询 `view_of`、系统注册/执行、帧回调打通与观测面；持有槽位表、桶表与系统表。
> 交叉链接：[../README.md](../README.md)、[./entity.md](entity.md)、[./storage.md](storage.md)、[./view.md](view.md)、[./system.md](system.md)、[../core/engine_loop.md](../core/engine_loop.md)、[../core/engine_registry.md](../core/engine_registry.md)（`engine.ecs_world` 条目）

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
| [./entity.md](entity.md) | 实体句柄 | world 是句柄有效性的**唯一判定者**（槽位代数比对） |
| [./storage.md](storage.md) | 桶/chunk/迁移核心 | world 持有 `archetypeStore store_`，组件内核委托迁移并更新定位表 |
| [./view.md](view.md) | 组合查询 | `view_of<Ts...>()` 取 `store().archetypes()` 构造视图 |
| [./system.md](system.md) | 系统表 | world 持有 `systemTable systems_`，公开门面委托 |
| [../core/engine_loop.md](../core/engine_loop.md) | 主循环 | `update` 对齐回调签名；`bind_loop` 注册帧回调 |
| [../core/engine_registry.md](../core/engine_registry.md) | 注册表 | `engine.ecs_world` 条目 = `world` 实例型条目；**每个条目实例是独立世界** |
| rhi/scene 场景树 | 既有 OOP 场景 | **并存不侵入**；r5 不做 `scene_node` → ECS 迁移（另轮议题） |

设计要点：

1. **唯一对外主入口**：本分支**不建聚合入口头 `ecs.h`**（沿用 r1–r4「无聚合入口头」口径），使用方按需 include `world.h`（连带 entity/storage/system/view）。
2. **非拷贝非移动**：world 持有唯一槽位表/桶表/系统表，删除拷贝与移动构造。
3. **操作类返回 result、谓词/查询返回裸值**：与 engine 既有约定一致。
4. **纯 CPU**：不含 SDL/rhi/UI 依赖；r5.4 起可经注册表按名创建（`engine.ecs_world`）。

## 2. 引入方式与依赖

```cpp
#include <engine/ecs/world.h>
```

头文件内部相对引入：

```text
world.h
├── ../../mylib/result.hpp → mylib::result
├── entity.h / storage.h / system.h / view.h → 句柄 / 桶存储 / 系统表 / 视图
├── namespace engine::core { class engineLoop; } → bind_loop 入参前向声明（不引入 engine_loop.h）
├── <cstddef> / <cstdint> / <functional> / <string> / <utility> / <vector>
```

实现 TU（`src/engine/ecs/world.cpp`）另引入：`engine/core/engine_loop.h`（`register_update`）、`<new>`（`bad_alloc`）、`<string>`、`<utility>`。

| 依赖 | 来源 | 用途 |
|---|---|---|
| `mylib::result` | 仓内头文件 | 操作类返回 |
| `mylib_engine` | 仓内 CMake target | world 实现编入该静态库（纯 CPU，无新增 DEPENDS） |

链接目标：

```cmake
target_link_libraries(demo PRIVATE mylib_engine)
```

## 3. 概念模型

```text
world
├── slots_             : vector<entitySlot>   （下标 0 保留 null；自由链 LIFO）
├── free_head_ / alive_count_
├── store_             : archetypeStore       （签名 → archetype；迁移核心）
├── migration_count_
├── invalid_handle_count_（mutable 观测计数）
└── systems_           : systemTable          （恒为执行序）

对外四组能力：
  实体生命周期（create/destroy/is_valid）
  组件存取（add/remove/get/has，模板薄封装 → erased 内核）
  查询（view_of<Ts...>，桶集驱动）
  系统调度（register_system/run_systems/update/bind_loop/has_system）
观测面：entity_count / archetype_count / migration_count / invalid_handle_count
```

### 3.1 注册表条目实例 = 独立世界

- `engine.ecs_world` 登记类型为 `engine::ecs::world`（`register_type<world>` → `make_shared<world>()`）。
- `create_typed<world>(kEcsWorldEntry)` **每次创建新的 world 实例**；两个实例各有槽位表/桶表/系统表，**互不干扰**。
- 与 `engine.context_host` 的语义对比：

| 条目 | 类型 | 实例语义 |
|---|---|---|
| `engine.context_host` | `contextHostSubsystem` | 每次创建独立包装句柄，但**操作同一静态门面**（状态在 `contextHost` 全局） |
| `engine.ecs_world` | `engine::ecs::world` | 每次创建**独立世界**（状态在实例内） |

- 因此不要把 ECS world 当全局单例使用；需要共享一个世界时，由调用方自己保存同一个 `shared_ptr<world>`。

### 3.2 数据一致性要点

- 每个存活实体恒有有效行定位：新实体直接落空签名桶 `{∅}`；销毁/迁移经 swap-remove 回填保持行紧凑，回填后同步更新定位表。
- 空桶与空 chunk 创建后保留不回收（回收策略后续增添，避免指针悬空）。
- 迁移失败处置在 storage 层（目标行回滚完备、行结构与定位表不动；源行已 move 列呈 moved-from），见 [./storage.md §5.2](storage.md)。

## 4. API 参考

### 4.1 实体生命周期

| 方法 | 返回 | 语义 |
|---|---|---|
| `create_entity()` | `mylib::result<entity>` | 创建实体（先备空签名桶再落行；index 0 永不产出，代数从 0 起随销毁递增）。槽位表扩容失败 → `internal_error` |
| `destroy_entity(entity)` | `mylib::result<void>` | 级联移除全部组件 + 槽位进自由链 + `generation++`（代数防悬挂）。null/过期句柄 → `not_found` |
| `is_valid(entity)` | `bool` | index/代数/存活三重比对；判无效计入 `invalid_handle_count` |

### 4.2 组件存取（模板薄封装）

| 方法 | 返回 | 语义 |
|---|---|---|
| `add_component<T>(e, Args&&...)` | `mylib::result<void>` | 就地构造并添加；重复 → `already_exists`；无效实体 → `not_found`。组件值先在栈上构造再移动进列——构造抛出时 world 状态未动 |
| `remove_component<T>(e)` | `mylib::result<void>` | 移除组件（触发桶回迁迁移）；不存在/实体无效 → `not_found` |
| `get_component<T>(e)` | `T*`（非 const）/ `const T*`（const） | 不存在/实体无效 → `nullptr`（谓词裸值口径） |
| `has_component<T>(e)` | `bool` | 实体无效 → `false`（并计无效判别） |

### 4.3 查询

| 方法 | 返回 | 语义 |
|---|---|---|
| `view_of<Ts...>()` | `view<Ts...>` | 筛「签名包含 Ts...」的桶集，逐行产出 `tuple<entity, Ts*...>`；空查询 `view_of<>()` 匹配全部桶、只产句柄；`exclude`/`any` 为占位（不可用），详见 [./view.md](view.md) |

### 4.4 系统调度

| 方法 | 返回 | 语义 |
|---|---|---|
| `register_system(name, fn, order=0)` | `mylib::result<void>` | name 在 world 内唯一（重名 `already_exists`）；空 fn `invalid_argument`；order 小者先、同 order 注册序 |
| `run_systems(frame_index)` | `mylib::result<void>` | 按执行序**串行**执行全部系统（空表成功空转）；系统异常不捕获 |
| `update(frame_index)` | `mylib::result<void>` | **= `run_systems`**（对齐 engineLoop `update_callback`） |
| `bind_loop(engineLoop&)` | `mylib::result<void>` | 把 update 注册进 loop 更新回调表；回调内吞 result（当前无失败路径） |
| `has_system(name)` | `bool` | 系统是否已注册（与执行序无关） |

### 4.5 观测面

| 方法 | 返回 | 语义 |
|---|---|---|
| `entity_count()` | `size_t` | 存活实体数（缓存计数） |
| `archetype_count()` | `size_t` | 当前桶数（**含空桶**；迁移建桶可观测） |
| `migration_count()` | `uint64_t` | 累计成功 archetype 迁移次数（add/remove 各 +1；销毁不迁移） |
| `invalid_handle_count()` | `uint64_t` | 句柄判别为无效的累计次数（口径见 §5.4） |

## 5. 行为详解

### 5.1 实体生命周期

**create**：

1. `find_or_create({})` 备空签名桶（失败即返回，无槽位变更）；
2. 自由链表非空 → 取头槽（代数 = 槽位当前代数）；否则 `slots_.emplace_back()`（首代 0；`bad_alloc` → `internal_error`）；
3. 空桶 `allocate_row` 落行；失败则归还槽位（链表复原/新槽弹出），不留半状态；
4. 置 `alive`、写定位、`alive_count_++`。

**destroy**：校验（唯一走 `is_valid`）→ 桶内 `release_row`（析构本行 + swap-remove 回填）→ 同步回填实体定位 → 槽位 `alive=false`、`loc={}`、`generation++`、头插自由链、计数 `--`。

**自由链 LIFO**：最近销毁的槽最先复用；index 0 永不入链（0 作链尾哨兵）。

### 5.2 组件存取与迁移记账

- `add_component`：模板层先 `is_valid` → 栈上构造 `T value` → `add_component_erased`；内核再校验、判重、委托 `store_.add_component` 迁移，成功后 `apply_migration` 更新「实体自身 + 源桶回填实体」定位并 `migration_count_++`。
- `remove_component`：内核校验 → 判含 → 委托 `store_.remove_component` → 同样记账。
- `get/has`：校验 → 查桶签名 → 经 `column_of` + `column_data` 取指针 / 判含。
- **组件指针失效**：add/remove 迁移换行、任意实体 destroy 触发尾行回填、world 析构后，此前取得的 `T*`/引用全部失效，须重新 `get_component`。
- 迁移失败语义见 [./storage.md §5.2](storage.md)（目标行回滚完备、源行 moved-from）。

### 5.3 系统执行与 loop 打通

- `run_systems` 委托 `systemTable::run`：按稳定序**串行**调用；空表成功空转。
- `update` 就是 `run_systems`；`bind_loop` 注册的回调签名 `void(uint64_t)`，内部 `(void)update(frame_index)`。
- **系统 fn 异常不捕获**：直接调用时向调用方传播；经 `bind_loop` 挂 engineLoop 时，异常使本帧 task 失败，engineLoop 帧末收 future 计本帧失败（`frame_index` 不推进），对齐 `engineLoop::update` 既有口径。
- **运行期注册禁令**：系统执行期间（`run_systems` 遍历 `entries_` 时）**禁止 `register_system`**——`entries_` 是 vector，插入使迭代器失效。请在两次执行之间注册。

### 5.4 invalid_handle_count 口径（写死）

- 计「句柄判别结果为无效」的次数：**每次 `is_valid(e) == false` 判别 +1**，无论来自公共 `is_valid` 还是内部前置校验（destroy/add/remove/get/has 都经 `is_valid` 这唯一判别口径）；
- 判别为有效的调用**一律不计**；
- 同一次 API 调用**至多计 1 次**（模板层先判，判无效即返回，不再进入内核）；
- 计数器为 `mutable`（`is_valid` 是 const 成员，观测面需累加）。

### 5.5 线程与生命周期（硬约束）

- **外部串行**：world 的实体/组件变更**同一时刻至多一个调用方写**（与 `engineLoop::start/stop` 外部串行口径一致）；查询只读同理。本类**不加锁**（保持轻量，r5 不引入同步原语）。
- **engineLoop 打通**：engineLoop 每个更新回调是**独立并行 task**（每回调一个 `task_token` 并行进线程池、帧末收齐）。多个回调同时触达同一 world 时，其变更**必须外部串行**（同一时刻至多一个回调写 world）。
- **view 遍历窗口**：`view` 构造与整轮遍历期间世界不得发生**结构变更**（迁移/尾行回填移动行）；仅改写组件值不受此限。见 [./view.md §5.2](view.md)。
- **`bind_loop` 生命周期**：回调捕获 world 的 `this` ⇒ **world 必须比 loop 长寿**。
- **`bind_loop` 单次绑定**：**每个 world 至多 `bind_loop` 一次**——重复绑定会每帧执行两遍，且并行回调并发触达 world。
- **系统执行期间禁注册**：见 §5.3。
- **不加锁、不做并行 system 调度**：读写声明仅注释预留（[./system.md](system.md)）。

## 6. 测试清单

验收测试：`tests/engine/test_ecs.cpp`（目标 `test_ecs`，8 用例）。2026-10-22 实测：**8/8 全过、真空跑 0/8**，ctest `test_ecs` 编号 **#251**（ctest 总量 251），回归 5/5。

| # | 用例 | 覆盖点与实测金标 |
|---|---|---|
| ① | `ecs.entity_lifecycle_recycle_and_generation` | 初始计数 0；`k_null_entity` invalid；create 3 实体后 entity_count=3、archetype_count=1、index 非 0 且互异；destroy 后计数 2、旧句柄失效（invalid 计数 1→2）；过期/null 销毁 `not_found`（→3/→5）；LIFO 复用同槽 + generation+1；全销毁后 0、空桶保留；再建 3 实体复用 `{b,c,a}` 槽、旧句柄全失效（invalid 终值 9） |
| ② | `ecs.component_add_get_remove_migration` | 4 实体 add A → migration=4；add B → migration=8；重复 add `already_exists`；es[0] 加 C 迁桶 `{A,B,C}`、尾行回填后 es[3] 数据正确；remove 回迁对称（migration 11/12）；空桶不回收（archetype 4）；无效句柄 add/remove `not_found`、get nullptr、has false（invalid 0→4） |
| ③ | `ecs.archetype_signature_grouping` | 同签名归同桶（桶数 2 不变）、不同签名分桶（3）；migration 逐步 1→7；回迁不建桶不回收；带组件实体销毁级联 + 过期句柄 add `not_found`（invalid 3） |
| ④ | `ecs.view_multi_component_query` | 6 实体 6 桶、migration=9；`view<A,B>` 集合逐名相等（`{e3,e4}`）；`view<A>`=4、`view<A,B,C>`=1、`view<B,C>`=1、`view<A,C>`=2、`view<B>`=3；空匹配不崩；行指针与 `get_component` 同址同值 |
| ⑤ | `ecs.bulk_entities_smoke` | N=100000 创建；4 组签名 → `archetype_count=4`、`migration_count=150000`；`view<A>`=75000、`view<B>`=50000、`view<C>`=25000、`view<A,B>`=50000、`view<A,B,C>`=25000；销毁半数（50000）后迁移仍 150000、bucket 4、invalid 0；重建视图 37500/25000/25000/12500，逐行值校验 |
| ⑥ | `ecs.system_order_and_execute` | 空表 run/update 成功；执行序金标 **`{a,c,d,b}`**（帧号 42 透传）；重名 `already_exists`、空 fn `invalid_argument` 不入表；第二轮序不变、实体 4→8 |
| ⑦ | `ecs.loop_bridge_frame_advance` | `bind_loop` 后 update_count=1；`loop.run(3)` → 完成 3 帧、frame_index=3、系统执行 **3** 次、帧号 0/1/2、实体 3；stop 后状态不变 |
| ⑧ | `ecs.registry_world_entry` | `register_engine_ecs_types()` 两次均 ok、names 首次恰 +1（`engine.ecs_world`）、二次无新增；`has_engine_type` true；`create_typed<world>` 两次得到不同实例、均 `entity_count==0`/`archetype_count==0`；w1 建实体后 w1=1、w2 仍 0（**实例隔离**）；未登记名 `create`/`create_typed` → `not_found` |

## 7. 常见问题

**world 是单例吗？** 不是。`world` 是有状态实例类型；`engine.ecs_world` 注册表条目每次 `create_typed` 都创建**独立世界**。与 `contextHostSubsystem`（多实例操作同一静态门面）不同。需要共享世界时请保存同一个 `shared_ptr<world>`。

**为什么没有 `ecs.h` 聚合头？** r1–r4 已确立「无聚合入口头」口径；`world.h` 已是主入口并连带包含 entity/storage/system/view。加聚合头只会增加编译面与两套包含路径。

**world 能拷贝/移动吗？** 不能（拷贝/移动构造与赋值均 delete）。它持有唯一槽位表、桶表与系统表，无可移植语义。

**engineLoop 并行回调里能同时写同一个 world 吗？** 不能。engineLoop 每个回调是独立并行 task；多个回调触达同一 world 时变更必须**外部串行**（同一时刻至多一个写）。本轮不加锁。

**`bind_loop` 后 world 能先于 loop 销毁吗？** 不能。回调捕获 world 的 `this`，world 必须比 loop 长寿。推荐先 `loop.stop()`，再按「world 先、loop 后」的顺序回收。

**`bind_loop` 能绑定多个 loop 吗？** 每个 world 至多绑定一次（一个 loop）。重复绑定 = 每帧执行两遍 + 并行回调并发触达 world，违反外部串行。

**为什么系统执行中不能注册新系统？** `entries_` 是 `std::vector`，`run` 正遍历它；插入会导致迭代器失效（未定义行为）。请在两次执行之间注册。

**销毁实体算迁移吗？** 不算。销毁只做桶内 swap-remove 与槽位回收，不改变实体签名，`migration_count` 不增加（测试 ⑤ 钉死销毁半数前后均为 150000）。

**组件指针什么时候失效？** add/remove 迁移、任意 destroy 的尾行回填、world 析构都会使旧指针失效；句柄本身不受迁移影响，重新 `get_component(e)` 即可。
