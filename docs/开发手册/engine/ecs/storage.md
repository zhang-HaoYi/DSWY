# storage 开发手册

> 模块文件：`include/engine/ecs/storage.h`（声明 + 模板薄封装 `component_type_of<T>`）+ `src/engine/ecs/storage.cpp`（非模板核心，编入静态库 `mylib_engine`）
> 职责：ECS 组件存储核心——组件类型 ID 分配、类型擦除列操作表、组件签名、512 行 SoA chunk、archetype 桶链、签名→桶映射与 archetype 迁移（add/remove 组件的行迁移与 swap-remove 回填）。
> 交叉链接：[../README.md](../README.md)、[./entity.md](entity.md)（行内实体句柄）、[./view.md](view.md)（经桶集遍历）、[./world.md](world.md)（唯一调用方/门面）、[../core/engine_registry.md](../core/engine_registry.md)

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
| [./entity.md](entity.md) | 实体句柄 | chunk 另设恒存在的 entity 列（行→句柄），**不属于**组件签名 |
| [./world.md](world.md) | 世界门面 | 本模块**不对外暴露**：world 持有 `archetypeStore`，经 `find_or_create` / `add_component` / `remove_component` / `archetypes()` 调用 |
| [./view.md](view.md) | 组合查询 | view.cpp 经 `archetypeStore::archetypes()` 只读遍历桶集，chunk 行扫描 |
| [./system.md](system.md) | 系统调度 | 系统不直接触达本模块；读写组件一律经 `world::view_of` / `get_component` |
| [../core/engine_registry.md](../core/engine_registry.md) | 注册表 | `engine.ecs_world` 条目创建 world，间接持有本模块实例 |

设计要点：

1. **方案 B（Archetype/Chunk）**：签名相同实体归同桶，桶内按 chunk 链 SoA 列存储，3D 场景按组件组合批量遍历时缓存友好。
2. **头源分离（硬要求）**：模板只出现在 `component_type_of<T>()` 薄封装；chunk/archetype/store 核心**不 include 任何具体组件类型**，全部落 `storage.cpp`。
3. **类型擦除**：列操作经 `componentTypeOps` 函数表（stride/construct/move/destroy），组件类型对核心不可见。
4. **增添接口**：新组件类型 = 新 `T` 首次使用即自动分配 ID 并登记操作表，无需改 ECS 核心。

## 2. 引入方式与依赖

```cpp
#include <engine/ecs/storage.h>
```

头文件内部相对引入：

```text
storage.h
├── ../../mylib/result.hpp → mylib::result（allocate_row / release_row / find_or_create / 迁移）
├── entity.h               → engine::ecs::entity（chunk 的 entity 列、回填信息）
├── <cstddef> / <cstdint>  → size_t / uint32_t / std::byte
├── <memory> / <new>       → unique_ptr / 放置 new
├── <type_traits>          → 静态断言（可拷贝/可移动/可析构/无多态/对齐）
├── <unordered_map>        → archetype_map
├── <utility> / <vector>   → move / 列存储与桶链
```

实现 TU（`src/engine/ecs/storage.cpp`）另引入：`<algorithm>`（二分/排序）、`<mutex>`（组件类型登记簿互斥）、`<stdexcept>`、`<string>`。

| 依赖 | 来源 | 用途 |
|---|---|---|
| `mylib::result` | 仓内 `include/mylib/result.hpp` | 操作类返回（`internal_error` / `not_found` / `already_exists` / `invalid_argument`） |
| `mylib_engine` | 仓内 CMake target | 本模块编入该静态库（纯 CPU，无 SDL/rhi/UI 依赖） |

编译标准 C++20。

## 3. 概念模型

```text
componentSignature = sorted vector<component_type_id>   （升序去重，archetype 的键）
        │
        ▼
archetypeStore : unordered_map<签名, archetype>          （签名哈希 + 完整列表比对）
        │
        ▼
archetype（桶） : 签名 + 列操作表 + chunk 链（桶内签名恒定）
        │
        ▼
chunk（块） : 固定 512 行 SoA
    ├── entity 列（行→句柄，恒存在，非签名组成）
    └── 每组件类型一列：512 * stride 原始字节（type-erased）
        行号 = 实体在本桶内的下标
```

