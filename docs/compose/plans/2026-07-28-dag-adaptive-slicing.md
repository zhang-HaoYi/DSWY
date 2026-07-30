# DAG 动态切片优化 Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use compose:subagent (recommended) or compose:execute to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 让 DAG 调度器在小批次/大批次尾部时动态减少切片数，平衡并行性能与调度开销

**Architecture:** 静态 batch 感知约束（bitmap_manager）+ 实时负载微调（dag_scheduler 节点级采样），纯逻辑封装不动物理线程池

**Tech Stack:** C++20, std::atomic, std::shared_ptr

## Global Constraints

- 位图管理器是线程池的逻辑封装，不修改物理线程池
- 所有状态变更通过 std::atomic 保护，无锁设计
- 采样频率控制：每 8 次提交检查一次，避免过度检查开销
- 向后兼容：默认参数保持旧接口不变

---

## Task 1: bitmap_manager 接口扩展

**Covers:** [S1] batch 感知切片

**Files:**
- Modify: `include/AI/network/core/bitmap_manager.h:49`
- Modify: `src/ai_network/core/bitmap_manager.cpp:41-58`

**Interfaces:**
- Consumes: 无
- Produces: `decide_subtask_count(int out_channels, int batch_size = 1, int spatial_size = 1)`

- [ ] **Step 1: 修改 bitmap_manager.h 头文件**

```cpp
// bitmap_manager.h:49 - 修改函数签名
/**
 * 根据当前负载建议切片数（供 dag_scheduler/conv_layer 使用）
 * 当 intra 堆积过多时减少切片，避免池队列过深
 * @param out_channels  输出通道数
 * @param batch_size    批次大小（默认1，向下兼容）
 * @param spatial_size  每个样本的空间尺寸 H*W（默认1，向下兼容）
 */
int decide_subtask_count(int out_channels, int batch_size = 1, int spatial_size = 1) const;
```

- [ ] **Step 2: 修改 bitmap_manager.cpp 实现**

```cpp
// bitmap_manager.cpp:41-58 - 重写 decide_subtask_count
int bitmap_manager::decide_subtask_count(int out_channels, int batch_size, int spatial_size) const {
    // 1. 基础切片：按核心线程数
    int base_slices = std::max(1, static_cast<int>((out_channels + core_threads_ - 1) / core_threads_));

    // 2. 工作量约束：每个线程至少处理 min_work_per_slice 个元素
    //    低于阈值则减少切片，避免调度开销 > 计算收益
    int total_elements = batch_size * out_channels * spatial_size;
    int min_work_per_slice = static_cast<int>(core_threads_) * 512;  // 每线程最少512个float
    int max_slices = std::max(1, total_elements / min_work_per_slice);

    // 3. 取两者较小值
    int slices = std::min(base_slices, max_slices);

    // 4. 原有intra堆积调整（保留）
    size_t intra_pending = pending_intra_tasks_.load(std::memory_order_relaxed);
    if (intra_pending > core_threads_ * 4) {
        slices = std::max(1, slices / 2);
    } else if (intra_pending > core_threads_ * 2) {
        slices = std::max(1, slices * 3 / 4);
    }

    return slices;
}
```

- [ ] **Step 3: 编译验证**

```bash
cd build && cmake --build . --target mylib 2>&1 | Select-String "error"
```

- [ ] **Step 4: Commit**

```bash
git add include/AI/network/core/bitmap_manager.h src/ai_network/core/bitmap_manager.cpp
git commit -m "feat(bitmap): decide_subtask_count 添加 batch_size 和 spatial_size 参数"
```

---

## Task 2: dag_scheduler 节点状态扩展

**Covers:** [S2-C] 实时负载微调

**Files:**
- Modify: `include/AI/network/core/dag_scheduler.h:117-132`

**Interfaces:**
- Consumes: 无
- Produces: `node_state::submit_count`, `node_state::effective_subtasks`

- [ ] **Step 1: 修改 node_state 结构体**

```cpp
// dag_scheduler.h:117-132 - 在 node_state 中新增字段
struct node_state {
    std::atomic<int> prereq_count{0};           // 剩余未完成的前置节点数
    std::vector<int> dependents;                 // 依赖本节点的节点索引列表
    std::function<void(int)> prepare_fn;         // 准备函数(inter-op中同步执行)
    std::function<void(int,int)> subtask_fn;     // 子任务函数(intra-op中执行)
    int num_subtasks = 0;                        // 子任务总数
    int weight = 0;                              // 节点权重（FLOPs 加权）
    std::atomic<int> pending_subtasks{0};        // CAS提交守卫（0=未提交, -1=已提交）

    // 新增：动态微调状态
    std::atomic<int> submit_count{0};            // 提交计数（采样用）
    std::atomic<int> effective_subtasks{0};      // 生效的子任务数（0=未计算）

    node_state() = default;
    // 禁止拷贝/移动(因atomic成员)
    node_state(const node_state&) = delete;
    node_state& operator=(const node_state&) = delete;
    node_state(node_state&&) = delete;
    node_state& operator=(node_state&&) = delete;
};
```

