# vk_resources

> 模块文件：`include/rhi/vulkan/vk_resources.h`（header-only，全 inline）
> 职责：Vulkan 原生资源实现——`vk_buffer`（VkBuffer+VkDeviceMemory，map/unmap、host/device-local 双路径、**C4 溢出三接口**）、`vk_texture`（VkImage+VkImageView，layout 状态机与 staging 上传/读回）、`vk_sampler`（VkSampler）。
> 交叉链接：[resources](../resources.md)、[vk_device](vk_device.md)、[vk_utils](vk_utils.md)、[vk_buffer_pool](vk_buffer_pool.md)

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型与 API](#3-类型与-api)
4. [行为详解](#4-行为详解)
5. [常见问题](#5-常见问题)

## 1. 模块定位

C3 原生口径：全部直接消费 `VkBuffer`/`VkImage`/`VkSampler`/`VkDeviceMemory`/`VkImageView`，不为对齐 DX12/GL 引中间层。

| 类 | 原生对象 | 抽象面 |
|---|---|---|
| `vk_buffer` | `VkBuffer` + `VkDeviceMemory` | `rhi::buffer`（map/unmap/get_size/get_type/readback_data + C4 溢出四接口） |
| `vk_texture` | `VkImage` + `VkDeviceMemory` + `VkImageView` | `rhi::texture`（get_*/upload_data/readback_pixels/get_native_handle） |
| `vk_sampler` | `VkSampler` | `rhi::sampler`（空接口，vk 自建） |

## 2. 引入方式与依赖

```cpp
#include <rhi/vulkan/vk_resources.h>   // 仅 MYLIB_RHI_HAS_VULKAN 构建有效
```

依赖：`../resources.h`、`vk_utils.h`（`vk_gpu_core`/映射/屏障/拷贝助手）、`message/print.hpp`。

## 3. 类型与 API

### `vk_buffer`

```cpp
vk_buffer(shared_ptr<vk_gpu_core>, size, type, usage, properties,
          bool initial_storage_released = false);   // 溢出模式新建免 churn
```

| API | 说明 |
|---|---|
| `map()/unmap()` | `vkMapMemory`；非 coherent 内存读前 `vkInvalidate`、写后 `vkFlush`（规范路径）；存储已释放时先 `ensure_storage` |
| `readback_data(dst, size, offset)` | host-visible：map 读；device-local：内部 staging 拷贝（`vk_copy_buffer_to_host`）；失败返回 false（map 异常被转 false） |
| `upload_data(data, size, offset)` | host-visible：map 写；device-local：内部 staging 拷贝；越界/失败抛 `rhi_error` |
| `get_native_handle()` | `VkBuffer` 指针宽度装箱（基类无此纯虚，故非 override） |
| `get_vk_buffer()/get_vk_memory()/is_host_visible()/is_valid_handle()` | vk 原生访问 |
| **C4**：`set_overflow/is_overflow/ensure_storage/release_storage/is_storage_released` | 见 §4.2 |

### `vk_texture`

| API | 说明 |
|---|---|
| `upload_data(data, mip_level)` | staging → immediate submit（layout 迁移 + `vkCmdCopyBufferToImage`，第 0 层）→ 终态 `SHADER_READ_ONLY_OPTIMAL`；**二次上传**从当前 layout 起迁移（状态机） |
| `readback_pixels(dst, fmt, x,y,w,h, mip)` | 当前 layout → `TRANSFER_SRC` → `vkCmdCopyImageToBuffer`（行紧凑）→ 还原 layout；`m_layout==UNDEFINED`（无内容）返回 false |
| `get_native_handle()` | `VkImage` 指针装箱 |
| `get_vk_image()/get_vk_view()/get_vk_format()/get_layout()/set_layout()` | T5 layout 状态机消费 |

构造校验（显式失败，不产生 validation error）：无 `VkFormat` 格式 / 尺寸 0 / cube≠6 层 / 3D≠1 层 / mip 超尺寸上限 → 抛 `rhi_error`。

### `vk_sampler`

`vkCreateSampler`：filter→`VkFilter`、address→`VkSamplerAddressMode`、`compare_op≠never` → `compareEnable`；anisotropy 恒关（需 `samplerAnisotropy` 特性，T4 不启用）；`maxLod=16` 允许全 mip 链。`get_vk_sampler()/get_native_handle()`。

## 4. 行为详解

### 4.1 内存与可见性

- 内存类型选择（与分配同口径，按实际选中类型的 flags 判定）：`host_visible` 声明 → `HOST_VISIBLE` 优先 `HOST_COHERENT`（退化：非 coherent 走 flush/invalidate）；`device_local` → `DEVICE_LOCAL`；均未声明 → 默认 `DEVICE_LOCAL`。
- 分配经 `vk_gpu_core::allocate_memory`（计入分配跟踪 → `vk_vram_monitor` used 口径）；绑定失败/无匹配类型 → 显式失败（构造抛错 / `ensure_storage` 返回 false）。
- buffer usage 恒并入 `TRANSFER_SRC|TRANSFER_DST`（内部 staging 拷贝需要；无该标志 validation 报错——vk 原生能力面差异，C3/C5）。

### 4.2 C4 显存溢出三接口（覆写 resources.h:44-51 默认空实现）

语义对齐 GL（`gl_resources.h:167-225`），vk 落地差异：

| 接口 | vk 行为 |
|---|---|
| `set_overflow/is_overflow` | 标记位（回池释放 VRAM 的判据） |
| `release_storage()` | **销毁 `VkBuffer`+`VkDeviceMemory`（保留 C++ 对象身份**——池 free/pending 表指针不变），幂等；非 coherent 先 unmap |
| `ensure_storage()` | 已驻留直接 true；否则按原创建参数重建 VkBuffer+内存（`VK_ERROR_OUT_OF_DEVICE_MEMORY` → false + `_err` 日志，不静默） |
| `is_storage_released()` | 状态查询 |

**触发链路（C4，对齐 GL 调用方路径）**：`vk_buffer_pool::obtain_raw`（`update_overflow_state` 驱动）→ 溢出激活时新建缓冲 `initial_storage_released` + `set_overflow(true)` → 使用期 `device::upload/download_buffer_to_gpu`、`buffer::map/readback_data` 均先 `ensure_storage()` → 回池确认（`retire_until`）时 `is_overflow() → release_storage()` → 使用率回落退出溢出，复用时 `ensure_storage` 恢复驻留。

**不复刻 GL 既有缺陷**（驱逐在用缓冲 → 数值归零/buffer=NULL）：池只触碰 free/pending 表，持用中的缓冲永不被释放；测试 `overflow_end_to_end_trigger` 在非溢出/溢出/复用/恢复四阶段均断言「使用期 `!is_storage_released()` + 句柄非 NULL + 数值逐字节一致」。

### 4.3 layout 状态机与屏障

- 初始 `UNDEFINED`；上传后 `SHADER_READ_ONLY_OPTIMAL`；读回往返还原旧 layout（`m_layout` 全程可观察）。
- `UNDEFINED → X` 用 `TOP_OF_PIPE/0`（内容丢弃语义）；其余 src/dst 用全命令保守掩码（前序用法未知时不制造 hazard；T5 落地真实 stage/access 映射表后收敛为精确值）。
- aspect 由纹理格式推导（depth/stencil/color 自动）。

### 4.4 析构顺序

`~vk_texture`：view → image → free memory；`~vk_buffer`：unmap → destroy buffer → free memory；`~vk_sampler`：destroy sampler。**契约**：资源必须先于 `vk_context::shutdown()`（设备句柄销毁）析构——与 GL/DX12 同口径。

## 5. 常见问题

**Q：release_storage 后 VkBuffer 句柄变 NULL，算「保留对象句柄」吗？**
A：抽象层语义的「对象」是 `rhi::buffer` 实例（池的指针身份）——GL 保留 GL name 同样只是驱动侧标识；vk 保留 C++ 对象身份 + 可重建的原生对象，`ensure_storage()` 后句柄恢复。测试断言的是对象身份与使用期句柄有效性。

**Q：为什么 upload 终态是 SHADER_READ_ONLY？**
A：T4 默认采样用途的合理终态；真实用途（attachment/storage）的 layout 由 T5 状态机接管后经 `set_layout` 修正——本任务的断言只关心往返数据与零 validation error。

**Q：压缩纹理（BC）能创建吗？**
A：`create_texture` 可以（格式映射支持 BC1-7）；但 T4 的 `upload_data/readback_pixels` 仅覆盖非压缩格式（`vk_format_texel_size` 返回 0 → 显式失败），压缩上传留待后续任务（手册如实标注）。
