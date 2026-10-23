# engine_registry 开发手册

> 模块文件：`include/engine/core/engine_registry.h`（声明）+ `src/engine/engine_registry.cpp`（实现，编入静态库 target `mylib_engine`，r4 起新增）
> 职责：引擎子系统类型注册表接线（游戏引擎基建 r4；r5.4 起含 ECS world 条目）——`engine::core::register_engine_types()` 是引擎条目进入 runtime 通用类型注册表 `runtime::registry::type_registry_index()`（全局共享表）的唯一权威入口，外部按名创建引擎子系统。
> 交叉链接：[../README.md](../README.md)（engine 分支总览）、被包装门面 [context_host.md](context_host.md)（r2）、被登记类型 [ui_canvas_bridge.md](ui_canvas_bridge.md)（r3）与 [../ecs/world.md](../ecs/world.md)（r5 ECS 世界条目）、runtime 侧 `include/runtime/registry/type_registry.hpp`、验收测试 `tests/engine/test_engine_runtime.cpp` 与 `tests/engine/test_ecs.cpp`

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
| `runtime/registry/type_registry.hpp` | 通用类型注册表（creator_fn 按名存储） | 本模块是它的**引擎侧唯一写入口**：引擎条目一律经 `register_engine_types()` 登记，不散装调 `register_type` |
| `engine/core/context_host.h`（r2） | 上下文宿主静态门面 | 本体全静态、不可构造 ⇒ 登记其**可构造包装** `contextHostSubsystem`（12/12 方法全量委托，语义真实指向静态门面） |
| `engine/core/ui_canvas_bridge.h`（r3） | 承接桥（可默认构造） | 直接以 `uiCanvasBridge` 本体作条目：`create_typed` 创建即得「未 create」初始态 |
| `engine/ecs/world.h`（r5） | ECS 世界门面（默认构造、非拷贝非移动） | 直接以 `engine::ecs::world` 本体作条目：`engine.ecs_world`，**每次 create 得到独立世界**（实例隔离） |
| `engine/core/coordinate.h`（r1） | 坐标层纯头约定 | **不登记**：无状态常量/函数无可判定实例语义，按「无意义就不注册」口径如实留白（引用一律 include 头文件） |
| `engine/core/engine_loop.h`（r4） | 主循环脚手架 | 消费方视角：主循环装配时按名取引擎条目（本模块登记，engine_loop 不重复登记） |

设计要点：

1. **唯一权威入口**。宿主、渲染管线等子系统不再各自暴露散装工厂，一律经 `register_engine_types()` 统一登记，外部按名创建：
   ```cpp
   auto& reg = runtime::registry::type_registry_index();
   auto host = reg.create_typed<engine::core::contextHostSubsystem>(
                   engine::core::kContextHostEntry);
   ```
2. **`engine.` 点分前缀 = 全局表命名空间**。注册表进程内共享，前缀防跨模块撞名；前缀内小写下划线对齐子系统文件名（`context_host` / `ui_canvas_bridge`）。
3. **幂等**。`register_*_types()` 可任意次调用：重名（含本函数上次登记的结果）按 `already_exists` 归一为成功返回，不覆盖既有条目。
4. **如实留白**。`coordinate.h` 不注册（无状态纯头，无可判定实例语义）；ECS 自 r5.4 起**已真登记**（`engine.ecs_world`，不再是占位）；类型指纹缺失如实挂账——三条口径均在头注载明。
5. **API 口径对齐 engine 既有约定**：操作类返回 `mylib::result`，谓词/查询返回裸 `bool`；类名 camelCase，函数与变量 snake_case。

## 2. 引入方式与依赖

```cpp
#include <engine/core/engine_registry.h>
```

头文件内部相对引入：

```text
engine_registry.h
├── ../../mylib/result.hpp → mylib::result（register_* / activate / deactivate 返回）
├── <cstddef> / <cstdint> / <string> → size_t / uint64_t / std::string（查询签名）
└── namespace rhi { class context; } → 仅前置声明（指针参数，同 context_host.h）
```

实现 TU（`src/engine/engine_registry.cpp`）才引入：`engine/core/context_host.h`（委托目标）、`runtime/registry/type_registry.hpp`（`type_registry_index`）、`engine/ecs/world.h`（r5.4 ECS 条目类型）、`engine/core/ui_canvas_bridge.h`（**仅 `MYLIB_ENGINE_HAS_UI_BRIDGE` 宏在场时**）。头文件本身**不引入** world.h 或任何 ECS 头（常量只是字符串，功能声明无需完整类型，保持轻头）。

