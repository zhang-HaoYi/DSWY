# engine_loop 开发手册

> 模块文件：`include/engine/core/engine_loop.h`（声明）+ `src/engine/engine_loop.cpp`（实现，编入静态库 target `mylib_engine`，r4 起新增）
> 职责：引擎主循环脚手架（游戏引擎基建 r4）——每帧更新任务统一进 runtime 线程池、资源加载与缓冲统一走 runtime 内存池「engine」令牌记账、可选接通 r2 上下文宿主。
> 交叉链接：[../README.md](../README.md)（engine 分支总览）、宿主 [context_host.md](context_host.md)（r2）、注册表 [engine_registry.md](engine_registry.md)（r4）、runtime 侧 `runtime/thread_pool.hpp` / `runtime/task_token.hpp` / `runtime/memory/memory_token.hpp`、验收测试 `tests/engine/test_engine_runtime.cpp`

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
| `runtime/thread_pool.hpp` | 进程级线程池单例 | 更新回调与加载任务的执行载体；本模块**只使用、不关池** |
| `runtime/task_token.hpp` | 任务令牌（future 语义） | `update` 帧末收齐、`load_async`/`load_asset_async` 结果交还调用方 |
| `runtime/runtime.hpp` / `runtime/memory/memory_token.hpp` | 令牌表 + 内存池 | `start()` 创建「engine」令牌（预算记账），`load_asset_async`/`engine_allocate` 真实分配 |
| `engine/core/context_host.h`（r2） | 上下文宿主 | `config.activate_host` 可选激活；**认领归属**（P1）：只回收本循环激活的宿主 |
| `engine/core/engine_registry.h`（r4） | 注册表接线 | 同轮交付的另一面：注册表管「按名创建子系统」，本模块管「主循环跑起来」 |

设计要点：

1. **帧模型 = 快照 → 并行 submit → 帧末收齐**。`register_update` 可多个；每帧把全部回调各提交一个任务，帧末逐 `task_token` 收齐——单回调异常**不中断**其余收割，成功才推进帧号。
2. **生命周期三不原则（如实边界）**：不 `shut_down` 全局单例线程池（只清自家状态）；不擅自调 `Runtime::init`（非幂等，重入会清整个令牌表）；不代收割调用方持有的加载令牌（future 一次性）。
3. **宿主认领归属（P1）**：`start(activate_host)` 激活前先判 `contextHost::is_active()`——他方已激活则不认领，`stop()` 不动他方宿主；仅本循环把宿主从「未激活」拉起才认领、对称回收。
4. **【重要】start/stop 外部串行口径**：二者自身无并发保护（`host_activated_by_us_` 为普通 bool、判定与置位是 check-then-act），并发责任在调用方（同 `contextHost::activate` 口径）；可并发的只有查询（`is_running`/`frame_index`）与受 `update_mutex_` 保护的更新注册表。
5. **API 口径对齐 engine 既有约定**：操作类返回 `mylib::result`，谓词/查询返回裸值；类名 camelCase（`engineLoop`），函数与变量 snake_case。

## 2. 引入方式与依赖

```cpp
#include <engine/core/engine_loop.h>
```

头文件内部相对引入：

```text
engine_loop.h
├── ../../mylib/result.hpp → mylib::result（start/stop/update/register_update/load_* 返回）
├── runtime/memory/memory_token.hpp → runtime::memory::MemoryToken（token()/engine_allocate）
├── runtime/task_token.hpp → runtime::task_token<T>（load_async / load_asset_async 返回）
├── runtime/thread_pool.hpp → 线程池完整定义（load_async 模板内 submit 需要）
└── <atomic> / <mutex> / <vector> / <functional> … → 运行态、注册表与回调
```

实现 TU（`src/engine/engine_loop.cpp`）才引入：`engine/core/context_host.h`（宿主激活/判归属）、`runtime/runtime.hpp`（`Runtime::token` / `Runtime::create_token`）。

