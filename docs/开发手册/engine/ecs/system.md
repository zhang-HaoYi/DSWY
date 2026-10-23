# system 开发手册

> 模块文件：`include/engine/ecs/system.h`（声明）+ `src/engine/ecs/system.cpp`（系统表实现，编入 `mylib_engine`）
> 职责：ECS 系统调度层——系统元数据 `systemInfo`、系统表 `systemTable`（注册去重、稳定序插入、按序**串行**执行、按名查询）；与 `world` 门面及 `engineLoop` 的帧回调打通。
> 交叉链接：[../README.md](../README.md)、[./world.md](world.md)（`register_system` / `run_systems` / `bind_loop` 门面）、[./view.md](view.md)（系统读路径）、[../core/engine_loop.md](../core/engine_loop.md)（帧回调/future 口径）、[../core/engine_registry.md](../core/engine_registry.md)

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
| [./world.md](world.md) | 世界门面 | world 持有 `systemTable systems_`，公开 `register_system` / `run_systems` / `update` / `has_system` / `bind_loop` 薄门面 |
| [../core/engine_loop.md](../core/engine_loop.md) | 主循环 | `world::update` 签名对齐 `update_callback`（`void(uint64_t)`）；`bind_loop` 调 `register_update` |
| [./view.md](view.md) | 查询/视图 | 系统读组件经 `view_of`；写组件经 world 组件 API |
| [./storage.md](storage.md) | 存储 | 系统**不直接**触达桶表；存储细节对系统不可见 |

设计要点：

1. **稳定序 = 插入即排序**：`entries_` 自身恒为执行序（order 升序、同 order 按注册序）；`upper_bound` 定位插入，运行期无需每帧重排，顺序不漂移。
2. **串行执行**：本轮 `run()` 逐个按序调用系统函数，无并行 system 调度。
3. **读写声明为注释占位**：`systemInfo` 只有 `name` / `order` 两个真实成员，read/write 只是注释说明（**不是结构成员**），本轮不消费、不做冲突分组。
4. **头源分离**：本头无模板，全部实现落 `system.cpp`。

## 2. 引入方式与依赖

```cpp
#include <engine/ecs/system.h>   // 通常经 world.h 间接包含
```

头文件内部相对引入：

```text
system.h
├── ../../mylib/result.hpp → mylib::result（add / run）
├── <cstdint>              → uint64_t（frame_index）
├── <functional>           → std::function<void(world&, uint64_t)>（系统执行体）
├── <string>               → std::string（系统名）
└── <vector>               → entries_（系统表）
```

实现 TU（`src/engine/ecs/system.cpp`）另引入 `<algorithm>`（`upper_bound`）、`<utility>`（move）。

| 依赖 | 来源 | 用途 |
|---|---|---|
| `mylib::result` | 仓内 `include/mylib/result.hpp` | `add` / `run` 返回 |
| `mylib_engine` | 仓内 CMake target | 本模块编入该静态库（纯 CPU） |

## 3. 概念模型

```text
systemInfo { name, order }
    └─ 真实成员仅 name/order
       【预留】read/write 组件签名集 = 注释占位（不落成员）
                 │
systemTable      ▼
    entries_ = vector<systemEntry>  （恒为执行序）
        │  upper_bound(order) 插入 ⇒ order 升序、同 order 注册序
        │
    run(world&, frame_index)：串行 for 循环调用 fn(w, frame)
```

### 3.1 两套「预留」哲学对照

| 预留点 | 形态 | 本轮行为 |
|---|---|---|
| `systemInfo` read/write | **注释占位**（不落结构成员） | 仅供未来并行调度做冲突分组的文字说明；无字段、无访问器 |
| `view.querySpec::excluded/any_groups` | 结构位预留 | 字段存在但不被消费，见 [./view.md §3.2](view.md) |

> 不要把「systemInfo 注释里的 read/write」当成已有成员；编译期访问即失败，这是有意为之。

### 3.2 稳定序语义

- `order` 小者先执行；
- **同 order 按注册序**：先注册先执行、后注册排在后面；
- 证据（测试 ⑥）：注册序 `b(10) → a(-5) → c(3) → d(3)`，执行金标序 **`{a, c, d, b}`**。

## 4. API 参考

### 4.1 `struct systemInfo`

| 成员 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `name` | `std::string` | 空 | 系统名（world 内唯一，重名 `already_exists`） |
| `order` | `int` | `0` | 执行序（小者先；同 order 按注册序，稳定） |
| ~~read/write~~ | — | — | **仅注释预留**，无结构成员 |

### 4.2 `systemTable`

| 方法 | 返回 | 说明 |
|---|---|---|
| `add(name, fn, order)` | `mylib::result<void>` | 注册：重名 `already_exists`、空 `fn` `invalid_argument`（均在任何表变更前返回）；按稳定序插入。`entries_` 扩容分配失败沿 `bad_alloc` 传播 |
| `run(world&, frame_index)` | `mylib::result<void>` | 按序**串行**执行；空表成功空转；系统函数异常不在本层捕获 |
| `has(name)` | `bool` | 按名线性查找（谓词裸 bool） |

