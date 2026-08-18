# C2F/SPPF Backward GPU化 + Forward传输消除 实施计划

> **For agentic workers:** REQUIRED SUB-SKILL: Use compose:subagent (recommended) or compose:execute to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 将C2F/SPPF的backward从纯CPU改为GPU加速，同时消除forward路径中~56次不必要的GPU↔CPU传输，使GL训练速度显著超过纯CPU。

**Architecture:** 采用"分解式GPU backward"策略——利用已有的`dispatch_conv2d_backward_gpu`等GPU基础算子，在C2F/SPPF内部逐层调用GPU backward，中间梯度保持在GPU上不下载。Forward路径改为保留GPU tensor引用，不再提前download到CPU。CPU路径完全不受影响。

**Tech Stack:** OpenGL Compute Shaders, GLSL, C++20, 现有`gpu_backward_dispatcher`基础设施

## Global Constraints

- CPU实现是ground truth，所有着色器公式必须与CPU数学等价
- 纯CPU路径（`forward_batch`/`backward_dag`）不得修改
- 着色器uniform命名必须为`push_constant_1_N`格式，全部int类型，float用`intBitsToFloat()`转换
- 不打破现有主体架构（yolov8_network的layer拓扑、workspace机制、DAG调度器）
- GL路径可以大幅重写，与CPU实现区别很大
- Release编译测试，不修改官方CMake配置

---

## 文件结构

| 文件 | 操作 | 职责 |
|------|------|------|
| `include/AI/network/Compatible/yolov8/layers/c2f_layer.h` | 修改 | 添加`gpu_forward_state`结构体、`forward_gpu_resident_v2`（无中间download）、`backward_gpu`方法 |
| `include/AI/network/Compatible/yolov8/layers/sppf_layer.h` | 修改 | 添加`gpu_forward_state`结构体、`forward_gpu_resident_v2`、`backward_gpu`方法 |
| `include/AI/network/gpu/gpu_backward_dispatcher.h` | 修改 | 添加`dispatch_bn_backward_gpu`、`dispatch_activation_backward_gpu`的GPU-resident版本 |
| `include/AI/network/Compatible/yolov8/yolov8_network.h` | 修改 | forward_gpu_sequential改用v2接口、backward_sequential改用GPU backward |
| `tests/test_yolov8.cpp` | 修改 | 添加C2F backward GPU正确性对比测试 |

---

## Task 1: C2F forward GPU常驻v2 — 消除中间download

**目标：** 重写`c2f_layer::forward_gpu_resident`，使整个C2F前向过程中数据始终保持在GPU上，不download任何中间结果到CPU。backward所需的状态保存到`gpu_forward_state`结构体。

### Step 1.1: 定义GPU前向状态结构体

在`c2f_layer.h`的`bottleneck_block`结构体内部（line ~30附近），添加：

```cpp
// GPU前向状态：保存backward所需的GPU tensor引用，避免提前download
struct gpu_forward_state {
    // CV1
    gpu_tensor cv1_input;     // C2F层输入（GPU）
    gpu_tensor cv1_output;    // CV1输出（GPU）
    // 每个bottleneck block
    struct block_gpu_state {
        gpu_tensor input;     // block输入（GPU）
        gpu_tensor cv1_output; // block CV1输出（GPU）
        gpu_tensor cv2_output; // block CV2输出（GPU）
        bool has_shortcut;
    };
    std::vector<block_gpu_state> blocks;
    // Concat（在CPU上拼接，因为需要多路合并）
    // CV2
    gpu_tensor cv2_input;     // concat输出（GPU）
    gpu_tensor cv2_output;    // CV2输出（GPU）
    // 最终输出
    gpu_tensor output;        // C2F最终输出（GPU）
};
```

### Step 1.2: 重写bottleneck_block::forward_gpu_resident

将`c2f_layer.h:167-260`的`bottleneck_block::forward_gpu_resident`改为：

