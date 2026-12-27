# 线程池 API 字典

> 对应头文件：`include/runtime/thread_pool.hpp`、`include/runtime/task_token.hpp`
> 实现：`src/runtime/thread_pool.cpp`
> 本页描述 2026-11-04「全大核计算位图 + 物理核优先定向投递 + 亲和性绑定」改造后的接口。
> 签名、字段、默认值一律以头文件为准；两者不一致时按源码修文档，不按文档猜行为。

## 概述

线程池从 `thread` 模块迁移到 `runtime` 模块，原 `thread::thread_pool` 通过转发头文件保持兼容。

本轮改造新增：

- 单源逻辑线程数 `runtime::device::logical_thread_count()`（Windows 为 `GetActiveProcessorCount(ALL_PROCESSOR_GROUPS)`），无参 `init()` 的默认值与「主核心上限」同源；
- 公开只读计算位图 `compute_bitmap`（`lp_order` 物理核优先序 + `lp_class` 每 LP 类别）；
- 核心线程按 `lp_order[i]` 绑定单个逻辑处理器（Windows `SetThreadGroupAffinity`）；
- 提交侧三层定向投递（物理核空闲 → SMT 兄弟空闲 → 共享溢出 FIFO），非 affinity 模式逐字保留改造前的共享队列路径；
- 每任务日志默认关闭（`DSWY_THREAD_POOL_LOG=1` 恢复，旧键 `MYLIB_THREAD_POOL_LOG` 兼容）。

## 位置与命名空间

```cpp
// 新位置
#include "runtime/thread_pool.hpp"

// 向后兼容（转发到新位置）
#include "thread/pool.hpp"
```

```cpp
namespace runtime {
    class thread_pool;
    template<typename T> class task_token;
    thread_pool& get_pool();
    bool in_pool_task();
}

// 向后兼容
namespace thread {
    using thread_pool = runtime::thread_pool;
    template<typename T> using task_token = runtime::task_token<T>;
    thread_pool& get_pool();
}
```

## 快速上手

```cpp
#include "runtime/thread_pool.hpp"

int main() {
    auto& pool = runtime::get_pool();

    pool.init();                 // 核心线程数 = 逻辑线程数；亲和性默认开启
    // pool.init(8);             // 只给核心线程数，其余取默认
    // pool.init(8, true, 0);    // 等价于默认 max 推导
    // pool.init(8, true, 0, false);  // 关闭亲和性（走改造前共享队列）

    auto token = pool.submit([](int a, int b) { return a + b; }, 10, 20);
    int result = token.get();    // 30

    pool.submit_lightweight([]() { /* 无返回值后台任务 */ });

    pool.shut_down();
    return 0;
}
```

## 单例访问

```cpp
static thread_pool& thread_pool::get_instance();
thread_pool& runtime::get_pool();   // 便捷函数，等价于 get_instance()
```

线程池不可拷贝、不可移动（拷贝/移动构造与赋值均 `= delete`），只有进程内唯一实例。

## 初始化

```cpp
void init(size_t core_threads = default_core_threads(),
          bool allow_expand = true,
          size_t max_threads = 0,
          bool enable_affinity = true);
```

| 参数 | 默认值 | 说明 |
|------|--------|------|
| `core_threads` | `default_core_threads()` | 核心线程数。**超过全机逻辑线程数时夹紧到该值并打一条 warn，不抛异常**；传 0 时按 1 处理 |
| `allow_expand` | `true` | 是否允许动态扩展临时线程（仅溢出路径/旧路径扩容判据触发） |
| `max_threads` | `0` | 最大线程数。**0 表示按「夹紧后的核心线程数」推导**：`allow_expand ? core*2 : core`；显式值不按硬件核数夹紧，只保证 `max >= core` |
| `enable_affinity` | `true` | 是否允许把核心线程绑定到计算位图的 LP。拓扑无效 / 异构机 / 任一核心线程绑定持久失败时自动退化为不绑定 |

已初始化时再次调用 `init()` 会抛 `std::runtime_error("Thread pool already initialized")`（需先 `shut_down()`）。

### 默认核心线程数：单源逻辑线程数

```cpp
DSWY_API std::uint32_t default_core_threads();
```

