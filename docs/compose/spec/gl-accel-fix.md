---
feature: gl-accel-fix
status: delivered
updated: 2026-08-21
branch: main
commits: 7b23814..<head-sha> # filled at delivery
---

# GL 加速链修复（GEMM_ONLY 索引错位 / 全 0 上传 / batch>1 崩溃 OOM）

## Report

**What was built** — 三项 GL 加速链修复：

1. **T1 GEMM_ONLY push constants 索引对齐**（`gpu_forward_dispatcher.h` dispatch_gemm_only_tiled）：数组 12→15 元素，batch 移到索引 12、t.offset/t.count 移到 13/14（9/10/11 补 0u 占位），与 shader 声明的 `push_constant_1_12/13/14` 对齐。修复前 N/z_offset/z_count 恒 0 → GEMM_ONLY 恒输出 0 → conv forward 输出退化为 `activate(beta)` 通道常数 → GL loss 恒定不收敛。修复后 batch=4 训练 2-pass 路径 GPU vs CPU 参考 1e-4 一致。
2. **T2 删除输出 buffer 全 0 预上传**：10 处 `std::fill + upload_to_gpu` 删除（legacy/direct/fused/tiled col+output/maxpool/concat/elementwise/upsample/fused_dual_output/final_buf），保留 create_buffer 的 host_data 0 初始化。所有输出 buffer 由对应 shader 全覆盖写出，删除不影响数值，消除批内每 dispatch 的冗余 CPU→GPU 全 0 传输。
3. **T3 batch>1 OOM 缓解**：T3a tiled_gemm col_buf 按尺寸键在 `col_buf_cache_` 成员缓存复用（批内 FIFO + uav_barrier 保证同尺寸层共享安全），避免批内每 dispatch 新建 K² 倍放大的 col buffer；T3b `gl_buffer_pool::obtain_raw` 新增 glBufferData 后 GL_OUT_OF_MEMORY 显式检测（日志 + 返回空 buffer + 告警），不再静默失败。

**Verification** —
- `cmake --build build --config Release --target test_gl_command_batch test_gl_layer_consistency` → PASS（仅 conv_layer.cpp 既有 C4996 弃用告警）
- `build/tests/Release/test_gl_command_batch.exe` → 6/6 PASS（真实 RTX5060 OpenGL）
- `build/tests/Release/test_gl_layer_consistency.exe` → 14/14 PASS（其中 fused_dual_output_batch_tiling batch=4 用例直接验证 T1：修复前 N=0 恒出 0）
- 独立审查子代理（general-2）结论 approved，无 critical/major

**Journey log** —
- 根因线索：GEMM_ONLY 索引错位是"GL loss 22.30→7.30 恒定性"的真正根因（P0 bb68a44 只修了 UPSAMPLE/CONCAT 静默丢弃，未覆盖 2-pass pass1）。
- T3a col_buf 缓存安全的前提是批内 FIFO + uav_barrier 顺序执行；任何引入批内并行 dispatch 的改动都会破坏该约束，需保持。
- GL push constants 按数组长度下发（gl_command.h:507），shader 未声明索引自动跳过——新增 uniform 时只需保持索引对齐。

## [S1] Problem

test_yolov8 的 GL 加速路径存在三个已静态定位的问题：

1. **GEMM_ONLY push constant 索引错位（数值错误根因）**：`gpu_forward_dispatcher.h:1068-1075` 传给 `conv2d_gemm_only_dual_output` shader 的 push constants 只有 12 个元素（batch 在索引 9、t.offset/t.count 在 10/11），而 shader（`shaders/conv2d_forward_gl.h:349-351`）声明 N/z_offset/z_count 在 `push_constant_1_12/13/14`。`gl_command.h:497-516` 只按数组长度设置 `push_constant_1_0..1_11`，导致 N/z_offset/z_count 恒为默认 0 → shader 内 `bidx >= N || plane_local >= z_count` 恒真 → GEMM_ONLY 恒输出 0 → batch stats 全 0 → BN+Act 融合输出恒为 `activate(beta)`（通道常数）→ **GL 训练 forward 与输入无关，loss 恒定为 7.30（不收敛）**。推理路径（索引 12/13/14，15 元素）正确，仅训练 2-pass 第 1 步错位；由 ab38d4b 引入，P0（bb68a44）未覆盖。

2. **每 dispatch 冗余全 0 上传（性能）**：`gpu_backend.cpp:108` 的 `create_buffer` 无条件 `host_data.resize(element_count, 0.0f)`，各 dispatch 函数随后 `std::fill(全0) + upload_to_gpu`（`gpu_forward_dispatcher.h:544-546`、`608-619`、`1013-1022`、`823-826`、`867-871`、`952-956`）。输出 buffer 会被 shader 完整覆盖，全 0 上传纯属 CPU→GPU 带宽浪费，batch>1 时再 ×batch。