- 不再download cv1_output、cv2_output到CPU（删除line 214, 233的download）
- 将GPU tensor保存到输出参数`gpu_forward_state::block_gpu_state`中
- Residual连接在GPU上执行（使用elementwise add shader或简单upload input做加法）
- 输入参数增加`block_gpu_state&`输出参数

关键变更（伪代码）：
```cpp
result<gpu_tensor> forward_gpu_resident(
    const gpu_tensor& input_gpu, int batch_size,
    gpu_forward_dispatcher& dispatcher,
    const gpu_tensor& cv1_weight, const gpu_tensor& cv1_bias,
    const gpu_tensor& cv1_gamma, ..., const gpu_tensor& cv1_var,
    const gpu_tensor& cv2_weight, const gpu_tensor& cv2_bias,
    const gpu_tensor& cv2_gamma, ..., const gpu_tensor& cv2_var,
    // 新增：GPU状态输出
    block_gpu_state& gpu_state,
    float bn_epsilon = 1e-5f)
{
    // 保存输入到GPU状态（不download）
    gpu_state.input = input_gpu;  // 引用/拷贝GPU tensor元数据

    // CV1 forward（GPU）
    auto cv1_out = cv1_->forward_gpu_resident(input_gpu, ...);
    gpu_state.cv1_output = cv1_out.value();  // 保存GPU引用

    // CV2 forward（GPU）
    auto cv2_out = cv2_->forward_gpu_resident(cv1_out.value(), ...);
    gpu_state.cv2_output = cv2_out.value();

    // Residual（GPU上执行）
    if (shortcut_) {
        // 使用elementwise_add shader: output = cv2_out + input * alpha
        auto result = dispatcher.dispatch_elementwise_add_gpu(
            cv2_out.value(), input_gpu, residual_alpha_);
        gpu_state.has_shortcut = true;
        return result;
    }
    gpu_state.has_shortcut = false;
    return cv2_out;
}
```

### Step 1.3: 重写c2f_layer::forward_gpu_resident

将`c2f_layer.h:600-734`的C2F forward改为：

- 不再download cv1 output（删除line 639-642）
- 不再download每个block output（删除line 683-689）
- 不再download cv2 output（删除line 725-728）
- Split/Concat在CPU上执行（这是不可避免的，因为需要重排内存布局）
- 但只在split/concat边界做download/upload，不在每个conv后做
- 所有GPU tensor保存到`gpu_forward_state`

关键变更：
```cpp
result<gpu_tensor> forward_gpu_resident(
    const gpu_tensor& input_gpu, int batch_size,
    gpu_forward_dispatcher& dispatcher,
    const std::vector<gpu_tensor>& all_weights, ...)
{
    gpu_forward_state fwd_state;

    // CV1 forward（GPU）— 不download
    auto cv1_out = cv1_->forward_gpu_resident(input_gpu, ...);
    fwd_state.cv1_output = cv1_out.value();

    // Download cv1 output only for CPU split（不可避免）
    std::vector<float> cv1_cpu;
    dispatcher.download_tensor(cv1_out.value(), cv1_cpu);

    // Split + Bottleneck blocks
    for (int bi = 0; bi < n_blocks_; ++bi) {
        // Upload current到GPU
        auto current_gpu = dispatcher.upload_tensor(current);

        // Block forward（GPU）— 不download内部conv结果
        block_gpu_state block_state;
        auto block_result = blocks_[bi].forward_gpu_resident(
            current_gpu.value(), ..., block_state);

        fwd_state.blocks.push_back(std::move(block_state));

        // 只download block最终输出用于CPU concat
        std::vector<float> block_cpu;
        dispatcher.download_tensor(block_result.value(), block_cpu);
        block_outputs.push_back(block_cpu);
        current = block_cpu;
    }

    // CPU concat → Upload到GPU
    // ...（现有concat逻辑不变）

    // CV2 forward（GPU）— 不download
    auto cv2_out = cv2_->forward_gpu_resident(concat_gpu.value(), ...);
    fwd_state.cv2_output = cv2_out.value();
    fwd_state.output = cv2_out.value();

    // 保存GPU状态供backward使用
    gpu_forward_states_[current_layer_idx_] = std::move(fwd_state);

    // 最终结果仍然download到CPU（给saved_layer_outputs_用）
    // 但这是最后一次download，不是每个conv都download
    std::vector<float> out_cpu;
    dispatcher.download_tensor(cv2_out.value(), out_cpu);
    return cv2_out;
}
```

