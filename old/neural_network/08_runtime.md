# 运行时调度

## 概述

运行时调度模块负责网络的 DAG 构建和执行调度，支持 CPU 并发和 GPU 串行执行。

## 架构

```
┌─────────────────────────────────────────────────────────────┐
│                    运行时调度                                │
├─────────────────────────────────────────────────────────────┤
│  ┌─────────────────┐                                        │
│  │ RuntimeScheduler│  运行时调度器                          │
│  └────────┬────────┘                                        │
│           │                                                 │
│           ▼                                                 │
│  ┌─────────────────┐    ┌─────────────────┐                │
│  │ DAGNode         │    │ BitmapManager   │                │
│  │ (DAG 节点)       │    │ (位图管理器)     │                │
│  └─────────────────┘    └─────────────────┘                │
└─────────────────────────────────────────────────────────────┘
```

## 执行模式

```cpp
enum class ExecutionMode {
    CPU_DAG,    // CPU模式：DAG位图并发
    GPU_SERIAL, // GPU模式：串行执行
    AUTO        // 自动选择
};
```

| 模式 | 说明 | 适用场景 |
|------|------|----------|
| `CPU_DAG` | CPU 并发执行，支持 inter-op 和 intra-op 两层并行 | 通用场景 |
| `GPU_SERIAL` | GPU 串行执行，内部 DAG CPU 回退 | GPU 加速场景 |
| `AUTO` | 根据设备能力自动选择 | 通用场景 |

## 运行时调度器 (RuntimeScheduler)

### 接口定义

```cpp
namespace AI::neural_network::runtime {

class RuntimeScheduler {
public:
    RuntimeScheduler();
    ~RuntimeScheduler();
    
    // 禁止拷贝和移动
    RuntimeScheduler(const RuntimeScheduler&) = delete;
    RuntimeScheduler& operator=(const RuntimeScheduler&) = delete;
    
    // 初始化调度器
    void init(ExecutionMode mode, size_t core_threads = 0);
    
    // 构建 DAG
    void build_dag(const Network& network);
    
    // 执行前向传播
    void forward(Network& network, const Tensor& input);
    
    // 执行反向传播
    void backward(Network& network, const Tensor& grad);
    
    // 等待所有任务完成
    void wait();
    
    // 检查是否已初始化
    bool is_initialized() const;
    
    // 获取执行模式
    ExecutionMode mode() const;
    
    // 获取核心线程数
    size_t core_threads() const;
    
    // 获取 DAG 节点数量
    size_t node_count() const;
    
    // 添加 DAG 节点
    int add_node(std::shared_ptr<DAGNode> node);
    
    // 获取 DAG 节点
    std::shared_ptr<DAGNode> node(int index) const;
};

} // namespace AI::neural_network::runtime
```

### 使用示例

```cpp
// 创建调度器
RuntimeScheduler scheduler;

// 初始化
scheduler.init(ExecutionMode::CPU_DAG, 4);

// 构建 DAG
scheduler.build_dag(network);

// 执行前向传播
scheduler.forward(network, input);

// 等待完成
scheduler.wait();
```

## DAG 节点 (DAGNode)

### 接口定义

```cpp
class DAGNode {
public:
    DAGNode();
    ~DAGNode();
    
    // 设置准备函数（inter-op）
    void set_prepare_fn(std::function<void(int)> fn);
    
    // 设置子任务函数（intra-op）
    void set_subtask_fn(std::function<void(int, int)> fn);
    
    // 设置子任务数量
    void set_num_subtasks(int num);
    
    // 设置权重（计算量加权调度）
    void set_weight(int weight);
    
    // 添加依赖节点
    void add_dependency(int node_index);
    
    // 获取子任务数量
    int num_subtasks() const;
    
    // 获取权重
    int weight() const;
    
    // 获取依赖节点
    const std::vector<int>& dependencies() const;
};

} // namespace AI::neural_network::runtime
```

### 使用示例

```cpp
// 创建节点
auto node = std::make_unique<DAGNode>();

// 设置准备函数
node->set_prepare_fn([](int node_index) {
    // 准备阶段（如 im2col）
});

// 设置子任务函数
node->set_subtask_fn([](int slice_id, int total_slices) {
    // 子任务执行（如 GEMM）
});

// 设置子任务数量
node->set_num_subtasks(4);

// 设置权重
node->set_weight(10);

// 添加依赖
node->add_dependency(0);  // 依赖节点 0

// 添加到调度器
int index = scheduler.add_node(std::move(node));
```

## DAG 执行流程