| 依赖 | 来源 | 用途 |
|---|---|---|
| `mylib::result` | 仓内 `include/mylib/result.hpp` | 操作类接口统一返回 |
| `runtime::registry`（`mylib_runtime`） | 仓内 CMake target | 类型注册表本体（`src/engine/CMakeLists.txt` r4 起 `DEPENDS` +`runtime`） |
| `mylib_rhi`（+ 已构建后端） | 仓内 CMake target | 宿主条目委托触达 `contextHost`（既有 r2 依赖） |
| `mylib_message` | 仓内 CMake target | 日志（既有 r2 依赖） |
| SDL2（**间接门禁**） | 三方，`find_package(SDL2 QUIET)` | `SDL2::SDL2` 在场 ⇒ `mylib_engine` PUBLIC 定义 `MYLIB_ENGINE_HAS_UI_BRIDGE=1` ⇒ 条目 `engine.ui_canvas_bridge` 登记；缺失则桥接源不编入、条目不登记 |

链接目标：编入 **`mylib_engine`**（与 r2/r3 同库）：

```cmake
target_link_libraries(demo PRIVATE mylib_engine)   # 连带 runtime / rhi / message / 已构建后端
```

> ⚠️ 消费方若触达渲染管线条目（`uiCanvasBridge` 符号面），链接面须按 `test_ui_canvas_bridge` 先例携带 ui/SDL/GL 配方（WHOLE_ARCHIVE ui 后端 + SDL2_image/ttf 兼容式）——门禁宏随 `mylib_engine` PUBLIC 传播，宏在而链接面缺则链接失败。

编译标准 C++20（仓库 `MYLIB_CXX_STANDARD`）。

## 3. 概念模型

### 3.1 注册表条目清单

| 条目名（全局表键） | 登记类型 | 语义 | 门禁 |
|---|---|---|---|
| `engine.context_host` | `contextHostSubsystem` | 上下文宿主子系统的可构造视图（操作同一 r2 静态门面） | 无 |
| `engine.ui_canvas_bridge` | `uiCanvasBridge` | 可创建的渲染承接通路句柄（创建即「未 create」初始态） | `MYLIB_ENGINE_HAS_UI_BRIDGE`（SDL2 在场） |
| `engine.ecs_world` | `engine::ecs::world` | ECS 世界实例（默认构造；**每个条目实例是独立世界**，实例间状态隔离） | 无（纯 CPU） |
| —（不登记） | `coordinate.h`（r1） | 纯头无状态约定，无可构造实例语义 | 如实留白 |

### 3.2 分组注册拓扑

```text
register_engine_types()            ← 一站式幂等权威入口
├── register_engine_host_types()    → register_once<contextHostSubsystem>("engine.context_host")
├── register_engine_render_types()  → register_once<uiCanvasBridge>("engine.ui_canvas_bridge")
│                                     （无 SDL2 构建 = 空成功，不引用未入库符号）
└── register_engine_ecs_types()     → register_once<engine::ecs::world>("engine.ecs_world")
                                      （r5.4 起真登记；每次 create 独立世界）
```

任一组失败即停（分组内已幂等，重跑安全）；前缀命名与三分组结构自 r4 起未变，ECS 接入只替换了末组的占位体，既有条目与调用方零改动。

### 3.3 静态门面 → 可构造视图

`contextHost` 是无实例的静态门面（见 [context_host.md §3.3](context_host.md)），注册表按名创建需要可构造类型 ⇒ 引入 `contextHostSubsystem` 薄包装：

- 生命周期 + 查询 + 观测/判别面共 **12 个公开方法全量委托**，签名逐字对齐 `context_host.h`，无自有逻辑；
- `create_typed<kContextHostEntry>()` 每次得到独立句柄，但操作**同一宿主**（状态在静态门面）；
- 条目实例不持有宿主状态，**析构无副作用**（不隐式 deactivate）。

### 3.4 幂等与类型安全口径

| 机制 | 行为 |
|---|---|
| `register_once<T>` 辅助 | `register_type<T>` 成功 ⇒ success；`already_exists` ⇒ **归一为幂等成功**（不覆盖，含本函数上次登记结果）；其它错误原样透传 |
| 同名异类型风险 | runtime `TypeRegistry` 只存 `creator_fn`、**无类型指纹** ⇒ 「同名不同类型」在本层不可识别；由 `engine.` 命名前缀规避，**如实挂账不做类型核验**（零侵入 runtime，runtime 改动另轮） |