| 依赖 | 来源 | 用途 |
|---|---|---|
| `mylib::result` | 仓内 `include/mylib/result.hpp` | 操作类接口统一返回 |
| `mylib_runtime`（线程池/令牌/注册表） | 仓内 CMake target | `src/engine/CMakeLists.txt` r4 起 `DEPENDS` +`runtime` |
| `mylib_rhi`（+ 已构建后端） | 仓内 CMake target | `activate_host` 触达 `contextHost`（r2 既有依赖面） |
| `mylib_message` | 仓内 CMake target | 日志（r2 既有依赖） |

链接目标：编入 **`mylib_engine`**：

```cmake
target_link_libraries(demo PRIVATE mylib_engine)   # 连带 runtime / rhi / message / 已构建后端
```

编译标准 C++20（仓库 `MYLIB_CXX_STANDARD`）。

## 3. 概念模型

### 3.1 生命周期与进程级资源共享

```text
engineLoop::start(config)
  ① activate_host？ ─ 是 → contextHost::is_active()?
  │                     ├ 否 → activate() 成功 ⇒ host_activated_by_us_ = true（认领）
  │                     └ 是 → 跳过激活、不认领（他方宿主 stop 不动）
  │            （任一步失败 = 整体未启动；池 init 抛出时回滚已拉起的宿主激活）
  ② thread_pool 未 initialized？ → init(core, allow_expand, max_threads)
  │            （已 initialized = 进程他方先拉起 ⇒ 直接复用，绝不重复 init）
  ③ Runtime 令牌表已有「engine」？ → 复用（不覆盖既有预算）
  │            └ 无 → Runtime::create_token("engine", memory_budget)
  ④ running_ = true

engineLoop::stop()
  running_ = false；host_activated_by_us_ 为真才 deactivate（对称回收）
  ✗ 不 shut_down 线程池单例　✗ 不复位 frame_index　✗ 不代收割加载令牌
```

线程池与令牌是**进程级共享资源**：多处 `engineLoop`、或他方代码直接使用同一池/令牌表；本模块只按「复用优先、不越权收尾」的口径接入。

### 3.2 帧执行时序

```text
update() =
  ① 未 start → not_initialized
  ② 锁内快照 updates_（提交/收割期间允许他方 register_update/clear_updates）
  ③ 池不可用 → not_initialized
  ④ 逐回调 pool.submit([cb, frame]) → task_token<void>（提交中途失败：已入队的收齐再返回）
  ⑤ 帧末逐 token get()：单回调异常不中断收割，记首个异常
  ⑥ 有异常 → internal_error 失败（本帧 frame_index 不推进）
     全成功 → ++frame_index_
run(n) = 依次 update()，首个失败帧即返回（值为已完成帧数）
```

### 3.3 资源加载与内存令牌

| 路径 | 分配点 | 结果交还 | 归还责任 |
|---|---|---|---|
| `load_async(fn)` | 不分配（纯任务） | `task_token<invoke_result_t<Fn>>` | 调用方 `get()` 取值 |
| `load_asset_async(size, loader)` | **调用线程先行**（预算不足即时失败、不入池） | `task_token<engineAssetBuffer{data,size}>` | 调用方读毕 `engine_deallocate(ptr, size)`；loader 抛异常时**当场归还**再转失败 |
| `engine_allocate/deallocate` | 「engine」令牌 `MemoryToken`（预算内、活跃分配跟踪、线程安全） | 裸指针 | 调用方，size 必须与分配一致 |

`token()` **实时解析不缓存**：`Runtime::token("engine")` 未命中（表名不匹配）返回 nullptr——Runtime 收尾清表后安全退化，优于缓存裸指针悬空；表写入只发生在 `start()`（串行阶段），运行期仅并发只读。

### 3.4 engineLoopConfig（默认值即默认启动）

