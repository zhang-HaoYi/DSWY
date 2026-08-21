# DAG Workspace 降级实现计划

> **For agentic workers:** REQUIRED SUB-SKILL: Use compose:subagent (recommended) or compose:execute to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 将 workspace 退化为纯粹工作区，清理 saved_layer_outputs_ 索引逻辑，消除双重内存占用

**Architecture:** workspace 每层独立 slot + saved_layer_outputs_ 预分配 + 设备一致性原则保持

**Tech Stack:** C++20, MSVC 14.44, OpenGL/DX12 compute shaders

## Global Constraints

- 全中文注释
- MSVC /W3 零警告
- 保持设备一致性原则：CPU层传CPU数据，GPU层传GPU数据
- 保持最少传输设计：后层自行管理前层设备不同时的数据转换
- 接口签名不变，只改内部实现

---

## Task 1: 清理 layer_workspace 结构体

**Covers:** S4

**Files:**
- Modify: `include/AI/network/Compatible/yolov8/yolov8_network.h:344-354`

**Interfaces:**
- Consumes: 无
- Produces: 简化后的 `layer_workspace` 结构体

- [ ] **Step 1: 修改 layer_workspace 结构体**

在 `yolov8_network.h` 中找到 `layer_workspace` 结构体定义（约行 344-354），删除 `saved_input` 和 `saved_output` 指针字段，新增 `grad_output` 字段：

```cpp
// ===== Workspace：prepare_fn 的状态存储，从层对象分离 =====
// prepare_fn 只写 workspace + layer_outputs，不写层对象成员变量
// backward 从 workspace 读取 forward 状态，避免并发践踏
// workspace 退化为纯粹工作区：承接 DAG 并发下的层内数据修改
struct layer_workspace {
    aligned_vector<float> input;       // forward 输入 / backward fwd_input
    aligned_vector<float> output;      // forward 输出 / backward fwd_output
    aligned_vector<float> col_buffer;  // im2col 缓冲区（CONV forward）
    aligned_vector<float> grad_output; // backward 输出梯度
};
```

- [ ] **Step 2: 编译验证**

```bash
cmake --build build --config Debug 2>&1 | head -50
```

预期：编译错误，提示 `saved_input`/`saved_output` 未定义（被其他代码引用）

- [ ] **Step 3: Commit**

```bash
git add include/AI/network/Compatible/yolov8/yolov8_network.h
git commit -m "refactor: 简化 layer_workspace 结构体，删除 saved_input/saved_output 指针"
```

---

## Task 2: 修改 backward_dag 删除 workspace 指针设置

**Covers:** S3, S4

**Files:**
- Modify: `include/AI/network/Compatible/yolov8/yolov8_network.h:1801-1826`

**Interfaces:**
- Consumes: 简化后的 `layer_workspace`（Task 1）
- Produces: backward_dag 不再设置 workspace 指针

- [ ] **Step 1: 修改 backward_dag 入口**

在 `backward_dag` 函数中（约行 1810-1826），删除 workspace 指针设置代码：

```cpp
// 改前（行 1810-1826）
if (!saved_layer_outputs_.empty()) {
    for (int li = 0; li < static_cast<int>(layers_.size()); ++li) {
        size_t li_s = static_cast<size_t>(li);
        auto& ws = workspace_[li];
        if (li_s + 1 < saved_layer_outputs_.size()) {
            ws.saved_output = &saved_layer_outputs_[li_s + 1];
        }
        if (li_s < saved_layer_outputs_.size()) {
            ws.saved_input = &saved_layer_outputs_[li_s];
        }
    }
    // ... 日志
}

// 改后：删除整个 if 块，只保留错误检查
if (saved_layer_outputs_.empty()) {
    print(MES::_err, "[backward_dag] saved_layer_outputs_ 为空!");
    return;
}
```

- [ ] **Step 2: 修改 DETECT backward 中的 workspace 指针引用**

在 `backward_dag` 的 DETECT backward 节点（约行 1905-1911），删除 `ws.saved_output` 指针使用：

```cpp
// 改前
if (ws.saved_output) {
    feature_maps.push_back(*ws.saved_output);
} else {
    feature_maps.push_back(ws.output);
}

// 改后：直接从 saved_layer_outputs_ 读取
int from_li = resolved - 1;
if (from_li >= 0 && from_li + 1 < static_cast<int>(saved_layer_outputs_.size())
    && !saved_layer_outputs_[from_li + 1].empty()) {
    feature_maps.push_back(saved_layer_outputs_[from_li + 1]);
} else {
    // fallback: 从 workspace 读取（DAG forward 期间）
    feature_maps.push_back(ws.output);
}
```