### 3.1 组件类型 ID 与操作表

- `component_type_id = uint32_t`，**0 保留为无效**；由 `component_type_of<T>()` 的 `static` 局部变量在**首次实例化**时分配（进程内单调递增）。
- 分配时同步登记 `componentTypeOps`：

| 字段 | 含义 |
|---|---|
| `stride` | 元素字节宽（列内行距） |
| `construct` | 拷贝构造（`::new (dst) T(*src)`；预留：实体复制/克隆） |
| `move` | 移动构造（迁移逐列 move） |
| `destroy` | 析构（行/桶级联） |

- 登记簿为函数局部单例：`std::mutex` 保护并发注册/查询；`unique_ptr<componentTypeOps>` 保证函数表地址恒稳（chunk/archetype 长期持有该指针）；同一 ID **首登记为准**、幂等。
- ID 用尽（2^32-1 之后）时 `next_component_type_id()` 返回 0，建桶时因操作表缺失失败（`internal_error`）——理论边界。

### 3.2 组件签名与哈希

- `componentSignature.ids` 恒为**升序去重**；`==` 按完整列表逐个比对；`contains` 二分查找。
- `signature_with_added` / `signature_with_removed` 保持升序规范形（已含/不含则原样返回）。
- `componentSignatureHash`：顺序敏感组合哈希，**FNV-1a 风格**（实现用自定义基数/质数，非标准 FNV 参数）。这是**进程内实现细节**，只用于 `unordered_map` 分桶；哈希碰撞由 `key_equal` 的完整列表比对消解。**不承诺跨进程/跨构建/持久化稳定**（不要把它当组件签名指纹写盘）。

### 3.3 chunk / archetype / 定位结构

- `chunk::kRows = 512`，构造时一次分配 `kRows * stride` 原始字节；`entities_` 预留满额（`reserve_row` 不分配、不抛）。
- `archetype` 持有 `vector<unique_ptr<chunk>>`（指针恒稳）与 `total_rows_` 缓存；除末尾非空块外各块恒满，回填只从**桶尾**取行。
- `rowLocation { archetype* arch; chunk* in_chunk; size_t row; }`：world 槽位表持有；`chunk*` 经 `unique_ptr` 恒稳、`archetype*` 经 `unordered_map` 节点恒稳，重哈希/扩容不使定位悬空。
- `rowRelease { bool backfilled; entity backfill_entity; rowLocation backfill_location; }`：swap-remove 回填信息。
- `migrationOutcome { rowLocation location; rowRelease release; }`：迁移成功结果（新定位 + 源桶回填）。

## 4. API 参考

### 4.1 `component_type_of<T>()`（模板薄封装）

```cpp
template <class T>
component_type_id component_type_of();
```

| 静态断言 | 要求 |
|---|---|
| `std::is_copy_constructible_v<T>` | 组件须可拷贝（存储层按值构造 + 迁移） |
| `std::is_move_constructible_v<T>` | 组件须可移动（迁移逐列 move） |
| `std::is_destructible_v<T>` | 可析构（行/桶销毁级联） |
| `!std::is_polymorphic_v<T>` | 无继承多态（POD-ish，按值布局） |
| `alignof(T) <= alignof(std::max_align_t)` | 列缓冲按 `operator new` 对齐 |

语义：同一 `T` 恒得同一 ID；magic static 保证线程安全；首次实例化分配 ID → 填充并登记操作表。分配/登记中的 `bad_alloc` 沿调用链向上传播（**不转 result 错误码**）——对齐 [./world.md](world.md) 的 result/异常口径。

### 4.2 `chunk`