| 字段 | 类型 | 默认 | 语义 |
|---|---|---|---|
| `core_threads` | `size_t` | 0 | 池核心线程数；0 = 硬件并发数（**仅池未初始化时生效**；实现内归一，避免 init 把显式 0 降级为 1 线程） |
| `allow_expand` | `bool` | true | 是否允许临时线程扩展（同上） |
| `max_threads` | `size_t` | 0 | 池最大线程数；0 = 自动（同上） |
| `memory_budget` | `size_t` | 64 MiB | 引擎令牌预算；**进程已有「engine」令牌时不重建、不覆盖** |
| `activate_host` | `bool` | false | start 时激活 r2 上下文宿主（默认关，不强制） |

## 4. API 参考

### 4.1 类型与常量

| 名称 | 说明 |
|---|---|
| `kEngineTokenName`（`"engine"`） | 引擎内存令牌名（Runtime 令牌表键） |
| `update_callback` = `std::function<void(uint64_t frame_index)>` | 每帧回调（入参 = 当前帧序号；异常由帧收齐阶段传播为帧失败） |
| `engineAssetBuffer{ void* data; size_t size; }` | 资源缓冲产物（data 经引擎令牌分配，读毕归还） |
| `engineLoopConfig` | 见 §3.4 |

### 4.2 生命周期

| 方法 | 返回 | 语义 |
|---|---|---|
| `start(config = {})` | `mylib::result<void>` | **幂等**：重复 start 为成功空操作、不改配置。成功 = 线程池就绪 + 引擎令牌就位（+ 可选宿主已激活）；失败见 message（典型：池 init 抛出 / 宿主被环境变量回滚）。**须外部串行调用** |
| `stop()` | `mylib::result<void>` | **幂等**：只清本循环状态（running 置假 + 对称回收本循环激活的宿主）；不关池、不复位帧号、不代收割。**须外部串行调用** |
| `is_running()` | `bool` | 运行态（atomic，可跨线程查询） |
| 析构 `~engineLoop()` | — | 兜底 `stop()`（对称回收本循环激活的宿主） |

### 4.3 帧循环

| 方法 | 返回 | 语义 |
|---|---|---|
| `register_update(cb)` | `mylib::result<void>` | 注册每帧回调（可多次；空回调 `invalid_argument`）；**stop 后保留注册表，restart 沿用** |
| `clear_updates()` | `void` | 清空回调表 |
| `update_count()` | `size_t` | 已注册回调数量 |
| `update()` | `mylib::result<void>` | 跑一帧：见 §3.2。失败 = 未 start / 池不可用 / 回调异常 |
| `run(frame_count)` | `mylib::result<uint64_t>` | 连跑 n 帧；成功值为完成帧数，失败为首个失败帧原因 |
| `frame_index()` | `uint64_t` | 已完成帧数（单调递增，stop 不复位；atomic 可跨线程查询） |

### 4.4 资源加载

| 方法 | 返回 | 语义 |
|---|---|---|
| `load_async(fn)`（模板） | `mylib::result<task_token<invoke_result_t<Fn>>>` | 任意加载器进线程池。失败 = 未 start / 池不可用（`not_initialized`）/ submit 抛出（转 `internal_error`，**不抛给调用方**） |
| `load_asset_async(size, loader = {})` | `mylib::result<task_token<engineAssetBuffer>>` | 见 §3.3。失败 = 未 start（`not_initialized`）/ size 0（`invalid_argument`）/ 令牌缺失 / 预算不足（`unavailable`）/ 池不可用（**已分配缓冲当场归还**） |

### 4.5 引擎内存分配（令牌记账）

| 方法 | 返回 | 语义 |
|---|---|---|
| `engine_allocate(size, alignment = alignof(max_align_t))` | `void*` | 委托「engine」令牌 allocate；失败（未 start / 预算不足 / size 0）返回 **nullptr** |
| `engine_deallocate(ptr, size)` | `void` | size 必须与分配时一致（MemoryToken 按 size 归还预算）；令牌缺失（Runtime 已收尾）为安全 no-op |
| `token()` | `runtime::memory::MemoryToken*` | 解析「engine」令牌（**非拥有**；未 start 返回 nullptr）。指针在 `Runtime::shutdown/Runtime::init` 后失效——**宿主程序须保证 engineLoop stop 先于 Runtime 收尾** |