## 4. API 参考

### 4.1 条目名常量

| 常量 | 值 | 说明 |
|---|---|---|
| `kContextHostEntry` | `"engine.context_host"` | 宿主子系统条目名（`inline constexpr const char*`） |
| `kUiCanvasBridgeEntry` | `"engine.ui_canvas_bridge"` | 渲染管线（承接桥）条目名（无 SDL2 构建不登记） |
| `kEcsWorldEntry` | `"engine.ecs_world"` | ECS 世界条目名（r5.4；实例型，每实例独立世界） |

### 4.2 注册入口（均可重复调用，幂等）

| 函数 | 返回 | 语义 |
|---|---|---|
| `register_engine_host_types()` | `mylib::result<void>` | 登记宿主条目 |
| `register_engine_render_types()` | `mylib::result<void>` | 登记渲染管线条目；**无 SDL2 构建为空成功** |
| `register_engine_ecs_types()` | `mylib::result<void>` | 登记 ECS 世界条目：`register_once<engine::ecs::world>(kEcsWorldEntry)`——幂等、不覆盖；`create_typed<world>` 每次得到**独立世界实例** |
| `register_engine_types()` | `mylib::result<void>` | 一站式登记全部引擎子系统（宿主 + 渲染管线 + ECS）；任一组失败即停，失败 message 带分组前缀（「宿主条目登记失败: …」/「渲染管线条目登记失败: …」） |
| `has_engine_type(name)` | `bool` | 查询引擎条目是否存在（薄封装 `type_registry_index().has()`，不重复造轮子） |

### 4.3 contextHostSubsystem（宿主条目类型）

全部实例方法委托 `contextHost` 静态门面（签名逐字对齐 [context_host.md §4](context_host.md)）：

| 分组 | 方法 | 返回 |
|---|---|---|
| 生命周期 | `activate()` / `deactivate()` | `mylib::result<void>`（幂等，失败见 message） |
| | `is_active()` | `bool` |
| 记账查询 | `logical_count()` / `physical_count()` | `size_t` |
| | `physical_id_of(const rhi::context*)` | `uint64_t`（非宿主/空指针/未 initialize 返回 0） |
| | `is_hosted(const rhi::context*)` | `bool`（对象级判别，空指针 false） |
| | `ref_count_of(const rhi::context*)` | `size_t`（非宿主返回 0） |
| GL 线程纪律 | `is_thread_owner(const rhi::context*)` | `bool`（空指针/非宿主 false） |
| | `gl_thread_violation_count()` | `uint64_t` |
| | `release_gl_claim(const rhi::context*)` | `mylib::result<void>`（线程交接；空指针 `null_pointer`） |
| 共存观测 | `coexist_warning_count()` | `uint64_t`（只观测不阻断） |

> 按名创建用 `create_typed<contextHostSubsystem>(kContextHostEntry)`；条目实例彼此独立但操作同一静态门面，析构无副作用。

### 4.4 ECS world（世界条目类型）

`engine.ecs_world` 登记类型为 `engine::ecs::world`（r5.4 起）：

| 维度 | 语义 |
|---|---|
| 创建 | `create_typed<engine::ecs::world>(kEcsWorldEntry)` → `std::shared_ptr<world>`；默认构造，创建即空世界（`entity_count()==0`、`archetype_count()==0`） |
| 实例隔离 | **每个条目实例是独立世界**：槽位表/桶表/系统表均属实例，两次创建互不干扰（w1 建实体不影响 w2） |
| 与宿主条目对比 | `contextHostSubsystem` 多实例操作**同一静态门面**；`world` 多实例各持**独立状态** |
| 类型约束 | 非拷贝非移动；`register_type<T>` 用 `std::make_shared<T>()` 默认构造，可直接登记 |
| 完整 API | 见 [../ecs/world.md](../ecs/world.md)（本文不复制 ECS 世界内部 API） |

> 不要把 `engine.ecs_world` 当全局单例：需要共享一个世界时，保存同一个 `shared_ptr<world>`，不要重复 `create_typed` 后误以为操作同一世界。

## 5. 行为详解

### 5.1 登记时序与首次调用