- [ ] **Step 2: 编译验证**

```bash
cd build && cmake --build . --target mylib 2>&1 | Select-String "error"
```

- [ ] **Step 3: Commit**

```bash
git add include/AI/network/core/dag_scheduler.h
git commit -m "feat(dag): node_state 添加 submit_count 和 effective_subtasks 原子字段"
```

---

## Task 3: dag_scheduler 动态微调逻辑

**Covers:** [S2-C] 实时负载微调

**Files:**
- Modify: `src/ai_network/core/dag_scheduler.cpp:176-277`

**Interfaces:**
- Consumes: `bitmap_manager::pending_intra_tasks()`, `bitmap_manager::core_threads()`
- Produces: `submit_node` 使用 `effective_subtasks` 代替 `num_subtasks`

- [ ] **Step 1: 修改 submit_node 函数**

```cpp
// dag_scheduler.cpp:176-277 - 在 submit_node 中添加动态微调
void dag_scheduler::submit_node(std::shared_ptr<shared_state> state,
                                int node_index) {
    assert(state && "shared_state is null");
    assert(node_index >= 0 &&
           node_index < static_cast<int>(state->nodes.size()));

    auto& node = state->nodes[static_cast<size_t>(node_index)];

    print(MES::_log, "<dag_scheduler> [DIAG] submit_node 入口 node={} subtasks={} pending_subtasks={}",
          node_index, node->num_subtasks, node->pending_subtasks.load());

    // CAS: 0 → -1，确保单次提交
    int expected = 0;
    if (!node->pending_subtasks.compare_exchange_strong(
            expected, -1, std::memory_order_acq_rel)) {
        print(MES::_log, "<dag_scheduler> [DIAG] submit_node CAS失败 node={} expected=0 actual={}", node_index, expected);
        return;
    }

    print(MES::_log, "<dag_scheduler> [DIAG] submit_node CAS成功 node={}", node_index);

    // ===== 新增：动态微调逻辑 =====
    int effective_subtasks = node->num_subtasks;
    if (state->bitmap_ && node->num_subtasks > 1) {
        // 静态采样：使用节点自己的原子计数器
        int count = node->submit_count.fetch_add(1, std::memory_order_relaxed);

        // 每 8 次提交检查一次（count & 7 == 0）
        if ((count & 7) == 0) {
            size_t pending = state->bitmap_->pending_intra_tasks();
            size_t core = state->bitmap_->core_threads();

            int new_effective;
            if (pending > core * 3) {
                new_effective = std::max(1, node->num_subtasks / 2);
            } else if (pending > core * 2) {
                new_effective = std::max(1, node->num_subtasks * 3 / 4);
            } else {
                new_effective = node->num_subtasks;
            }

            // 原子写，其他线程读到的要么是旧值要么是新值
            node->effective_subtasks.store(new_effective, std::memory_order_release);
        }

        // 读取当前生效值（可能被更新）
        int cached = node->effective_subtasks.load(std::memory_order_acquire);
        if (cached > 0) {
            effective_subtasks = cached;
        }
    } else {
        node->effective_subtasks.store(node->num_subtasks, std::memory_order_release);
    }
    // ===== 动态微调逻辑结束 =====

    if (effective_subtasks > 0) {
        auto& pool = thread::get_pool();
        // inter-op：prepare_fn + 分发 subtask
        pool.submit([state, node_index, effective_subtasks]() {
            auto& n = state->nodes[static_cast<size_t>(node_index)];

            print(MES::_log, "<dag_scheduler> [DIAG] inter-op lambda 开始 node={}", node_index);

            // prepare（im2col 等同步操作）
            if (n->prepare_fn) {
                print(MES::_log, "<dag_scheduler> [DIAG] prepare_fn 执行 node={}", node_index);
                n->prepare_fn(node_index);
                print(MES::_log, "<dag_scheduler> [DIAG] prepare_fn 完成 node={}", node_index);
            }

            // 分发 subtask 到线程池（本线程立即返回）
            int total = effective_subtasks;
            print(MES::_log, "<dag_scheduler> [DIAG] inter-op 开始分发 subtask node={} total={}", node_index, total);
            auto counter = std::make_shared<std::atomic<int>>(total);
            for (int s = 0; s < total; ++s) {
                if (state->bitmap_) {
                    state->bitmap_->on_task_submitted(task_tag::INTRA_OP);
                }
                print(MES::_log, "<dag_scheduler> [DIAG] 提交 subtask node={}/{}", node_index, s);
                thread::get_pool().submit_lightweight([state, node_index, s, total, counter]() {
                    print(MES::_log, "<dag_scheduler> [DIAG] subtask lambda 开始 node={}/{}", node_index, s);
                    auto& n = state->nodes[static_cast<size_t>(node_index)];
                    try {
                        if (n->subtask_fn) {
                            print(MES::_log, "<dag_scheduler> [DIAG] subtask_fn 执行 node={}/{}", node_index, s);
                            n->subtask_fn(s, total);
                            print(MES::_log, "<dag_scheduler> [DIAG] subtask_fn 完成 node={}/{}", node_index, s);
                        }
                    } catch (const std::exception& e) {
                        print(MES::_err, "<dag_scheduler> 节点 {} 的 subtask[{}] 异常: {}", node_index, s, e.what());
                    } catch (...) {
                        print(MES::_err, "<dag_scheduler> 节点 {} 的 subtask[{}] 异常(未知类型)", node_index, s);
                    }
                    int remaining = counter->fetch_sub(1, std::memory_order_acq_rel);
                    print(MES::_log, "<dag_scheduler> [DIAG] subtask 完成 node={}/{} remaining={}", node_index, s, remaining);
                    if (remaining == 1) {
                        print(MES::_log, "<dag_scheduler> [DIAG] 最后一个subtask, 触发 on_node_complete node={}", node_index);
                        on_node_complete(state, node_index);
                    }
                    if (state->bitmap_) {
                        state->bitmap_->on_task_completed(task_tag::INTRA_OP);
                    }
                    print(MES::_log, "<dag_scheduler> [DIAG] subtask lambda 退出 node={}/{}", node_index, s);
                });
            }
            print(MES::_log, "<dag_scheduler> [DIAG] inter-op 分发完毕 node={}", node_index);
        });
    } else {
        // 零子任务：prepare_fn 后直接完成
        auto& pool = thread::get_pool();
        pool.submit([state, node_index]() {
            auto& n = state->nodes[static_cast<size_t>(node_index)];
            print(MES::_log, "<dag_scheduler> [DIAG] 零子任务 lambda 开始 node={}", node_index);
            if (n->prepare_fn) {
                try {
                    n->prepare_fn(node_index);
                } catch (const std::exception& e) {
                    print(MES::_err, "<dag_scheduler> 节点 {} 的 prepare_fn 异常: {}", node_index, e.what());
                    on_node_complete(state, node_index);
                    throw;
                } catch (...) {
                    print(MES::_err, "<dag_scheduler> 节点 {} 的 prepare_fn 异常(未知类型)", node_index);
                    on_node_complete(state, node_index);
                    throw;
                }
            }
            print(MES::_log, "<dag_scheduler> [DIAG] 零子任务完成, 触发 on_node_complete node={}", node_index);
            on_node_complete(state, node_index);
        });
    }
}
```