- [ ] **Step 3: 编译验证**

```bash
cmake --build build --config Debug 2>&1 | head -50
```

预期：编译错误，提示其他位置仍引用 `saved_input`/`saved_output`

- [ ] **Step 4: Commit**

```bash
git add include/AI/network/Compatible/yolov8/yolov8_network.h
git commit -m "refactor: backward_dag 删除 workspace 指针设置，直接从 saved_layer_outputs_ 读取"
```

---

## Task 3: 修改 saved_layer_outputs_ 预分配逻辑

**Covers:** S3, S5

**Files:**
- Modify: `include/AI/network/Compatible/yolov8/yolov8_network.h:2276-2277`
- Modify: `include/AI/network/Compatible/yolov8/yolov8_network.h:1734-1738`

**Interfaces:**
- Consumes: 无
- Produces: saved_layer_outputs_ 预分配 + 按索引赋值

- [ ] **Step 1: 修改 forward_gpu_sequential 的 saved_layer_outputs_ 初始化**

在 `forward_gpu_sequential` 中（约行 2276-2277），改为预分配：

```cpp
// 改前
saved_layer_outputs_.clear();
saved_layer_outputs_.push_back(batch_input);

// 改后
saved_layer_outputs_.clear();
saved_layer_outputs_.resize(layers_.size() + 1);
saved_layer_outputs_[0] = std::move(batch_input);
```

- [ ] **Step 2: 修改 forward_batch 的 saved_layer_outputs_ 保存**

在 `forward_batch` 末尾（约行 1734-1738），保持移动语义：

```cpp
// 保持不变（已经是移动语义）
saved_layer_outputs_ = std::move(layer_outputs);
```

- [ ] **Step 3: 编译验证**

```bash
cmake --build build --config Debug 2>&1 | head -50
```

- [ ] **Step 4: Commit**

```bash
git add include/AI/network/Compatible/yolov8/yolov8_network.h
git commit -m "refactor: saved_layer_outputs_ 预分配，forward_gpu_sequential 改用 resize+索引赋值"
```

---

## Task 4: 修改 forward_gpu_sequential 的 push_back 为索引赋值

**Covers:** S3, S5

**Files:**
- Modify: `include/AI/network/Compatible/yolov8/yolov8_network.h:2426, 2461, 2467-2468, 2564, 2661, 2732, 2777, 2904`

**Interfaces:**
- Consumes: 预分配的 saved_layer_outputs_（Task 3）
- Produces: GPU成功层保持空，CPU回退层按索引赋值

- [ ] **Step 1: 修改 CONV 层 GPU 成功分支**

在 `forward_gpu_sequential` 的 CONV GPU 成功分支（约行 2426），删除 push_back：

```cpp
// 改前
saved_layer_outputs_.emplace_back();  // 空数组占位，保持li+1索引

// 改后：删除这行，因为 saved_layer_outputs_[li+1] 已预分配为空
```

- [ ] **Step 2: 修改 CONV 层 CPU 回退分支**

在 `forward_gpu_sequential` 的 CONV CPU 回退分支（约行 2467-2468），改为索引赋值：

```cpp
// 改前
saved_layer_outputs_.emplace_back(conv->output.begin(), conv->output.end());
ws.full_output = saved_layer_outputs_.back();

// 改后
saved_layer_outputs_[li + 1].assign(conv->output.begin(), conv->output.end());
ws.output = saved_layer_outputs_[li + 1];
```

- [ ] **Step 3: 修改非 CONV 层的 push_back**

对 C2F/SPPF/UPSAMPLE/CONCAT/DETECT 层的类似 push_back 代码进行相同修改：

```cpp
// 所有 push_back/emplace_back 改为索引赋值
saved_layer_outputs_[li + 1].assign(output.begin(), output.end());
```

- [ ] **Step 4: 编译验证**

```bash
cmake --build build --config Debug 2>&1 | head -50
```

- [ ] **Step 5: Commit**

```bash
git add include/AI/network/Compatible/yolov8/yolov8_network.h
git commit -m "refactor: forward_gpu_sequential 所有层改为 saved_layer_outputs_[li+1] 索引赋值"
```

---

## Task 5: 清理 backward_pending_ 死代码

**Covers:** S4

**Files:**
- Modify: `include/AI/network/Compatible/yolov8/yolov8_network.h:337`
- Modify: `include/AI/network/Compatible/yolov8/yolov8_network.h:1836-1857`

**Interfaces:**
- Consumes: 无
- Produces: 删除 backward_pending_ 成员变量和计算代码

- [ ] **Step 1: 删除 backward_pending_ 成员变量声明**