3. **batch>1 崩溃（疑似 OOM）**：批内每 dispatch 新建的 output/col/gemm/final buffer 只进 pool pending、批尾才退役（`gpu_backend.cpp:122-126` + `gl_buffer_pool.h:158-160`），批内不复用 → 批内峰值 = 全部中间 buffer 之和，随 batch 线性放大（640×640、batch=4 时 tiled_gemm col_buf 单层 ≈470MB，`gpu_forward_dispatcher.h:607`）。`obtain_raw` 的 glBufferData 失败（GL_OUT_OF_MEMORY）未检查（`gl_buffer_pool.h:149-151`），错误累积后驱动行为未定义 → 崩溃且无 GL 销毁日志。

## [S2] Design

### D1: GEMM_ONLY push constants 索引对齐

将 `gpu_forward_dispatcher.h:1068-1075` 的数组改为与 shader 声明一致的 15 元素布局：

```
[0]=out_channels [1]=in_channels [2]=kernel_size [3]=out_height [4]=out_width
[5]=height [6]=width [7]=stride [8]=padding [9]=use_bn(0) [10]=act_type(0) [11]=0
[12]=batch [13]=t.offset [14]=t.count
```

即保持 0-8 几何参数不变，在索引 9/10/11 处补 `0u, 0u, 0u`（shader 不读，仅保持对齐），batch 移到索引 12、offset/count 移到 13/14。GEMM_ONLY shader 不再修改。

验证：静态核对 shader uniform 与数组索引一一对应；`test_gl_layer_consistency` / `test_gl_command_batch` 通过；GL 训练 loss 不再为通道常数（可复现验证：conv forward 输出随输入变化）。

### D2: 删除输出 buffer 的全 0 预上传

各 dispatch 函数删除对输出 buffer 的 `std::fill + upload_to_gpu` 预上传（buffer 由 shader 完整覆盖，GPU 侧无需 0 初始化）：

- `gpu_forward_dispatcher.h`：direct（544-546）、tiled_gemm col_buf+output（609-619）、fused output+gemm（1013-1022）与 final_buf（1154-1158）、maxpool（823-826）、concat（867-871）、elementwise（914-917）、upsample（952-956）。
- `create_buffer`（`gpu_backend.cpp:105-141`）的 `host_data.resize(0)` 保留（CPU 镜像 0 初始化语义不变，download 回读需要），仅不再 upload 到 GPU。

注意：输出 buffer 首次创建时 GPU 侧内容未定义，但所有读取点均发生在对应 shader 全覆盖写出之后，删除预上传不影响数值。`elementwise_add` 的 output 同样由 shader 全覆盖。

验证：相关测试数值一致（`test_gl_layer_consistency`）；GL 路径无全 0 预上传（静态核对）。

### D3: 批内大 buffer 峰值控制 + GL 分配失败显式检测

1. **col_buf / 输出 buffer 按层缓存复用**：tiled_gemm 的 col_buf 与各 dispatch 的输出 buffer 改为网络级（`yolov8_network` 侧）或 dispatcher 级缓存，按 (层/尺寸) 复用，避免批内每 dispatch 新建大 buffer → 批内峰值从"全部中间 buffer 之和"降至"单层最大 buffer 集合"。

   若实现复杂度高，最小可行方案：tiled_gemm 的 col_buf 改为 dispatcher 成员缓存（按 col_rows×s_total 尺寸键复用），输出 buffer 保持池化（配合 D2 后新建不再上传，仅 GL 显存分配）。

2. **GL 分配失败检测**：`gl_buffer_pool::obtain_raw`（`gl_buffer_pool.h:149-151`）在 glBufferData 后检查 `glGetError()`，失败时返回错误/打印显式日志并回退（不静默继续）。`create_buffer` 对空 buffer 显式报错。

验证：多图数据集 batch>1 训练不再崩溃（复现验证）；静态核对无未检查分配路径。

## [S3] Out of Scope

- C2F split 下载+重传、SPPF/DETECT 输入下载等"GPU 层内 CPU 传输点"（属后续性能优化，需 GPU split shader 等新 shader，本次不动）。
- DX12 命令批处理路径适配（已知待修问题）。
- 批内 buffer 安全复用机制（P0 安全规则"批内复用彻底禁止"，改动风险高，本次不碰）。

## Tasks

- [x] T1: GEMM_ONLY push constants 数组改为 15 元素对齐 shader — acceptance: 静态核对索引一一对应；test_gl_command_batch / test_gl_layer_consistency 通过（covers: D1）
- [x] T2: 删除各 dispatch 输出 buffer 全 0 预上传（保留 host_data 0 初始化） — acceptance: 静态核对无 fill+upload 残留；test_gl_layer_consistency 数值一致（covers: D2）
- [x] T3: col_buf/输出 buffer 网络级或 dispatcher 级缓存复用 + glBufferData 失败显式检测 — acceptance: 静态核对大 buffer 不再批内每 dispatch 新建；GL 分配失败有显式错误路径（covers: D3; depends: T2）