### Step 1.4: 验证

- 编译通过（`cmake --build`）
- 运行`test_yolov8`，GL forward输出与CPU数值一致（tolerance 1e-4）
- 确认传输次数从~56降到~10（每个C2F只在split/concat边界传输）

### Step 1.5: 提交

```bash
git add include/AI/network/Compatible/yolov8/layers/c2f_layer.h
git commit -m "refactor: C2F forward_gpu_resident_v2 消除中间download — GPU状态保存到gpu_forward_state"
```

---

## Task 2: C2F backward GPU化 — 核心优化

**目标：** 实现`c2f_layer::backward_gpu`，将C2F内部所有conv的backward在GPU上执行，中间梯度保持在GPU。

### Step 2.1: 在gpu_backward_dispatcher中添加分解式backward辅助方法

在`gpu_backward_dispatcher.h`中添加新方法（private或public均可）：

```cpp
// 分解式conv backward：分别执行BN backward → Activation backward → Conv backward
// 中间结果保持在GPU上，返回grad_input GPU tensor
result<gpu_tensor> dispatch_conv_backward_decomposed_gpu(
    const gpu_tensor& input,      // forward input（GPU）
    const gpu_tensor& weights,    // conv weights（GPU）
    const gpu_tensor& grad_output, // upstream gradient（GPU）
    // BN参数
    const gpu_tensor& gamma,
    const gpu_tensor& mean,
    const gpu_tensor& var,
    // 卷积参数
    int batch, int in_channels, int out_channels,
    int height, int width, int kernel_size, int stride, int padding,
    int out_height, int out_width,
    int act_type,  // 激活类型（CPU枚举：0=RELU,1=SIGMOID,2=TANH,3=LEAKY,5=SWISH）
    float bn_epsilon,
    // 输出
    gpu_tensor& grad_input_out,   // 返回给上游的梯度（GPU）
    gpu_tensor& grad_weights_out, // 权重梯度（GPU）— 供CPU momentum更新
    gpu_tensor& grad_bias_out)    // 偏置梯度（GPU）— 供CPU momentum更新
{
    // 1. BN backward: grad_output → grad_bn_output + grad_gamma + grad_beta
    gpu_tensor grad_bn_out;
    auto bn_r = dispatch_bn_backward_gpu(input, grad_output, gamma, mean, var,
                                          batch, out_channels, height * width,
                                          bn_epsilon, grad_bn_out);
    if (!bn_r.ok()) return bn_r.error();

    // 2. Activation backward: grad_bn_out → grad_act_out
    gpu_tensor grad_act_out;
    auto act_r = dispatch_activation_backward_gpu(input, grad_bn_out, act_type,
                                                   batch * out_channels * height * width,
                                                   grad_act_out);
    if (!act_r.ok()) return act_r.error();

    // 3. Conv backward (纯GEMM，不含BN/Activation): grad_act_out → grad_input + grad_weights + grad_bias
    auto conv_r = dispatch_conv2d_backward_gpu(input, weights, grad_act_out,
                                                batch, in_channels, out_channels,
                                                height, width, kernel_size, stride, padding,
                                                out_height, out_width);
    if (!conv_r.ok()) return conv_r.error();

    grad_input_out = std::move(conv_r.value().grad_input);
    grad_weights_out = std::move(conv_r.value().grad_weights);
    grad_bias_out = std::move(conv_r.value().grad_bias);
    return result<void>::success();
}
```

