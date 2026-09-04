# 第一章 架构与设计

## 1.1 总体架构

AI/network 模块采用**四层递进架构**，自底向上逐层抽象：

```
┌─────────────────────────────────────────────────────────┐
│                    统一 API 层 (api/)                      │
│  network_base · network · native_network · trainer       │
│  inference · data_loader · model_io · metrics            │
├─────────────────────────────────────────────────────────┤
│                   网络模型层 (models/)                     │
│  ann_network (MLP)                                       │
├─────────────────────────────────────────────────────────┤
│                    网络层系统 (layers/)                    │
│  dense_layer · conv2d_layer · pool_layer                 │
│  flatten_layer · batch_norm_layer · dropout_layer        │
├─────────────────────────────────────────────────────────┤
│                  核心数学基础 (core/)                      │
│  tensor · activate · loss · optimizer · parallel         │
│  quantization · error                                    │
└─────────────────────────────────────────────────────────┘
    ↑ GPU 加速 (gpu/) · 兼容层 (Compatible/) · RL (rl/)
```

### 横向扩展层

除了纵向四层外，还有三个横向扩展模块：

- **GPU 加速层** (`gpu/`): 为各层提供 RHI 计算着色器加速
- **兼容层** (`Compatible/`): YOLOv8、GGUF 等第三方模型格式适配
- **强化学习** (`rl/`): Q-learning Agent 实现

---

## 1.2 核心设计模式

模块广泛运用以下设计模式：

### 1.2.1 Strategy 模式 — 优化器与调度器

```cpp
// optimizer.h
class optimizer_base {
public:
    virtual void update(tensor_data& weight, const tensor_data& grad) = 0;
    virtual std::unique_ptr<optimizer_base> clone() const = 0;
};

class sgd_optimizer : public optimizer_base { ... };
class adam_optimizer : public optimizer_base { ... };
class adamw_optimizer : public optimizer_base { ... };
```

`lr_scheduler` 同样采用 Strategy 模式：

```cpp
class lr_scheduler {
public:
    float get_lr(int epoch);
    // 策略: constant / step / exponential / cosine / warmup_cosine
};
```

### 1.2.2 Adapter 模式 — native_network

`native_network` 将 `ann_network`（具体模型）适配为 `network_base`（抽象接口），使统一 API 层无需感知底层模型实现。

```cpp
class native_network : public network_base {
    ann_network m_impl;  // 被适配对象
public:
    // 实现 network_base 的全部虚方法
    void forward(const tensor_data& input) override { m_impl.forward(input); }
    void backward(const tensor_data& grad) override { m_impl.backward(grad); }
    // ...
};
REGISTER_NETWORK(mlp, native_network);
```

### 1.2.3 Bridge 模式 — network_base / network 双层抽象

- `network_base`: 纯抽象接口（训练/推理/持久化/序列化）
- `network`: 高层统一入口，内部持有 `unique_ptr<network_base>` + 构建器模式

```cpp
class network {
    std::unique_ptr<network_base> m_impl;
    // ... builder methods ...
public:
    network& add_dense(size_t units, activation act);
    training_history fit(tensor_data& X, tensor_data& Y, const training_config& cfg);
    tensor_data predict(const tensor_data& input);
    void save(const std::string& path);
    static network load(const std::string& path);
};
```

### 1.2.4 Factory 模式 — network_factory

```cpp
class network_factory {
    using creator_fn = std::unique_ptr<network_base>(*)();
    std::unordered_map<std::string, creator_fn> m_registry;
public:
    static network_factory& instance();
    bool register_network(const std::string& name, creator_fn fn);
    std::unique_ptr<network_base> create(const std::string& name);
};

#define REGISTER_NETWORK(name, class_name) \
    static bool _registered_##name = \
        network_factory::instance().register_network(#name, \
            []() { return std::make_unique<class_name>(); });
```

### 1.2.5 Singleton 模式 — gpu_compute_manager

```cpp
class gpu_compute_manager {
public:
    static gpu_compute_manager& instance();
    // GPU 计算操作
    void matmul(...);
    void conv2d(...);
    void elementwise_add(...);
    void activate(...);
};
```

### 1.2.6 Template Method 模式 — optimizer_base / lr_scheduler

基类定义骨架算法，子类填充具体策略。例如 `optimizer_base::update()` 调用可覆盖的 `apply_gradient()`。

---

## 1.3 数据流向

### 训练流程