在 `yolov8_network` 类声明中（约行 337），删除：

```cpp
// 删除这行
std::vector<int> backward_pending_;  // backward_dag 待处理计数
```

- [ ] **Step 2: 删除 backward_dag 中的 backward_pending_ 计算**

在 `backward_dag` 中（约行 1836-1857），删除整个 backward_pending_ 计算块：

```cpp
// 删除以下代码
backward_pending_.assign(layers_.size(), 0);
// ... 整个 for 循环
```

- [ ] **Step 3: 编译验证**

```bash
cmake --build build --config Debug 2>&1 | head -50
```

- [ ] **Step 4: Commit**

```bash
git add include/AI/network/Compatible/yolov8/yolov8_network.h
git commit -m "refactor: 删除 backward_pending_ 死代码"
```

---

## Task 6: 修改 backward_dag CONV 节点直接读取 saved_layer_outputs_

**Covers:** S3, S4

**Files:**
- Modify: `include/AI/network/Compatible/yolov8/yolov8_network.h:2013-2030`

**Interfaces:**
- Consumes: 预分配的 saved_layer_outputs_（Task 3）
- Produces: CONV backward 直接从 saved_layer_outputs_ 读取，不再拷贝到局部变量

- [ ] **Step 1: 修改 CONV backward 的 forward 数据读取**

在 `backward_dag` 的 CONV 节点（约行 2013-2030），简化为直接读取：

```cpp
// 改前：拷贝到局部变量
aligned_vector<float> fwd_in_local, fwd_out_local;
bool fwd_in_ready = false, fwd_out_ready = false;
// ... 多处检查和拷贝

// 改后：直接从 saved_layer_outputs_ 读取（按引用，零拷贝）
const aligned_vector<float>* fwd_in = nullptr;
const aligned_vector<float>* fwd_out = nullptr;
int in_expected = batch_size * conv->in_channels * conv->input_height * conv->input_width;
int out_expected = batch_size * conv->out_channels * conv->output_height * conv->output_width;

// 1. 从 saved_layer_outputs_ 读取（预分配后按索引访问）
if (li >= 0 && li < static_cast<int>(saved_layer_outputs_.size())
    && static_cast<int>(saved_layer_outputs_[li].size()) == in_expected) {
    fwd_in = &saved_layer_outputs_[li];
}
if (li + 1 >= 0 && li + 1 < static_cast<int>(saved_layer_outputs_.size())
    && static_cast<int>(saved_layer_outputs_[li + 1].size()) == out_expected) {
    fwd_out = &saved_layer_outputs_[li + 1];
}

// 2. saved 缺失时从 GPU cache 下载
if (!fwd_in) {
    auto fwd_in_gpu_it = fwd_input_gpu_cache_.find(li);
    if (fwd_in_gpu_it != fwd_input_gpu_cache_.end() && fwd_in_gpu_it->second.buffer) {
        std::vector<float> tmp;
        auto& bwd_disp_ref = AI::network::compatible::compatible_gpu_manager::instance().get_backward_dispatcher();
        bwd_disp_ref.download_tensor(fwd_in_gpu_it->second, tmp);
        // 需要临时存储，使用 workspace
        auto& ws = this->workspace_[li];
        ws.input.assign(tmp.begin(), tmp.end());
        fwd_in = &ws.input;
    }
}
if (!fwd_out) {
    auto fwd_out_gpu_it = fwd_output_gpu_cache_.find(li);
    if (fwd_out_gpu_it != fwd_output_gpu_cache_.end() && fwd_out_gpu_it->second.buffer) {
        std::vector<float> tmp;
        auto& bwd_disp_ref2 = AI::network::compatible::compatible_gpu_manager::instance().get_backward_dispatcher();
        bwd_disp_ref2.download_tensor(fwd_out_gpu_it->second, tmp);
        auto& ws = this->workspace_[li];
        ws.output.assign(tmp.begin(), tmp.end());
        fwd_out = &ws.output;
    }
}

// 3. 调用 backward
if (fwd_in && fwd_out) {
    conv->backward(dout, &din, batch_size, *fwd_in, *fwd_out, bwd_threads);
} else {
    print(MES::_err, "[backward_dag] CONV[{}] 缺少 forward 数据, 跳过", li);
    // ... 错误处理
}
```

- [ ] **Step 2: 编译验证**

```bash
cmake --build build --config Debug 2>&1 | head -50
```

- [ ] **Step 3: Commit**

```bash
git add include/AI/network/Compatible/yolov8/yolov8_network.h
git commit -m "refactor: backward_dag CONV 节点直接从 saved_layer_outputs_ 读取，减少拷贝"
```

