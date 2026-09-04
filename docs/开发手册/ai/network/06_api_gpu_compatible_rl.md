# 第六章 GPU 加速 / 兼容层 / 强化学习

---

## 6.1 GPU 计算后端 (`gpu/`)

### 6.1.1 架构概览

GPU 加速层使用 My_lib 的 RHI（Render Hardware Interface）计算管线，在运行时透明地加速密集张量运算。

```
                     network 层
                         │
                    dense_layer / conv2d_layer
                         │
                         ▼
              gpu_compute_manager (Singleton)
                         │
                         ▼
                   gpu_backend (抽象)
              ┌──────────┼───────────┐
              ▼          ▼           ▼
         matmul()    conv2d()   activate()
              │          │           │
              ▼          ▼           ▼
         RHI compute_shader_dispatcher
              │          │           │
         ┌────┴──┐  ┌───┴───┐   ┌──┴──┐
         │matmul │  │conv2d │   │relu │ ...
         │shader │  │shader │   │shader│
         └───────┘  └───────┘   └─────┘
```

### 6.1.2 gpu_backend

```cpp
class gpu_backend {
public:
    static gpu_backend& instance();
    
    // 初始化/清理
    bool initialize();          // 创建 RHI device 和 compute context
    void shutdown();            // 释放所有 GPU 资源
    bool is_available() const;
    
    // ── GPU 运算（核心接口）──
    // 矩阵乘法: C = A @ B
    bool matmul(gpu_buffer& A, gpu_buffer& B, gpu_buffer& C,
                size_t M, size_t N, size_t K);
    
    // 二维卷积: output = conv2d(input, kernel)
    bool conv2d(gpu_buffer& input, gpu_buffer& kernel, gpu_buffer& output,
                size_t N, size_t C, size_t H, size_t W,
                size_t K, size_t out_c, size_t stride, size_t pad);
    
    // 逐元素加: C = A + B
    bool elementwise_add(gpu_buffer& A, gpu_buffer& B, gpu_buffer& C, size_t count);
    
    // 逐元素乘: C = A * B
    bool elementwise_mul(gpu_buffer& A, gpu_buffer& B, gpu_buffer& C, size_t count);
    
    // 激活函数
    bool activate(gpu_buffer& input, gpu_buffer& output,
                  activation act, size_t count);
    
    // 激活函数导数
    bool activate_derivative(gpu_buffer& input, gpu_buffer& output,
                             activation act, size_t count);
    
    // 池化
    bool max_pool2d(gpu_buffer& input, gpu_buffer& output,
                    size_t N, size_t C, size_t H, size_t W,
                    size_t k, size_t stride, size_t pad,
                    gpu_buffer& indices);  // max 位置
    
    bool avg_pool2d(gpu_buffer& input, gpu_buffer& output,
                    size_t N, size_t C, size_t H, size_t W,
                    size_t k, size_t stride, size_t pad);
    
    // 逐元素操作:GELU/SiLU/LeakyReLU
    bool gelu(gpu_buffer& input, gpu_buffer& output, size_t count);
    bool silu(gpu_buffer& input, gpu_buffer& output, size_t count);
};
```

### 6.1.3 gpu_buffer

```cpp
class gpu_buffer {
public:
    // 构造
    gpu_buffer();
    ~gpu_buffer();
    
    // 创建缓冲区
    bool create(size_t byte_size, const void* data = nullptr);
    void release();
    
    // 数据传输
    bool upload(const void* data, size_t byte_size, size_t offset = 0);
    bool download(void* data, size_t byte_size, size_t offset = 0);
    
    // 元数据
    size_t byte_size() const;
    bool is_valid() const;
    
    // RHI 内部句柄
    rhi_buffer_handle native_handle() const;
    
    gpu_buffer(const gpu_buffer&) = delete;
    gpu_buffer& operator=(const gpu_buffer&) = delete;
    gpu_buffer(gpu_buffer&& other) noexcept;
};
```

### 6.1.4 gpu_layer_data

每层的 GPU 数据封装：

```cpp
struct gpu_layer_data {
    gpu_buffer weights;
    gpu_buffer bias;
    gpu_buffer input;       // 输入缓存（GPU 侧）
    gpu_buffer output;      // 输出缓存（GPU 侧）
    gpu_buffer grad_input;  // 梯度（GPU 侧）
    gpu_buffer grad_weight; // 权重梯度（GPU 侧）
    gpu_buffer grad_bias;   // 偏置梯度（GPU 侧）
    
    // 上传权重
    void upload_weights(const tensor_data& w, const tensor_data& b);
    void download_weights(tensor_data& w, tensor_data& b);
    
    // 上传激活
    void upload_activation(const tensor_data& act);
    void download_activation(tensor_data& act);
};
```

