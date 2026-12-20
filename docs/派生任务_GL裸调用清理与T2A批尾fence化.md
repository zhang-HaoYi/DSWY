# 派生任务：全库 OpenGL 裸调用清理 与 T2-A 批尾 fence 化

- 状态：待启动
- 产出日期：2026-12-20
- 来源：rhi/GL 唯一执行线程（gl_submit_executor）落地轮的挂账派生
- 相关提交：基线回退点 630021e5（rhi 全量快照）、5c24e9c8（rhi 旧文档删除）
- 相关手册：docs/开发手册/rhi/opengl/gl_submit_executor.md、gl_command.md、docs/开发手册/rhi/compute_shader.md
- 用户裁定原话：「产出派生任务，全库opengl裸调用清理与t2-a」；「一个测试不够，加一个压力测试」；「损坏时预期的，旁路了。」；「计划文档建议写在docs下，不进compose」

## 任务总表

| ID | 任务 | 优先级 | 依赖 | 状态 |
|---|---|---|---|---|
| A | 全库 OpenGL 裸调用清理 | 高 | 无 | 待启动 |
| B | T2-A 批尾 fence 化（投递方等待 + 执行线程轮询） | 高 | 无（与 A 可并行） | 待启动 |
| C | AI 推理 worker 迁移为纯投递（派生自 A1） | 中 | A 的 A1 批 | 待启动 |

---

## 任务 A：全库 OpenGL 裸调用清理

### A.0 目标

把所有直接发射 GL 的调用点收进「GL 唯一执行线程」纪律：跨线程调用一律经
device / command_buffer 三件套 run_on_submit_executor 投递，或由调用方证明自己
就在执行线程上。清理完成后，进程内除执行线程外没有任何线程能触达 GL。

### A.1 现状清单（grep 口径：gl 紧跟大写字母再跟左括号，2026-12-20 计数）

| 区域 | 文件 | 裸调用数 | 分批 |
|---|---|---|---|
| src/ui_rhi | rhi_ui_renderer.cpp 等 4 文件 | 227 | A2 |
| include/rhi/postprocess | bloom / color_correction / effect_chain / fullscreen_quad / render_target / tone_mapping | 128 | A1 |
| include/UI | opengl_window_adapter.h / view_renderer.h / rhi_ui_context.h | 51 | A2 |
| src/CV | gpu_backend.cpp / stereo_camera.cpp | 13 | A3 |
| src/engine | ui_canvas_bridge.cpp | 5 | A3 |
| src/rhi | hook/rhi_hook_gl.cpp | 3 | A1 |
| 已接入 | gl_command.h / gl_device.h / gl_context.h / compute_shader.h | — | 完成 |

### A.2 分批与步骤

- [ ] A1 后端内与 rhi 侧：postprocess 六个头、rhi_hook_gl、gl_resources 的 map/unmap/upload、gl_shader 编译、gl_pipeline、gl_descriptor_set、gl_device 的 present/readback、gl_multi_gpu
  - 步骤 1：逐文件判定调用点所在线程，以及是否持有 thread_local 绑定态 bs()
  - 步骤 2：持有绑定态的段只投递其中触达 GL 的子调用（不得整段投递，见手册 §4.5）
  - 步骤 3：present / readback 归执行线程（用户裁定：「提交线程吧」）
  - 步骤 4：每文件完成后跑 A.4 回归
- [ ] A2 UI 渲染侧：src/ui_rhi、include/UI 窗口适配与视图渲染
  - 与引擎渲染线程化耦合：渲染循环若仍跑在主线程且主线程即执行线程，则是零改动的「证明 + 注释」；否则改投递
  - 步骤：先做线程归属审计表，再决定逐点投递还是整段归位
- [ ] A3 引擎与 CV 侧：src/engine/ui_canvas_bridge、src/CV/gpu、stereo_camera
  - 步骤：同 A1；CV 的 GPU 调用点多为上传/读回，优先走三件套
- [ ] A4 收口：裸调用扫描复扫归零 + 手册接入点清单更新 + CHANGELOG 记账

### A.3 硬约束

- 不得把触碰 thread_local 绑定态 bs() 的段整体投递（会在执行线程改到别人的绑定态）
- 错误取走 take_last_error 必须与发射同线程
- 每批交付前 GL 回归必须全绿（既有失败除外，见 A.5）
- 关闭态 RHI_GL_SUBMIT_EXECUTOR=0 下行为须与旧路径逐位一致