- 注册表条目在**首次调用 `register_engine_types()` 时**写入（进程内全局表，跨 TU 同址）；未登记前 `create` 一律 `not_found`。
- 测试/宿主在按名创建前先断言 `register_engine_types().ok()`（幂等，重复调用安全）。
- 表写入不加锁假设：r4 调用点位于启动/测试装配的串行阶段（与 engineLoop 令牌表写入同口径）；运行期只做并发只读查找。

### 5.2 幂等重入（already_exists 归一）

- 第二次 `register_engine_types()`：`register_type` 返回 `already_exists` ⇒ 归一为 success，**names 集合无新增无丢失**。
- 不覆盖语义：即便条目被他人以 `overwrite=true` 强占（模拟他人同名注册），重入登记**仍不覆盖**既有 creator——测试用「计数 creator」钉死（见 §6）。
- 失败透传：`already_exists` 之外的注册错误（如非法名）原样返回，不吞错。

### 5.3 桥接门禁（MYLIB_ENGINE_HAS_UI_BRIDGE）

```text
find_package(SDL2 QUIET) 命中 SDL2::SDL2
    ⇒ src/engine/CMakeLists.txt：编入 ui_canvas_bridge.cpp + PUBLIC 定义宏
    ⇒ engine_registry.cpp：#ifdef 登记 engine.ui_canvas_bridge
未命中
    ⇒ 桥接源不编入 ⇒ 不 include 桥接头、不引用 uiCanvasBridge 符号
    ⇒ register_engine_render_types() 空成功（如实返回，不造假条目）
```

宏经 `mylib_engine` **PUBLIC 传播**（仅宏本身，SDL 链接面仍归使用方目标携带）——注册表 TU 与消费方测试按同一宏判定，口径逐字一致。

### 5.4 边界行为

| 场景 | 行为 |
|---|---|
| 未登记名 `create_typed` | 失败 `not_found`（runtime 侧「类型未注册: name」） |
| `register_engine_types()` 部分成功后重跑 | 已成功分组 already_exists 归一、失败分组继续尝试 ⇒ 重跑安全 |
| 无 SDL2 构建调 `register_engine_render_types()` | 空成功（条目不存在，`has_engine_type(kUiCanvasBridgeEntry)` 为 false） |
| 他人强占 `engine.*` 同名异类型条目 | 本层**不察觉**、按已登记处理（类型指纹缺失挂账，见 §3.4） |
| `coordinate.h` 想按名创建 | 无此条目（不登记是设计口径，不是遗漏） |
| `engine.ecs_world` 两次创建 | 得到两个**独立世界**（状态隔离）；不是同一世界的两个句柄 |
| 未注册 `engine.ecs_missing` | `create` / `create_typed` 均失败 `not_found`（r5.4 测试 ⑧ 钉死） |

### 5.5 ECS 条目实例隔离

- `create_typed<world>(kEcsWorldEntry)` 的 creator 是 `[] { return std::make_shared<world>(); }`，每次调用新建实例。
- 实例隔离的直接证据（`test_ecs` ⑧）：w1 `create_entity()` 后 `w1->entity_count()==1`、`w2->entity_count()==0`；两指针不同。
- 登记本身不持有 world 实例：注册表只存 creator，实例生命周期由调用方的 `shared_ptr` 管理。
- 与 `contextHostSubsystem` 的差异已在 §3.1 / §4.4 写明：宿主条目是「多视图同一全局门面」，ECS 条目是「一实例一世界」。

## 6. 测试清单

验收测试：`tests/engine/test_engine_runtime.cpp`（r4 新增目标 `test_engine_runtime`，9 用例 + 真空 0/9，本模块承其中 4 例）：