- 定义在 `.cpp`：默认参数在调用点求值，但依赖只落在本模块，不把 `runtime/device` 头文件带回 `thread_pool.hpp`。
- 取值 = `runtime::device::logical_thread_count()`：Windows 为 `GetActiveProcessorCount(ALL_PROCESSOR_GROUPS)`（跨处理器组求和），其它平台回退 `std::thread::hardware_concurrency()`，保证返回值 > 0。
- **不再使用 `std::thread::hardware_concurrency()` 作为无参默认**（Windows 上该值会漏掉 >64 LP 的处理器组）。

### 主核心上限与 max 推导（新口径）

```text
	core = (入参 core_threads == 0) ? 1 : 入参 core_threads
	core = min(core, logical_thread_count())        // 超限夹紧 + warn
	max  = (入参 max_threads == 0)
	         ? (allow_expand ? core*2 : core)        // 按「夹紧后」的 core 推导
	         : max(入参 max_threads, core)            // 显式值不夹紧，仅保证 >= core
```

16C32T 实测：

| 调用 | core_threads | max_threads |
|------|-------------:|------------:|
| `init()` | 32 | 64 |
| `init(48, true, 0)` | 32（夹紧 + warn） | 64（按夹紧后的 32 推导，不是 96） |
| `init(48, false, 0)` | 32 | 32 |
| `init(0, true, 0)` | 1 | 2 |
| `init(4, true, 7)` | 4 | 7 |

> 注意：旧文档「max_threads = 0 即 core_threads * 2（按入参）」的表述已作废。`init(48,true,0)` 在 32 逻辑线程机上是 32/64，不是 48/96。

### 亲和性绑定与启动屏障

- 核心线程 `i` 绑定 `bitmap().lp_order[i]`（单个 LP，不绑整个物理核）。
- 绑核在线程内部完成：核心线程启动后先绑定，单次尝试失败最多重试 3 次（立即重试 + `std::this_thread::yield()`），再把结果经启动期屏障汇报给 `init()`。
- 启动期屏障：`init()` 等待全部核心线程汇报绑定结果，最多 2s。
- **任一核心线程重试 3 次仍失败，或 2s 内汇报不全 → 整机回退**：
  - `bitmap().valid=false`，`lp_order` / `lp_class` 清空，`affinity_enabled()=false`；
  - 已绑定成功的线程在同一个一次性屏障上被要求复位为该处理器组的全核掩码（`SetThreadGroupAffinity`，掩码 = 该组全部 LP），然后才进主循环；
  - 提交与 worker 全部走改造前的共享队列单路径。
- 「整机回退」不是「全部失败才回退」（旧实现语义已作废）。

## 计算位图 compute_bitmap

```cpp
struct compute_bitmap_entry {
    std::uint16_t group;  ///< 处理器组号
    std::uint32_t lp;     ///< 组内逻辑处理器下标 [0,64)
};

struct compute_bitmap {
    bool valid = false;                    ///< 是否可用于优化（false = 走改造前路径）
    bool heterogeneous = false;            ///< 拓扑存在多种 EfficiencyClass（大小核）
    std::uint32_t logical_threads = 0;     ///< 逻辑处理器总数
    std::uint32_t physical_cores = 0;      ///< 物理核数
    std::vector<std::uint8_t> lp_class;    ///< 全局 LP 序（group*64+lp 升序）每项 1=大核/可用、0=小核
    std::vector<compute_bitmap_entry> lp_order;  ///< 物理核优先序（截断到本次核心线程数）
};
```

### 字段逐项说明

| 字段 | 类型 | 含义 |
|------|------|------|
| `valid` | `bool` | 仅当「拓扑有效 + 均质机 + 本次 init 允许亲和性 + 全部核心线程绑定成功」时为 true；任何退化条件为 false |
| `heterogeneous` | `bool` | 拓扑中存在多种 `EfficiencyClass`（大小核）。本期**只要为 true 就整机退化**，因此 `valid==true` 时该字段恒为 false |
| `logical_threads` | `uint32_t` | 全机逻辑处理器总数（跨处理器组求和；与 `logical_thread_count()` 同源） |
| `physical_cores` | `uint32_t` | 物理核数（= 拓扑 `cores.size()`） |
| `lp_class` | `vector<uint8_t>` | 按全局键（`group*64+lp`）升序，每个 LP 一个字节；`1`=大核/可用、`0`=小核。异构机整张位图退化，本期均质机全为 1 |
| `lp_order` | `vector<compute_bitmap_entry>` | 物理核优先序：核按最小 LP 升序，第 r 轮取每个核的第 r 个 LP；**截断到本次 init 的核心线程数**；核心线程 `i` 绑定 `lp_order[i]` |

