# GL Forward GPU 加速修复方案

## 问题总结

| 问题 | 影响 | 根因 |
|------|------|------|
| GL loss收敛差 (25.4 vs 21.3) | **P0** | CONV层GPU shader缺少BN+激活 |
| GL速度慢 (21.3s vs 18.4s) | P1 | 非CONV层CPU回退 + 单线程串行 |

## 现有GPU资源盘点

### 已实现的GPU着色器
| 着色器 | 状态 | 用途 |
|--------|------|------|
| `conv2d_forward_gl.h` | ⚠️ 缺少BN+激活 | CONV前向 |
| `activation_forward_gl.h` | ✅ 完整 | SiLU/ReLU/LeakyReLU/Sigmoid |
| `pool_forward_gl.h` | ✅ 完整 | MaxPool (但缺少Same Padding) |
| `concat_forward_gl.h` | ⚠️ 只支持2路 | 通道拼接 |
| `upsample_forward_gl.h` | ✅ 完整 | 最近邻插值 |
| `norm_backward_gl.h` | ✅ 完整 | BN反向 |

### 已实现的Dispatcher接口
```cpp
// gpu_forward_dispatcher.h
dispatch_conv2d_forward_gpu()    // CONV前向
dispatch_activation_gpu()        // 激活函数
dispatch_maxpool_forward_gpu()   // MaxPool
dispatch_concat2_forward_gpu()   // Concat 2路
dispatch_upsample_forward_gpu()  // Upsample
```

---

## 修复方案

### Phase 1: 修复loss收敛差（P0）

#### 方案A: CONV后单独调用activation（推荐）

**修改文件**: `yolov8_network.h` 的 `forward_gpu_sequential`

```cpp
// 当前代码（CONV后无激活）
auto r = fwd_disp.dispatch_conv2d_forward_gpu(...);

// 修复后（CONV后调用activation）
auto r = fwd_disp.dispatch_conv2d_forward_gpu(...);
if (r.ok() && conv->use_bn) {
    // TODO: 调用BN GPU shader（需要新增batchnorm_forward_gl.h）
    // 暂时回退CPU处理BN
    std::vector<float> cpu_out;
    fwd_disp.download_tensor(r.value(), cpu_out);
    conv->bn->forward(cpu_out, batch_size, spatial);
    cpu_out = conv->bn->output;
    r = fwd_disp.upload_tensor(cpu_out);
}
if (r.ok()) {
    fwd_disp.dispatch_activation_gpu(r.value(), static_cast<int>(conv->act_type));
}
```

**优点**: 改动小，复用现有activation shader
**缺点**: BN仍走CPU，需要download/upload

#### 方案B: 融合BN+激活到CONV shader（性能最优）

**修改文件**: `conv2d_forward_gl.h`

新增uniform参数：
```glsl
uniform int push_constant_1_9;   // use_bn (0/1)
uniform int push_constant_1_10;  // act_type
uniform int push_constant_1_11;  // epsilon (float bits)
// binding [4]=gamma, [5]=beta, [6]=running_mean, [7]=running_var
```

**优点**: 单次dispatch完成CONV+BN+Activation，无数据传输
**缺点**: shader复杂度增加，需要管理更多binding

**建议**: 先用方案A验证loss收敛，再用方案B优化性能

---

### Phase 2: 非CONV层GL加速（P1）

#### 2.1 SPPF层GL加速

**现有资源**: `dispatch_maxpool_forward_gpu` + `dispatch_concat2_forward_gpu` + `dispatch_activation_gpu`

**修改文件**: `yolov8_network.h` 的 `forward_gpu_sequential` default分支

```cpp
case layer_type::SPPF: {
    auto sppf = std::static_pointer_cast<layers::sppf_layer>(layer.layer_ptr);
    
    // 1. CV1: 通道压缩 (需要单独处理，或回退CPU)
    // 暂时回退CPU，后续可新增1x1 conv shader
    
    // 2. MaxPool x3 (GPU)
    auto pool1 = fwd_disp.dispatch_maxpool_forward_gpu(
        gpu_data, hidden_channels, h, w, kernel_size, 1, h, w);
    auto pool2 = fwd_disp.dispatch_maxpool_forward_gpu(
        pool1, hidden_channels, h, w, kernel_size, 1, h, w);
    auto pool3 = fwd_disp.dispatch_maxpool_forward_gpu(
        pool2, hidden_channels, h, w, kernel_size, 1, h, w);
    
    // 3. 4路拼接 (需要扩展concat shader支持4路)
    // 暂时回退CPU
    
    // 4. CV2: 通道恢复 (需要单独处理)
    break;
}
```

**需要新增**:
- `concat4_forward_gl.h`: 支持4路拼接
- 或者: 复用concat2三次拼接

#### 2.2 C2F层GL加速

**现有资源**: `dispatch_concat2_forward_gpu` + `dispatch_activation_gpu`

**挑战**: C2F内部有多个bottleneck块，每个块包含2个conv

**简化方案**: 只加速bottleneck的残差连接
```cpp
// bottleneck forward_gpu 中的shortcut
if (shortcut_ && in_channels_ == out_channels_) {
    // 当前: CPU逐元素加法
    // 优化: 使用elementwise_add shader
    auto& gpu_mgr = compatible_gpu_manager::instance();
    gpu_mgr.run_elementwise_add(cv2_out, scaled_input, output);
}
```

#### 2.3 其他层

| 层类型 | 现有GPU支持 | 加速方案 |
|--------|-------------|----------|
| UPSAMPLE | ✅ `dispatch_upsample_forward_gpu` | 直接使用 |
| CONCAT | ⚠️ 只支持2路 | 扩展或多次调用 |
| DETECT | - | 训练时无需加速 |

---

## 实施计划

### Step 1: 修复CONV BN+激活（1天）
1. 在 `forward_gpu_sequential` 的CONV分支添加activation调用
2. BN暂时回退CPU
3. 验证loss收敛是否对齐

### Step 2: SPPF MaxPool GPU化（0.5天）
1. 在SPPF分支调用 `dispatch_maxpool_forward_gpu`
2. 4路拼接暂时回退CPU

### Step 3: C2F shortcut GPU化（0.5天）
1. 在bottleneck的shortcut处使用elementwise_add

### Step 4: 性能优化（可选）
1. 新增 `batchnorm_forward_gl.h` 着色器
2. 融合BN到CONV shader
3. 新增 `concat4_forward_gl.h` 支持4路拼接

---

## 预期效果

| 指标 | 当前 | Phase 1后 | Phase 2后 |
|------|------|-----------|-----------|
| Loss收敛 | 25.4 | ~21.3 | ~21.3 |
| 速度 | 21.3s | ~20s | ~17s |

---

## 关键文件

| 文件 | 修改内容 |
|------|----------|
| `yolov8_network.h:2174-2315` | forward_gpu_sequential 添加activation/BN |
| `conv2d_forward_gl.h` | (Phase 4) 融合BN |
| `gpu_forward_dispatcher.h` | (如需) 新增batchnorm dispatch |
| `c2f_layer.h:129-165` | bottleneck shortcut GPU化 |
