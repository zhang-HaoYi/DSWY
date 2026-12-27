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

### 3.4 T2-A fence 注册表（批尾 fence 化）

| 接口 | 说明 | 失败/边界 |
|---|---|---|
| `bool register_fence(uint64_t token, fence_probe probe)` | 执行线程登记在飞 fence；probe 是 0 超时探测回调（本头不 include GL 头、不持有 GLsync，token 由调用方按 uint64 位提供） | 非执行线程 / 未启用 / 无效 token 返回 false |
| `bool wait_fence(uint64_t token, timeout_us)` | 投递方等 fence 完成；完成即唤醒、交接失效返回 false | 超时保留在册供原 token 重试；completed 哨兵直接成功 |
| `size_t poll_fences()` | 执行线程 0 超时轮询在飞 fence，完成即唤醒投递方 | 仅执行线程可调用；无在册 fence 立即返回 0 |
| `size_t fence_count() const` | 在册 fence 数（诊断 / 测试断言） | — |

注册表的 probe 回调由 `gl_command.h` 提供：内部 0 超时 `glClientWaitSync`，成功时在执行线程 `glDeleteSync`；超时/失败保留 sync 不删。交接（`release_ownership` / `unregister_owner`）会把在飞 fence 标失败并唤醒等待方，投递方不悬挂。

R1 加固：`poll_fences` 全程持 `mutex_` 调用 probe（消除原 unlock→probe 窗口的 UAF）——`unregister_fence` 与析构线程的 glDeleteSync 走同一把锁，回调返回前无法撤销注册或删同步对象；probe 对执行器无重入（只做 GL 0 超时等待/删除与自身成员更新），故持锁不自死锁。第 9 用例 `probe_holds_lock_against_unregister` 以原子标志钉住该不变量。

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
| 批尾 glFinish（仅执行线程原地，无执行线程时旧路径） | `gl_command.h submit_and_wait` | 等待前后各 pump(0) |
| 跨线程批尾 fence（投递方等待） | `gl_command.h submit_and_register_fence / wait_fence_token`、`compute_shader.h consume_batch` / 单算子拆分路径 | 执行线程发射 + 登记 fence 立即返回；投递方 `wait_fence` 等待；执行线程空闲轮询推进 |
| 延迟 fence 等待（投递方等待） | `gl_command.h wait_deferred` | 跨线程时 `wait_fence`；执行线程原地路径保留 glClientWaitSync + pump(0) |
| 跨线程投递等待 | `gl_command.h run_on_submit_executor` | 由执行线程在自己的等待点泵 |

### 4.4 发射段整体投递（错误归属）

GL 错误细节存于发射线程的线程局部状态（`gl_take_error_text`），必须与发射同线程
取走。因此 consume_batch 把「闭包执行 → 批尾提交 → 错误取走 → 池账本」整段投递；
单算子路径把「begin → 绑定/发射 → end → submit_and_wait → take_last_error → 池账本」
整段投递。调用线程阻塞等待，闭包按引用捕获且等待期间不改动这些对象。

### 4.5 不能投递的段

触碰调用线程 thread_local 绑定态 `bs()` 的段不能整体投递（投递后会在执行线程上
改到别人的绑定态）。当前处理：`ensure_descriptor_set()` 保持在调用线程执行；
着色器/管线/缓冲/纹理创建只把 `device_->create_*` 这一调用投递，结果回填本线程。

T1 补充（后端内与 rhi 侧裸调用清理，入口统一为 `include/rhi/opengl/gl_post.h`
的 `gl_post()`，语义与三件套逐位一致）：