| 用例 | 覆盖点 |
|---|---|
| `engine_registry.register_engine_types_idempotent` | 幂等重入 names 逐名无新增无丢失 + `has_engine_type` 正/反例；**【P2-5①】计数 creator 钉死不覆盖**——重入前以 `overwrite=true` 强占宿主条目为计数 creator，重入登记后 `create` 仍调到被强占 creator（计数 +1 而非停 0），复原条目交还后续用例（窗口内一律 EXPECT 保证复原必执行） |
| `engine_registry.entries_create_and_names` | `names()` 含全部已登记引擎条目（桥接条目按宏）；`create_typed<contextHostSubsystem>` 真实创建且初始未激活（`is_active()==false`、逻辑/物理计数 0）；未注册名创建失败 `not_found` |
| `engine_registry.host_entry_activate_and_query` | 宿主条目语义可判定：activate → is_active/计数 → 幂等再激活 → deactivate 回落（环境变量强制回滚时记「真空跑」）；**【P2-4】观测/判别面委托断言**——空指针口径与静态门面逐字一致（`is_hosted/physical_id_of/ref_count_of/is_thread_owner` 空指针、`gl_thread_violation_count/coexist_warning_count` 与门面相等、`release_gl_claim(nullptr)` 返回 `null_pointer` 暴露错接） |
| `engine_registry.render_entry_initial_state` | 渲染管线条目 `create_typed<uiCanvasBridge>` → `is_created()==false` + stats 归零 + `shutdown()` 幂等空操作（**无 SDL2 构建编译期跳过 ⇒ 真空跑**） |

ECS 条目另由 `tests/engine/test_ecs.cpp`（目标 `test_ecs`）第 ⑧ 例覆盖：

| 用例 | 覆盖点 |
|---|---|
| `ecs.registry_world_entry`（r5.4） | `register_engine_ecs_types()` 两次均 ok；`names()` 首次恰新增 `engine.ecs_world`（contains + 大小差 1）、第二次无新增；`has_engine_type(kEcsWorldEntry)` 为真；`create_typed<world>` 创建即空世界（entity/archetype 均 0）；两次 create 为不同实例且状态隔离（w1 建实体后 w1=1、w2=0）；未登记名 `create`/`create_typed` → `not_found` |

口径（与 r2/r3 engine 测试一致）：环境不可用（宿主被 `MYLIB_RHI_CONTEXT_HOST` 强制回滚 / 无 SDL2）⇒ 用例提前清理返回记「真空跑」，`main` 末尾打印自描述汇总行（N>0 ⇒ 对应 PASSED 不计覆盖）；纯 CPU 路径（注册表）不需要 GUI/GPU，真跑不真空。

验收结果（2026-10-22 实测）：`tests/engine` **6/6** 全过——r1–r4 回归 5/5（coordinate 12 + spike 5 + host 9 + bridge 3 + engine_runtime 9）+ **test_ecs 8/8**（真空 0/8，ctest 编号 #251，ctest 总量 251）；注册表新增条目未破坏 r4 幂等/names 断言。r4 质量门 PASS-with-fixes（1×P1 宿主认领 + 5×P2）→ 修复轮 6 项全闭环。

## 7. 常见问题

**为什么要包装一层 `contextHostSubsystem`，不直接登记 `contextHost`？** `contextHost` 全静态、不可构造（没有可 `make_shared` 的实例语义）；注册表按名创建需要可构造类型。包装层零自有状态、12 方法全量委托，语义真实指向静态门面。

**条目能覆盖别人的注册吗？** 不能。`register_once` 把 `already_exists` 归一为幂等成功、**不覆盖**；只有显式 `register_type<T>(name, overwrite=true)`（runtime 原语，测试复原用）才会覆盖。测试以计数 creator 钉死了这条口径。

**怎么判断本构建有没有 `engine.ui_canvas_bridge` 条目？** 查宏 `MYLIB_ENGINE_HAS_UI_BRIDGE`（随 `mylib_engine` PUBLIC 传播）或运行时 `has_engine_type(kUiCanvasBridgeEntry)`；无 SDL2 构建两者皆无，`register_engine_render_types()` 空成功。

**为什么 `coordinate.h` 不注册？** 纯头无状态常量/函数约定，没有「可判定的实例」——注册一个无法语义判定的条目是造假。按「无意义就不注册」如实留白，坐标引用一律 `#include <engine/core/coordinate.h>`。

**同名不同类型会怎样？** runtime `TypeRegistry` 只存 `creator_fn`、无类型指纹，本层识别不了「同名不同类型」；风险由 `engine.` 前缀做命名空间规避（若他人强占 `engine.*` 同名异类型条目，本层按已登记处理）。此为**如实挂账**——类型核验需改 runtime，另轮处理。

**ECS 什么时候接？** r5.4 已接：`register_engine_ecs_types()` 实登记 `engine::ecs::world`（常量 `kEcsWorldEntry = "engine.ecs_world"`），幂等口径不变；`create_typed<world>` 每次创建**独立世界**。完整 API 见 [../ecs/world.md](../ecs/world.md)。`register_engine_types()` 三分组结构自 r4 起未变，接入只替换了末组占位体。