| 方法 | 返回 | 说明 |
|---|---|---|
| `chunk(sig, ops)` | — | 按签名序分配列；列操作表缺失抛 `std::invalid_argument`，分配失败抛 `bad_alloc`（调用方回滚） |
| `row_count()` / `column_count()` / `has_room()` | `size_t` / `bool` | 在用行数 / 组件列数 / 是否可追加 |
| `reserve_row(entity, size_t&)` | `bool` | 追加一行（**不构造组件**）；满返回 false |
| `entity_at(row)` | `const entity&` | 行→句柄（越界返回空实体防御值） |
| `column_data(col, row)` | `void*` / `const void*` | 列内行原始字节（越界 `nullptr`） |
| `destroy_row_components(row)` | `void` | 析构该行全部组件列（不移动不回填） |
| `move_row_from(src, src_row, dst_row)` | `entity` | 同签名块间整行移动并析构源行（回填用） |
| `pop_row()` | `void` | 尾行出栈（组件须已析构/移动毕） |

### 4.3 `archetype`

| 方法 | 返回 | 说明 |
|---|---|---|
| `archetype(sig, ops)` | — | 建桶（非拷贝）；ops 与签名一一对应且已预检 |
| `signature()` / `entity_count()` / `chunks()` | 引用/数值 | 桶签名 / 全桶行数 / chunk 链只读（view 入口） |
| `has_component(id)` | `bool` | 签名是否含该组件（二分） |
| `column_of(id)` | `size_t` | 签名升序位置；未包含返回 `kInvalidColumn` |
| `allocate_row(entity)` | `result<rowLocation>` | 追加到末尾有空位的 chunk（无则新建） |
| `release_row(at, out)` | `result<void>` | 析构行 → swap-remove；回填信息经 out |
| `discard_last_row(at)` | `void` | 回退刚分配未用的尾行（迁移失败原子性用；不析构组件） |

### 4.4 `archetypeStore`

| 方法 | 返回 | 说明 |
|---|---|---|
| `find_or_create(sig)` | `result<archetype*>` | 签名匹配复用；建桶前逐 id 预检操作表，任一缺失 `internal_error` |
| `add_component(e, from, added, value)` | `result<migrationOutcome>` | 迁入「签名 + added」桶，value（已构造）移动进新列，共享列逐列 move |
| `remove_component(e, from, removed)` | `result<migrationOutcome>` | 迁入「签名 - removed」桶；removed 列随源行析构 |
| `size()` | `size_t` | 当前桶数（含空桶） |
| `archetypes()` | `const archetype_map&` | 桶集只读遍历入口（view 用；system 不直接使用） |

## 5. 行为详解

### 5.1 分配与 swap-remove 回填

- 新实体首落**空签名桶 `{∅}`**（world 负责先 `find_or_create({})`），行号从 0 递增。
- `release_row`：
  1. 定位桶尾（末尾非空 chunk 的末行）；
  2. 被删行**全列析构**；
  3. 若被删行就是桶尾 → 直接 `pop_row`；
  4. 否则把桶尾行（实体 + 全列）`move_row_from` 进空位、桶尾 `pop_row`，并经 `rowRelease` 回传「哪个实体换到了哪里」——world 据此更新该实体定位。
- 行紧凑性：除末尾非空块外各块恒满，洞只可能出现在末块末尾。

### 5.2 迁移原子性与失败语义

`add_component` 的迁移顺序（`remove_component` 对称）：

```text
1) 查/建目标桶          失败 ⇒ 源行未动
2) 先分配目标行          失败 ⇒ 源行未动（目标桶可能留空块，无害）
3) 逐列 move 共享列 + 构造新列
     中途异常 ⇒ 逆序析构已构造目标列 + discard_last_row
4) 源行 swap-remove      成功后回传新定位 + 回填信息
```

**失败语义（必须如实理解）**：

- 目标行回滚完备：已构造的目标列全部析构、目标行退回，**行结构与实体定位表不动**；
- **源行已 move 的列呈 moved-from（值丢失）**——失败不是「源实体原样保留」；行结构未变，但列值不保证。这是「先分配目标、再逐列 move」的必然代价，组件的移动构造应为 nothrow/POD-ish；
- 失败时返回 `internal_error`（`bad_alloc` 在 chunk 分配处已被 `allocate_row` 转为 `internal_error`；组件 move 构造抛出的任意异常在迁移层被捕获回滚）。

### 5.3 类型擦除与头源分离