| 段 | 处理 | 理由 |
|---|---|---|
| postprocess 六头（bloom / color_correction / effect_chain / fullscreen_quad / render_target / tone_mapping）的发射/绑定/删除段 | 整段 `gl_post` | 无 `bs()`；FBO/program/纹理/VAO 绑定自洽（结尾解绑）；保存/恢复 FBO 绑定态是 GL 上下文态非 `bs()`；参数先在本线程取好，闭包按引用捕获 |
| `gl_descriptor_set::bind/bind_uniform_buffer/bind_texture/bind_storage_buffer` | `gl_post` | `g_gl_bind_state` 是进程级全局镜像（非 `bs()`），可投递；被调用方 compute_shader 发射段已投递时原地执行，不重复投递 |
| `gl_buffer` 的 map/unmap/upload/readback/ensure_storage/release_storage | `gl_post` | 错误取走 `glGetError` 与发射同线程（闭包内），`m_mapped_data` 指针与 dst 数据回填调用线程；`g_gl_bind_state` 全局镜像可投递 |
| `gl_texture` 的构造/upload/readback/generate_mipmaps/bind/unbind 与 `gl_sampler` 的构造/bind/unbind | `gl_post` | 同上；活跃单元 `gl_current_texture_unit` 在闭包内读取才与实际被改单元一致 |
| `gl_shader` 构造/析构/反射 | `gl_post` | 编译异常回填调用线程后原样重抛；compute 路径已在 device 级 posting 内，原地执行不重复投递 |
| `gl_pipeline` 的 VAO 创建/删除/属性 | `gl_post` | init 期；`bind/bind_state` 已随 command_buffer 发射段归位，逐调用方核验后不重复投递 |
| `gl_device` 的 present / readback / download 就绪等待 / 设备信息查询 | `gl_post` | 用户裁定：present 归执行线程、download 与发射同线程；`glFinish` 前 `glMemoryBarrier` 与发射同闭包 |
| `gl_multi_gpu` 查询段 / compute pipeline 发射段 | `gl_post` | 查询段初始化期；dispatch 段并入 compute 已投递闭包，查询段回填调用线程 |
| `rhi_hook_gl.cpp` 的 capture_frame_gl | `gl_post` | 用户裁定：hook 由 assume_ownership 抢权改为 post 投递；`glGetError` 与 `glReadPixels` 同闭包取走 |

T4 补充（A2/A3/A4 UI、引擎、CV 侧收口；C8 裁定：UI 侧保持调用结构，只补 `is_owner_thread` 运行期断言与自证注释，不改调用结构）：

| 段 | 处理 | 理由 |
|---|---|---|
| `src/UI/rhi/rhi_ui_texture_impl.cpp` 的 upload/bind/unbind/set_filter/destroy/create_from_pixels | 入口断言 + 自证注释，裸 GL 保持原样 | 窗口线程即 GL owner，同线程（F1/C8） |
| `src/UI/rhi/rhi_ui_font_impl.cpp` 的 legacy 字形纹理创建/删除 | 同上 | 同上 |
| `src/UI/rhi/rhi_ui_renderer.cpp` 的初始化/帧边界/着色器编译/缓冲创建/flush_batch | 同上；错误取走 `glGetError` 留在 `end_frame` 同线程 | 同上 |
| `src/UI/rhi/rhi_ui_context.cpp::present` | 降级 glFlush 改走 submit-and-wait 语义（`gl_post` 投递 owner 并阻塞等待），关闭态/无 owner 原地 glFlush | 可见语义不变（C5）；无「无 owner 时闭包不执行」缺口 |
| `include/UI/Window/render/view_renderer.h`、`adapter/opengl_window_adapter.h` | 入口断言 + 自证注释 | 3D 段 / 帧边界均在 owner 线程，调用结构不变 |
| `src/engine/ui_canvas_bridge.cpp::capture_backbuffer` | READ FBO / glReadBuffer / glReadPixels 走 `gl_post` 三件套，像素回填调用线程 | 截图读回与发射同闭包；关闭态/无 owner 原地执行 |
| `src/engine/ui_canvas_bridge.cpp` 的 VAO 属性配置裸 glBindBuffer | 自证注释，不投递 | 初始化期由 GL owner 调用 |
| `src/CV/gpu/gpu_backend.cpp`、`src/CV/camera/stereo_camera.cpp` 的 image `glMemoryBarrier` | 并入 dispatcher 已投递的发射闭包（`uav_barrier` 掩码含 GL_SHADER_IMAGE_ACCESS_BARRIER_BIT + submit_and_wait 的 fence/glFinish），不再单独发射 | 不新增独立投递；dispatch 已全量同步，读回可见 |
| `src/CV/gpu/gpu_backend.cpp::query_gl_max_texture_size` 的 `glGetIntegerv` | 自证注释，不投递 | 初始化期能力查询，owner 线程，无错误取走需求 |