退化时 `valid=false`、`logical_threads`/`physical_cores` 为 0、`lp_order`/`lp_class` 为空，`usable_core_threads()` 返回 0。

### 16C32T 的 lp_order 示例

处理器组恒 64 LP，组内 `lp` 是**组内下标**而不是全局编号；跨组全局键 = `group * 64 + lp`。

本机（AMD Ryzen 9 9955HX，16C32T，单处理器组，兄弟 LP 相邻）无参 `init()` 的 `lp_order`：

```text
0,2,4,6,8,10,12,14,16,18,20,22,24,26,28,30,   // 第 0 轮：16 个物理核各取首 LP
1,3,5,7,9,11,13,15,17,19,21,23,25,27,29,31    // 第 1 轮：同一批核的 SMT 兄弟
```

即 `lp_order[0..15]` 落在 16 个互不相同的物理核，`lp_order[i+16]` 与 `lp_order[i]` 同核。若机器编号不是兄弟相邻（如 Linux 常见 0..15 / 16..31），序列由拓扑推出而不是硬编码；判据始终是「每核取一个 LP，核按最小 LP 升序」。

`init(4)` 只保留前 4 项（0,2,4,6），即 4 个不同物理核。

## 只读查询

```cpp
bool is_initialized() const;
size_t core_threads() const;             // 夹紧后的核心线程数（不含临时线程）
size_t max_threads() const;              // 本次 init 生效的最大线程数
const compute_bitmap& bitmap() const;    // 计算位图（退化时 valid=false）
bool affinity_enabled() const;           // 本次 init 是否真正启用了绑定
std::uint32_t usable_core_threads() const;  // = bitmap().lp_order.size()；无位图时为 0
```

| 接口 | 说明 |
|------|------|
| `is_initialized()` | 内部为 `std::atomic<bool>`（init release 发布 / 提交方 acquire 读）；关闭窗口内并发读安全 |
| `core_threads()` | 本次 init 夹紧后的核心线程数；`init(48,...)` 在 32 LP 机返回 32 |
| `max_threads()` | 本次 init 生效值；0 入参时为 `allow_expand ? core*2 : core` |
| `bitmap()` | 返回引用，调用方不得持有跨 `init()`/`shut_down()` 的引用（每次 init 重建） |
| `affinity_enabled()` | true 表示核心线程按 `lp_order` 绑核并启用三层定向投递；false 表示走改造前共享队列 |
| `usable_core_threads()` | 可参与定向投递的核心线程数 |

### dispatch_stats() —— 诊断/测试用，非稳定业务 API

```cpp
struct dispatch_stats {
    std::uint64_t tier1 = 0;    // 层①命中：目标物理核 core_load==0 且有空闲 worker
    std::uint64_t tier2 = 0;    // 层②命中：目标物理核 core_load==1 且 SMT 兄弟空闲
    std::uint64_t overflow = 0; // 层①②均未命中 → 落共享溢出 FIFO 的提交数
    std::uint64_t dropped = 0;  // shut_down 回收的「未执行」任务数（槽 + 溢出队列）
};

dispatch_stats stats() const;   // 快照，每次 init 清零
```

- 用途：测试/基准核对「三层候选分别命中多少、有多少落溢出」，以及 shut_down 时未执行任务的对账。
- 非 affinity 模式下 `tier1`/`tier2`/`overflow` 恒为 0（共享队列旧路径不经过定向投递）；`dropped` 在两种模式下都可能非 0（关闭时清空 `tasks_` 的残留任务也计入 dropped）。
- **该接口及其字段仅用于诊断与测试，不承诺跨版本稳定；业务代码不应依赖其数值。**

## 任务提交

```cpp
// 完整功能：返回 task_token<T>
template<typename Func, typename... Args>
auto submit(Func&& func, Args&&... args)
    -> task_token<std::invoke_result_t<Func, Args...>>;

// 轻量级：void 任务，无 promise/future 开销
void submit_lightweight(std::function<void()> task);

// 当前线程是否正在池任务上下文中执行
bool in_pool_task();
```

