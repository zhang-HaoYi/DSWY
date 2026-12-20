# gl_submit_executor 手册

> 模块文件：`include/rhi/opengl/gl_submit_executor.h`（header-only，进程级单例）
> 职责：GL 唯一执行线程（提交执行器）——把「谁执行 GL」收敛为一条纪律，其它线程经
> post 投递命令发射，不再各自抢占上下文。
> 交叉链接：[gl_context](gl_context.md)（执行权登记/交接）、[gl_command](gl_command.md)
> （发射段投递与 fence 发行段）、[compute_shader](../compute_shader.md)（批尾与单算子投递）、
> [../resources.md](../resources.md) 与 [../device.md](../device.md)（三件套虚接口）、
> 验收测试 `tests/rhi/test_gl_submit_executor.cpp`。

## 目录

1. [背景与定位](#1-背景与定位)
2. [概念模型](#2-概念模型)
3. [API 参考](#3-api-参考)
4. [行为详解](#4-行为详解)
5. [接入点清单](#5-接入点清单)
6. [开关与回退](#6-开关与回退)
7. [测试清单](#7-测试清单)
8. [易错点](#8-易错点)

## 1. 背景与定位

| 相邻模块 | 分工 | 与本模块的关系 |
|---|---|---|
| `gl_context.h` | 上下文创建与线程亲和 | initialize 登记执行线程；make_current_on_thread / done_current 经本设施串行交接；shutdown 撤销执行权 |
| `gl_command.h` / `gl_device.h` | 后端发射与资源创建 | 覆写三件套虚接口，跨线程调用经本设施投递 |
| `rhi/resources.h` / `rhi/device.h` | 后端无关接口 | 提供缺省三件套（无执行线程概念、原地执行），DX12/VK/WebUI 零改动 |
| `rhi/compute_shader.h` | 计算调度器 | 单算子发射段、批尾 consume、begin_batch、着色器/管线/缓冲创建按三件套投递 |

动机（与既有实测一致）：`tests/engine/test_context_spike.cpp` GL-③ 证明 GL 上下文
同一时刻只能绑定一个线程，他线程抢占失败。多线程各自 make_current_on_thread 抢占
带来切换开销与「当前谁持有上下文」的复杂状态，也让绑定状态镜像
（`gl_bind_state.h`）与线程局部错误归属（`gl_take_error_text`）必须在多个发射线程
之间保持一致。本设施把这些状态收敛到唯一执行线程上。

## 2. 概念模型

| 概念 | 含义 |
|---|---|
| 执行线程（owner） | 当前绑定 GL 上下文、因而唯一可以发射 GL 的线程；由 context initialize 登记 |
| 投递（post） | 把任务体交给执行线程执行；执行线程上调用则原地执行 |
| 泵（pump） | 执行线程排空队列；执行线程的阻塞等待点靠它推进别人排队的投递 |
| 执行权交接 | make_current_on_thread / done_current 触发的归属变更，等在执行任务结束后才改写 |
| 纪元（owner_epoch） | 每次登记或交接递增，用于断言交接确实发生 |

## 3. API 参考

### 3.1 单例与开关

| 接口 | 说明 |
|---|---|
| `static gl_submit_executor& instance()` | 进程级单例（故意不销毁：线程退出期可能仍有投递方在等待） |
| `bool enabled() const` | 开关状态（进程启动读一次，见 §6） |

### 3.2 执行权登记 / 交接

| 接口 | 说明 | 失败/边界 |
|---|---|---|
| `void register_owner()` | 当前线程登记为执行线程（上下文 initialize 成功后调用） | 关闭态 no-op |
| `void assume_ownership()` | 当前线程接管执行权（make_current_on_thread 后调用）；等正在执行的任务结束 | 关闭态 no-op |
| `void release_ownership()` | 当前线程交还执行权（done_current 路径）；非执行线程调用 no-op | 排队任务保持排队 |
| `void unregister_owner()` | 撤销执行权（上下文 shutdown）；在队任务按失败回传 | 投递方不永久悬挂 |
| `bool has_owner() const` / `bool is_owner_thread() const` | 是否有执行线程 / 当前线程是否即执行线程 | — |
| `uint64_t owner_epoch() const` | 执行权纪元（测试断言用） | — |

### 3.3 投递与泵

| 接口 | 说明 | 返回 |
|---|---|---|
| `bool post(std::function<void()> task, bool wait = true)` | 投递任务；执行线程上调用原地执行 | true=执行完成或已入队；false=无执行线程登记、任务失败、执行权已撤销 |
| `size_t pump(size_t max_tasks = 0)` | 执行线程排空队列（0=全部） | 本次执行任务数；非执行线程返回 0 |
| `bool pump_until(done, timeout_ms = 0)` | 反复泵 + 检查谓词；执行线程边等边泵，非执行线程只等 | 谓词是否满足 |
| `size_t pending_count() const` / `uint64_t executed_count() const` | 诊断计数（累计执行数含原地执行） | — |

## 4. 行为详解

### 4.1 三条执行路径

| 调用场景 | 实际行为 |
|---|---|
| 执行线程上 post | 原地执行（可重入：任务体内再投递不自锁），与旧路径逐位一致、零额外跳转 |
| 其它线程 post（有执行线程） | 入队并阻塞等待；由执行线程泵到该任务时执行，结果回传投递方 |
| 任意线程 post（无执行线程） | 拒绝并打 WAR 日志，返回 false——不隐式在无上下文的线程上执行 |

### 4.2 交接串行化

`assume_ownership` / `release_ownership` / `unregister_owner` 都会先等
「正在执行的任务」结束（idle 等待）再改写归属，防止任务执行到一半上下文被换绑。
交接期间排队任务保持排队，由下一位执行线程登记后泵执行。

### 4.3 执行线程的等待点必须泵

投递方阻塞时只有执行线程能推进队列。因此执行线程的阻塞等待点必须调用 pump 或
pump_until，否则其它线程的投递会饿死。当前已接入的等待点：

| 等待点 | 位置 | 做法 |
|---|---|---|
| 批尾 glFinish（执行线程原地等待） | `gl_command.h submit_and_wait` | 等待前后各 pump(0) |
| 延迟 fence 等待（执行线程原地等待） | `gl_command.h wait_deferred` | 等待前 pump(0) |
| 跨线程投递等待 | `gl_command.h submit_and_wait / submit_deferred / wait_deferred` | 由执行线程在自己的等待点泵 |

### 4.4 发射段整体投递（错误归属）

GL 错误细节存于发射线程的线程局部状态（`gl_take_error_text`），必须与发射同线程
取走。因此 consume_batch 把「闭包执行 → 批尾提交 → 错误取走 → 池账本」整段投递；
单算子路径把「begin → 绑定/发射 → end → submit_and_wait → take_last_error → 池账本」
整段投递。调用线程阻塞等待，闭包按引用捕获且等待期间不改动这些对象。

### 4.5 不能投递的段

触碰调用线程 thread_local 绑定态 `bs()` 的段不能整体投递（投递后会在执行线程上
改到别人的绑定态）。当前处理：`ensure_descriptor_set()` 保持在调用线程执行；
着色器/管线/缓冲/纹理创建只把 `device_->create_*` 这一调用投递，结果回填本线程。

## 5. 接入点清单

| 接入点 | 文件 | 投递内容 |
|---|---|---|
| 三件套虚接口（缺省原地） | `include/rhi/resources.h`、`include/rhi/device.h` | has_submit_executor / is_executor_thread / run_on_submit_executor |
| GL 后端覆写 | `include/rhi/opengl/gl_command.h`、`gl_device.h` | 转发到本设施，无执行线程时退回原地 |
| submit_and_wait / submit_deferred / wait_deferred | `include/rhi/opengl/gl_command.h` | glFinish / glFenceSync / glClientWaitSync 发行段 |
| 执行权登记与交接 | `include/rhi/opengl/gl_context.h` | initialize / make_current_on_thread / done_current / shutdown |
| 批尾 consume_batch | `include/rhi/compute_shader.h` | 整段发射（含错误取走与池账本） |
| 单算子发射段 | `include/rhi/compute_shader.h` | begin → 发射 → 提交 → 错误取走 → 池账本 |
| begin_batch 的 cmd_buffer->begin | `include/rhi/compute_shader.h` | GL 错误队列排空 |
| create_shader / create_compute_pipeline / create_buffer / create_texture | `include/rhi/compute_shader.h` | 仅 device 调用本体，结果回填调用线程 |

## 6. 开关与回退

| 环境变量 | 缺省 | 作用 |
|---|---|---|
| `RHI_GL_SUBMIT_EXECUTOR` | `1`（开） | `0` = 关闭：所有 post 原地执行，行为回到旧路径（旧路径本就无跨线程安全保障，关闭态不新增也不修复该问题） |

进程启动时读一次，运行中改环境变量无效；全集登记见
[../debug/README.md](../debug/README.md) 统一映射表。

## 7. 测试清单

| 用例（`tests/rhi/test_gl_submit_executor.cpp`） | 覆盖 |
|---|---|
| `owner_post_runs_inline` | 执行线程原地执行 + 计数口径 |
| `worker_post_runs_on_owner_thread` | 跨线程投递在执行线程执行（任务体内真跑 glFinish） |
| `cross_thread_device_create_buffer` | 设备级创建跨线程投递，产物可映射写入 |
| `ownership_transfer_is_serialized` | 交接纪元递增、归属随线程改变、可交还收回 |
| `post_rejected_without_owner` | 无执行线程时拒绝投递 |

口径：需真实 GL 上下文（GLFW 隐藏窗口夹具），无上下文或开关关闭时用例真空跑 PASS，
main 末尾打印自描述汇总行（`[提交执行器] 真空跑 N/5`，N=0 才是真跑）。

## 8. 易错点

- 投递方阻塞时只有执行线程能推进队列：执行线程新增阻塞等待点时必须同步接入 pump，
  否则表现为「其它线程的 submit_and_wait 永久挂起」。
- 触碰 thread_local 绑定态 bs() 的段不得整体投递（见 §4.5），否则会在执行线程上
  改到别人的绑定态。
- 错误取走必须与发射同线程：把 take_last_error 留在投递方会读到空串，GL 错误静默丢失。
- 关闭态（RHI_GL_SUBMIT_EXECUTOR=0）不提供跨线程安全：多线程发射仍依赖调用方自己的
  线程亲和纪律。
- 交接（make_current_on_thread）要求旧持有线程已释放上下文；本设施只串行化归属改写，
  不会替旧持有线程解绑。- 死锁窗口：投递方在持有 frame_slot 互斥（frame_slot::m）期间投递并阻塞等待，若执行
  线程此时也要取同一槽的互斥（例如它自己在 end_batch_submit），执行线程会卡在锁上而
  永远不去泵，形成互相等待。规避口径：跨线程投递的两个线程必须使用不同帧槽
  （acquire_frame_slot / set_current_slot），或执行线程侧不持槽锁进入等待点。
