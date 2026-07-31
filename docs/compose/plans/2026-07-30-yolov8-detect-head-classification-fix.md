# YOLOv8 Detect Head 分类/回归卷积头修复计划

> **For agentic workers:** REQUIRED SUB-SKILL: Use compose:subagent (recommended) or compose:execute to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 在 detect_head 中添加标准 YOLOv8 的 cv2（回归）和 cv3（分类）1x1 卷积头，确保分类 logit 有独立的可学习投影层，修复所有分类置信度卡在0.5的问题。

**Architecture:** Detect 头从纯透传拼接改为包含 cv2（reg_max*4 通道，无激活）和 cv3（num_classes 通道，无激活）的标准 YOLOv8 结构。分类 logit 不再经过 ReLU，梯度可自由回传。支持通道级并行。

**Tech Stack:** C++20, conv2d_layer, dag_scheduler, thread::pool

## Global Constraints

- MSVC /W3 零警告
- 全中文注释
- 保持向后兼容：推理路径不受影响
- 并行加速：cv2/cv3 forward 使用通道级切片并行（scheduler.submit_intra）
- 新增代码遵循现有代码风格（snake_case, 4空格缩进）

---

## 文件结构

| 文件 | 操作 | 职责 |
|------|------|------|
| `include/AI/network/Compatible/yolov8/layers/detect_head.h` | 修改 | 添加 cv2/cv3 卷积头，更新 forward/backward |
| `include/AI/network/Compatible/yolov8/yolov8_network.h` | 修改 | 更新 weight_update_dag 处理 DETECT 参数；更新 backward_dag 路由；更新 build_from_config |

---

### Task 1: detect_head 添加 cv2/cv3 卷积层成员

**Covers:** Detect 头架构修复

**Files:**
- Modify: `include/AI/network/Compatible/yolov8/layers/detect_head.h:68-78` (构造函数)
- Modify: `include/AI/network/Compatible/yolov8/layers/detect_head.h:1690-1696` (private 成员)

**Interfaces:**
- Consumes: detect_config (已有)
- Produces: cv2_ (回归头), cv3_ (分类头) conv2d_layer 指针

- [ ] **Step 1: 修改构造函数，创建 cv2/cv3 卷积层**

在 `detect_head` 构造函数中，根据 input_shapes_ 延迟创建 cv2/cv3（需要知道输入通道数）。添加 `init_conv_heads()` 方法，在 `set_input_shapes()` 被调用时初始化。

```cpp
// 在 detect_head 类 public 区域添加：
void init_conv_heads() {
    if (input_shapes_.empty() || conv_heads_initialized_) return;
    int in_ch = std::get<0>(input_shapes_[0]);  // 所有尺度通道数相同
    int reg_out = config_.reg_max * 4;
    int cls_out = config_.num_classes;
    
    // cv2: 回归头 (1x1 conv, 无激活, 无BN)
    cv2_ = std::make_unique<AI::network::layers::conv2d_layer>(
        in_ch, reg_out, 1, 1, 0, AI::network::core::_LINEAR);
    cv2_->set_input_shape(std::get<1>(input_shapes_[0]), std::get<2>(input_shapes_[0]));
    cv2_->init_weights();
    
    // cv3: 分类头 (1x1 conv, 无激活, 无BN)
    cv3_ = std::make_unique<AI::network::layers::conv2d_layer>(
        in_ch, cls_out, 1, 1, 0, AI::network::core::_LINEAR);
    cv3_->set_input_shape(std::get<1>(input_shapes_[0]), std::get<2>(input_shapes_[0]));
    cv3_->init_weights();
    
    conv_heads_initialized_ = true;
}
```

- [ ] **Step 2: 修改 set_input_shapes 调用 init_conv_heads**

```cpp
void set_input_shapes(const std::vector<std::tuple<int, int, int>>& shapes) {
    input_shapes_ = shapes;
    init_conv_heads();  // 输入形状确定后初始化卷积头
}
```

- [ ] **Step 3: 添加 private 成员变量**

在 `private:` 区域添加：
```cpp
std::unique_ptr<AI::network::layers::conv2d_layer> cv2_;  // 回归头
std::unique_ptr<AI::network::layers::conv2d_layer> cv3_;  // 分类头
bool conv_heads_initialized_ = false;
```