## 5. 行为详解

### 5.1 start 的复用与回滚

| 场景 | 行为 |
|---|---|
| 池已由进程他方 `init` | 直接复用：**不重复 init**、既有线程配置（core_threads 等）不被改写（恶意配置 8 线程也无效） |
| 池未初始化 | 按 config 拉起；`core_threads==0` 归一为 `hardware_concurrency()` |
| 令牌已存在 | 复用，**不覆盖既有预算**（config.memory_budget 只在首建生效） |
| 宿主激活失败（如 `MYLIB_RHI_CONTEXT_HOST=0` 回滚） | 整体 start 失败，**不留半开状态**（不置 running、不认领） |
| 池 init 抛出 | 回滚本步之前已拉起的宿主激活，保持「未启动」语义一致 |
| 重复 start | 成功空操作，不改配置 |

### 5.2 宿主认领归属（P1）

```text
start(activate_host=true):
  contextHost::is_active()?
    ├ false → activate() ⇒ 成功才 host_activated_by_us_ = true（认领在案）
    └ true  → 跳过激活、不认领（activate 幂等成功也不归本循环所有）
stop():
  host_activated_by_us_ 为真才 deactivate（对称回收）
  他方激活的宿主一律不动
```

测试正反路径钉死：正常路径 start→激活→stop→回落未激活；「他方」先激活时 start 后仍 active、stop 后**仍 active**（不被误去激活），他方再自行 deactivate 收尾。

### 5.3 【重要】start/stop 外部串行口径

`start`/`stop` 自身**无并发保护**：`host_activated_by_us_` 为普通 bool、`running_` 的判读与置位是 check-then-act——`start∥stop` / `start∥start` / `stop∥stop` 并发属数据竞争，并发责任在调用方（同 `contextHost::activate` 口径，保持轻量不加锁）。可并发的只有 `is_running()`/`frame_index()` 查询与持 `update_mutex_` 的注册表操作；帧执行的线程安全由 runtime 线程池承担。

### 5.4 与 runtime 全局单例的边界（如实记录）

- **不 shut_down 线程池**：池为进程级共享、无引用计数保护，代关会波及他方在途任务；即使池由本循环拉起也不关（进程退出时 `thread_pool` 析构自动收尾）。
- **不调 `Runtime::init`**：该入口非幂等（重入会 `clear` 整个令牌表、摧毁他方令牌），且 runtime 未提供 `is_initialized` 查询，无法安全判重；引擎令牌只经 `Runtime::create_token` 单独创建（不依赖 init 状态）。进程级 Runtime 生命周期归宿主程序管理。
- **令牌表写入只在 start（串行阶段）**；运行期 `token()` 只做并发只读查找（实时解析不缓存）。

### 5.5 边界行为

| 场景 | 行为 |
|---|---|
| 未 start 调 `update()` / `load_async` / `load_asset_async` | 失败 `not_initialized`（不抛） |
| `register_update(nullptr)` | 失败 `invalid_argument` |
| `load_asset_async(0, …)` | 失败 `invalid_argument`（不入池、不分配） |
| 提交中途 submit 抛出 | 已入队任务先收齐（不留孤儿 token）再返回失败 |
| 单个更新回调抛异常 | 不中断其余回调收割；首个异常计为本帧失败，**帧号不推进** |
| loader 抛异常（load_asset_async） | 缓冲当场归还 + 异常经 `task_token::get()` 传播（不留悬空活跃分配） |
| `stop()` 后再 `update()` | 失败 `not_initialized`（帧号保持，restart 后继续累计） |
| 令牌被 Runtime 收尾清掉后 `engine_deallocate` | 安全 no-op（MemoryToken 析构已兜底释放） |

## 6. 测试清单

验收测试：`tests/engine/test_engine_runtime.cpp`（r4 新增目标 `test_engine_runtime`，9 用例 + 真空 0/9，本模块承其中 5 例）：

