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
- 独立审查子代理（general-2）结论 approved，无 critical/major；T4 独立审查（general-4）发现 bottleneck 块保存点遗漏（c2f_layer.h:202/214/226），修复后复核 approved
- T4 后 batch=16 训练不再 bad_alloc（host_data 全 0 镜像由 ~8-10GB 降至 ~1-2GB）

**Journey log** —
- 根因线索：GEMM_ONLY 索引错位是"GL loss 22.30→7.30 恒定性"的真正根因（P0 bb68a44 只修了 UPSAMPLE/CONCAT 静默丢弃，未覆盖 2-pass pass1）。
- batch=16 bad_alloc 根因：gpu_tensor 的 host_data CPU 全 0 镜像随 batch 线性放大（fwd cache/BN 状态/gemm_pre_bn/SPPF 状态/col_buf 整轮驻留），非内存践踏。
- D4 瘦身安全前提：gpu_tensor 拷贝构造深拷贝 host_data（cache 副本 clear 不影响瞬态链）；download_from_gpu 空 host_data 按 element_count 重填（gpu_backend.cpp 必要配套修改）；尺寸判断必须用 element_count 而非 host_data.size()。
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

### D4: host_data 瘦身（batch=16 bad_alloc 根因修复）

**问题**：`gpu_tensor`（`gpu_backend.h:97-138`）的 host_data（CPU 全 0 镜像）随 batch 线性放大。GPU 常驻中间 tensor 整轮训练驻留：fwd_input/output_gpu_cache_（yolov8_network.h:3560-3561 才清）、BN 状态 buffer ×21 层（norm_layer.h:44-48）、gemm_pre_bn_gpu（conv_layer.cpp:1308）、C2F 成员（c2f_layer.h:73-75/1716-1722）、SPPF fwd_gpu_state_（sppf_layer.h:737-739）、col_buf_cache_。batch=16（640×640）时全 0 镜像合计 ≈8-10GB CPU 堆 → std::bad_alloc。

**方案**：GPU 常驻中间 tensor 在保存到成员/cache 后清空 host_data（`host_data.clear()`）。下载路径 `download_from_gpu`（gpu_forward_dispatcher.h:496）会重填 host_data，backward 消费安全；上传路径（create_and_upload/update_tensor）均先赋值 host_data 再 upload，安全。

**必须同步迁移的 5 处 host_data.size() 判断**（否则 GPU 成功被误判失败 → 全走 CPU fallback）：
- `yolov8_network.h:2415`：`r.value().host_data.size() > 0` → `r.value().element_count > 0`
- `yolov8_network.h:3125`：`prev_out->second.host_data.size() == expected_size` → `prev_out->second.element_count == expected_size`（注意 element_count 是 dispatch 时的输出元素数，恒等于尺寸）
- `bn_running_stats.h:31,34,37,40,43`：`host_data.size() != element_count` → `element_count != element_count`（用 gpu_tensor 的 element_count 成员）
- `gpu_forward_dispatcher.h:669`：`bias.element_count > 0 || !bias.host_data.empty()`（前件已含 element_count，瘦身后无害，无需改）
- `gpu_forward_dispatcher.h:790`：`tensor.host_data.size()` → `tensor.element_count`（activation 元素数）

**清空点（保存之后清）**：
1. fwd_input/output_gpu_cache_ 赋值点（yolov8_network.h:2417-2418/2552-2553/2649-2650/2721/2766）
2. BN 状态 buffer（bn_running_stats.h ensure_bn_state_buffers 创建后）
3. conv->gemm_pre_bn_gpu（conv_layer.cpp:1308 后）
4. C2F fwd_input_gpu_/fwd_cv1_out_gpu_/fwd_cv2_out_gpu_/fwd_cv2_input_gpu_（c2f_layer.h 保存点后）
5. SPPF fwd_gpu_state_ 6 个 tensor（sppf_layer.h:737-739 后）——**注意**：`cv2_->full_input` 在 744 行已从 concat_out.host_data 复制独立副本，之后清 concat_out.host_data 安全
6. col_buf_cache_（gpu_forward_dispatcher.h col_buf 缓存创建后）

**不清**：weights_gpu_cache_（真实权重数据，backward 更新需要 host 侧语义）、下载后被 CPU 消费的（full_input 等独立副本）。

验证：batch=16 训练不再 bad_alloc（复现验证）；test_gl_command_batch 6/6 + test_gl_layer_consistency 14/14 通过（数值不受影响）；静态核对无残留 host_data.size() 判断。

### D5: RHI 显存溢出机制（VRAM 卸载，batch=8/16 容量问题缓解）

**问题**：batch=8/16 崩溃根因是 GPU 显存工作集超 8GB（全尺度模型：BN 状态 4.5GB@b8 + gemm_pre_bn 2.25GB + fwd cache 1.2GB + C2f 0.85GB），非代码逻辑 bug。