```
┌─────────────────────────────────────────────────────────────┐
│                    DAG 执行流程                              │
├─────────────────────────────────────────────────────────────┤
│                                                             │
│  1. 构建 DAG                                                │
│     ┌─────────────────────────────────────────────────┐    │
│     │  网络结构 → DAG 节点 → 依赖关系                   │    │
│     └─────────────────────────────────────────────────┘    │
│                          │                                  │
│                          ▼                                  │
│  2. 拓扑排序                                                │
│     ┌─────────────────────────────────────────────────┐    │
│     │  计算节点优先级，确定执行顺序                       │    │
│     └─────────────────────────────────────────────────┘    │
│                          │                                  │
│                          ▼                                  │
│  3. 并发执行                                                │
│     ┌─────────────────────────────────────────────────┐    │
│     │  Inter-op: 节点间并行                            │    │
│     │  Intra-op: 节点内并行（如通道切片）                │    │
│     └─────────────────────────────────────────────────┘    │
│                          │                                  │
│                          ▼                                  │
│  4. 动态负载均衡                                            │
│     ┌─────────────────────────────────────────────────┐    │
│     │  位图管理器监控 pending 任务数                      │    │
│     │  动态调整 effective_subtasks                       │    │
│     └─────────────────────────────────────────────────┘    │
│                          │                                  │
│                          ▼                                  │
│  5. 完成通知                                                │
│     ┌─────────────────────────────────────────────────┐    │
│     │  最后一个子任务触发 on_node_complete              │    │
│     │  通知依赖节点，触发后续执行                        │    │
│     └─────────────────────────────────────────────────┘    │
│                                                             │
└─────────────────────────────────────────────────────────────┘
```

## 位图管理器 (BitmapManager)

位图管理器负责监控任务负载，实现动态负载均衡。

### 功能

- 监控 inter-op 和 intra-op 任务的 pending 数量
- 动态调整每个节点的 effective_subtasks
- 提供去中心化的负载均衡

### 负载均衡策略

```cpp
// 削减用均值（稳），恢复用瞬时值（快）
if (avg_pending > core * 3) {
    new_effective = max(1, num_subtasks / 2);
} else if (avg_pending > core * 2) {
    new_effective = max(1, num_subtasks * 3 / 4);
} else {
    new_effective = (pending <= core) ? num_subtasks : effective_subtasks;
}
```

## 线程池集成

运行时调度器基于 `thread::pool` 实现任务调度。

```cpp
// 初始化线程池
auto& pool = thread::get_pool();
if (!pool.is_initialized()) {
    pool.init();
}

// 提交任务
pool.submit([node, slice_id, total_slices]() {
    node->subtask_fn(slice_id, total_slices);
});
```

## GPU 模式

### 执行流程

```
┌─────────────────────────────────────────────────────────────┐
│                    GPU 模式执行流程                          │
├─────────────────────────────────────────────────────────────┤
│                                                             │
│  1. 标记 GPU 节点                                            │
│     ┌─────────────────────────────────────────────────┐    │
│     │  GPU 算子标记为 GPU 执行                          │    │
│     └─────────────────────────────────────────────────┘    │
│                          │                                  │
│                          ▼                                  │
│  2. DAG 调度                                                │
│     ┌─────────────────────────────────────────────────┐    │
│     │  检测到 GPU 节点时，回退到 CPU 执行               │    │
│     └─────────────────────────────────────────────────┘    │
│                          │                                  │
│                          ▼                                  │
│  3. 串行执行                                                │
│     ┌─────────────────────────────────────────────────┐    │
│     │  GPU 算子内部串行执行                             │    │
│     │  与其他 CPU 算子可并行                            │    │
│     └─────────────────────────────────────────────────┘    │
│                                                             │
└─────────────────────────────────────────────────────────────┘
```

## 性能优化

### 1. 通道级并行

对于卷积算子，按输出通道切片并行执行：

```cpp
// 按通道切片
int ch_per_thread = (out_channels + num_threads - 1) / num_threads;

for (int t = 0; t < num_threads; ++t) {
    int ch_start = t * ch_per_thread;
    int ch_end = min(ch_start + ch_per_thread, out_channels);
    
    // 每个线程处理不同的通道范围
    scheduler.submit_intra([&, ch_start, ch_end]() {
        // GEMM 计算
    });
}
```

### 2. 缓存分块

对于大矩阵乘法，使用缓存分块减少内存访问：

```cpp
// 分块大小
constexpr size_t K_BLOCK_TARGET = 128 * 1024;  // 128K floats

// 沿 K 维度分块
for (int k0 = 0; k0 < col_rows; k0 += k_block_size) {
    int k1 = min(k0 + k_block_size, col_rows);
    
    // 分块计算
    gemm(...);
    
    // 累加到输出
    for (int i = 0; i < out_channels * col_cols; ++i) {
        output_ptr[i] += gemm_accum[i];
    }
}
```

## 最佳实践

1. **初始化**：在使用调度器前调用 `init()` 初始化
2. **线程数**：根据 CPU 核心数设置合适的线程数
3. **节点权重**：为计算密集型节点设置更高的权重
4. **依赖关系**：正确设置节点依赖关系
5. **等待完成**：在访问结果前调用 `wait()` 等待完成

## 扩展

### 自定义调度策略

继承 `RuntimeScheduler` 实现自定义调度策略：

```cpp
class MyCustomScheduler : public RuntimeScheduler {
public:
    void build_dag(const Network& network) override {
        // 自定义 DAG 构建逻辑
    }
    
    void forward(Network& network, const Tensor& input) override {
        // 自定义前向传播调度
    }
};
```