- [ ] **Step 4: 添加 accessor 方法**

```cpp
AI::network::layers::conv2d_layer* get_cv2() { return cv2_.get(); }
AI::network::layers::conv2d_layer* get_cv3() { return cv3_.get(); }
const AI::network::layers::conv2d_layer* get_cv2() const { return cv2_.get(); }
const AI::network::layers::conv2d_layer* get_cv3() const { return cv3_.get(); }
bool has_conv_heads() const { return conv_heads_initialized_; }
```

- [ ] **Step 5: Commit**

```bash
git add include/AI/network/Compatible/yolov8/layers/detect_head.h
git commit -m "feat(detect_head): 添加 cv2/cv3 分类回归卷积头成员"
```

---

### Task 2: detect_head forward 训练模式使用 cv2/cv3

**Covers:** Detect 头前向传播修复

**Files:**
- Modify: `include/AI/network/Compatible/yolov8/layers/detect_head.h:443-454` (forward_training)
- Modify: `include/AI/network/Compatible/yolov8/layers/detect_head.h:91-109` (forward_batch_slice)

**Interfaces:**
- Consumes: feature_maps (C2f 输出), cv2_, cv3_
- Produces: output (拼接 [cv2(fm), cv3(fm)] per scale)

- [ ] **Step 1: 修改 forward_training 使用 cv2/cv3**

```cpp
void forward_training(
    const std::vector<std::vector<float>>& feature_maps,
    std::vector<float>& output,
    int batch_size
) {
    output.clear();
    if (!conv_heads_initialized_ || !cv2_ || !cv3_) {
        // 回退：旧行为（纯拼接）
        for (const auto& fm : feature_maps) {
            output.insert(output.end(), fm.begin(), fm.end());
        }
        return;
    }
    
    // 对每个尺度的特征图分别应用 cv2 和 cv3
    for (const auto& fm : feature_maps) {
        int elements_per_batch = static_cast<int>(fm.size()) / batch_size;
        int c = std::get<0>(input_shapes_[0]);
        int h = std::get<1>(input_shapes_[0]);
        int w = std::get<2>(input_shapes_[0]);
        int spatial = h * w;
        
        // cv2: 回归头输出 [batch, reg_max*4, H, W]
        std::vector<float> reg_out(batch_size * cv2_->out_channels * spatial);
        cv2_->forward(const_cast<std::vector<float>&>(fm), batch_size);
        reg_out = cv2_->output;
        
        // cv3: 分类头输出 [batch, num_classes, H, W]
        std::vector<float> cls_out(batch_size * cv3_->out_channels * spatial);
        cv3_->forward(const_cast<std::vector<float>&>(fm), batch_size);
        cls_out = cv3_->output;
        
        // 拼接：[reg_out, cls_out] for each batch sample
        for (int b = 0; b < batch_size; ++b) {
            const float* reg_ptr = reg_out.data() + b * cv2_->out_channels * spatial;
            const float* cls_ptr = cls_out.data() + b * cv3_->out_channels * spatial;
            output.insert(output.end(), reg_ptr, reg_ptr + cv2_->out_channels * spatial);
            output.insert(output.end(), cls_ptr, cls_ptr + cv3_->out_channels * spatial);
        }
    }
}
```

- [ ] **Step 2: 修改 forward_batch_slice 使用 cv2/cv3**