**方案**（RHI 层通用机制，不触碰网络层）：
1. **VRAM 真实查询**：`gl_vram_monitor`（include/rhi/opengl/gl_vram_monitor.h）——NVX 扩展（GL_GPU_MEMORY_INFO_TOTAL/CURRENT_AVAILABLE_MEMORY_NVX，KB）→ DXGI 回退（IDXGIAdapter3::QueryVideoMemoryInfo，选显存最大的非软件适配器）→ 均不可用则整体退化。实测 total=8151MB。
2. **缓冲池溢出模式**（gl_buffer_pool.h）：acquire 时查询使用率，≥85% 进入溢出模式（<80% 退出，带滞回）；溢出缓冲构造后立即 `release_storage()`（glBufferData(0) 释放 VRAM 保留句柄，数据驻留 host_data），upload/download 路径 `ensure_storage()` 按需重分配；**释放点必须在 retire_until（GPU 确认完成）而非 retire_raw**——pending 期间缓冲仍可能被「已录制未执行」的批命令引用。
3. **告警日志**：`<rhi_buffer> vram已使用{xx}%`，进入/退出/进行中（变化≥5%）节流打印，`MES::_war`。

**已知限制**：NVIDIA 驱动将 host-visible GL 缓冲置于系统内存——NVX 当前使用率不反映池缓冲占用，85% 阈值可能在真实训练（dispatch 绑定工作集）才触发，属保守降级；池化缓冲实际驻留系统内存的机制（GL 驱动自主决定）意味着溢出模式的收益取决于驱动行为。

### D6: C2F GPU 权重缓存失效（loss 震荡根因）

**问题**：`c2f_gpu_weights_` 只在 forward 上传（yolov8_network.h:2504-2542），backward_sequential 清理块（3563-3584）只清 `weights_gpu_cache_`/`sppf_gpu_weights_`，**漏清 c2f** → weight_update_dag 每轮更新 CPU 权重后，C2F forward/backward 恒用第一轮旧 GPU 权重 → 梯度与权重错位 → loss 震荡不收敛（22→44）。

**修复**：清理块补 `c2f_gpu_weights_.clear()`（每轮重建，用最新 CPU 权重）。

**配套防御**：CONV GPU 成功判定（2415）补 `buffer` 有效性检查——GL_OOM 空 buffer（element_count 保留、buffer=nullptr）不再被误判成功写入 cache。

## [S3] Out of Scope

- C2F split 下载+重传、SPPF/DETECT 输入下载等"GPU 层内 CPU 传输点"（属后续性能优化，需 GPU split shader 等新 shader，本次不动）。
- DX12 命令批处理路径适配（已知待修问题）。
- 批内 buffer 安全复用机制（P0 安全规则"批内复用彻底禁止"，改动风险高，本次不碰）。

## Tasks

- [x] T1: GEMM_ONLY push constants 数组改为 15 元素对齐 shader — acceptance: 静态核对索引一一对应；test_gl_command_batch / test_gl_layer_consistency 通过（covers: D1）
- [x] T2: 删除各 dispatch 输出 buffer 全 0 预上传（保留 host_data 0 初始化） — acceptance: 静态核对无 fill+upload 残留；test_gl_layer_consistency 数值一致（covers: D2）
- [x] T3: col_buf/输出 buffer 网络级或 dispatcher 级缓存复用 + glBufferData 失败显式检测 — acceptance: 静态核对大 buffer 不再批内每 dispatch 新建；GL 分配失败有显式错误路径（covers: D3; depends: T2）
- [x] T4: host_data 瘦身 — 清空 GPU 常驻中间 tensor 的 CPU 镜像（6 类保存点）+ 5 处 host_data.size() 判断迁移到 element_count — acceptance: batch=16 训练不再 bad_alloc；test_gl_command_batch 6/6 + test_gl_layer_consistency 14/14 通过；静态核对无残留 host_data.size() 判断（covers: D4; depends: T1/T2/T3）
- [x] T5: RHI 显存溢出机制 — gl_vram_monitor（NVX→DXGI 回退）+ buffer 池 85% 阈值溢出卸载（acquire 不驻留/upload 分配/retire 确认后释放）+ `<rhi_buffer>` 告警 — acceptance: 三测试套件通过（6/6+14/14+3/3）；静态核对溢出生命周期完整（covers: D5; depends: T3）
- [x] T6: C2F GPU 权重缓存随步清除 + CONV GPU 成功判定补 buffer 有效性 — acceptance: 清理块含 c2f_gpu_weights_.clear()；loss 震荡消除（复现验证 batch=4）；OOM 空 buffer 不再误判成功（covers: D6）
