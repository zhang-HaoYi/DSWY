# YOLOv8 Memory Analysis Report

## Current Memory Usage Issues

### 1. forward_token_ Budget Calculation ✅ FIXED
**Location:** `yolov8_network.h:1519`
**Issue:** Budget calculation `batch_size * layer.channels * layer.height * layer.width * sizeof(float) * 3` is overly generous.
**Impact:** Over-allocation by 2-3x actual usage.
**Fix:** Added `calculate_forward_budget()` static function for precise per-layer budget accumulation. Added `get_forward_token_budget()` accessor.

### 2. workspace_ Memory Retention ✅ FIXED
**Location:** `yolov8_network.h:284`
**Issue:** `unordered_map<int, layer_workspace>` retains internal buckets after `clear()`.
**Impact:** Memory fragmentation, ~10-20% overhead.
**Fix:** Added `workspace_.rehash(0)` after `clear()` to release bucket memory.

### 3. saved_layer_outputs_ Duplication ✅ FIXED
**Location:** `yolov8_network.h:288`
**Issue:** Saves complete `layer_outputs` vector, duplicating forward pass data.
**Impact:** 2x memory for feature maps during backward pass.
**Fix:** `std::move(layer_outputs)` 替代拷贝；backward 完成后调用 `clear() + shrink_to_fit()` 彻底释放。

### 4. grad_buffers_ Persistence ✅ FIXED
**Location:** `yolov8_network.h:254`
**Issue:** Gradient buffers not cleared after backward pass.
**Impact:** Memory not released between epochs.
**Fix:** backward_dag/backward_sequential 完成后调用 `grad_buffers_.clear(); grad_buffers_.shrink_to_fit()`。

### 5. last_batch_output_ Retention ✅ FIXED
**Location:** `yolov8_network.h:291`
**Issue:** Final batch output kept for backward pass, not cleared after use.
**Impact:** Additional memory retention.
**Fix:** backward 完成后调用 `last_batch_output_.clear(); last_batch_output_.shrink_to_fit()`。

### 6. conv_layer backward 缓冲区常驻内存 ✅ FIXED
**Location:** `conv_layer.h:52-58`, `conv_layer.cpp:set_input_shape`
**Issue:** `bw_dout_t_/bw_wt_/bw_grad_col_` 等 backward 缓冲区在 `set_input_shape` 时按最大尺寸预分配为成员变量，所有层同时存活。
**Impact:** YOLOv8 nano 640x640 batch=4 时仅 backward 缓冲就占 ~2.1GB（Conv5 单层 1.6GB）。
**Fix:** 改为 backward() 函数内的局部变量，每层 backward 完成后自动释放。col_buffer 保留为成员（forward/backward 共享复用）。

## Architecture

```
Memory Hierarchy:
  MemoryToken (budget control)
    └─ MemoryAllocator (global pool)
         ├─ BufferPool
         ├─ Arena
         └─ TypedPool

YOLOv8 Memory Flow:
  forward_batch:
    ├─ forward_token_ = MemoryToken("forward_workspace", total_budget)
    ├─ workspace_[li] = {input, full_input, output, full_output, col_buffer}
    ├─ saved_layer_outputs_ = move(layer_outputs)
    └─ last_batch_output_ = saved_layer_outputs_.back()

  backward_dag:
    ├─ workspace_ rebuild from saved_layer_outputs_
    ├─ grad_buffers_[li] = gradient data
    ├─ DAG parallel backward execution
    └─ cleanup: workspace_, grad_buffers_, last_batch_output_, saved_layer_outputs_

  backward_sequential (batch_size > 1 fallback):
    ├─ Same rebuild + cleanup
    └─ Serial execution (no DAG parallelism)
```

## Recommendations

1. ~~Optimize budget calculation with empirical measurements~~ → Done (calculate_forward_budget)
2. ~~Use `shrink_to_fit()` after `clear()` operations~~ → Done
3. Implement lazy allocation for workspace (future optimization)
4. ~~Clear temporary buffers after use~~ → Done (grad_buffers_, last_batch_output_, saved_layer_outputs_)
5. ~~Integrate runtime memory pool for controlled allocation~~ → Partial (forward_token_ uses MemoryToken)