- 池未初始化时（包括 `shut_down()` 返回之后）两者都打印错误并抛 `std::runtime_error("Thread pool not initialized. Call init() first.")`。
- `submit` 用 `std::promise`/`std::future` 回传结果；任务抛出异常时经 `set_exception` 转交给 `task_token::get()`，worker 不会因此退出。
- `in_pool_task()` 语义：worker 执行任务期间为 true（任务抛异常也复位）。消费方（如 GEMM 行块并行）据此在池任务内强制串行回退，避免「提交 + 同步等待」的嵌套过载。

### task_token<T>

```cpp
T get();           // 阻塞获取结果（只能调用一次）
void wait();       // 等待完成（可多次调用）
uint64_t id();     // 任务 ID
```

移动语义，不可拷贝。注意：关闭期间被丢弃的任务不会兑现 token（`get()` 不会返回），见「关闭语义」。

## 调度语义：三层定向投递

仅在 `affinity_enabled()==true` 时生效；每个参与分层的核心线程有一个深度 1 的定向任务槽。

```text
submit() / submit_lightweight()
        │
        ▼
  in-flight 守卫（dispatch_active_ 登记）
        │
        ├─ stop_ 已置位 ──────────────► 丢弃，stats().dropped++
        │
        ▼
  层①：目标物理核 core_load == 0 且该核有空闲 worker（state==0）→ 投递到该 worker 的槽
        │ 未命中
        ▼
  层②：目标物理核 core_load == 1 且该核另一 worker 空闲（SMT 兄弟）→ 投递到该 worker 的槽
        │ 未命中
        ▼
  层③：落共享溢出 FIFO（沿用 mutex_），并按「无空闲核心线程」判据尝试扩容一个临时线程
```

| 层 | 命中条件 | 统计字段 |
|----|----------|----------|
| ① | 目标物理核 `core_load == 0` 且该核有空闲 worker（槽空且未在跑） | `stats().tier1` |
| ② | 目标物理核 `core_load == 1` 且该核另一个 worker 空闲（SMT 兄弟） | `stats().tier2` |
| ③ | 两层均未命中 → 共享溢出 FIFO + 扩容判据 | `stats().overflow` |

要点：

- **tier 内 round-robin**：`dispatch_cursor_` 递推扫描起点，避免负载总压 0 号核。
- **提交不阻塞、不拒绝**：提交方只做有限次 CAS（两层各扫一圈，CAS 尝试次数 ≤ 2×核心线程数），不 sleep、不等待空闲线程、不因池满丢弃（关闭期丢弃除外）。
- **每 worker 内 FIFO**：定向槽深度 1，worker 先取自己的槽，再取溢出队列，否则在自己的条件变量上等；全局 FIFO 顺序只在 affinity 模式变为 per-worker FIFO。
- **三态单原子任务槽**：`state` 的 0=空闲 / 1=忙碌 / >1=槽内 `node*`；`0`/`1` 是哨兵（堆指针至少 2 字节对齐，`static_assert(alignof(node)>=2)`）。worker 用一次 `CAS(node→1)` 同时完成「取走任务 + 标记忙碌」，消除「已取走但尚未置忙碌」的双投递窗口。
- **core_load 计数**：投递前先 `+1` 再 CAS（CAS 失败立即回滚），任务执行完 `-1`；先回滚计数再把 `state` 置 0，保证提交端读到的负载只会偏高。
- **溢出 FIFO 消费**：worker 空闲时先查溢出队列，但不占用定向槽（`overflow_busy` 单独标记），避免与 tier2 的投递 CAS 撞车。
- **临时线程**：只消费溢出 FIFO、不绑核、不参与位图分层，空闲即自杀（与改造前一致）。

### 非 affinity 模式（退化路径）

`affinity_enabled()==false` 时，`submit`/`submit_lightweight` **逐字走改造前的共享队列路径**：单 `tasks_` 队列 + `mutex_` + `cv_`，核心/临时线程抢同一队列，`idle_core_count_` 与 `core_thread_busy_` 维护原有忙碌语义，扩容判据与改造前一致。行为等价改造前（全局 FIFO）。

## 退化条件表