```cpp
void forward_batch_slice(
    const std::vector<std::vector<float>>& feature_maps,
    std::vector<float>& output,
    int batch_size, int b0, int b1
) {
    assert(b0 >= 0 && b1 <= batch_size && b0 < b1);
    output.clear();
    
    if (!conv_heads_initialized_ || !cv2_ || !cv3_) {
        // 回退：旧行为
        for (const auto& fm : feature_maps) {
            int elements_per_batch = static_cast<int>(fm.size()) / batch_size;
            const float* src = fm.data() + static_cast<size_t>(b0) * elements_per_batch;
            int slice_size = (b1 - b0) * elements_per_batch;
            output.insert(output.end(), src, src + slice_size);
        }
        return;
    }
    
    int h = std::get<1>(input_shapes_[0]);
    int w = std::get<2>(input_shapes_[0]);
    int spatial = h * w;
    int slice_bs = b1 - b0;
    
    for (const auto& fm : feature_maps) {
        int elements_per_batch = static_cast<int>(fm.size()) / batch_size;
        
        // 提取 [b0, b1) 范围的输入
        std::vector<float> slice_input(fm.data() + b0 * elements_per_batch,
                                       fm.data() + b1 * elements_per_batch);
        
        // cv2 forward (slice_bs 个样本)
        cv2_->forward(slice_input, slice_bs);
        std::vector<float> reg_out = cv2_->output;
        
        // cv3 forward (slice_bs 个样本)
        cv3_->forward(slice_input, slice_bs);
        std::vector<float> cls_out = cv3_->output;
        
        // 拼接输出
        for (int b = 0; b < slice_bs; ++b) {
            const float* reg_ptr = reg_out.data() + b * cv2_->out_channels * spatial;
            const float* cls_ptr = cls_out.data() + b * cv3_->out_channels * spatial;
            output.insert(output.end(), reg_ptr, reg_ptr + cv2_->out_channels * spatial);
            output.insert(output.end(), cls_ptr, cls_ptr + cv3_->out_channels * spatial);
        }
    }
}
```

- [ ] **Step 3: Commit**

```bash
git add include/AI/network/Compatible/yolov8/layers/detect_head.h
git commit -m "feat(detect_head): forward 训练模式使用 cv2/cv3 卷积头"
```

---

### Task 3: detect_head backward 通过 cv2/cv3 回传梯度

**Covers:** Detect 头反向传播修复

**Files:**
- Modify: `include/AI/network/Compatible/yolov8/layers/detect_head.h:460-499` (backward)

**Interfaces:**
- Consumes: grad_output (损失梯度)
- Produces: grad_inputs (路由到 C2f 层的梯度), cv2_->dw/db, cv3_->dw/db

- [ ] **Step 1: 修改 backward 通过 cv2/cv3 反向传播**

```cpp
void backward(const std::vector<float>& grad_output,
              std::vector<std::vector<float>>& grad_inputs,
              int batch_size) {
    grad_inputs.resize(input_shapes_.size());
    
    if (!conv_heads_initialized_ || !cv2_ || !cv3_) {
        // 回退：旧行为（纯梯度路由）
        // ... 原有代码 ...
        return;
    }
    
    // 计算每个 scale 的大小
    std::vector<size_t> scale_sizes(input_shapes_.size());
    size_t per_sample_total = 0;
    for (size_t i = 0; i < input_shapes_.size(); ++i) {
        int c = std::get<0>(input_shapes_[i]);
        int h = std::get<1>(input_shapes_[i]);
        int w = std::get<2>(input_shapes_[i]);
        scale_sizes[i] = static_cast<size_t>(c) * h * w;
        per_sample_total += scale_sizes[i];
    }
    
    // 分配输出缓冲区
    for (size_t i = 0; i < input_shapes_.size(); ++i) {
        grad_inputs[i].resize(static_cast<size_t>(batch_size) * scale_sizes[i], 0.0f);
    }
    
    // 对每个 sample 和 scale，分离 reg/cls 梯度，通过 cv2/cv3 反向传播
    for (int b = 0; b < batch_size; ++b) {
        size_t sample_offset = static_cast<size_t>(b) * per_sample_total;
        
        for (size_t si = 0; si < input_shapes_.size(); ++si) {
            // 计算该 scale 在 grad_output 中的偏移
            size_t src_start = sample_offset;
            for (size_t k = 0; k < si; ++k) src_start += scale_sizes[k];
            
            int c = std::get<0>(input_shapes_[si]);
            int h = std::get<1>(input_shapes_[si]);
            int w = std::get<2>(input_shapes_[si]);
            int spatial = h * w;
            int reg_ch = cv2_->out_channels;  // reg_max * 4
            int cls_ch = cv3_->out_channels;  // num_classes
            
            // 分离 reg 和 cls 梯度
            std::vector<float> reg_grad(reg_ch * spatial);
            std::vector<float> cls_grad(cls_ch * spatial);
            
            const float* src = grad_output.data() + src_start;
            for (int ch = 0; ch < reg_ch; ++ch) {
                std::copy(src + ch * spatial, src + (ch + 1) * spatial,
                         reg_grad.data() + ch * spatial);
            }
            for (int ch = 0; ch < cls_ch; ++ch) {
                std::copy(src + (reg_ch + ch) * spatial, src + (reg_ch + ch + 1) * spatial,
                         cls_grad.data() + ch * spatial);
            }
            
            // cv2 backward (回归头)
            std::vector<float> reg_input_grad;
            cv2_->backward(reg_grad, &reg_input_grad, 1);
            
            // cv3 backward (分类头)
            std::vector<float> cls_input_grad;
            cv3_->backward(cls_grad, &cls_input_grad, 1);
            
            // 累加到 grad_inputs[si]
            float* dst = grad_inputs[si].data() + b * scale_sizes[si];
            for (size_t i = 0; i < reg_input_grad.size(); ++i) {
                dst[i] += reg_input_grad[i];
            }
            for (size_t i = 0; i < cls_input_grad.size(); ++i) {
                dst[i] += cls_input_grad[i];
            }
        }
    }
}
```

