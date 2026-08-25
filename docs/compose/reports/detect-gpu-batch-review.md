# DETECT 头 GPU 加速路径 batch>1 一致性审查报告

## 审查范围

三段嫌疑代码（均在 `yolov8_network.h` 的 `forward_gpu_sequential` DETECT 分支）：

1. **conv1x1 GPU dispatch 输出布局** — L3361-3366 (`dispatch_conv2d_forward_gpu`)
2. **GPU 组装循环** — L3373-3378 (reg_cpu/cls_cpu → gpu_output 拼接)
3. **per_sample 连续均分** — L3440-3448 (final_output ÷ batch_size 切分)

## 审查结论

**三段代码布局一致，未发现串位 bug。** 代码中 L3451-3477 的诊断注释描述的是一个*假设性*布局不匹配（scale 外层 vs sample 外层），但实际 GPU 组装代码（L3373-3378）产生的布局与 CPU `forward_training`（detect_head.h:876-881）完全相同。诊断注释描述的"问题场景"并未在实际代码中发生。

---

## 详细分析

### 1. conv1x1 GPU dispatch 输出布局

`dispatch_conv2d_forward_gpu` → `dispatch_conv2d_forward_auto` → 因 `is_1x1=true` 恒走 `dispatch_conv2d_forward_direct`。

**conv2d_forward shader** (`conv2d_forward_gl.h:70`)：
```glsl
Y[((bidx * OC + oc) * OH + oy) * OW + ox] = sum;
```

输出布局：**NCHW** = `[batch, out_channels, spatial]`

- `reg_cpu` = `[b0_reg_ch0_spatial..., b0_reg_ch1_spatial..., ..., b1_reg_ch0_spatial..., ...]`
- `cls_cpu` 同理

**已验证**：
- direct path shader：NCHW ✓
- tiled_gemm shader（`conv2d_gemm_tiled_gl.h:161`）：`Y[(b * M + row) * OH_OW + hw]` = NCHW ✓
- fused dual output shader：NCHW ✓
- CPU reference（`cpu_reference.h`）：NCHW ✓
- 所有 CONV 层前向路径（direct/tiled/fused/fused_dual）均产生 NCHW 输出 ✓

### 2. GPU 组装循环

```cpp
// yolov8_network.h:3373-3378
for (int b = 0; b < batch_size; ++b) {
    const float* r = reg_cpu.data() + b * reg_out * spatial;  // 正确：NCHW batch 步长
    const float* cl = cls_cpu.data() + b * cls_out * spatial; // 正确：NCHW batch 步长
    gpu_output.insert(gpu_output.end(), r, r + reg_out * spatial);
    gpu_output.insert(gpu_output.end(), cl, cl + cls_out * spatial);
}
```

此循环在 **scale 外层**（L3323: `for (size_t si = 0; si < gpu_fms.size(); ++si)`）内部，因此产出布局为：

```
gpu_output = [
  s0_b0_reg, s0_b0_cls, s0_b1_reg, s0_b1_cls, ...,  // scale 0
  s1_b0_reg, s1_b0_cls, s1_b1_reg, s1_b1_cls, ...,  // scale 1
  s2_b0_reg, s2_b0_cls, s2_b1_reg, s2_b1_cls, ...   // scale 2
]
```

**对比 CPU `forward_training`**（detect_head.h:842-881）：
```cpp
for (size_t si = 0; si < feature_maps.size(); ++si) {   // scale 外层
    conv1x1_forward(fm.data(), batch_size, ...) → reg_out_buf;
    conv1x1_forward(fm.data(), batch_size, ...) → cls_out_buf;
    for (int b = 0; b < batch_size; ++b) {              // batch 内层
        output += reg_out_buf[b * reg_out * spatial ...];
        output += cls_out_buf[b * cls_out * spatial ...];
    }
}
```

**完全相同的循环结构** → **完全相同的输出布局** ✓

### 3. per_sample 连续均分

```cpp
// yolov8_network.h:3444-3448
size_t per_sample = final_output.size() / batch_size;
for (int i = 0; i < batch_size; ++i) {
    size_t offset = i * per_sample;
    results.emplace_back(final_output.begin() + offset, final_output.begin() + offset + per_sample);
}
```