### 6.1.5 gpu_compute_manager

```cpp
class gpu_compute_manager {
public:
    static gpu_compute_manager& instance();
    
    // 初始化
    bool initialize();
    void shutdown();
    bool is_initialized() const;
    
    // 状态查询
    std::string device_name() const;
    size_t device_memory() const;
    bool supports_fp16() const;
    bool supports_int8() const;
    
    // GPU 层数据工厂
    std::shared_ptr<gpu_layer_data> create_layer_data(
        size_t weight_bytes, size_t bias_bytes,
        size_t max_activation_bytes);
};
```

---

## 6.2 兼容层 (`Compatible/`)

兼容层负责将 My_lib 网络与第三方框架/格式桥接。

### 6.2.1 架构

```
compatible_factory (Singleton)
    │
    ├── compatible_base (抽象基类)
    │    ├── yolo8_detector
    │    ├── yolo8_classifier
    │    ├── gguf_loader
    │    └── ...
    │
    ├── gpu_dispatcher (GPU 调度包装器)
    ├── operator_evaluator
    └── component_merger
```

### 6.2.2 compatible_base

```cpp
class compatible_base {
public:
    virtual ~compatible_base() = default;
    
    // 执行接口
    virtual tensor_data execute(const tensor_data& input) = 0;
    
    // 元数据
    virtual std::string name() const = 0;
    virtual std::string version() const = 0;
    
    // 序列化
    virtual json to_json() const;
    virtual bool from_json(const json& j);
};

class compatible_factory {
public:
    static compatible_factory& instance();
    
    bool register_compatible(const std::string& name,
                             std::unique_ptr<compatible_base>(*creator)());
    std::unique_ptr<compatible_base> create(const std::string& name);
};

#define REGISTER_COMPATIBLE_LAYER(name, class_name)
```

### 6.2.3 operator_evaluator

用于评估和比较算子在不同实现间的数值精度：

```cpp
struct operator_eval_result {
    double max_abs_error;
    double mean_abs_error;
    double max_rel_error;
    bool within_tolerance;
};

class operator_evaluator {
public:
    static operator_eval_result evaluate_matmul(
        const tensor_data& A, const tensor_data& B,
        const std::string& impl_a = "cpu",
        const std::string& impl_b = "gpu");
    
    static operator_eval_result evaluate_conv2d(
        const tensor_data& input, const tensor_data& kernel,
        size_t stride, size_t padding);
    
    static std::vector<operator_eval_result> compare_all_impls(
        const std::string& op_name, const tensor_data& input);
};
```

### 6.2.4 component_merger

用于多模型集成：

```cpp
struct integration_candidate {
    std::string model_name;
    double confidence;
    tensor_data output;
};

struct integration_result {
    tensor_data final_output;
    std::vector<integration_candidate> candidates;
    bool success;
};

class component_merger {
public:
    integration_result weighted_average(
        const std::vector<integration_candidate>& candidates);
    integration_result max_voting(
        const std::vector<integration_candidate>& candidates);
    integration_result stacking(
        const std::vector<integration_candidate>& candidates,
        std::unique_ptr<network_base> meta_model);
};
```

### 6.2.5 gpu_dispatcher

GPU 调度包装器，提供高层 GPU 运算接口供 Compatible 子模块使用：

```cpp
class gpu_dispatcher {
public:
    gpu_dispatcher();
    ~gpu_dispatcher();
    
    // 初始化
    bool initialize();
    bool is_initialized() const;
    
    // 池化操作
    tensor_data max_pool2d(const tensor_data& input, int kernel_size, int stride);
    tensor_data avg_pool2d(const tensor_data& input, int kernel_size, int stride);
    
    // 拼接
    tensor_data concat(const std::vector<tensor_data>& tensors, int axis);
    
    // DFL 解码（YOLOv8 特定）
    tensor_data dfl_decode(const tensor_data& input);
    
    // 通用激活
    tensor_data apply_activation(const tensor_data& input, activation act);
    
    // 逐元素操作
    tensor_data elementwise_add(const tensor_data& a, const tensor_data& b);
    tensor_data elementwise_mul(const tensor_data& a, const tensor_data& b);

private:
    std::shared_ptr<compute_shader_dispatcher> m_dispatcher;
    bool m_initialized = false;
};
```

---

## 6.3 强化学习 (`rl/`)

### 6.3.1 q_learning_agent