- [ ] **Step 2: Commit**

```bash
git add include/AI/network/Compatible/yolov8/layers/detect_head.h
git commit -m "feat(detect_head): backward 通过 cv2/cv3 卷积头回传梯度"
```

---

### Task 4: detect_head 添加权重收集/更新方法

**Covers:** Detect 头权重更新支持

**Files:**
- Modify: `include/AI/network/Compatible/yolov8/layers/detect_head.h` (public 方法)

**Interfaces:**
- Consumes: cv2_, cv3_
- Produces: collect_parameters(), apply_momentum_update(), get_total_param_count()

- [ ] **Step 1: 添加权重管理方法**

```cpp
// 收集所有可训练参数
void collect_parameters(std::vector<float>& out) const {
    if (cv2_) {
        out.insert(out.end(), cv2_->weights.begin(), cv2_->weights.end());
        out.insert(out.end(), cv2_->bias.begin(), cv2_->bias.end());
    }
    if (cv3_) {
        out.insert(out.end(), cv3_->weights.begin(), cv3_->weights.end());
        out.insert(out.end(), cv3_->bias.begin(), cv3_->bias.end());
    }
}

// 获取总参数量
size_t get_total_param_count() const {
    size_t count = 0;
    if (cv2_) count += cv2_->weights.size() + cv2_->bias.size();
    if (cv3_) count += cv3_->weights.size() + cv3_->bias.size();
    return count;
}

// Momentum 权重更新
void apply_momentum_update(float learning_rate, float momentum, float weight_decay,
                           std::vector<float>& velocity_w, std::vector<float>& velocity_b) {
    if (!cv2_ || !cv3_) return;
    
    auto update_conv = [&](AI::network::layers::conv2d_layer* conv,
                          size_t& vw_offset, size_t& vb_offset) {
        // 权重更新: v = mom*v + dw + wd*w; w -= lr*v
        for (size_t i = 0; i < conv->weights.size(); ++i) {
            velocity_w[vw_offset + i] = momentum * velocity_w[vw_offset + i]
                                       + conv->dw[i] + weight_decay * conv->weights[i];
            conv->weights[i] -= learning_rate * velocity_w[vw_offset + i];
            conv->weights[i] = std::clamp(conv->weights[i], -10.0f, 10.0f);
        }
        vw_offset += conv->weights.size();
        
        // 偏置更新: v = mom*v + db; b -= lr*v
        for (size_t i = 0; i < conv->bias.size(); ++i) {
            velocity_b[vb_offset + i] = momentum * velocity_b[vb_offset + i] + conv->db[i];
            conv->bias[i] -= learning_rate * velocity_b[vb_offset + i];
            conv->bias[i] = std::clamp(conv->bias[i], -10.0f, 10.0f);
        }
        vb_offset += conv->bias.size();
    };
    
    size_t vw_off = 0, vb_off = 0;
    update_conv(cv2_.get(), vw_off, vb_off);
    update_conv(cv3_.get(), vw_off, vb_off);
}
```

- [ ] **Step 2: Commit**

```bash
git add include/AI/network/Compatible/yolov8/layers/detect_head.h
git commit -m "feat(detect_head): 添加权重收集和 momentum 更新方法"
```