注意：需要确认`dispatch_bn_backward_gpu`和`dispatch_activation_backward_gpu`是否存在GPU-resident版本。如果不存在，需要先添加（见Task 2.1a）。

### Step 2.1a: 添加BN/Activation backward GPU-resident版本（如需要）

检查`gpu_backward_dispatcher.h`中现有方法：

- `dispatch_batchnorm_backward` (line 841) — 非GPU-resident，内部做upload/download
- `dispatch_activation_backward` (line 787) — 非GPU-resident
- `dispatch_activation_backward_gpu` (line 1113) — GPU-resident版本已存在
- `dispatch_bn_backward_gpu` — 需要检查是否存在

如果BN backward没有GPU-resident版本，添加：

```cpp
result<gpu_tensor> dispatch_bn_backward_gpu(
    const gpu_tensor& input,
    const gpu_tensor& grad_output,
    const gpu_tensor& gamma,
    const gpu_tensor& mean,
    const gpu_tensor& var,
    int batch, int channels, int spatial_size,
    float epsilon,
    gpu_tensor& grad_input_out)
{
    // 分配grad_input GPU buffer
    gpu_tensor grad_in = device_mgr_->create_buffer(input.host_data.size());
    // 执行BN backward shader（复用现有shader代码）
    // ...
    grad_input_out = std::move(grad_in);
    return result<void>::success();
}
```

### Step 2.2: 实现c2f_layer::backward_gpu

在`c2f_layer.h`中添加新方法：

```cpp
// GPU backward：所有内部conv在GPU上backward，中间梯度不下载
// grad_output_gpu: 上游梯度（GPU tensor）
// 返回: grad_input（GPU tensor）+ 所有internal conv的grad_weights/grad_bias（CPU，供momentum更新）
struct backward_gpu_result {
    gpu_tensor grad_input;  // 给上游层的梯度（GPU）
    // 每个internal conv的梯度（CPU，已经download）
    struct conv_grad {
        std::vector<float> grad_weights;
        std::vector<float> grad_bias;
    };
    std::vector<conv_grad> conv_grads; // 顺序: cv1, block0.cv1, block0.cv2, ..., cv2
};

result<backward_gpu_result> backward_gpu(
    const gpu_tensor& grad_output_gpu,
    const gpu_forward_state& fwd_state,
    gpu_backward_dispatcher& bwd_disp,
    int batch_size)
{
    backward_gpu_result result;
    int hidden_channels = out_channels_ * expansion_;
    int spatial_size = input_height_ * input_width_;

    // === 阶段1: CV2 backward ===
    // grad_output → grad_concat
    gpu_tensor grad_concat_gpu;
    {
        auto r = bwd_disp.dispatch_conv_backward_decomposed_gpu(
            fwd_state.cv2_input,    // cv2 forward input = concat输出
            cv2_weights_gpu_,       // cv2权重（GPU缓存）
            grad_output_gpu,
            cv2_gamma_gpu_, cv2_mean_gpu_, cv2_var_gpu_,
            batch_size, out_channels_, out_channels_,
            input_height_, input_width_,
            input_height_, input_width_, // kernel_size, stride, padding for 1x1 conv
            1, 1, 0,
            static_cast<int>(cv2_->act_type), bn_epsilon_,
            grad_concat_gpu,        // 输出: grad_concat（GPU）
            result.conv_grads[cv2_idx].grad_weights,  // 需要download
            result.conv_grads[cv2_idx].grad_bias);
        if (!r.ok()) return r.error();
    }

    // === 阶段2: Split grad_concat → parts（CPU download，不可避免） ===
    // 因为需要按通道维度重排梯度
    std::vector<float> grad_concat_cpu;
    bwd_disp.download_tensor(grad_concat_gpu, grad_concat_cpu);

    // 拆分为split_a, split_b, block_grads（同CPU backward逻辑）
    // ...

    // === 阶段3: Bottleneck blocks backward（逆序，GPU） ===
    gpu_tensor grad_current_gpu;  // 当前累积梯度
    // 从split_b + block_grads最后一个开始

    for (int bi = n_blocks_ - 1; bi >= 0; --bi) {
        // 将当前梯度upload到GPU
        auto grad_current = bwd_disp.upload_tensor(grad_current_for_block);

        // Block backward（GPU）
        // block内部：cv2 backward → activation backward → conv backward
        //           → residual add backward → cv1 backward → activation backward → conv backward
        auto block_r = blocks_[bi].backward_gpu(
            grad_current.value(), fwd_state.blocks[bi],
            bwd_disp, batch_size);
        if (!block_r.ok()) return block_r.error();

        // block_r.grad_input 是给block输入的梯度（GPU）
        // 需要与上一个block的梯度累加（residual connection）
        // ...

        // Download block的grad_weights/grad_bias
        // ...
    }

    // === 阶段4: CV1 backward ===
    // 合并split_a梯度 + block 0的grad_input
    auto grad_cv1_out = bwd_disp.upload_tensor(merged_grad_for_cv1);

    gpu_tensor grad_input_gpu;
    {
        auto r = bwd_disp.dispatch_conv_backward_decomposed_gpu(
            fwd_state.cv1_input,
            cv1_weights_gpu_,
            grad_cv1_out,
            cv1_gamma_gpu_, cv1_mean_gpu_, cv1_var_gpu_,
            batch_size, in_channels_, out_channels_,
            input_height_, input_width_,
            input_height_, input_width_,
            1, 1, 0,
            static_cast<int>(cv1_->act_type), bn_epsilon_,
            grad_input_gpu,
            result.conv_grads[cv1_idx].grad_weights,
            result.conv_grads[cv1_idx].grad_bias);
        if (!r.ok()) return r.error();
    }

    result.grad_input = std::move(grad_input_gpu);
    return result;
}
```