```cpp
template<typename State, typename Action>
class q_learning_agent {
public:
    q_learning_agent(
        const std::vector<Action>& actions,
        float learning_rate = 0.1f,
        float discount_factor = 0.99f,
        float exploration_rate = 1.0f,
        float exploration_decay = 0.995f,
        float min_exploration_rate = 0.01f
    );
    
    // ── 核心接口 ──
    Action choose_action(const State& state);
    void update(const State& state, const Action& action,
                float reward, const State& next_state, bool done);
    
    // ── 探索策略 ──
    Action greedy_action(const State& state);   // 贪心（纯 exploit）
    void set_exploration_rate(float rate);
    float get_exploration_rate() const;
    
    // ── Q 表操作 ──
    float get_q_value(const State& state, const Action& action) const;
    void set_q_value(const State& state, const Action& action, float value);
    void clear_q_table();
    size_t q_table_size() const;
    
    // ── 序列化 ──
    json to_json() const;
    bool from_json(const json& j);
    void save(const std::string& path) const;
    bool load(const std::string& path);
    
private:
    std::map<State, std::map<Action, float>> m_q_table;
    float m_lr, m_discount, m_exploration, m_exploration_decay, m_min_exploration;
    std::vector<Action> m_actions;
    
    // ε-贪心策略实现
    Action epsilon_greedy(const State& state);
    
    // Q-learning 更新公式
    // Q(s,a) ← Q(s,a) + α * [r + γ * max_a' Q(s',a') - Q(s,a)]
};
```

### 6.3.2 使用示例

```cpp
enum class GridAction { UP, DOWN, LEFT, RIGHT };

using Agent = q_learning_agent<std::pair<int,int>, GridAction>;

Agent agent({GridAction::UP, GridAction::DOWN,
             GridAction::LEFT, GridAction::RIGHT},
            0.1f, 0.99f, 1.0f, 0.995f, 0.01f);

for (int episode = 0; episode < 1000; ++episode) {
    std::pair<int,int> state = {0, 0};  // 起始位置
    bool done = false;
    
    while (!done) {
        GridAction action = agent.choose_action(state);
        auto [next_state, reward, done] = step(state, action);
        agent.update(state, action, reward, next_state, done);
        state = next_state;
    }
    
    if (episode % 100 == 0) {
        std::cout << "Episode " << episode
                  << ", ε = " << agent.get_exploration_rate() << "\n";
    }
}

// 使用训练后的策略
agent.set_exploration_rate(0.0f);  // 关闭探索
auto best_action = agent.choose_action(current_state);
```

---

## 6.4 Backward GPU 加速 (`gpu/gpu_backward_dispatcher.h`)

### 6.4.1 架构

Forward 保持 CPU（已验证正确），backward 通过 GPU 加速。

```
backward_dag()
    │
    ▼
compatible_gpu_backend (集成层)
    │
    ▼
gpu_backward_dispatcher (分块调度器)
    ├── dispatch_conv2d_backward()     // 按通道分片，3次dispatch（grad_input/weights/bias）
    ├── dispatch_maxpool_backward()    // 按元素数分块
    ├── dispatch_avgpool_backward()    // 按元素数分块
    ├── dispatch_activation_backward() // 按元素数分块
    ├── dispatch_batchnorm_backward()
    ├── dispatch_layernorm_backward()
    └── dispatch_elementwise_add_backward()  // CPU memcpy（纯拷贝无GPU加速意义）
         │
         ▼
    rhi::compute_shader_dispatcher (step-by-step接口)
         │
         ▼
    shaders/ 着色器文件夹（7个独立GLSL头文件）
```

### 6.4.2 TDR 防护

Windows TDR（Timeout Detection and Recovery）约 2 秒超时。大图 compute shader 执行超时触发 GPU 重置。

**分块策略**：`MAX_ELEMENTS_PER_TILE = 16 * 1024 * 1024`（16M 元素），通用元素数阈值分块。所有 backward 操作按此阈值分 tile dispatch。

### 6.4.3 GPU 失败回退

每个 dispatch 方法内部 try GPU，失败时自动回退 CPU 并打印 `MES::_war` 日志。

### 6.4.4 RHI step-by-step 接口

```cpp
// 1. 设置着色器
dispatcher->set_shader(config);
// 2. 创建描述符集
dispatcher->create_and_bind_descriptor_set(bindings);
// 3. 绑定缓冲区
dispatcher->bind_buffer(binding_index, &buffer_ptr);
// 4. 设置推送常量
dispatcher->set_push_constants(push_constants);
// 5. 执行调度
auto result = dispatcher->dispatch(dims);
```

---

## 6.5 GL 计算着色器约束（重要）

### 6.5.1 uniform 命名规则

**所有 GL 计算着色器的 uniform 必须命名为 `push_constant_1_N`（N=0,1,2,...）格式。**