| 条件 | 判定位置 | 位图 | 绑定 | 提交路径 |
|------|----------|------|------|----------|
| `enable_affinity=false` | `build_compute_bitmap()` 入口 | `valid=false`，`lp_order`/`lp_class` 空 | 不绑 | 改造前共享队列（全局 FIFO） |
| CPU 拓扑查询失败（`topo.valid==false`） | `build_compute_bitmap()` | 同上 | 不绑 | 改造前共享队列 |
| 异构机（`EfficiencyClass` 取值种类 > 1） | `build_compute_bitmap()` 读 `topo.heterogeneous` | 同上（`heterogeneous=false`，位图整体退化） | 不绑 | 改造前共享队列 |
| 任一核心线程重试 3 次仍绑定失败 | `init()` 启动期屏障 | `valid=false`，位图清空 | 已绑定线程复位为该组全核掩码 | 改造前共享队列 |
| 2s 屏障内汇报不全 | `init()` 启动期屏障（超时按回退处理） | 同上 | 同上 | 同上 |
| 测试注入 `DSWY_POOL_FORCE_TOPOLOGY=invalid\|heterogeneous` | `build_compute_bitmap()`（**仅测试用**） | 同上 | 不绑 | 改造前共享队列 |
| 测试注入 `DSWY_POOL_FORCE_BIND_FAIL=all\|first` | 绑定路径（**仅测试用**） | 整机回退 | 已绑定线程复位 | 改造前共享队列 |

退化后 `bitmap().valid==false`、`usable_core_threads()==0`、`affinity_enabled()==false`，线程池功能（初始化/提交/关闭）不受影响。

## 关闭语义

```cpp
void shut_down();
```

关闭链路（定向投递路径）：

```text
置 stop_ = true
  → 逐定向 worker 持锁 notify（唤醒等待）
  → 等 active_thread_count_ 归零
  → join
  → 等 dispatch_active_（in-flight 提交）归零
  → 扫定向槽（>1 的节点 delete 并计 dropped）+ 清 tasks_
  → 清 core/temp 线程（全部在释放槽数组之前）
  → 重置计数 / 位图
  → reset_dispatch_state() 释放槽数组
  → initialized_ = false
  → affinity_enabled_ = false
  （stop_ 保持 true 直到下一次 init）
```

对外语义：

- **定向投递路径**：`stop_` 置位后接受的提交**不再执行**，直接计入 `stats().dropped`（避免任务串到下一次 init 的线程上执行）；`stop_` 一直保持 true 到下一次 `init()`。
- **退化路径**（`enable_affinity=false` / 整机回退）：沿用改造前共享队列语义，关闭窗口内仍可能先把任务放进 `tasks_` 再由 `shut_down` 清空（该窗口未改）。
- `shut_down()` 返回后 `initialized_=false`，此后再 `submit`/`submit_lightweight`（所有路径）都抛「未初始化」异常。
- 关闭期间正在执行的定向提交由 in-flight 守卫覆盖：`shut_down()` 会等它们退出后才清空队列并释放定向投递状态。
- **关闭期间不保证已接受的任务执行**：`stats().dropped` 是「未执行任务」的计数口径，不能与提交数做严格对账（关闭期提交部分计入 dropped，部分可能已执行）。

## 日志开关与测试钩子

| 名称 | 取值 | 作用 | 稳定性 |
|------|------|------|--------|
| `DSWY_THREAD_POOL_LOG`（兼容旧键 `MYLIB_THREAD_POOL_LOG`） | `1` / `true` / `on` / `enable` / `yes`（`env_on` 真值表） | 恢复「每任务一条日志」（默认关闭）。`init()` 读取一次并缓存，worker 热路径不再查环境；初始化/启动/关闭/异常日志不受该开关影响；日志经 message 日志模块输出（落日志文件，不刷控制台） | 公开开关 |
| `DSWY_POOL_FORCE_TOPOLOGY`（兼容旧键 `MYLIB_POOL_FORCE_TOPOLOGY`） | `invalid` / `heterogeneous` | 强制走拓扑无效 / 异构机退化分支，用于覆盖退化路径 | **仅测试用**，可在任何版本移除 |
| `DSWY_POOL_FORCE_BIND_FAIL`（兼容旧键 `MYLIB_POOL_FORCE_BIND_FAIL`） | `all` / `first`（兼容旧值 `1`） | 强制全部核心线程 / 仅 1 号核心线程的每次绑定尝试失败，用于覆盖「整机回退 + 已绑定线程复位」分支 | **仅测试用**，可在任何版本移除 |

