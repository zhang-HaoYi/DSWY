# vk_buffer_pool

> 模块文件：`include/rhi/vulkan/vk_buffer_pool.h`（header-only，全 inline）
> 职责：Vulkan 显存缓冲池——2 幂分桶、LRU 驻留预算（`release_storage` 卸载）、pending 延迟退役、溢出状态机、OOM 跨桶救援、物理驱逐纪元；**照单全收 `buffer_pool.h` 对 AI 层的反向依赖（`gpu_tensor`），不解耦**（方案「明确不做」第 1 条）。
> 交叉链接：[buffer_pool](../buffer_pool.md)、[vk_resources](vk_resources.md)、[vk_vram_monitor](vk_vram_monitor.md)、[gl_buffer_pool](../opengl/gl_buffer_pool.md)

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [API 参考](#3-api-参考)
4. [行为详解](#4-行为详解)
5. [常见问题](#5-常见问题)

## 1. 模块定位

设计对齐 `gl_buffer_pool`（2 幂分桶 + LRU 驻留预算 + pending 延迟退役 + 溢出状态机），vk 落地差异：

| 机制 | gl | vk（本模块） |
|---|---|---|
| 溢出/驻留卸载 | `release_storage`（glBufferData(0)） | `release_storage`（销毁 VkBuffer+VkDeviceMemory，保留 C++ 对象身份） |
| 物理驱逐 | 空闲总数超限 delete（GL 池不推纪元） | 空闲总数超限 / OOM 跨桶救援 delete，**每次递增池纪元** `m_generation_`（buffer_pool.h 语义：仅物理 delete 递增） |
| 监视器 | NVX → DXGI 回退 | `vk_vram_monitor`（自分配跟踪口径） |
| OOM 处理 | glGetError 轮询 | 构造异常 catch → `emergency_evict_bucket_unlocked` 跨桶救援 → 重试一次 → nullptr |

## 2. 引入方式与依赖

```cpp
#include <rhi/vulkan/vk_buffer_pool.h>   // 仅 MYLIB_RHI_HAS_VULKAN 构建有效
```

依赖：`../buffer_pool.h`（**含 `AI/network/gpu/gpu_backend.h` 反向依赖——照收不解耦**）、`vk_resources.h`、`vk_vram_monitor.h`。构造需要 `shared_ptr<vk_gpu_core>`（设备无效抛 `rhi_error`）；**必须以 `shared_ptr` 持有**（`enable_shared_from_this`，`acquire` 的 `gpu_tensor` 删除器捕获 self 保活池）。

## 3. API 参考

### rhi::buffer_pool 接口实现

| API | 说明 |
|---|---|
| `acquire(size_bytes)` | 加锁 → `update_overflow_state`（虚，测试可覆写）→ 空闲表复用（代次+1）或新建 → `gpu_tensor`（删除器回池 pending） |
| `release(gpu_tensor)` | `buffer.reset()`（最后引用经删除器回池） |
| `retire_until(seq)` | pending 中 `release_seq ≤ seq` 放行：溢出缓冲 `release_storage` → 入 free → 桶 LRU 驻留预算卸载 → 空闲总数超限物理 delete（纪元+1）；返回放行数 |
| `current_submit_seq()` / 基类 `advance_submit_seq` / epoch 水位 | 继承基类（原子序号 + 在途帧 epoch） |
| `stats_summary()` | `created= reused= pending= free= evicted= vram=%`（对齐 DX12 关键字口径，AI 训练健康输出融合） |

### 诊断/测试访问器

`created_count` / `reused_count` / `evicted_count` / `free_count` / `pending_count` / `total_bytes()`（free+pending 桶字节）/ `get_generation(buf)` / `resident_free_count(bucket)`（桶内有 VRAM 空闲数）/ `reset()`（测试隔离）。

### 测试钩子

| API | 说明 |
|---|---|
| `set_bucket_vram_budget(bytes)` | 每桶驻留预算（默认 64MB；cap = `max(2, budget/key)`） |
| `set_max_total_free(n)` | 空闲对象总数上限（默认 2048） |
| `emergency_evict_bucket(target_bytes)` | OOM 跨桶紧急驱逐（公开版自加锁）→ `{对象数, 字节}` |
| `emergency_evict_bucket_unlocked(target)` | 已持锁版本（`obtain_raw` OOM 路径内部用，防自死锁） |
| `static next_overflow_state(active, pct)` | 溢出状态机纯函数（85/80 滞回 + pct<0 状态保持） |
| `protected vram_usage_pct() / update_overflow_state()` | virtual：测试子类覆写脚本化驱动溢出（无需真实显存贴边） |

## 4. 行为详解

### 4.1 分桶与复用

`bucket_key`：≥ 请求的最小 2 幂（最小 1KB）。复用优先「有 VRAM」的热对象（零替换），已卸载者最后用；非溢出模式复用时若存储已释放 → `ensure_storage` 重分配（失败退回 free 返回 nullptr——数值一致性防线）；溢出模式跳过（由 upload/download 路径按需分配）。

### 4.2 溢出触发链路（C4，见 [vk_resources](vk_resources.md) §4.2）

`obtain_raw` 内 `update_overflow_state()`（采样 `vk_vram_monitor`，85/80 滞回、pct<0 保持）→ 激活时新建缓冲 `initial_storage_released=true`（免「先分配再释放」churn，终态与 GL 一致）+ `set_overflow(true)` → 回池确认（`retire_until`，GPU 已完成）时释放 VRAM → 复用恢复。

**释放点必须在 `retire_until` 而非 `retire_raw`**：pending 期间缓冲仍可能被「已录制未执行」的批命令引用（同 GL 注释）。

### 4.3 LRU 驻留预算

`retire_until` 入 free 后统计桶内「有 VRAM」空闲数，超 `max_resident_for_bucket(key)` 按 LRU（`m_last_use` 升序）`release_storage`（对象保留）；空闲**对象总数**超 `m_max_total_free` 才物理 delete（delete 前确保已 `release_storage`，无 VRAM 挂账 ⇒ 不产生 churn 泄漏），每次物理 delete 纪元 `m_generation_` +1、`evicted_count` +1。

### 4.4 线程安全

池内状态由 `m_mutex` 保护（acquire/retire/reset/统计/诊断访问器；`retire_raw` 删除器入口自加锁；OOM 救援用 `_unlocked` 版防自死锁）；提交序号为基类原子量。`update_overflow_state` 在锁内执行——**测试覆写实现不得重入本池加锁接口**。

### 4.5 生命周期契约

池析构物理回收全部 free+pending（`vk_buffer` 析构释放 Vk 对象）⇒ **池必须先于 `vk_context::shutdown()` 销毁**；用户侧仍存活的缓冲经删除器持池 `shared_ptr`，池对象存活至最后引用释放（与 GL/DX12 同款）。

## 5. 常见问题

**Q：与 dx12_buffer_pool 的接口差异？**
A：本池按 vk 具备的 `release_storage` 语义走 GL 式卸载（对象保留），物理驱逐仅在总数超限/OOM 救援；`set_bucket_vram_budget`/`evicted_count`/`emergency_evict_bucket`/`total_bytes` 与 DX12 池同名钩子同语义，测试用例镜像 `test_dx12_buffer_pool` 并以 `is_storage_released()` 断言驻留状态。

**Q：AI 层如何接入 vk 池？**
A：`gpu_backend.cpp` / `compute_context_vram.cpp` 的后端分支当前只认 GL/DX12（用户并行基线，C10 零触碰）——vk 接线属后续任务；池本身对 `gpu_tensor` 反向依赖照单全收，接入时无需改 `buffer_pool.h`。