### Step 2.3: bottleneck_block添加backward_gpu方法

类似C2F，为`bottleneck_block`添加`backward_gpu`：

```cpp
result<block_backward_gpu_result> backward_gpu(
    const gpu_tensor& grad_output_gpu,
    const block_gpu_state& fwd_state,
    gpu_backward_dispatcher& bwd_disp,
    int batch_size)
{
    block_backward_gpu_result result;

    // 1. 如果有shortcut: grad += alpha * grad_output（GPU elementwise）
    gpu_tensor grad_cv2;
    if (fwd_state.has_shortcut) {
        grad_cv2 = bwd_disp.dispatch_elementwise_add_backward_gpu(
            grad_output_gpu, alpha_);
    } else {
        grad_cv2 = grad_output_gpu;
    }

    // 2. CV2 backward（GPU decomposed）
    gpu_tensor grad_cv1_out;
    auto cv2_r = bwd_disp.dispatch_conv_backward_decomposed_gpu(
        fwd_state.cv2_input, cv2_weights_gpu_, grad_cv2,
        cv2_bn_params..., conv_params...,
        grad_cv1_out, result.cv2_grad_w, result.cv2_grad_b);

    // 3. CV1 backward（GPU decomposed）
    gpu_tensor grad_input;
    auto cv1_r = bwd_disp.dispatch_conv_backward_decomposed_gpu(
        fwd_state.cv1_input, cv1_weights_gpu_, grad_cv1_out,
        cv1_bn_params..., conv_params...,
        grad_input, result.cv1_grad_w, result.cv1_grad_b);

    result.grad_input = std::move(grad_input);
    return result;
}
```

### Step 2.4: 验证C2F backward GPU正确性

- 编译通过
- 运行test_yolov8，对比C2F backward GPU输出与CPU输出（tolerance 1e-3）
- 验证梯度范数一致

### Step 2.5: 提交