### 4.6 B4 观测读数

`DSWY_PERF_FENCE_STATS`（缺省 1）下新增三组纯观测读数（`include/rhi/types.h` / `src/rhi/fence_wait_counter.cpp`）：

| 读数 | 含义 | 关闭态 |
|---|---|---|
| `fence_poll_count` / `fence_poll_us` | 执行线程 0 超时轮询次数 / 累计耗时 | 恒 0 |
| `fence_poster_wait_us(kind)` | 投递方在 `wait_fence` 上的墙钟（按 batch_tail / other 分桶） | 恒 0 |
| `fence_wait_count` / `fence_wait_us` | 既有 wait 次数 / 墙钟（语义零改动） | 恒 0 |

`reset_fence_wait_count()` 一并清零全部读数；既有 `fence_wait_kind::count` 与 `note()` 调用次数语义不变。

## 5. 接入点清单

| 接入点 | 文件 | 投递内容 |
|---|---|---|
| 三件套虚接口（缺省原地） | `include/rhi/resources.h`、`include/rhi/device.h` | has_submit_executor / is_executor_thread / run_on_submit_executor |
| GL 后端覆写 | `include/rhi/opengl/gl_command.h`、`gl_device.h` | 转发到本设施，无执行线程时退回原地 |
| submit_and_wait / submit_deferred / wait_deferred | `include/rhi/opengl/gl_command.h` | glFinish / glFenceSync / glClientWaitSync 发行段；跨线程批尾改发射+登记 fence、投递方等待 |
| submit_and_register_fence / wait_fence_token | `include/rhi/opengl/gl_command.h`、`include/rhi/resources.h` | 发射+登记 fence（不等待）/ 投递方等完成；缺省后端退化为 submit_and_wait |
| 执行权登记与交接 | `include/rhi/opengl/gl_context.h` | initialize / make_current_on_thread / done_current / shutdown |
| 批尾 consume_batch | `include/rhi/compute_shader.h` | 整段发射（含错误取走与池账本） |
| 单算子发射段 | `include/rhi/compute_shader.h` | begin → 发射 → 提交 → 错误取走 → 池账本 |
| begin_batch 的 cmd_buffer->begin | `include/rhi/compute_shader.h` | GL 错误队列排空 |
| create_shader / create_compute_pipeline / create_buffer / create_texture | `include/rhi/compute_shader.h` | 仅 device 调用本体，结果回填调用线程 |
| 单函数投递工具 | `include/rhi/opengl/gl_post.h` | gl_post / gl_post_value：无 device 指针的后端内裸调用点统一入口；关闭态/执行线程/无执行线程三态与三件套逐位一致 |
| postprocess 六头发射段 | `include/rhi/postprocess/*.h` | bloom / color_correction / effect_chain / fullscreen_quad / render_target / tone_mapping 的绑定/发射/删除整段 gl_post |
| buffer/texture/sampler 资源操作 | `include/rhi/opengl/gl_resources.h` | map/unmap/upload/readback/构造/析构 gl_post；错误取走闭包内、指针回填调用线程 |
| shader / pipeline / descriptor_set | `include/rhi/opengl/gl_shader.h`、`gl_pipeline.h`、`gl_descriptor_set.h` | 构造/编译/反射/VAO/绑定 gl_post；command_buffer / compute 已投递段不重复投递 |
| present / readback / download | `include/rhi/opengl/gl_device.h` | present 归执行线程；readback 与 download 就绪等待投递；设备信息查询回填 |
| compute_pipeline_enhanced / 适配器查询 | `include/rhi/opengl/gl_multi_gpu.h` | 查询段初始化期投递，dispatch 段投递，结果回填 |
| present 前整帧回读 hook | `src/rhi/hook/rhi_hook_gl.cpp` | 由 assume_ownership 抢权改 post 投递；glGetError 与发射同线程 |
| UI present 提交 | `src/UI/rhi/rhi_ui_context.cpp` | 降级 glFlush 走 submit-and-wait 语义（gl_post 投递 owner + 阻塞），保持可见语义 |
| UI 纹理/字形/渲染器/窗口适配器 | `src/UI/rhi/*.cpp`、`include/UI/Window/render/view_renderer.h`、`adapter/opengl_window_adapter.h` | F1 同线程：入口 is_owner_thread 断言 + 自证注释，调用结构不变 |
| 引擎画布截图读回 | `src/engine/ui_canvas_bridge.cpp` | gl_post 三件套读回，像素与尺寸回填调用线程 |
| CV 图像写→读屏障 | `src/CV/gpu/gpu_backend.cpp`、`src/CV/camera/stereo_camera.cpp` | 并入 dispatcher 已投递发射闭包，不新增独立投递 |
| 探测回调持锁 | `include/rhi/opengl/gl_submit_executor.h` | poll_fences 持 mutex_ 调用 probe，消除 UAF 窗口 |