### 4.3 world 门面（见 [./world.md §4](world.md)）

| 方法 | 等价于 |
|---|---|
| `world::register_system(name, fn, order=0)` | `systems_.add(...)` |
| `world::run_systems(frame_index)` | `systems_.run(*this, frame_index)` |
| `world::update(frame_index)` | **= `run_systems(frame_index)`**（engineLoop 回调签名） |
| `world::has_system(name)` | `systems_.has(name)` |
| `world::bind_loop(loop)` | `loop.register_update([this](uint64_t f){ (void)update(f); })` |

## 5. 行为详解

### 5.1 注册与失败口径

| 场景 | 结果 | 表状态 |
|---|---|---|
| 正常注册 | `success` | 按稳定序插入 |
| 重名 | `already_exists` | 不变（假执行体不入表） |
| `fn == nullptr` | `invalid_argument` | 不变 |
| 任意 `int order` | 合法 | —（不校验范围） |

失败均在任何表变更之前判定并返回，不留半状态。

### 5.2 执行与异常

- `run()` 按 `entries_` 顺序逐个调用 `entry.fn(w, frame_index)`，全程**串行**；空表返回 success。
- **系统函数异常不在本层捕获**：
  - 直接调用 `run_systems` → 异常向调用方传播；
  - 经 `bind_loop` 挂 `engineLoop` → 回调在并行 task 中抛出，engineLoop 帧末收齐 future，异常计本帧失败（对齐 `engineLoop::update` 既有口径）。
- `world::bind_loop` 在回调内 `(void)update(...)` 吞掉 result，但系统异常不会被吞（不是 result，是异常）。

### 5.3 运行期注册禁令

**系统执行期间禁止 `register_system`**：`entries_` 是 `std::vector`，执行中插入会使 for 循环的迭代器失效（未定义行为）。需要动态增删系统时，应在两次 `run_systems` 之间进行。

### 5.4 线程与生命周期（硬约束）

- **外部串行**：world 的实体/组件变更同一时刻至多一个调用方；engineLoop 每个更新回调是独立并行 task，多个回调触同一 world 时必须由调用方串行。本表不加锁。
- **loop 绑定**：
  - `bind_loop` 捕获 world 的 `this` ⇒ **world 必须比 loop 长寿**（loop 仍在跑帧时销毁 world = use-after-free）；
  - **每个 world 至多 `bind_loop` 一次**：重复注册会每帧执行两遍，且两个回调为独立并行 task、会并发触达 world（违反外部串行）。

### 5.5 可观测性

- 系统本身不提供执行计数/耗时观测；测试以系统函数内自增计数与帧号记录验证调用次数与顺序（测试 ⑥⑦）。
- `has_system(name)` 与执行序无关，仅判是否存在。

## 6. 测试清单

验收测试：`tests/engine/test_ecs.cpp`（目标 `test_ecs`，**实测 8/8、真空 0/8，ctest #251**）。本模块覆盖：

| 用例 | 覆盖点与实测金标 |
|---|---|
| ⑥ `ecs.system_order_and_execute` | 空系统表 `run_systems`/`update` 成功空转；未注册 `has_system` false；乱序注册 4 系统 → 执行序**逐位等于 `{a, c, d, b}`**、帧号 42 透传、同 order 稳定；重名 `already_exists`（假执行体 `dup_ran == false`）；空 fn `invalid_argument` 且不入表；第二轮执行序不变、实体计数 4→8 |
| ⑦ `ecs.loop_bridge_frame_advance` | `bind_loop` 后 `update_count()==1`；`loop.run(3)` 完成帧 3、`frame_index()==3`、系统执行计数 **3**、回调帧号 0/1/2、每帧建 1 实体（总数 3）；stop 后 world 状态不变 |

## 7. 常见问题

**并行系统调度在哪？** 不在 r5 范围。`systemInfo` 的 read/write 冲突分组只是**注释预留**，本轮一律串行执行；未来接入时需要在 `systemInfo` 里真正加字段并另立调度轮次。

**同 order 的系统执行顺序稳定吗？** 稳定，按注册序（先注册先执行）。实现用 `upper_bound` 插入到同 order 组末尾，`entries_` 恒有序，无需每帧重排。

**系统函数里能 `register_system` 吗？** 不能。执行中修改 `entries_` 会使迭代器失效；请在两次执行之间注册。

**系统函数抛异常会怎样？** 本层不捕获：直接调用时传播给调用方；经 `bind_loop` 挂 engineLoop 时由 engineLoop 帧末收 future、计本帧失败。详见 [../core/engine_loop.md](../core/engine_loop.md)。

**`bind_loop` 能调两次吗？** 不能。每 world 至多一次；重复绑定会让同一 world 每帧被执行两遍，且两个并行回调并发触达 world，违反外部串行。

**`world` 和 `loop` 谁先销毁？** world 必须先于 loop 销毁（回调捕获 world 的 `this`）。推荐先 `loop.stop()`，再销毁 loop/world（若 loop 生命周期更长，则 world 不能先析构）。
