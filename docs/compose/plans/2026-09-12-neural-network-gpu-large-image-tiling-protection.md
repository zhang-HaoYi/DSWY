# 神经网络分支 GPU 大图切分保护方案（A：设备限制层 + B：col 缓冲按 tile 分配）

- 日期：2026-09-12
- 范围：**src/AI/neural_network（新分支，非网络）**；DX12 后端当前挂起，仅保证 GL
- 背景问题：YOLOv8 batch=16 大图训练时 GL 报 0x1281（GL_INVALID_VALUE）

## 1. 问题定位

### 1.1 现状
- conv2d GEMM 路径（`conv2d_operator.cpp forward_gpu_gemm_impl`）已有 16M 元素切分，
  但**只切了 dispatch，没有切分配**：`gpu_col` 仍按 `R * S_total` 一次性全量分配
  （R = IC·K²，S_total = B·OH·OW）。batch=16 大图时该缓冲可达数百 MB～GB 级，
  超过 `GL_MAX_SHADER_STORAGE_BLOCK_SIZE` 后 `glBindBufferBase` 即报 GL_INVALID_VALUE
  —— 这是 0x1281 的最大嫌疑。
- 设备限制查询残缺：`gl_device.h get_device_info()` 只查了
  `GL_MAX_COMPUTE_WORK_GROUP_SIZE`，未查：
  - `GL_MAX_COMPUTE_WORK_GROUP_COUNT[3]`（X 通常 2³¹-1，Y/Z 仅 65535）
  - `GL_MAX_SHADER_STORAGE_BLOCK_SIZE`
- 切分阈值 16M 硬编码，非设备能力推导；DX12 后端挂起，仅作默认值兜底。

### 1.2 不做的事
- 不改 dispatch_global 通用分批（方案 C，二期）。
- 不动 DX12 实际查询（挂起），仅保持其 device_info 默认值合法。
- 不改旧分支 src/ai_network_gpu / AI/network。

## 2. 方案 A：RHI 设备限制层

### 2.1 device_info 扩展（include/rhi/device.h）
```cpp
struct device_info {
    std::string device_name;
    uint32_t max_compute_work_group_size = 0;
    uint32_t max_compute_work_group_count[3] = {65535, 65535, 65535}; // 兜底保守值
    size_t   max_storage_buffer_size = 0;   // 字节；0 = 未知（调用方用兜底）
    size_t   dedicated_video_memory = 0;
    size_t   dedicated_system_memory = 0;
};
```

### 2.2 GL 后端查询（gl_device.h）
- `glGetIntegeri_v(GL_MAX_COMPUTE_WORK_GROUP_COUNT, i, ...)` × 3 维，结果为 0 时用兜底 65535。
- `glGetIntegerv(GL_MAX_SHADER_STORAGE_BLOCK_SIZE, ...)`（GL 4.3 核心），字节单位。

### 2.3 DX12 后端
- 仅填合理默认：count = {65535, 65535, 65535}，max_storage_buffer_size = 0（未知），
  不做真实查询。

### 2.4 compute_context 缓存
- initialize() 时缓存 device_info，新增 `const rhi::device_info& device_limits() const`。
- 新增便捷方法 `size_t max_tile_elements() const`：
  `max_storage_buffer_size ? max_storage_buffer_size / sizeof(float) : 兜底 16M`。

## 3. 方案 B：conv2d GEMM col 缓冲按 tile 分配

### 3.1 阈值推导
```
budget = min(兜底 16M, device_limits().max_tile_elements())
tile_max = min(S_total, budget / R)，至少 1
```
同时用 max_compute_work_group_count 夹紧 dispatch：
- im2col：`tile_count ≤ max_count[0] * 8`（x = tile_count，local 8）；`R ≤ max_count[1] * 8`
- GEMM：`OC ≤ max_count[0] * 8`（一般远小于，不做缩，仅校验告警）

### 3.2 col 缓冲
- 分配大小从 `R * S_total` 改为 `R * tile_max`（循环外一次分配，各 tile 复用）。
- 索引语义变化（shader 同步修改）：
  - im2col：`col[row * count + (c - offset)] = v`（stride 由 S_total 改为本块 count）
  - GEMM：`col[(kk+lx) * count + (col_idx - offset)]`
- push_constant 布局不变（[9]=S_total 保留传递，shader 端不再用作 stride；
  [1]=N 保留，写回 out 仍按全局 col_idx 定位，无需改动）。

### 3.3 涉及文件
| 文件 | 改动 |
|---|---|
| include/rhi/device.h | device_info 增加两字段 |
| include/rhi/opengl/gl_device.h | 查询 WORK_GROUP_COUNT × 3 + MAX_SHADER_STORAGE_BLOCK_SIZE |
| include/rhi/directx12/dx12_device.h | 填默认值（不查询） |
| include/AI/neural_network/compute/compute_context.h | 缓存 limits + max_tile_elements() |
| src/AI/neural_network/operators/conv2d_operator.cpp | tile 预算推导、col 按 tile 分配、dispatch 夹紧 |
| include/AI/neural_network/gpu/shaders/conv2d_gemm_shader.h | stride 改为 tile 局部索引 |

## 4. 验证
1. 编译全量（MSVC / CMake 预设与既有构建一致）。
2. `test_gpu_batch_norm`、`test_gpu_dense` 回归（3/3、2/2）。
3. `test_gpu_cpu_benchmark` CPU/GPU 对拍一致。
4. 大图用例：YOLOv8 batch=16 训练不再出现 0x1281（col 缓冲 ≤ 设备 SSBO 上限）。

## 5. 风险
- GL_MAX_SHADER_STORAGE_BLOCK_SIZE 某些驱动返回 0 → 走 16M 兜底。
- shader stride 语义变化需与 CPU 对拍确认（GEMM 数学不变，仅访存重排）。