根因：`gl_command.h` 的 `set_compute_root_constants` 通过以下代码设置 uniform：

```cpp
// gl_command.h:487
GLint location = glGetUniformLocation(program,
    ("push_constant_" + std::to_string(binding_index) + "_" + std::to_string(i)).c_str());
```

其中 `binding_index` 固定为 1（来自 `compute_shader.h:369`），所以查找的名称固定为 `push_constant_1_0`、`push_constant_1_1`...

如果 uniform 命名不匹配，`glGetUniformLocation` 返回 -1，该值永远为 0，着色器无效但不会报错。

### 6.5.2 uniform 类型限制

**所有 uniform 必须声明为 `int` 类型**，即使语义上是 float。

原因：`set_compute_root_constants` 内部只调用 `glProgramUniform1i`，不支持 float。

**float 值的处理方式**：

```cpp
// C++ 端：float → uint32 位拷贝
uint32_t alpha_bits;
std::memcpy(&alpha_bits, &alpha, sizeof(float));
// push_constants = {N, act_type, alpha_bits}
```

```glsl
// GLSL 端：int → float 转换
uniform int push_constant_1_2; // alpha (float 的 uint32 位表示)
float alpha = intBitsToFloat(push_constant_1_2);
```

### 6.5.3 完整示例

```glsl
#version 430
layout(local_size_x = 256) in;
layout(std430, binding = 0) buffer Input  { float data_in[]; };
layout(std430, binding = 1) buffer Output { float data_out[]; };

// 【必须】push_constant_1_N 格式，全部 int 类型
uniform int push_constant_1_0; // element_count
uniform int push_constant_1_1; // act_type
uniform int push_constant_1_2; // alpha (float 的 uint32 位)

void main() {
    uint idx = gl_GlobalInvocationID.x;
    if (idx >= uint(push_constant_1_0)) return;
    float alpha = intBitsToFloat(push_constant_1_2);
    // ... 计算逻辑 ...
}
```

### 6.5.4 新建着色器检查清单

编写新的 GL 计算着色器时：

1. [ ] uniform 命名为 `push_constant_1_0`, `push_constant_1_1`, ...（不使用语义化名称）
2. [ ] 所有 uniform 类型为 `int`（float 用 `intBitsToFloat()` 转换）
3. [ ] C++ 端 push_constants 向量顺序与 uniform 索引一一对应
4. [ ] float 值通过 `std::memcpy` 转为 `uint32_t` 传递

---

## 6.6 命令批处理与 RHI 资源池优化（2026-08-20，T13-T16）

GL 加速链优化计划（`docs/compose/plans/2026-08-19-gl-chain-optimization.md`）落地，共 4 项资源层优化 + 1 项 P0 修复。

### 6.6.1 真 GEMM + 大图保护（`gpu/tiling_dispatcher.h`）

- `plan_tiles(total_elements, max_per_tile=16M, plane_alignment)`：统一分块器，空间维连续切分、batch 维保留整块、平面对齐（batch>1 传 plane=OH×OW）
- `conv2d_gemm_tiled_gl.h`：两阶段 shader——Stage A im2col 展开（越界补 0）+ Stage B 共享内存 8×8 tile GEMM（BM=BN=BK=8，K 维按 8 累加，NCHW 写回）
- forward 三路由：特征图 ≤64² 或 K1S1P0 → direct 直卷；否则 → tiled_gemm（大图防 TDR）
- backward 全部算子按 16M 分块（activation 元素维 / BN 特征维 / conv IC 行维 / pool 通道维）

### 6.6.2 Buffer 池 + 延迟释放（`rhi/buffer_pool.h` + `rhi/opengl/gl_buffer_pool.h`）

- 抽象接口：`acquire(size)` / `release(tensor)` / `retire_until(submit_seq)` / `current_submit_seq()`
- GL 实现：2 幂分桶（最小 1KB）free list；release 走 `shared_ptr<rhi::buffer>` 自定义删除器自动回池（进 pending 退役队列，标记提交序号）；`retire_until` 确认序号后退回空闲表，超 8 块/桶驻留上限时 `glDeleteBuffers` 物理回收
- `gpu_device_manager::create_buffer` 先 `retire_until(current_seq)` 再 `pool->acquire`（同步提交模型安全）
- **注意**：`buffer_pool::release(gpu_tensor)` 按值传参，必须 `std::move` 才能真正回池（拷贝传参保留调用方引用，缓冲滞留）

### 6.6.3 Descriptor 池 + 绑定缓存（`compute_shader.h` + `rhi/opengl/gl_descriptor_set.h`）