### A.4 每批验收命令

    cmake --build build --config Release --target test_rhi
    ctest --test-dir build -C Release -R "(rhi|gl_|ui_rhi|hook|deferred)"
    裸调用扫描：grep -rnE "\bgl[A-Z][A-Za-z0-9_]*\s*\(" --include=*.h --include=*.cpp <范围>
    逐条说明为何不需投递（在执行线程 / 仅初始化期 / 无上下文期）

### A.5 既有失败基线（不背账，回归判据）

- test_gl_layer_consistency 4 条：activation_backward relu6 / silu、fused_dual_output_batch_tiling、sppf_backward_no_download
- test_gl_command_batch 1 条：batch_release_reacquire
- test_rhi_dx12 2 条：vector_add / grayscale_conversion（用户裁定：预存着色器转换，不追）

---

## 任务 B：T2-A 批尾 fence 化

### B.0 目标

把批尾同步从「执行线程上 glFinish（队列被 GPU 节拍化）」改为「执行线程只发射 +
登记 fence，投递方等完成信号，执行线程空闲时 0 超时轮询 fence」。投递方可见语义
不变（submit_and_wait 返回时该批 GPU 工作已完成），队列不再被 GPU 阻塞。

### B.1 现状

| 位置 | 现行为 |
|---|---|
| gl_command.h submit_and_wait | glFinish（跨线程时投递到执行线程后 glFinish，执行线程被阻塞） |
| gl_command.h submit_deferred / wait_deferred | 已有 glFenceSync / glClientWaitSync 发行段（跨线程已投递），但 wait 仍是执行线程阻塞式 |
| compute_shader.h consume_batch | 批尾走 submit_and_wait 或 submit_deferred（T2-A 分支已具备） |

### B.2 步骤

- [ ] B1 在 gl_submit_executor.h 增 fence 注册表：执行线程登记 GLsync，提供 poll_fences()（0 超时轮询 + 完成即唤醒投递方）与 wait_fence(token, timeout)
- [ ] B2 gl_command_buffer::submit_and_wait 改为：投递「发射 + glFenceSync」→ 调用方等 fence；执行线程在无任务可泵时以 0 超时轮询在飞 fence（有等待者才轮询，无等待者阻塞 cv）
- [ ] B3 wait_deferred 同口径收口：调用方等 fence，不在执行线程上 glClientWaitSync 长阻塞
- [ ] B4 观测：用既有 MYLIB_PERF_FENCE_STATS 分桶（batch_tail / other）对比前后「执行线程阻塞时长」与「投递方等待时长」
- [ ] B5 压测：多生产者并发投递下断言 GPU 忙时执行线程仍能执行后续批次（新增用例进 tests/rhi/test_gl_submit_executor.cpp 或 test_rhi_deferred_submit）

### B.3 验收

- test_rhi_deferred_submit_gl / _dx12 全绿（sync 与 deferred 结果逐位一致的既有断言）
- test_gl_submit_executor 7 用例全绿
- 新增 B5 压测全绿；fence 轮询粒度导致的额外延迟有读数（B4）

### B.4 开放问题

- 轮询粒度（建议 0.2–1ms 自适应）对小批次延迟的影响需实测
- 若轮询延迟不可接受，备选为 share group 第二 context 挂看守线程做事件驱动等待
  （代价：多一个上下文与线程，需确认 sync 对象跨上下文等待行为）

---

## 任务 C：AI 推理 worker 迁移为纯投递（派生自 A1）

- [ ] C1 前置：A1 完成（后端内裸调用清零），worker 不再需要 make_current_on_thread
- [ ] C2 async_inference_engine 去掉 worker 切绑（gl_make_current_on_worker 默认改否），主线程等待点接入 gl_submit_executor::pump_until（否则跨线程投递会饿死）
- [ ] C3 死锁口径落实：worker 与执行线程使用不同帧槽（acquire_frame_slot / set_current_slot），或执行线程侧不持槽锁进入等待点
- [ ] C4 验收：推理路径在 RHI_GL_SUBMIT_EXECUTOR=1 下结果与 =0 逐位一致；主线程与 worker 全程无 make_current_on_thread 调用（grep 断言）

---

## 验收基线与风险登记

- 仓库既有损坏对象：git fsck 报 broken tree 19fae63d1ae2249ca0da4b02d32316baccc5dda8 导致提交后 auto-gc repack 失败——用户裁定「损坏时预期的，旁路了」，不处理、不阻塞本表任务。
- 全程判据：GL 回归 8 项 + 新执行器 7 用例（含 2 压测）全绿；ctest rhi 相关 34 项失败数不高于 A.5 基线（3 条既有）。