---

## Task 7: 修改 backward_dag SPPF 节点直接读取 saved_layer_outputs_

**Covers:** S3, S4

**Files:**
- Modify: `include/AI/network/Compatible/yolov8/yolov8_network.h:2140-2148`

**Interfaces:**
- Consumes: 预分配的 saved_layer_outputs_（Task 3）
- Produces: SPPF backward 直接从 saved_layer_outputs_ 读取

- [ ] **Step 1: 修改 SPPF backward 的 forward 数据读取**

在 `backward_dag` 的 SPPF 节点（约行 2140-2148），简化为直接读取：

```cpp
// 改前：拷贝到局部变量
aligned_vector<float> sppf_fwd_input;
bool sppf_fwd_ready = false;
// ... 检查和拷贝

// 改后：直接从 saved_layer_outputs_ 读取
const aligned_vector<float>* sppf_fwd_in = nullptr;
int sppf_in_expected = batch_size * sppf->get_in_channels() * sppf->get_output_height() * sppf->get_output_width();

if (li >= 0 && li < static_cast<int>(saved_layer_outputs_.size())
    && static_cast<int>(saved_layer_outputs_[li].size()) == sppf_in_expected) {
    sppf_fwd_in = &saved_layer_outputs_[li];
}

// saved 缺失时从 GPU cache 下载
if (!sppf_fwd_in) {
    auto fwd_in_gpu_it = fwd_input_gpu_cache_.find(li);
    if (fwd_in_gpu_it != fwd_input_gpu_cache_.end() && fwd_in_gpu_it->second.buffer) {
        std::vector<float> tmp;
        auto& bwd_disp_ref = AI::network::compatible::compatible_gpu_manager::instance().get_backward_dispatcher();
        bwd_disp_ref.download_tensor(fwd_in_gpu_it->second, tmp);
        auto& ws = this->workspace_[li];
        ws.input.assign(tmp.begin(), tmp.end());
        sppf_fwd_in = &ws.input;
    }
}

if (sppf_fwd_in) {
    sppf->backward(dout, grad_input, batch_size, *sppf_fwd_in);
} else {
    print(MES::_war, "[backward] SPPF[{}] forward 输入缺失，跳过", li);
    // ... 错误处理
}
```

- [ ] **Step 2: 编译验证**

```bash
cmake --build build --config Debug 2>&1 | head -50
```

- [ ] **Step 3: Commit**

```bash
git add include/AI/network/Compatible/yolov8/yolov8_network.h
git commit -m "refactor: backward_dag SPPF 节点直接从 saved_layer_outputs_ 读取"
```

---

## Task 8: 修改 backward_sequential 的 saved_layer_outputs_ 读取

**Covers:** S3, S5

**Files:**
- Modify: `include/AI/network/Compatible/yolov8/yolov8_network.h:3099-3168`

**Interfaces:**
- Consumes: 预分配的 saved_layer_outputs_（Task 3）
- Produces: backward_sequential 适配新的索引逻辑

- [ ] **Step 1: 修改 CONV backward 的 forward 数据读取**

在 `backward_sequential` 的 CONV 节点（约行 3099-3168），适配预分配后的索引逻辑：

```cpp
// saved_layer_outputs_[li] = 层 li 的输入
// saved_layer_outputs_[li+1] = 层 li 的输出
// GPU成功层：saved_layer_outputs_[li+1] 为空，需要从 GPU cache 读取

// 读取 fwd_in（层 li 的输入）
if (li >= 0 && li < static_cast<int>(saved_layer_outputs_.size())
    && !saved_layer_outputs_[li].empty()
    && static_cast<int>(saved_layer_outputs_[li].size()) == batch_size * per_sample_in) {
    // CPU 层或 CPU 回退层：直接从 saved_layer_outputs_ 读取
    fwd_in = &saved_layer_outputs_[li];
} else {
    // GPU 成功层：从 GPU cache 下载
    // ... 现有逻辑
}

// 读取 fwd_out（层 li 的输出）
if (li + 1 >= 0 && li + 1 < static_cast<int>(saved_layer_outputs_.size())
    && !saved_layer_outputs_[li + 1].empty()
    && static_cast<int>(saved_layer_outputs_[li + 1].size()) == batch_size * per_sample_out) {
    // CPU 层或 CPU 回退层：直接从 saved_layer_outputs_ 读取
    fwd_out = &saved_layer_outputs_[li + 1];
} else {
    // GPU 成功层：从 GPU cache 下载
    // ... 现有逻辑
}
```

- [ ] **Step 2: 编译验证**

```bash
cmake --build build --config Debug 2>&1 | head -50
```