- GL 绑定状态镜像缓存（进程级）：key = `(kind<<56)|(detail<<32)|index`，绑定点已绑同一句柄时跳过重复 bind；**上下文重建后必须 `reset_gl_bind_state()`**
- descriptor_set 缓存：key = shader 名 + 布局绑定(binding→type) + 按 binding 排序的资源**对象指针**；命中跳过逐 buffer write；容量上限 32，超限清空
- **关键约束**：批次执行后（含 flush）必须 `descriptor_set_cache_.clear()`——池化缓冲退役后可被复用/销毁（句柄或对象地址变化），缓存命中旧 set 会读到已释放 buffer（输出全零/垃圾）

### 6.6.4 命令批处理（`compute_shader.h` + `rhi/command_queue.h`）

训练链三分批（`yolov8_network.h`）：forward 一批 / backward 一批 / 权重更新一批，批尾统一同步（GL = 一次 glFinish），同步频率从每算子降到每批。

```cpp
dispatcher.begin_batch();          // 进入录制模式（创建 command_recorder）
// ... 全部 dispatch 仅录制（bind/dispatch/uav_barrier 快照到批次）...
dispatcher.end_batch_submit();     // 提交 → 队列消费线程执行 → 批尾统一同步 → 缓冲池退役
```

- 批内 CPU 读回（`download_tensor`/`update_tensor`）自动触发 `flush_batch_if_active()`（提交已录制命令 + 临时同步 + 继续录制）
- BN running stats 更新注册 dispatcher 延迟队列（`defer_task`），批尾统一执行（避免逐 conv 拆批同步）

### 6.6.5 P0 经验：空批次 flush 丢失 recorder 录制状态（重要）

**症状**：GL 训练 loss 恒定（22.30 逐字节不变，权重未更新）；逐层数学测试全绿。

**根因**：`end_batch_submit_internal` 空批次快速路径在 flush（keep_recording）场景未重建 recorder——`batch_recorder_.end()` 后 `is_recording_` 停在 false。SPPF 连续 6 次 download 触发多次 flush，第 2 次起为空批次直接 return，之后 `record_custom` 被 `is_recording_` 检查**静默丢弃** → head（UPSAMPLE/CONCAT/C2F）输出全零 → 梯度失效。

**约束**：空批次快速路径在 keep_recording 场景必须 `batch_recorder_.begin()` 重建；任何"空操作快速返回"路径都要检查是否破坏了 recorder/录制状态机。

**验证**：GL loss 22.30 → 7.30（epoch 10 收敛）；隔离测试 `test_gl_command_batch` 6/6（单算子基线 / 批内多 dispatch / 批内链依赖 / flush 读回+继续录制 / descriptor 复用 / 池化释放复用）。

### 6.6.6 DX12 批处理待适配

`consume_batch` 在未 `begin()` 的 `batch_cmd_buffer_` 上执行录制命令——GL 立即模式容忍（dispatch 直接执行），DX12 命令列表从未 Open，批内命令全部丢弃。DX12 不着色器暂不影响，适配时需补 batch_cmd_buffer_ 的 begin/end 生命周期管理。

---

## 6.7 GL 加速链修复系列（2026-08-21，6011ad5 / 0336c3c / cdfbfbd / 6f07a7c / 6bab33a）

### 6.7.1 GEMM_ONLY push constants 索引错位（loss 恒定根因）

**症状**：GL 训练 loss 恒定 7.30（P0 修复后仍是恒定值而非收敛）。

**根因**：`dispatch_conv2d_forward_fused_dual_output` 训练 2-pass 的 pass1（`conv2d_gemm_only_dual_output`）push constants 数组 12 个元素（batch 在索引 9），而 shader 声明 N/z_offset/z_count 在 `push_constant_1_12/13/14`（中间 9/10/11 不存在）。GL 设置循环按数组长度下发（`gl_command.h set_compute_root_constants`），三个关键 uniform 恒为默认 0 → shader 内 `bidx >= N || plane_local >= z_count` 恒真 → GEMM 恒输出 0 → batch stats 全 0 → BN+Act 融合输出恒为 `activate(beta)`（通道常数）。推理路径（15 元素，batch 在索引 12）正确。

**约束**：GL push constants 按数组长度下发，shader 未声明的中间索引自动跳过（location=-1）——**新增 uniform 必须保持 C++ 数组与 shader 声明索引一一对应**；训练/推理两条路径的数组布局需一致对齐。

**验证**：`test_gl_layer_consistency` 的 `fused_dual_output_batch_tiling`（batch=4 训练 2-pass 路径）GPU vs CPU 1e-4 一致，是该路径的天然回归用例。

### 6.7.2 host_data 惰性镜像语义（batch=16 bad_alloc 根因）