## 6. 开关与回退

| 环境变量 | 缺省 | 作用 |
|---|---|---|
| `DSWY_RHI_GL_SUBMIT_EXECUTOR` | `1`（开） | 值首字符为 `0` 即关闭（其余值如 `1`/`off` 视为开）：所有 post 原地执行，行为回到旧路径（旧路径本就无跨线程安全保障，关闭态不新增也不修复该问题） |

读取口径：规范键 `DSWY_RHI_GL_SUBMIT_EXECUTOR` 优先（含同名 `MYLIB_RHI_GL_SUBMIT_EXECUTOR` 回退），
仅规范键未设置时回退历史旧键 `RHI_GL_SUBMIT_EXECUTOR`；判定保持基线首字符语义（`v[0] == '0'` 关闭）。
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
| `stress_concurrent_posters_serialized` | 压力：4 线程 x 250 次投递，串行不变量 + 计数守恒 + 限时完成 |
| `stress_ownership_churn_no_hang` | 压力：15 轮交接，每轮限时完成、纪元单调 |
| `stress_fence_pending_does_not_block_queue` | B5 压力：3 生产者持续投递 + 在飞 fence 未完成时执行线程仍能执行后续批次；含交接失效在飞 fence 不悬挂断言 |
| `probe_holds_lock_against_unregister` | 第 9 用例（R1）：探测回调执行期间析构线程的 unregister_fence 被同一把锁挡住，回调返回后才撤销——闭环 unlock→probe 的 UAF 窗口 |

口径：需真实 GL 上下文（GLFW 隐藏窗口夹具），无上下文或开关关闭时用例真空跑 PASS，
main 末尾打印自描述汇总行（`[提交执行器] 真空跑 N/9`，N=0 才是真跑）。B5 用例另打印
B4 读数（`fence_poll_count` / `fence_poll_us` / `fence_poster_wait_us`）。

## 8. 易错点

- 投递方阻塞时只有执行线程能推进队列：执行线程新增阻塞等待点时必须同步接入 pump，
  否则表现为「其它线程的 submit_and_wait 永久挂起」。
- 触碰 thread_local 绑定态 bs() 的段不得整体投递（见 §4.5），否则会在执行线程上
  改到别人的绑定态。
- 错误取走必须与发射同线程：把 take_last_error 留在投递方会读到空串，GL 错误静默丢失。
- 关闭态（DSWY_RHI_GL_SUBMIT_EXECUTOR 首字符为 0，或旧键 RHI_GL_SUBMIT_EXECUTOR 同口径）不提供跨线程安全：多线程发射仍依赖调用方自己的
  线程亲和纪律。
- 交接（make_current_on_thread）要求旧持有线程已释放上下文；本设施只串行化归属改写，
  不会替旧持有线程解绑。- 死锁窗口：投递方在持有 frame_slot 互斥（frame_slot::m）期间投递并阻塞等待，若执行
  线程此时也要取同一槽的互斥（例如它自己在 end_batch_submit），执行线程会卡在锁上而
  永远不去泵，形成互相等待。规避口径：跨线程投递的两个线程必须使用不同帧槽
  （acquire_frame_slot / set_current_slot），或执行线程侧不持槽锁进入等待点。