- [ ] **Step 3: Commit**

```bash
git add include/AI/network/Compatible/yolov8/yolov8_network.h
git commit -m "refactor: backward_sequential 适配 saved_layer_outputs_ 预分配索引逻辑"
```

---

## Task 9: 修改 workspace 释放时机

**Covers:** S6

**Files:**
- Modify: `include/AI/network/Compatible/yolov8/yolov8_network.h:2216-2228`
- Modify: `include/AI/network/Compatible/yolov8/yolov8_network.h:3574-3575`

**Interfaces:**
- Consumes: 无
- Produces: workspace 在 forward/backward 完成后立即释放

- [ ] **Step 1: 确认 backward_dag 的 workspace 释放**

在 `backward_dag` 末尾（约行 2216-2228），确认已有释放逻辑：

```cpp
// 已有代码，保持不变
workspace_.clear();
workspace_.rehash(0);
forward_token_.reset();
grad_buffers_.clear();
grad_buffers_.shrink_to_fit();
last_batch_output_.clear();
last_batch_output_.shrink_to_fit();
saved_layer_outputs_.clear();
saved_layer_outputs_.shrink_to_fit();
```

- [ ] **Step 2: 确认 backward_sequential 的 workspace 释放**

在 `backward_sequential` 末尾（约行 3574-3575），确认已有释放逻辑：

```cpp
// 已有代码，保持不变
workspace_.clear();
workspace_.rehash(0);
forward_token_.reset();
grad_buffers_.clear();
grad_buffers_.shrink_to_fit();
saved_layer_outputs_.clear();
saved_layer_outputs_.shrink_to_fit();
```

- [ ] **Step 3: 在 forward_batch 末尾添加 workspace 释放**

在 `forward_batch` 末尾（约行 1757 后），添加 workspace 释放：

```cpp
// DAG forward 完成后立即释放 workspace
workspace_.clear();
workspace_.rehash(0);
forward_token_.reset();

return layer_outputs;
```

- [ ] **Step 4: 编译验证**

```bash
cmake --build build --config Debug 2>&1 | head -50
```

- [ ] **Step 5: Commit**

```bash
git add include/AI/network/Compatible/yolov8/yolov8_network.h
git commit -m "refactor: forward_batch 完成后立即释放 workspace"
```

---

## Task 10: 全量编译验证

**Covers:** S7

**Files:**
- Test: `tests/test_yolov8.cpp`

**Interfaces:**
- Consumes: 所有前述 Task 的改动
- Produces: 编译通过 + 基本功能正常

- [ ] **Step 1: 全量编译**

```bash
cmake --build build --config Release 2>&1 | tail -20
```

预期：零 error，零 warning

- [ ] **Step 2: 运行 test_yolov8**

```bash
./build/Release/test_yolov8.exe --backend cpu --epochs 2
```

预期：训练正常完成，loss 收敛

- [ ] **Step 3: 运行 test_all_gpu（如果可用）**

```bash
./build/Release/test_all_gpu.exe --opengl
```

预期：GPU 测试通过

- [ ] **Step 4: Commit**

```bash
git add -A
git commit -m "test: workspace 降级全量编译验证通过"
```

---

## Task 11: 更新文档

**Covers:** S8

**Files:**
- Modify: `CHANGELOG.md`
- Modify: `include/AI/network/README.md`

**Interfaces:**
- Consumes: 所有前述 Task 的改动
- Produces: 文档更新

- [ ] **Step 1: 更新 CHANGELOG.md**

在 CHANGELOG.md 顶部添加：

```markdown
## [1.13.13] - 2026-08-20

### Changed
- **DAG Workspace 降级**：workspace 退化为纯粹工作区，不再承接层间信息传递
- **saved_layer_outputs_ 预分配**：forward 开始时 resize(layers_.size()+1)，按索引赋值
- **清理 dead code**：删除 backward_pending_ 死代码
- **简化 layer_workspace**：删除 saved_input/saved_output 指针，新增 grad_output 字段

### Fixed
- 消除 workspace 与 saved_layer_outputs_ 双重内存占用（~1.7GB）
- 统一数据链路：CPU 数据走 saved_layer_outputs_，GPU 数据走 fwd_output_gpu_cache_

### Removed
- layer_workspace::saved_input / saved_output 指针
- backward_pending_ 成员变量
```

- [ ] **Step 2: 更新 README.md**

在 AI network README 中补充 workspace 降级说明

- [ ] **Step 3: Commit**

```bash
git add CHANGELOG.md include/AI/network/README.md
git commit -m "docs: 更新 CHANGELOG 和 README 记录 workspace 降级"
```