**问题**：`gpu_tensor` 的 host_data（CPU 全 0 镜像）随 batch 线性放大，GPU 常驻中间 tensor 整轮驻留（fwd cache / BN 状态 buffer / gemm_pre_bn / C2F / SPPF / col_buf），batch=16 时合计 8-10GB CPU 堆 → `std::bad_alloc`（非内存践踏）。

**修复**：保存到成员/cache 后清空 host_data（`host_data.clear()`）；下载路径 `download_from_gpu` 空镜像按 `element_count` 重填（gpu_backend.cpp）；尺寸判断迁移 `element_count` 成员（bn_running_stats.h 5 处、yolov8_network.h:2415/3138、gpu_forward_dispatcher.h:790）。

**语义约束（重要）**：host_data 变「惰性镜像」后——
1. **尺寸判断必须用 `element_count`**（不得依赖 `host_data.size()`，否则 GPU 成功被误判失败 → 全走 CPU fallback）
2. **消费必须走 `download_tensor`/共享 buffer**（下载自动重填），不得直接读 host_data
3. `gpu_tensor` 拷贝构造深拷贝 host_data——cache 副本 clear 不影响瞬态链（D4 安全前提）

### 6.7.3 C2F GPU 权重缓存失效（loss 震荡根因）

**症状**：GL 训练 loss 震荡不收敛（22→44，有下降趋势但震荡上升）。

**根因**：`c2f_gpu_weights_` 只在 forward 首次上传（yolov8_network.h:2504），backward 清理块只清 `weights_gpu_cache_`/`sppf_gpu_weights_`，**漏清 c2f** → `weight_update_dag` 每轮更新 CPU 权重后，C2F forward/backward 恒用第一轮旧 GPU 权重 → 梯度与权重错位。

**修复**：backward_sequential 清理块补 `c2f_gpu_weights_.clear()`（每轮重建用最新权重）。

**配套防御**：CONV GPU 成功判定（`element_count > 0`）补 `buffer` 有效性检查——GL_OOM（显存耗尽）时 acquire 返回空 buffer（element_count 保留、buffer=nullptr），不再被误判成功写入 cache 导致后续绑定出垃圾。

### 6.7.4 RHI 显存溢出机制（VRAM 卸载，`rhi/opengl/gl_vram_monitor.h` + `gl_buffer_pool.h`）

batch=8/16 崩溃根因是 GPU 显存工作集超 8GB（全尺度模型：BN 状态 4.5GB@b8 + gemm_pre_bn 2.25GB + fwd cache 1.2GB）。RHI 层新增通用溢出机制：

- **VRAM 真实查询**：NVIDIA `GL_NVX_gpu_memory_info`（运行时 `glewIsSupported` 检测，KB）→ DXGI `IDXGIAdapter3::QueryVideoMemoryInfo` 回退（选显存最大的非软件适配器）→ 均不可用整体退化。实测 total=8151MB，不硬编码。
- **溢出模式**：缓冲池 acquire 时查使用率，**≥85% 进入**（<80% 退出，带滞回）；溢出 buffer 构造后 `release_storage()`（glBufferData(0) 释放 VRAM 保留句柄，数据驻留 host_data），upload/download 路径 `ensure_storage()` 按需重分配（GL_OUT_OF_MEMORY 显式检测）
- **释放点必须在 `retire_until`（GPU 确认完成）而非 `retire_raw`**——pending 期间缓冲仍可能被「已录制未执行」的批命令引用，提前释放破坏数据有效性
- 告警：`<rhi_buffer> vram已使用{xx}%`，进入/退出/进行中（变化≥5%）节流

**已知限制**：NVIDIA 驱动将 host-visible GL 缓冲置于系统内存——NVX 当前使用率不反映池缓冲占用，85% 阈值在真实训练（dispatch 绑定工作集）才触发，属保守降级。

### 6.7.5 缓冲池 churn 泄漏（40MB/轮）+ 健康统计融合

**根因**：`max_free_per_bucket=8` 远小于每批同尺寸峰值需求（1K 桶 held=174），`retire_until` 超限即物理 `delete` → 每轮新建+销毁 ~654 个 GL buffer（created_count 单调 +654/轮），NVIDIA 驱动未完全回收 delete 显存 → 净增 40MB/轮。`held`（池外存活）分桶直方图每轮一致证明是 churn（新建+销毁）而非引用滞留。

**修复**：`retire_until` 超限不再 delete，改 `release_storage()`（释放 VRAM 保留对象）+ 对象总数上限（2048）超限才 delete（此时无 VRAM 挂账）；`obtain_raw` 复用 storage_released 对象时 `ensure_storage()` 重分配。created 增量归零、reused 每轮 ~1554 次。**注意**：单纯放大 cap 会把「线性泄漏」转成「一次性 +1~2GB 驻留」（8GB 卡 epoch5 就 bad_alloc），必须结合 release_storage。