- `storage.cpp` 不出现任何具体组件类型：所有列操作经 `componentTypeOps` 指针调用。
- `chunk::move_row_from` 假定源块与本块**同签名**（同 archetype 内交换），前置条件不满足无运行时防护。
- 组件对齐超过 `alignof(std::max_align_t)` 会在 `component_type_of<T>()` 处**编译期**失败。
- 列缓冲用 `std::vector<std::byte>`（`operator new` 对齐），因此不支持过度对齐类型。

### 5.4 空桶/空 chunk 与回收

- 空桶与空 chunk 创建后**保留不回收**：`archetype_count()` 不因实体迁出而下降（测试 ②③ 金标钉死）。
- 原因：回收会使 `archetype*` / `chunk*` 定位悬空，且需要额外的指针失效协议；回收策略是后续增添点。
- `size()` 含空桶；view 遍历自动跳过空桶/空块。

### 5.5 内存与异常口径

| 场景 | 行为 |
|---|---|
| `component_type_of<T>()` 首次登记的分配失败 | `bad_alloc` 沿调用链向上传播（不转 result 错误码） |
| `archetypeStore::find_or_create` 建桶分配失败 | 捕获 `bad_alloc` → `internal_error` |
| `archetype::allocate_row` chunk 分配失败 | 捕获 `bad_alloc` / `std::exception` → `internal_error` |
| 迁移中组件 move 构造抛出 | 捕获 → 回滚目标行 → `internal_error`（源行 moved-from） |
| 正常路径（重复 add / remove 不存在） | world 层先判，`already_exists` / `not_found` |

## 6. 测试清单

验收测试：`tests/engine/test_ecs.cpp`（目标 `test_ecs`，**实测 8/8、真空 0/8，ctest #251**）。本模块直接由以下用例覆盖：

| 用例 | 覆盖点与实测金标 |
|---|---|
| ② `ecs.component_add_get_remove_migration` | add→get 值一致；重复 add `already_exists`；remove→get `nullptr`；4 实体在 `{A,B}` 加 C 迁入 `{A,B,C}`，源桶尾元素回填后各列数据逐字段正确；remove 回迁对称；无效句柄 `not_found`/`nullptr` |
| ③ `ecs.archetype_signature_grouping` | 同签名归同桶（`archetype_count` 不涨）、不同签名分桶；migration_count 逐步金标 **1→7**；空桶不回收（桶数不因回迁下降） |
| ⑤ `ecs.bulk_entities_smoke` | 10 万实体 + 4 组签名 → `archetype_count == 4`、`migration_count == 150000`；销毁半数后桶数与迁移计数不变（销毁不迁移）、逐行值校验回填正确 |

## 7. 常见问题

**为什么用 SoA 而不是 AoS？** 3D 系统批量遍历同一组件列（如全部 transform）时连续扫描，缓存命中与 SIMD 友好；AoS 每行跨全部组件，浪费带宽。代价是增删组件要整行迁移。

**增删组件为什么是「迁移」而不是原地改桶？** archetype 的签名恒定是查询驱动的基础（桶集匹配 O(桶数)）；行必须与签名一致。增删组件 = 换桶，同时用 swap-remove 保持桶内行紧凑。

**迁移失败会丢数据吗？** 会丢「已 move 列的源值」：目标行回滚完备、实体定位/行结构不动，但源行中被 move 的列处于 moved-from 状态，值不再保证。组件应满足 POD-ish/nothrow move；需要更强保证时应在业务层先备份。

**签名哈希能存盘当类型指纹吗？** 不能。它是进程内 `unordered_map` 分桶用实现细节（自定义 FNV-1a 风格参数），不承诺跨进程/跨构建/持久化稳定；跨进程识别需另做类型指纹（对齐 runtime 侧挂账口径）。

**为什么空桶不回收？** 桶指针被实体行定位与 view 快照持有；回收会引入悬空风险与失效协议。保留空桶只占少量元数据，回收策略留作后续增添。

**`component_type_of<T>()` 能并发首次调用吗？** 能。magic static 初始化线程安全；登记簿用互斥锁保护。但**组件的读写**仍须 world 外部串行（见 [./world.md §5](world.md)）。