- [ ] **Step 2: 编译验证**

```bash
cd build && cmake --build . --target mylib 2>&1 | Select-String "error"
```

- [ ] **Step 3: Commit**

```bash
git add src/ai_network/core/dag_scheduler.cpp
git commit -m "feat(dag): submit_node 添加动态微调逻辑（采样+负载感知）"
```

---

## Task 4: yolov8_network 调用方适配

**Covers:** [S3] 接口一致性

**Files:**
- Modify: `include/AI/network/Compatible/yolov8/yolov8_network.h:736-738`

**Interfaces:**
- Consumes: `decide_subtask_count(out_channels, batch_size, spatial_size)`
- Produces: `num_subtasks` 传递给 `dag_scheduler_.set_node_fn`

- [ ] **Step 1: 修改 register_dag_forward_conv**

```cpp
// yolov8_network.h:736-738 - 修改切片数计算
// 使用位图管理器的负载感知切片决策（通道级切片）
auto& sched = AI::network::core::ai_scheduler::get_instance();
int spatial = conv->output_height * conv->output_width;
int num_subtasks = sched.bitmap().decide_subtask_count(conv->out_channels, batch_size, spatial);
```

- [ ] **Step 2: 编译验证**

```bash
cd build && cmake --build . --target mylib 2>&1 | Select-String "error"
```

- [ ] **Step 3: Commit**

```bash
git add include/AI/network/Compatible/yolov8/yolov8_network.h
git commit -m "feat(yolov8): register_dag_forward_conv 传入 batch_size 和 spatial_size"
```

---

## Task 5: 集成测试验证

**Covers:** 功能验证

**Files:**
- Modify: `tests/test_yolov8.cpp` (可选：添加小批次测试用例)

**Interfaces:**
- Consumes: 完整的 DAG 动态切片功能
- Produces: 测试通过

- [ ] **Step 1: 运行现有测试**

```bash
cd build && cmake --build . --target test_yolov8 && ./tests/Release/test_yolov8.exe
```

- [ ] **Step 2: 验证小批次场景（可选）**

在 test_yolov8.cpp 中添加 batch_size=1 的测试用例，验证动态切片生效。

- [ ] **Step 3: Commit**

```bash
git add tests/test_yolov8.cpp
git commit -m "test(yolov8): 验证小批次动态切片功能"
```