```
用户代码                    统一 API 层                 模型层              核心层
    │                          │                        │                   │
    ├─ network::fit() ────────►│                        │                   │
    │                          ├─ trainer.train()       │                   │
    │                          │    ├─ data_loader 批次  │                   │
    │                          │    ├─ network_base.fwd─►│                   │
    │                          │    │                    ├─ layer[i].fwd───►│
    │                          │    │                    │                   ├─ tensor.matmul
    │                          │    │                    │                   ├─ activate::fn
    │                          │    │                    │                   ├─ loss::compute
    │                          │    │                    │◄──────────────────┤
    │                          │    │                    ├─ layer[i].back◄──┤
    │                          │    │                    │                   ├─ activate::deriv
    │                          │    │                    │                   ├─ loss::gradient
    │                          │    ├─ optimizer.update──►                   ├─ optimizer.step
    │                          │    ├─ lr_scheduler.next─►                   │
    │                          │    └─ 记录 history─────►                    │
    │◄──── training_history────┤                        │                   │
```

### 推理流程

```
用户代码                    统一 API 层                 模型层              核心层
    │                          │                        │                   │
    ├─ network::predict() ────►│                        │                   │
    │                          ├─ inference_engine      │                   │
    │                          │    ├─ 数据预处理         │                   │
    │                          │    ├─ network_base.fwd─►│                   │
    │                          │    │                    ├─ layer[i].fwd───► tensor ops
    │                          │    ├─ 后处理            │                   │
    │◄──── tensor_data ────────┤                        │                   │
```

---

## 1.4 工厂注册体系

模块包含两个并行的工厂体系：

| 工厂 | 注册对象 | 注册宏 |
|------|----------|--------|
| `network_factory` | `network_base` 子类 | `REGISTER_NETWORK(name, class)` |
| `compatible_factory` | `compatible_base` 子类 | `REGISTER_COMPATIBLE_LAYER(name, class)` |

工厂在静态初始化阶段自动注册，无需手动添加代码。网络类型通过字符串 `"mlp"` 等名称路由。

---

## 1.5 GPU 加速架构

```
gpu_compute_manager (Singleton)
    │
    ├─ gpu_backend — RHI 抽象
    │    ├─ matmul (GPU: compute matmul)
    │    ├─ conv2d (GPU: compute conv2d)
    │    ├─ elementwise_add/gelu/silu
    │    └─ activate (RELU/SIGMOID/TANH)
    │
    ├─ gpu_layer_data — 每层的 GPU 缓冲区
    │    ├─ weights GPU buffer
    │    ├─ bias GPU buffer
    │    └─ activations GPU buffer
    │
    └─ gpu_dispatcher (Compatible 层)
         ├─ pooling_ops
         ├─ concat_ops
         ├─ dfl_decode_ops
         └─ generic_activation
```

GPU 加速在 dense/conv 层内部透明集成：运行时检测 GPU 可用性，自动选择 CPU/GPU 路径。

---

## 1.6 DAG 调度系统

YOLOv8 训练的 forward/backward/weight_update 三阶段全部基于 DAG 调度器并行执行。

### 核心组件

| 组件 | 职责 |
|------|------|
| `ai_scheduler` (singleton) | 纯策略层，包装 `thread::pool`；提供 `submit_inter()`/`submit_intra()` |
| `dag_scheduler` | 非阻塞 Continuation 模式 DAG 执行引擎；init → set_node_fn → execute → wait |
| `bitmap_manager` | 负载监控；`on_task_submitted/completed` 原子计数；`pending_intra_avg()` 滑动窗口均值；`decide_subtask_count()` 自适应切片 |

### 执行流程

```
dag_scheduler::execute()
    │
    ├─ 收集根节点（prereq_count == 0）→ 优先级队列（按 FLOPs 权重排序）
    │
    ├─ submit_node(state, root_idx)
    │    ├─ pool.submit(inter-op lambda)     ← inter-op：同步执行 prepare_fn
    │    │    ├─ prepare_fn()                ← im2col 等预处理
    │    │    └─ for s in 0..num_subtasks:   ← 分发 subtask 到线程池
    │    │         bitmap.on_task_submitted(INTRA_OP)
    │    │         pool.submit_lightweight(subtask_lambda)
    │    │              └─ subtask_fn(s, total)
    │    │                   └─ counter->fetch_sub(1)
    │    │                        └─ if last: on_node_complete()
    │    │                             ├─ 更新 dependents 的 prereq_count
    │    │                             ├─ 就绪节点推入优先级队列
    │    │                             └─ completed_count++ → notify wait()
    │
    └─ dag_scheduler::wait()  ← 阻塞直到 completed_count == total_nodes
```