| 用例 | 覆盖点 |
|---|---|
| `engine_loop.parallel_update_tasks_complete` | N=8 回调一帧收齐：计数全完成 + **真实并行 ≥2 个不同工作线程** + 帧号推进；`load_async` 5 个值任务逐个取回（0+1+4+9+16=30）；`run(3)` 累计、stop 后 `update()` 失败 |
| `engine_loop.load_async_result_retrieved` | 异步任务完成且结果取回；未 start 的循环拒绝加载（`not_initialized`，不抛） |
| `engine_loop.memory_token_alloc_write_readback` | 令牌名/预算断言；分配 256B → 0x5A 写入 → 读回一致 + `allocated()` 记账闭环；**超预算（budget+1）拒绝**；`load_asset_async` 真实路径（工作线程填充 → 读回校验 → 归还，allocated 回到基线） |
| `engine_loop.pool_lifecycle_start_states` | 态 A 池已 init（恶意 8 线程配置）⇒ 不重复 init、core_threads 不变、stop 不关池；态 B shut_down 后 start 以 **5 线程**拉起（≠ 态 A 旧值，消除巧合）+ 拉起后走帧正常 |
| `engine_loop.host_claim_exclusive_ownership` | **【P1】宿主认领归属正反路径**：正常 start(activate_host) 认领→stop 对称去激活；「他方」先激活 ⇒ start 不认领→stop 后宿主仍 active（不动他方），他方再自行 deactivate 收尾（环境回滚时记真空跑） |

口径：环境不可用（宿主被 `MYLIB_RHI_CONTEXT_HOST` 强制回滚 / 无 SDL2）⇒ 用例提前清理返回记「真空跑」，`main` 末尾打印自描述汇总行（N>0 ⇒ 对应 PASSED 不计覆盖）；纯 CPU 路径（注册表/线程池/内存令牌）真跑不真空。exe 输出 `build/tests/<配置>/engine/`，`add_test` WORKING_DIRECTORY=build。

验收结果：ctest `tests/engine` **5/5 全过**（coordinate 12 + spike 5 + host 9 + bridge 3 + **engine_runtime 9**），含 r1–r3 回归；质量门 PASS-with-fixes（**1×P1 = 宿主认领归属** + 5×P2）→ 修复轮 6 项全闭环。

## 7. 常见问题

**`stop()` 之后线程池还在吗？** 在。stop 只清本循环状态，不 `shut_down` 池单例——池为进程级共享，代关会波及他方在途任务；进程退出时由 `thread_pool` 析构自动收尾。

**为什么 `start` 不能并发调用？** `host_activated_by_us_`/`running_` 的判定与置位是 check-then-act，本模块不加锁保持轻量（同 `contextHost::activate` 口径），串行责任在调用方；可并发的只有查询与注册表操作。

**宿主已被别的模块激活，我再 `start(activate_host=true)` 会怎样？** start 检测到 `contextHost::is_active()` 后跳过激活且**不认领**，stop 不会替你去激活他方宿主（P1 认领归属，正反路径均有测试）。

**`load_asset_async` 的缓冲谁归还？** 调用方读毕 `engine_deallocate(buf.data, buf.size)`；loader 抛异常时实现已当场归还，不会漏。预算在**调用线程**先行扣减，失败即时可见（`unavailable`）。

**`token()` 返回的裸指针能存着吗？** 尽量不存：它在 `Runtime::shutdown/Runtime::init` 后失效。宿主程序须保证 engineLoop `stop()` 先于 Runtime 收尾；实现每次实时解析（未命中返回 nullptr）正是为了 Runtime 清表后安全退化。

**为什么不直接调 `Runtime::init()`？** `Runtime::init` 非幂等——重入会 `clear` 整个令牌表摧毁他方令牌，且 runtime 没有 `is_initialized` 可判重。引擎令牌经 `Runtime::create_token` 单独创建即可用，进程级 Runtime 生命周期归宿主程序管理。

**帧号什么时候推进？** 只在本帧全部回调成功后 `++frame_index_`；任一回调异常 ⇒ `update()` 返回失败且帧号不推进（成功才推进口径）。