> 环境变量只在 `init()` 时读取（`DSWY_POOL_FORCE_BIND_FAIL` 在绑定路径读取）；运行中修改不会生效。
>
> 规范键与旧键统一由 `include/debug/debug_config.hpp` 声明，读取经 `dswy::debug::env_on` / `env_canonical`（`include/debug/env.hpp`）优先取 `DSWY_` 键、未设置时自动回退同名 `MYLIB_` 旧键；键名回退兼容旧脚本与 CTest 环境变量；真值判定统一按 `env_on` 真值表（旧口径 `1` / `true` 为子集）。

## 兼容层

```cpp
#include "thread/pool.hpp"   // 转发头文件

int main() {
    auto& pool = thread::get_pool();   // 等价于 runtime::get_pool()
    pool.init(4);
    auto token = pool.submit([] { return 42; });
    int result = token.get();
    pool.shut_down();
    return 0;
}
```

`thread::thread_pool` / `thread::task_token<T>` 是 `runtime` 侧的别名转发；`namespace thread` 的自引用别名已删除（C2955 根因），别名由 `thread/pool.hpp` 与 `thread/task_token.hpp` 转发提供。

## 已知限制与未验证项

| 项 | 说明 |
|----|------|
| 非 Windows 平台 | 拓扑返回 `valid=false`、亲和性不绑定、定向投递不启用（走改造前共享队列）。Linux/macOS 的拓扑与绑定代码只有 TODO，未在真实非 Windows 环境编译/运行验证 |
| >64 LP（多处理器组） | 未实测。worker 只在自己组内绑定；跨组负载不均、`lp_order` 跨组序列、整机回退时的「组内全核掩码复位」均未在多组机器验证 |
| 异构机（大小核） | 整机退化：不区分大小核、不做大核筛选，`bitmap().valid=false`；`EfficiencyClass` 语义在 Win11 24H2+ 部分平台可能返回统一值导致漏判（保守按均质机处理，行为安全但不区分大小核） |
| 2s 绑定屏障超时语义 | `init()` 侧超时按「持久失败」整机回退；worker 侧 commit 等待超时则按「保留当前绑定」继续。正常路径不触发，极端线程调度延迟下两侧结论理论上可能不一致 |
| `temp_workers_` 只增不减 | 既有缺陷：临时线程结束后线程对象仍留在 `temp_workers_` 中，长基准/长生命周期进程会累积线程句柄与内存。本期未修 |
| 已接受不保证执行 | 并发提交与关闭重叠时，`stop_` 置位后接受的提交计入 `dropped`、不保证执行（token 不会兑现）。定向路径的丢弃是显式语义，退化路径仍沿用改造前的「先入队再清空」窗口 |
| 多提交线程的物理核序列 | 「前 N_phys 个任务互异物理核」只在单提交线程下严格成立；并发提交下 `core_load` 的「先 add 后 CAS」短窗口会改变候选选择（不影响正确性） |
| 关闭后旧路径残留窗口 | 退化路径「提交通过 `initialized_` 检查后池恰已关闭」仍可能把任务留在 `tasks_`，由下一次 init 的 worker 执行——属改造前既有语义，未改 |

## 实测参考（本机 16C32T，AMD Ryzen 9 9955HX）

| 项 | 值 |
|----|----|
| 拓扑 | logical 32 / physical 16 / groups 1 / heterogeneous false / NUMA 0 |
| `lp_order` | 0,2,4,…,30,1,3,…,31 |
| 绑定 | 32 个 worker 各绑定一个不同 LP（采样恒等于绑定 LP） |
| 提交序分布 | 前 16 个任务落 16 个不同物理核，第 17~32 个为 SMT 兄弟 |
| 分层 32 任务闭环 | tier1=16 / tier2=16 / overflow=0 |
| 忙池提交 | 1e6 次提交约 85~91 ns/任务 |
| 同二进制 ABBA（10 对） | ①仅提交吞吐 +5.57%（on 更优）、①端到端 +3.33%、②提交延迟 −5.27%（on 更优）、③并行墙钟 +2.53%（on 略慢在门限内）、④前 16 任务不同物理核 16 vs 6 |

> 上表为同机同二进制配对测量结果，用于说明改造生效与量级；换机/换批次不保证复现，性能判据不以本表为准。