```bash
git add include/AI/network/Compatible/yolov8/layers/c2f_layer.h include/AI/network/gpu/gpu_backward_dispatcher.h
git commit -m "feat: C2F backward GPU化 — 分解式backward，中间梯度保持GPU"
```

---

## Task 3: SPPF backward GPU化

**目标：** SPPF的backward也在GPU上执行，消除重跑forward_cpu的开销。

### Step 3.1: SPPF添加gpu_forward_state

在`sppf_layer.h`中添加：

```cpp
struct gpu_forward_state {
    gpu_tensor cv1_input;
    gpu_tensor cv1_output;
    gpu_tensor pool1_output;
    gpu_tensor pool2_output;
    gpu_tensor pool3_output;
    gpu_tensor concat_output;  // 4路拼接结果
    gpu_tensor cv2_output;
};
```

### Step 3.2: SPPF forward_gpu_resident_v2

重写SPPF的forward，保持所有中间结果在GPU：
- CV1 forward（GPU）
- MaxPool x3（GPU）— 已有`dispatch_maxpool_forward_gpu`
- Concat 4路（GPU）— 已有`dispatch_concat2_forward_gpu`
- CV2 forward（GPU）
- 所有中间tensor保存到`gpu_forward_state`
- 只在最终输出download一次

### Step 3.3: SPPF backward_gpu

```cpp
result<gpu_tensor> backward_gpu(
    const gpu_tensor& grad_output_gpu,
    const gpu_forward_state& fwd_state,
    gpu_backward_dispatcher& bwd_disp,
    int batch_size)
{
    // 1. CV2 backward（GPU decomposed）
    gpu_tensor grad_concat;
    bwd_disp.dispatch_conv_backward_decomposed_gpu(
        fwd_state.concat_output, cv2_weights_, grad_output_gpu, ...,
        grad_concat, cv2_grad_w, cv2_grad_b);

    // 2. Split grad_concat → 4份（CPU download，不可避免）
    std::vector<float> grad_concat_cpu;
    bwd_disp.download_tensor(grad_concat, grad_concat_cpu);
    // 拆分为grad_cv1_out, grad_pool1, grad_pool2, grad_pool3

    // 3. MaxPool backward x3（GPU）
    // pool3 → pool2
    auto grad_pool3_gpu = bwd_disp.upload_tensor(grad_pool3);
    auto grad_pool2_from3 = bwd_disp.dispatch_maxpool_backward_gpu(
        fwd_state.pool2_output, grad_pool3_gpu, ...);
    // pool2 → pool1
    // pool1 → cv1

    // 4. CV1 backward（GPU decomposed）
    // ...

    return grad_input_gpu;
}
```

### Step 3.4: 验证 + 提交

```bash
git add include/AI/network/Compatible/yolov8/layers/sppf_layer.h
git commit -m "feat: SPPF backward GPU化 — 消除forward_cpu重跑"
```

---

## Task 4: yolov8_network集成GPU backward路径

**目标：** 修改`backward_sequential`和`forward_gpu_sequential`，使用新的GPU backward接口。

### Step 4.1: backward_sequential中C2F/SPPF使用GPU backward

修改`yolov8_network.h:2843-2892`的C2F/SPPF case：