**健康统计**：`rhi::buffer_pool` 新增虚接口 `stats_summary()`（后端无关，默认空串）；GL 训练每 batch 输出追加 `| pool[created=.. reused=.. pending=.. free=.. vram=..%]`（`rhi_pool_stats_summary()`，命名不暴露后端）。

### 6.7.6 排查方法论（可复用）

- **created_count 增长 ≠ 引用泄漏**：必须配合「池外存活(held)/pending/free 分桶」区分 churn 与滞留——held 恒定证明是 churn
- **GL 显存增长三来源**：① 对象 churn（glGenBuffers/glDeleteBuffers 往返，驱动延迟回收）② 存储替换残留（release_storage→ensure_storage 的 glBufferData 重分配）③ 真实工作集（随 batch 线性，无法通过复用消除，只能减 batch/缩放模型/溢出卸载）
- **诊断**：`dump_stats(label)` + held 分桶计数（gl_buffer_pool.h，临时诊断保留）

## 6.8 DX12 显存缓冲池落地（2026-08-21，T14）

AI 模块最终接入 DX12，DX12 侧此前 `dx12_buffer_pool` 是占位（acquire 返回空缓冲并告警，回退直接创建）。本次用 **DX12 原生机制**实现统一 `rhi::buffer_pool` 接口。

### 6.8.1 设计原则（用户明确要求）

**不照搬 GL 机制**。DX12 与 GL 天生不一致，RHI 的作用是抹除差异、提供统一 API；后端内部实现由后端自己决定。GL 的 2 幂分桶/LRU 驻留预算/release_storage 溢出模式/代次标记是 GL 特有的，DX12 不复制。保留的只是接口语义：release 后缓冲不可立即复用，GPU 确认完成（提交序号门控）后才回空闲表。

### 6.8.2 实现（`rhi/directx12/dx12_staging_buffer.h` 中 `dx12_buffer_pool`）

- **精确尺寸分组**：空闲表按「4 字节对齐后的缓冲字节数」分组（D3D12 缓冲宽度要求 4 字节对齐），同尺寸复用、跨尺寸不互借
- **延迟退役**：release/gpu_tensor 析构 → 自定义删除器（捕获池 shared_ptr，池寿命不短于在途缓冲）→ 入 pending 队列标记 release_seq；`retire_until(submit_seq)` 把 `release_seq <= submit_seq` 的退回空闲表。GPU 完成确认由调用方（dispatcher 联动）保证，池不持有 fence（避免过度设计）
- **COM 生命周期**：池以裸指针持有 dx12_staging_buffer（GPU DEFAULT + UPLOAD + READBACK），销毁由析构释放 ID3D12Resource
- `stats_summary()`：`created/reused/pending/free/bytes` 摘要串（与 GL 侧 `stats_summary()` 同一虚接口，训练健康输出融合）

### 6.8.3 接入（`gpu_backend.cpp`）

`#ifdef _WIN32` directx12 分支（与 GL 分支对称）：`dynamic_cast<dx12_context*>` 取 `ID3D12Device*` 建池 + `set_pool_linkage`（advance / retire_until(current) / retire_until(seq-1) 三回调）；上下文无设备时告警回退直接创建。

### 6.8.4 测试与验证

- `tests/rhi/test_dx12_buffer_pool.cpp`：3 用例（acquire→release→retire→acquire 命中同指针 / 未 retire 不复用 / 多尺寸各归各组）；无窗口初始化（GPU 失败回退 WARP），初始化失败 SKIP 而非失败
- `ctest -C Release -R test_dx12_buffer_pool`：1/1 Passed（3/3 用例，NVIDIA RTX 5060 Laptop GPU）
- `test_all_gpu --dx12` matmul/elementwise_add/conv2d 经池化路径 PASS
- GL 侧零改动：test_rhi_buffer_pool 3/3、`test_all_gpu --opengl` 回归通过

### 6.8.5 已知 / 坑