---

### Task 5: yolov8_network weight_update_dag 处理 DETECT 层参数

**Covers:** Detect 头权重更新集成

**Files:**
- Modify: `include/AI/network/Compatible/yolov8/yolov8_network.h:2132-2320` (weight_update_dag)
- Modify: `include/AI/network/Compatible/yolov8/yolov8_network.h:2226-2248` (velocity 初始化)

**Interfaces:**
- Consumes: detect_head::get_total_param_count(), apply_momentum_update()
- Produces: DETECT 层权重正确更新

- [ ] **Step 1: 修改 velocity 初始化，包含 DETECT 层**

在 `weight_update_dag()` 的 velocity 初始化循环中（约 line 2230），添加 DETECT 层处理：

```cpp
} else if (lyr.type == layer_type::DETECT) {
    auto detect = std::static_pointer_cast<layers::detect_head>(lyr.layer_ptr);
    if (detect->has_conv_heads()) {
        size_t total = detect->get_total_param_count();
        velocity_w_[wi].resize(total, 0.0f);
        velocity_b_[wi].resize(total, 0.0f);
    }
}
```

- [ ] **Step 2: 修改 DAG 节点注册，处理 DETECT 层**

在 `weight_update_dag()` 的 switch 语句中（约 line 2256），将 DETECT 从 default 分离出来：

```cpp
case layer_type::DETECT: {
    auto detect = std::static_pointer_cast<layers::detect_head>(lyr.layer_ptr);
    if (detect->has_conv_heads()) {
        auto* vw = &velocity_w_[wi];
        auto* vb = &velocity_b_[wi];
        float wd = this->weight_decay_;
        dag_scheduler_.set_node_fn(wi, nullptr,
            [detect, learning_rate, mom, wd, vw, vb](int, int) {
                detect->apply_momentum_update(learning_rate, mom, wd, *vw, *vb);
            },
            1);
    } else {
        dag_scheduler_.set_node_fn(wi, nullptr, nullptr, 0);
    }
    break;
}
```

- [ ] **Step 3: 修改梯度裁剪，包含 DETECT 层**

在 `weight_update_dag()` 的梯度裁剪循环中（约 line 2147），添加 DETECT 层处理：

```cpp
} else if (lyr.type == layer_type::DETECT) {
    auto detect = std::static_pointer_cast<layers::detect_head>(lyr.layer_ptr);
    if (detect->has_conv_heads()) {
        auto* cv2 = detect->get_cv2();
        auto* cv3 = detect->get_cv3();
        if (cv2) {
            for (float v : cv2->dw) layer_norm_sq += v * v;
            for (float v : cv2->db) layer_norm_sq += v * v;
        }
        if (cv3) {
            for (float v : cv3->dw) layer_norm_sq += v * v;
            for (float v : cv3->db) layer_norm_sq += v * v;
        }
    }
}
```

同样在梯度缩放循环中添加 DETECT 层的梯度缩放。

- [ ] **Step 4: Commit**

```bash
git add include/AI/network/Compatible/yolov8/yolov8_network.h
git commit -m "feat(yolov8_network): weight_update_dag 支持 DETECT 层参数更新"
```

---

### Task 6: yolov8_network backward_dag DETECT 层路由梯度到 cv2/cv3

**Covers:** Detect 头反向传播集成

**Files:**
- Modify: `include/AI/network/Compatible/yolov8/yolov8_network.h:1688-1728` (DETECT backward_dag 节点)

**Interfaces:**
- Consumes: detect_head::backward()
- Produces: grad_buffers_[c2f_li] 正确接收梯度

- [ ] **Step 1: 修改 DETECT backward_dag 节点**

将 DETECT 层的 backward 从手动梯度路由改为调用 detect_head::backward()：