```cpp
case layer_type::C2F: {
    auto c2f = std::static_pointer_cast<layers::c2f_layer>(layer.layer_ptr);
    aligned_vector<float> dout = collect_backward_gradient(li, batch_size);
    clip_gradient_inplace(dout);

    if (use_gpu_backward()) {
        // 尝试GPU backward
        auto& gpu_mgr = compatible_gpu_manager::instance();
        auto& bwd_disp = gpu_mgr.get_backward_dispatcher();

        // 获取C2F的GPU前向状态
        auto& fwd_state = c2f_gpu_fwd_states_[li];

        // Upload grad_output到GPU
        auto grad_gpu = bwd_disp.create_and_upload_cached(
            std::vector<float>(dout.begin(), dout.end()));

        auto gpu_result = c2f->backward_gpu(grad_gpu.value(), fwd_state, bwd_disp, batch_size);
        if (gpu_result.ok()) {
            // Download grad_input到CPU（给上游层用）
            std::vector<float> grad_input_cpu;
            bwd_disp.download_tensor(gpu_result.value().grad_input, grad_input_cpu);
            aligned_vector<float> grad_input(grad_input_cpu.begin(), grad_input_cpu.end());
            clip_gradient_inplace(grad_input);

            // Download grad_weights/grad_bias并累加到层
            for (size_t k = 0; k < gpu_result.value().conv_grads.size(); ++k) {
                // 累加到对应conv的dw/db
            }

            route_gradient_to_prereqs(li, batch_size, grad_input);
            break;
        }
        print(MES::_war, "[backward_seq] C2F[{}] GPU backward失败, 回退CPU", li);
    }

    // CPU回退（现有代码不变）
    aligned_vector<float> grad_input;
    c2f->backward(dout, grad_input, batch_size);
    clip_gradient_inplace(grad_input);
    route_gradient_to_prereqs(li, batch_size, grad_input);
    break;
}
```

SPPF类似处理。

### Step 4.2: forward_gpu_sequential中保存GPU forward状态

修改`yolov8_network.h:2318-2382`的C2F forward分支：

```cpp
case layer_type::C2F: {
    auto c2f = std::static_pointer_cast<layers::c2f_layer>(layer.layer_ptr);
    // ... 现有权重缓存逻辑不变 ...

    auto result = c2f->forward_gpu_resident_v2(
        input_gpu.value(), batch_size, fwd_disp,
        ws_set.weights, ws_set.biases, ...);
    if (result.ok()) {
        // 保存GPU forward状态供backward使用
        c2f_gpu_fwd_states_[li] = c2f->get_gpu_forward_state();

        std::vector<float> out_cpu;
        fwd_disp.download_tensor(result.value(), out_cpu);
        layer_output.assign(out_cpu.begin(), out_cpu.end());
        break;
    }
    // ... CPU回退不变 ...
}
```

### Step 4.3: 清理逻辑

在`backward_sequential`末尾添加`c2f_gpu_fwd_states_.clear()`和`sppf_gpu_fwd_states_.clear()`。

### Step 4.4: 验证 + 提交

```bash
git add include/AI/network/Compatible/yolov8/yolov8_network.h
git commit -m "feat: yolov8_network集成C2F/SPPF GPU backward路径"
```

---

## Task 5: 端到端训练验证

**目标：** 验证GL训练在修复后能正确收敛，性能超过CPU。

### Step 5.1: 正确性验证

运行`test_yolov8`训练50轮，对比：
- GL backward GPU loss曲线 vs CPU loss曲线
- 最终mAP对比
- 数值容差：loss差 < 1%

### Step 5.2: 性能基准测试

对比4-batch训练时间：
- CPU forward+backward+update: baseline
- GL forward+backward+update (优化后): 预期 > 1.5x加速
- 记录传输次数（通过诊断日志）

### Step 5.3: 更新CONTEXT.md和CHANGELOG.md

记录优化成果。

### Step 5.4: 提交

```bash
git add -A
git commit -m "perf: GL训练C2F/SPPF backward GPU化 — 传输次数从~103降到~15"
```

---

## 风险与缓解

| 风险 | 影响 | 缓解 |
|------|------|------|
| BN backward shader公式与CPU不一致 | 梯度错误→不收敛 | Task 2.4数值对比验证，以CPU为准 |
| GPU内存不足（保存太多GPU tensor） | 运行时错误 | 只保存backward必需的tensor，及时释放 |
| Decomposed backward比fused慢 | 性能不达标 | 先实现decomposed，后续可优化为fused shader |
| SPPF pool backward GPU正确性 | 数值偏差 | 复用已有的`dispatch_maxpool_backward_gpu` |
| CPU路径意外被修改 | 回归 | 每个task都验证CPU路径不变 |