- **DX12 GLSL→HLSL 翻译器不完善**：`uniform`/`layout(std430...)` 行报 DXC error X3000（test_rhi_dx12 的 vector_add/grayscale 两个既有用例因比失败）。DX12 计算着色器测试应**直接写 HLSL**（RWStructuredBuffer + [numthreads] + SV_DispatchThreadID，参照 test_rhi_dx12 的 direct_hlsl/write_constant_only）
- **静态库改动需显式重建消费目标**：只重建 test_dx12_buffer_pool 后 test_all_gpu.exe 仍链接旧 lib——验证前显式重建消费目标
- **acquire OOM 分支已修复**：`new dx12_staging_buffer` 资源创建失败（check_hresult 抛 rhi_error）已包 try/catch 转返回 nullptr，显存耗尽走可诊断的空 buffer 告警路径；池设备句柄改 `ComPtr<ID3D12Device>` 自持（不依赖成员声明顺序）；新增显式 release + 统计口径测试用例（4/4 通过）
- **析构顺序约定**：池持有裸 `ID3D12Device*`，当前所有销毁路径安全（gpu_backend 成员声明顺序 m_buffer_pool 最后→最先析构；shutdown 先 reset 池再释放上下文；测试 teardown 先 pool 后 context）。若未来把池成员提到 context 之前声明会悬垂，注意保持

---

## 6.9 GL 链三方向优化（2026-08-22）

### 6.9.1 BN γ/β 梯度 GPU 化（`gpu_backward_dispatcher.h` + `c2f_layer.h` + `yolov8_network.h`）

**此前问题**：GPU 常驻反传链 `dispatch_bn_backward_gpu` 在 GPU 上算出 `grad_gamma_buf`/`grad_beta_buf` 后直接析构丢弃；业务层只消费 `grad_input` → `conv->bn->dgamma/dbeta` 恒 0、BN 缩放/偏移**冻结**。

**修复**：`dispatch_bn_backward_gpu` 新增可选输出 `gpu_tensor* out_grad_gamma/out_grad_beta`（默认 nullptr 向后兼容），经 `decomposed_conv_backward_gpu_result.grad_gamma/grad_beta` 透传出；`backward_sequential` 的 CONV 分支、C2F 顶层 cv1/cv2、bottleneck block cv1/cv2 GPU 反传就地 `download_tensor` 累加到 `conv->bn->dgamma/dbeta`（与 CPU `bn->backward` 的「清零+累加」语义对齐）。BN 参数恢复随步更新。

### 6.9.2 池化反传 same-padding 偏移（`shaders/pool_backward_gl.h`）

**此前的坑**：`MAXPOOL_BACKWARD_GL`/`AVGPOOL_BACKWARD_GL` 用 `in = out*S + k`（无 pad），而 forward 池化用 `in = out*S + k - pad`（pad=pool_size/2）。反传 argmax 定位与 forward 渐变域不一致 → 梯度写错位置。已补 `pad = pool_size/2`。

**约束**：反传池化输入必须与 forward 池化**窗口对称**（same-padding 偏移一致），否则梯度定位错位。凡标注了前后向的反传算子，都要核对窗口语义。

### 6.9.3 统一 forward 输入自获取（`yolov8_network.h`）

C2F/UPSAMPLE 在 `!gpu_data.ok()` 时原直接回退 CPU；现与 CONV/SPPF 一致——先复用前层 `fwd_output_gpu_cache_`（零上传零下载），缺失才回退。消除「前层已是 GPU 却回退 CPU 重上传」的浪费。

### 6.9.4 中止经验：SPPF backward 全 GPU 化对拍失败

尝试新增 `dispatch_split_channels_gpu` + `sppf::backward_gpu_resident`（CV2 decomposed → concat split → 三级 maxpool backward → CV1 decomposed，全程 GPU），与 CPU 参考对拍 `max_diff≈26`（数值不匹配，量级差 ~20 倍）。已整体回退，SPPF backward 保持原下载式 `backward_gpu`。

**未决根因（供后续排查）**：量级差大、非小误差，疑似 CV1 分解链梯度叠加或通道拼接错位；`dispatch_conv_backward_decomposed_gpu` 单点本身对 1x1 正确（C2F/Bottleneck 用例通过）。后续若重启，建议先隔离对拍「CV2 → grad_concat」与「maxpool 三级反传」单段，再进 CV1。

### 6.9.5 性能里程碑（test_yolov8 实测，2026-08-22）

| 配置 | GL | CPU | 说明 |
|------|-----|-----|------|
| 单图 batch=1 | **9.7 s/轮** | 7.2 s/轮 | 逼近（差距 ~35%） |
| 4 batch | **27 s/轮** | 40 s/轮 | **反超**（提速 ~32%） |

批量（≥4）场景 GL 相对 CPU 加速比优势显现，达到 GL 链优化验收「GL 4 图一轮 ≤ CPU 40s 的 1/3 ≈ 13.3s」的方向。GPU 常驻链经 BN γ/β GPU 化 + forward 输入自获取 + 命令批处理后，训练端到端耗时显著收敛，优于历史 GL~32s/轮基线。