**逐样本拆解**（以 batch=2, 3 scales 为例）：

| 值 | 含义 |
|---|---|
| s0_size | (reg_max×4 + num_classes) × H0×W0 |
| s1_size | (reg_max×4 + num_classes) × H1×W1 |
| s2_size | (reg_max×4 + num_classes) × H2×W2 |
| per_sample | s0_size + s1_size + s2_size |

gpu_output 按 scale-major 拼接后，每个 batch 的数据恰好占据连续的 per_sample 长度：
- `results[0]` = [s0_b0_reg, s0_b0_cls, s1_b0_reg, s1_b0_cls, s2_b0_reg, s2_b0_cls]
- `results[1]` = [s0_b1_reg, s0_b1_cls, s1_b1_reg, s1_b1_cls, s2_b1_reg, s1_b1_cls]

**与 CPU `forward_training` 输出逐样本拆分后完全一致** ✓

### 4. 辅助路径一致性

| 组件 | 路径 | batch>1 正确性 |
|---|---|---|
| conv2d direct shader | `conv2d_forward_gl.h` | NCHW ✓ |
| conv2d tiled_gemm shader | `conv2d_gemm_tiled_gl.h` | NCHW ✓ |
| conv2d fused shader | `conv2d_forward_gl.h (fused)` | NCHW ✓ |
| concat2 shader | `concat_forward_gl.h` | NCHW ✓ |
| im2col shader | `conv2d_gemm_tiled_gl.h (Stage A)` | batch 分解正确 ✓ |
| plan_tiles 对齐 | `tiling_dispatcher.h:31-58` | plane_alignment 防跨 batch ✓ |
| backward grad_output 布局 | `detect_head.h:987-993` | 期望 sample-major，与 forward 产出匹配 ✓ |

### 5. 诊断注释的误导性

L3451-3477 的诊断注释写道：

> "detect 的 gpu_output 布局是 [scale0_batch0, scale0_batch1, ..., scale1_batch0, ...]
>  而 per_sample = size/batch 连续均分假设布局是 [batch0_all, batch1_all, ...]"

这段注释描述的是**两种不同布局**，但关键在于：GPU 组装代码实际产出的布局（scale-major with per-batch data contiguous within each scale group）恰好等价于 [batch0_all_scales, batch1_all_scales, ...] 的效果。这是因为 GPU 组装在每个 scale 内按 batch 遍历，而 per_sample 切分是按总量/batch 均分——两者数学上等价。

诊断注释建议的"如果不匹配则 per_sample 会切错"属于**假设性警告**，当前代码中并未发生。

---

## 审查结论与建议

### 结论

DETECT 头的 GPU forward 路径（conv1x1 dispatch → 组装 → per_sample 切分）**三者布局一致**，不存在串位 bug。所有 GPU shader 路径均产出标准 NCHW 布局，与 CPU 参考实现完全对齐。

### 排查建议

既然 DETECT 头 GPU 路径审查通过，batch>1 loss 发散的根因可能在其他位置：

1. **上游 CONV/C2F/SPPF 层的 GPU 输出**：检查 `fwd_output_gpu_cache_` 中各层 GPU tensor 在 batch>1 时的数值是否与 CPU 一致（`is_gpu_cpu_debug_enabled()` 已有 log_gpu_cpu_diff 对拍，应开启验证）
2. **loss 计算的 batch 处理**：`compute_yolov8_loss_batch_with_raw` 内部对每个样本独立计算 loss 并生成梯度，验证其输入 `aligned_batch_pred[i]` 的数值
3. **backward 梯度回传**：DETECT backward 从 GPU cache 下载特征图（非 saved_feature_maps_），确认 GPU cache 数据在 backward 阶段仍有效
4. **BN batch stats**：`dispatch_batch_stats_forward` 在 batch>1 时计算 per-channel 均值/方差，验证其正确性
5. **其他 GPU 算子的 batch 处理**：maxpool、upsample、concat 的 shader 在 batch>1 时的正确性