### 关键设计约束

1. **CAS 原子提交**：每个节点通过 `pending_subtasks.compare_exchange_strong(0, -1)` 确保只提交一次
2. **非阻塞 Continuation**：inter-op 提交 subtask 后立即返回，最后一个 subtask 自动触发 `on_node_complete`
3. **负载感知切片**：`bitmap_manager::decide_subtask_count(out_channels)` 根据 `pending_intra_tasks_` 的滑动窗口均值（5次采样）动态调整切片数，削减用均值（稳），恢复用瞬时值（快），防止队列过深
4. **梯度路由**：backward 函数通过 `route_gradient_to_prereqs(li, batch_size, grad)` 直接传 grad_input 路由，不写 `grad_buffers_[li]`，避免 size 不匹配时覆盖

### YOLOv8 三阶段 DAG

| 阶段 | 依赖关系 | 节点数 |
|------|----------|--------|
| `forward_batch()` | 正向依赖图（from 索引） | ~23 层 |
| `backward_dag()` | 反向依赖图（dependents 反转） | ~23 层 |
| `weight_update_dag()` | 无依赖（所有层独立） | ~23 层 |

---

## 1.7 构建系统

```cmake
# src/AI/CMakeLists.txt
add_library(mylib_AI STATIC
    # client 实现文件
    client/llm_http_client.cpp
    client/llm_sse_parser.cpp
    ...
)
target_include_directories(mylib_AI PUBLIC ../../include)
target_link_libraries(mylib_AI PUBLIC
    mylib_message mylib_config mylib_file mylib_network
    nlohmann_json::nlohmann_json
    httplib::httplib
    OpenSSL::SSL OpenSSL::Crypto
)
```

`mylib_AI` 为 STATIC 库，硬性要求 `httplib+OpenSSL`。GPU 加速通过 RHI 模块可选集成，在 dense_layer 内部通过 `#ifdef MYLIB_USE_RHI` 开关控制。

---

## 1.7 模块依赖图

```
mylib_AI
  ├── mylib_message (日志/消息)
  ├── mylib_config (配置)
  ├── mylib_file (文件 I/O)
  ├── mylib_network (基础网络工具)
  ├── nlohmann_json (JSON 序列化)
  ├── httplib + OpenSSL (LLM 客户端)
  └── [optional] mylib_rhi (GPU 加速)
```

注意：`mylib_AI` 不依赖 `mylib_thread` 直接（但内部 `parallel.h` 使用 `std::thread` 实现的线程池）。`mylib_cv_frame` 的 `image_hash` 子模块依赖 `mylib_AI` 中的线程池，但反过来不成立。

---

## 1.8 图像保存与路由机制（Image Save Router）

### 1.8.1 概述

`image_save_router`（`include/AI/network/core/image_save_router.h`）是 AI 网络模块的图像保存路由架构，负责统一管理所有 BMP 图像生成与保存操作。该模块采用**基于路由分配的图像处理架构**，根据系统配置自动选择图像生成后端，彻底替代了原有的 stb_image 库方案。

### 1.8.2 路由规则

```cpp
// 图像保存路由选择
enum class image_save_route {
    YOLOV8_COMPATIBLE,  // 路由至YOLOv8兼容层
    OPENCV_DIRECT       // 直接使用OpenCV
};
```

路由选择逻辑：
1. **YOLOv8兼容层启用** → 自动将 BMP 图像生成任务路由至 YOLOv8 兼容层自带的图像生成模块
2. **YOLOv8兼容层禁用** → 直接使用 OpenCV 进行图像生成与处理
3. **OpenCV 不可用** → 降级为简易 BMP 写入（无 OpenCV 环境）

### 1.8.3 核心接口

#### 统一 BMP 保存入口

```cpp
// 保存BGR图像为BMP文件（统一路由入口）
static bool save_bmp(
    const std::filesystem::path& path,
    const unsigned char* bgr_data,
    int width, int height,
    data_flow_record* record = nullptr
);
```

#### 图像加载

```cpp
// 从文件加载图像到BGR缓冲区（OpenCV驱动）
static bool load_image_bgr(
    const std::filesystem::path& path,
    int& width, int& height,
    std::vector<unsigned char>& bgr_out
);
```

#### 绘制工具