```cpp
case layer_type::DETECT: {
    auto detect = std::static_pointer_cast<layers::detect_head>(layer.layer_ptr);
    dag_scheduler_.set_node_fn(li,
        [this, detect, li, current_grad, batch_size](int) {
            auto& lyr = this->layers_[static_cast<size_t>(li)];
            
            if (detect->has_conv_heads()) {
                // 新路径：通过 cv2/cv3 反向传播
                std::vector<std::vector<float>> grad_inputs;
                detect->backward(current_grad, grad_inputs, batch_size);
                
                // 路由梯度到 C2f 层
                size_t offset = 0;
                for (size_t fi = 0; fi < lyr.from.size(); ++fi) {
                    int from_idx = lyr.from[fi];
                    int resolved = this->resolve_from_index(from_idx, li);
                    if (resolved > 0 && fi < grad_inputs.size()) {
                        int c2f_li = resolved - 1;
                        this->grad_buffers_[static_cast<size_t>(c2f_li)] = std::move(grad_inputs[fi]);
                    }
                }
            } else {
                // 回退：旧行为（纯梯度路由）
                size_t offset = 0;
                for (int from_idx : lyr.from) {
                    int resolved = this->resolve_from_index(from_idx, li);
                    if (resolved > 0) {
                        int c2f_li = resolved - 1;
                        auto [c, h, w] = this->get_layer_shape(from_idx, li);
                        size_t scale_size = static_cast<size_t>(batch_size) * c * h * w;
                        std::vector<float> scale_grad(
                            current_grad.begin() + offset,
                            current_grad.begin() + offset + scale_size);
                        this->grad_buffers_[static_cast<size_t>(c2f_li)] = std::move(scale_grad);
                        offset += scale_size;
                    }
                }
            }
        },
        nullptr, 0);
    break;
}
```

- [ ] **Step 2: Commit**

```bash
git add include/AI/network/Compatible/yolov8/yolov8_network.h
git commit -m "feat(yolov8_network): backward_dag DETECT 层通过 cv2/cv3 路由梯度"
```

---

### Task 7: build_from_config 初始化 DETECT 层的 cv2/cv3

**Covers:** Detect 头构建集成

**Files:**
- Modify: `include/AI/network/Compatible/yolov8/yolov8_network.h:545-553` (build_from_config DETECT 分支)
- Modify: `include/AI/network/Compatible/yolov8/yolov8_network.h:672-682` (compute_layer_shapes DETECT 分支)

**Interfaces:**
- Consumes: detect_config, num_classes_
- Produces: detect_head 带有初始化的 cv2/cv3

- [ ] **Step 1: 修改 build_from_config DETECT 分支**

```cpp
} else if (layer_cfg.type == "Detect") {
    nl.type = layer_type::DETECT;
    
    layers::detect_config det_cfg;
    det_cfg.num_classes = num_classes_;
    det_cfg.training = training_;
    
    auto detect = std::make_shared<layers::detect_head>(det_cfg);
    nl.layer_ptr = detect;
    // cv2/cv3 将在 compute_layer_shapes 中通过 set_input_shapes 初始化
}
```

- [ ] **Step 2: 确保 compute_layer_shapes 调用 set_input_shapes**

当前代码已调用 `detect->set_input_shapes(detect_shapes)`，这将触发 `init_conv_heads()`。无需修改。

- [ ] **Step 3: Commit**

```bash
git add include/AI/network/Compatible/yolov8/yolov8_network.h
git commit -m "feat(yolov8_network): build_from_config 确保 DETECT 层 cv2/cv3 初始化"
```

---

### Task 8: 编译验证 + 运行测试

**Covers:** 验证修复

**Files:**
- Test: `tests/test_yolov8.cpp`

**Interfaces:**
- Consumes: 完整修复后的代码
- Produces: 编译通过，测试通过

- [ ] **Step 1: 编译项目**

```bash
cmake --build build --config Release --target test_yolov8
```

Expected: 编译成功，零 error

- [ ] **Step 2: 运行训练测试**

```bash
./build/Release/test_yolov8.exe
```

Expected: 训练成功完成，分类 loss 下降，分类置信度不再全为0.5

- [ ] **Step 3: 检查诊断输出**

确认以下诊断信息：
- `[DIAG-RAW-LOGITS]` 显示分类 logit 的 mean/std 不全为0
- `[Grad Debug]` 显示 cls 梯度 nonzero > 0
- `[Loss Debug]` 显示 cls loss 下降

- [ ] **Step 4: Commit**

```bash
git add -A
git commit -m "fix(yolov8): Detect 头添加 cv2/cv3 分类回归卷积头，修复分类置信度卡0.5"
```