```cpp
// 绘制矩形框（OpenCV优先）
static void draw_rect(unsigned char* bgr, int img_w, int img_h,
                      int x1, int y1, int x2, int y2,
                      std::array<unsigned char, 3> color, int thickness = 2);

// 绘制文本（OpenCV的cv::putText优先）
static void draw_text(unsigned char* bgr, int img_w, int img_h,
                      int x, int y, const std::string& text,
                      std::array<unsigned char, 3> color, int scale = 1);
```

#### 损失曲线绘制

```cpp
// 绘制损失曲线BMP（OpenCV专业版，带CSV数据流记录）
static void draw_loss_curve(
    const training_history& history,
    const std::string& output_path,
    const std::string& csv_path = "",
    const std::string& model_name = ""
);
```

### 1.8.4 数据流记录规范

以 CSV 文件作为数据记录的权威来源，精确记录图像数据的完整走向路径。

#### 数据流结构

```cpp
// 数据流路径记录
struct data_flow_record {
    std::string source_path;          // 源图像路径
    std::string output_path;          // 输出图像路径
    std::string csv_path;             // CSV记录文件路径
    std::string backend_used;         // 使用的后端名称
    int image_width = 0;              // 图像宽度
    int image_height = 0;             // 图像高度
    int num_detections = 0;           // 检测目标数量
    std::map<int, std::string> labels;  // 标签映射
    float processing_time_ms = 0.0f;  // 处理耗时
};
```

#### CSV 文件格式

```csv
# 图像数据流记录 - AI网络模块
# 创建时间: ...
# 模型名称: ...
# 路由后端: ...
# 列说明:
#   timestamp: 记录时间戳
#   model_name: 模型名称
#   source_path: 源图像路径（图像来源）
#   output_path: 输出图像路径（保存位置）
#   backend_used: 使用的图像生成后端
#   width,height: 图像尺寸（像素）
#   num_detections: 检测目标数量
#   labels: 标签映射（class_id:name）
#   processing_time_ms: 处理耗时（毫秒）
timestamp,model_name,source_path,output_path,backend_used,width,height,num_detections,labels,processing_time_ms
```

#### CSV 记录接口

```cpp
// 创建数据流CSV文件头
static bool create_dataflow_csv(
    const std::filesystem::path& csv_path,
    const std::string& model_name = ""
);

// 追加数据流记录到CSV文件
static void append_csv_record(
    const std::string& csv_path,
    const data_flow_record& record,
    const std::string& model_name = ""
);
```

### 1.8.5 技术栈变更

| 项目 | 原方案 | 新方案 |
|------|--------|--------|
| 图像加载 | stb_image（`stbi_load`/`stbi_image_free`） | OpenCV（`cv::imread`） |
| BMP 保存 | 自定义 BMP 文件头写入 | OpenCV（`cv::imwrite`） |
| 矩形绘制 | 逐像素循环 | OpenCV（`cv::rectangle`） |
| 文本绘制 | 5x7 位图字体 | OpenCV（`cv::putText`，抗锯齿） |
| 损失曲线 | 简易 BMP 像素操作 | OpenCV 图表引擎（坐标轴/网格/图例） |
| 数据记录 | 无 | CSV 数据流文件 |

### 1.8.6 调用链路

```
full_trainer::train_from_config()
  └─ train_loop()
       ├─ 训练日志 CSV（每轮记录 loss/accuracy）
       └─ draw_loss_curve()
            ├─ image_save_router::draw_loss_curve()
            │    ├─ draw_loss_curve_opencv()  [OpenCV 路径]
            │    └─ draw_loss_curve_fallback() [降级路径]
            └─ append_csv_record() → *_dataflow.csv

full_trainer::run_validation()
  └─ create_dataflow_csv() → validation/epoch_N/dataflow.csv
  └─ 对每张验证图像：
       ├─ image_save_router::load_image_bgr() [OpenCV 加载]
       ├─ draw_rect() / draw_text() [OpenCV 绘制]
       ├─ image_save_router::save_bmp() [OpenCV 保存]
       └─ append_csv_record() → CSV 记录

streaming_dataset::load_and_letterbox()
  └─ image_save_router::load_image_bgr() [OpenCV 加载]
```

### 1.8.7 错误处理

- 所有图像操作均返回 `bool` 或直接输出错误日志（与 OpenCV 风格一致）
- 图像加载失败时记录错误日志并返回 `false`
- 保存失败时（如路径不可写）记录错误日志
- 降级模式（无 OpenCV）下仍提供基本功能
- CSV 文件创建/写入失败时记录错误日志但不中断主流程
