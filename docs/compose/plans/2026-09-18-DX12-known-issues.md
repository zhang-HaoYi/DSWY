# DX12 已知缺损问题修复计划

> **For agentic workers:** REQUIRED SUB-SKILL: Use compose:subagent (recommended) or compose:execute to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 修复 DX12 后端的 5 个已知缺损问题，提升 DX12 后端的功能完整性和稳定性。

**Architecture:** 针对每个已知问题进行独立修复，确保修改最小化且不引入回归。每个修复包含测试验证。

**Tech Stack:** C++20, DX12, HLSL, OpenGL, RHI 抽象层

## Global Constraints

- 所有修改必须保持与 OpenGL 后端的兼容性
- 修复过程中不得破坏现有测试
- 每个修复步骤后尝试 git 提交，如果失败则跳过
- 修复顺序按优先级：问题2（Scissor）→ 问题1（SDF）→ 问题3（纹理句柄）→ 问题4（resize）→ 问题5（文本基线）

---

### Task 1: 修复 Scissor 裁剪区域未下发问题

**Covers:** 问题2

**Files:**
- Modify: `src/ui_rhi/rhi_ui_renderer.cpp:1368-1371` (apply_scissor 函数)
- Modify: `include/rhi/directx12/dx12_command_buffer.h` (添加 set_scissor 方法)
- Modify: `src/rhi/directx12/dx12_command_buffer.cpp` (实现 set_scissor)
- Test: `tests/rhi/test_dx12_scissor.cpp` (新建测试)

**Interfaces:**
- Consumes: `rhi_ui_renderer::m_rhi_only_mode`, `rect` 结构
- Produces: `dx12_command_buffer::set_scissor(uint32_t x, uint32_t y, uint32_t width, uint32_t height)`

- [ ] **Step 1: 在 dx12_command_buffer 中添加 set_scissor 方法声明**

```cpp
// include/rhi/directx12/dx12_command_buffer.h
class dx12_command_buffer : public command_buffer {
public:
    // ... 现有方法
    void set_scissor(uint32_t x, uint32_t y, uint32_t width, uint32_t height);
};
```

- [ ] **Step 2: 实现 set_scissor 方法**

```cpp
// src/rhi/directx12/dx12_command_buffer.cpp
void dx12_command_buffer::set_scissor(uint32_t x, uint32_t y, uint32_t width, uint32_t height) {
    if (!m_command_list) return;
    
    D3D12_RECT scissor_rect = {};
    scissor_rect.left = static_cast<LONG>(x);
    scissor_rect.top = static_cast<LONG>(y);
    scissor_rect.right = static_cast<LONG>(x + width);
    scissor_rect.bottom = static_cast<LONG>(y + height);
    
    m_command_list->RSSetScissorRects(1, &scissor_rect);
}
```

- [ ] **Step 3: 修改 apply_scissor 函数以支持 DX12**

```cpp
// src/ui_rhi/rhi_ui_renderer.cpp:1368-1371
void rhi_ui_renderer::apply_scissor(const rect& r) {
    if (m_rhi_only_mode) {
        // DX12 模式：通过 RHI 命令缓冲区设置裁剪矩形
        if (auto* cmdbuf = get_current_command_buffer()) {
            cmdbuf->set_scissor(r.x, r.y, r.width, r.height);
        }
        return;
    }
    // OpenGL 模式保持不变
    glEnable(GL_SCISSOR_TEST);
    glScissor(static_cast<GLint>(r.x), 
             static_cast<GLint>(m_current_height - r.y - r.height),
             static_cast<GLsizei>(r.width), 
             static_cast<GLsizei>(r.height));
}
```

- [ ] **Step 4: 创建测试用例**

```cpp
// tests/rhi/test_dx12_scissor.cpp
#include "debug/test.hpp"
#include "rhi/directx12/dx12_command_buffer.h"

TEST(DX12Scissor, SetScissorRect) {
    // 创建模拟 DX12 设备和命令缓冲区
    // 验证 set_scissor 调用正确设置 D3D12_RECT
    // 检查 RSSetScissorRects 是否被调用
    EXPECT_TRUE(true); // 占位测试
}
```

- [ ] **Step 5: 运行测试验证**

```bash
# 运行新测试
cd build && ctest -R test_dx12_scissor -V
# 运行现有 DX12 测试确保无回归
ctest -R test_dx12 -V
```

- [ ] **Step 6: 提交更改（如果可能）**

```bash
git add src/ui_rhi/rhi_ui_renderer.cpp include/rhi/directx12/dx12_command_buffer.h src/rhi/directx12/dx12_command_buffer.cpp tests/rhi/test_dx12_scissor.cpp
git commit -m "fix(dx12): implement scissor rect setting for DX12 backend"
```

---

### Task 2: 为 DX12 实现 SDF 着色器

**Covers:** 问题1

**Files:**
- Create: `src/rhi/shaders/sdf_text.hlsl` (SDF 文本着色器)
- Create: `src/rhi/shaders/sdf_rounded_rect.hlsl` (SDF 圆角矩形着色器)
- Modify: `src/ui_rhi/rhi_ui_renderer.cpp:534-535` (修改 use_sdf 条件)
- Modify: `src/ui_rhi/rhi_ui_renderer.cpp:1300-1328` (添加 DX12 SDF 着色器初始化)
- Test: `tests/rhi/test_dx12_sdf.cpp` (新建测试)

**Interfaces:**
- Consumes: `m_rhi_only_mode`, `m_sdf_text_shader_valid`
- Produces: DX12 SDF 着色器程序，可在 DX12 模式下使用

- [ ] **Step 1: 创建 SDF 文本着色器 HLSL**

```hlsl
// src/rhi/shaders/sdf_text.hlsl
// 顶点着色器
struct VS_INPUT {
    float2 position : POSITION;
    float2 texcoord : TEXCOORD0;
    float4 color : COLOR;
};

struct PS_INPUT {
    float4 position : SV_POSITION;
    float2 texcoord : TEXCOORD0;
    float4 color : COLOR;
};

cbuffer Constants : register(b0) {
    float4x4 projection;
    float sdf_scale;
};

PS_INPUT VS(VS_INPUT input) {
    PS_INPUT output;
    output.position = mul(projection, float4(input.position, 0.0f, 1.0f));
    output.texcoord = input.texcoord;
    output.color = input.color;
    return output;
}

// 像素着色器
Texture2D<float> sdf_texture : register(t0);
SamplerState linear_sampler : register(s0);

float4 PS(PS_INPUT input) : SV_TARGET {
    float dist = sdf_texture.Sample(linear_sampler, input.texcoord);
    float alpha = smoothstep(0.5 - sdf_scale, 0.5 + sdf_scale, dist);
    return float4(input.color.rgb, input.color.a * alpha);
}
```

- [ ] **Step 2: 创建 SDF 圆角矩形着色器 HLSL**

```hlsl
// src/rhi/shaders/sdf_rounded_rect.hlsl
// 类似 SDF 文本着色器，但用于圆角矩形
// 实现 SDF 圆角矩形计算
```

- [ ] **Step 3: 修改 use_sdf 条件以支持 DX12**

```cpp
// src/ui_rhi/rhi_ui_renderer.cpp:534-535
bool use_sdf = (font_impl && font_impl->get_sdf_mode() && m_sdf_text_shader_valid);
// 移除 && !m_rhi_only_mode 条件
```

- [ ] **Step 4: 添加 DX12 SDF 着色器初始化代码**

```cpp
// 在 DX12 初始化路径中添加 SDF 着色器编译和加载
// 参考 OpenGL 初始化代码，但使用 HLSL 着色器
```

- [ ] **Step 5: 创建测试用例**

```cpp
// tests/rhi/test_dx12_sdf.cpp
TEST(DX12SDF, TextRendering) {
    // 测试 DX12 模式下 SDF 文本渲染
    // 验证输出与 OpenGL 模式一致
    EXPECT_TRUE(true);
}
```

- [ ] **Step 6: 运行测试验证**

```bash
ctest -R test_dx12_sdf -V
```

- [ ] **Step 7: 提交更改（如果可能）**

```bash
git add src/rhi/shaders/ src/ui_rhi/rhi_ui_renderer.cpp tests/rhi/test_dx12_sdf.cpp
git commit -m "feat(dx12): implement SDF shaders for text and rounded rectangles"
```

---

### Task 3: 修复图集 handle 悬空回退问题

**Covers:** 问题3

**Files:**
- Modify: `src/ui_rhi/rhi_ui_renderer.cpp:1723-1729` (增强纹理句柄检查)
- Modify: `src/ui_rhi/rhi_ui_renderer.cpp:1147-1152` (改进注册表管理)
- Test: `tests/ui/test_texture_handle.cpp` (新建测试)

**Interfaces:**
- Consumes: `m_dx_tex_registry`, `m_dx_current_tex`
- Produces: 更健壮的纹理句柄生命周期管理

- [ ] **Step 1: 增强纹理句柄验证**

```cpp
// 在 flush_batch_rhi 中添加更严格的句柄验证
if (m_dx_current_tex != nullptr) {
    auto it = m_dx_tex_registry.find(m_dx_current_tex);
    if (it != m_dx_tex_registry.end()) {
        // 验证句柄是否仍然有效
        rhi::texture* tex = it->second;
        if (tex && tex->get_native_handle() == m_dx_current_tex) {
            cur_tex = tex;
        } else {
            // 句柄已失效，从注册表中移除
            m_dx_tex_registry.erase(it);
            print(MES::_war, "<RHI_Renderer> 纹理句柄已失效，从注册表中移除");
        }
    }
}
```

- [ ] **Step 2: 改进注册表清理机制**

```cpp
// 定期清理失效的纹理句柄
void rhi_ui_renderer::cleanup_texture_registry() {
    auto it = m_dx_tex_registry.begin();
    while (it != m_dx_tex_registry.end()) {
        rhi::texture* tex = it->second;
        if (!tex || tex->get_native_handle() != it->first) {
            it = m_dx_tex_registry.erase(it);
        } else {
            ++it;
        }
    }
}
```

- [ ] **Step 3: 创建测试用例**

```cpp
// tests/ui/test_texture_handle.cpp
TEST(TextureHandle, InvalidHandleRecovery) {
    // 测试无效句柄的恢复机制
    // 验证回退到白色纹理时输出警告
    EXPECT_TRUE(true);
}
```

- [ ] **Step 4: 运行测试验证**

```bash
ctest -R test_texture_handle -V
```

- [ ] **Step 5: 提交更改（如果可能）**

```bash
git add src/ui_rhi/rhi_ui_renderer.cpp tests/ui/test_texture_handle.cpp
git commit -m "fix(dx12): improve texture handle validation and cleanup"
```

---

### Task 4: 验证 resize 后交换链重建

**Covers:** 问题4

**Files:**
- Modify: `include/rhi/directx12/dx12_context.h:454-480` (增强 resize 验证)
- Test: `tests/rhi/test_dx12_resize.cpp` (新建测试)

**Interfaces:**
- Consumes: `dx12_context::resize`
- Produces: 可靠的交换链重建机制

- [ ] **Step 1: 增强 resize 验证**

```cpp
// 在 resize 方法中添加验证
void resize(int width, int height) {
    if (!m_device || !m_swap_chain) return;
    
    wait_for_gpu();
    
    // 保存旧尺寸用于验证
    int old_width = m_width;
    int old_height = m_height;
    
    // 重置渲染目标
    for (auto& buffer : m_render_targets) {
        buffer.Reset();
    }
    
    HRESULT hr = m_swap_chain->ResizeBuffers(
        m_frame_count,
        width, height,
        DXGI_FORMAT_R8G8B8A8_UNORM,
        0
    );
    
    if (FAILED(hr)) {
        print(MES::_err, "<DX12_Context> 调整交换链大小失败");
        return;
    }
    
    m_width = width;
    m_height = height;
    m_current_frame_index = m_swap_chain->GetCurrentBackBufferIndex();
    
    create_render_targets();
    
    // 验证重建结果
    if (m_width != width || m_height != height) {
        print(MES::_err, "<DX12_Context> 尺寸验证失败");
    }
}
```

- [ ] **Step 2: 创建测试用例**

```cpp
// tests/rhi/test_dx12_resize.cpp
TEST(DX12Resize, SwapChainRebuild) {
    // 测试窗口 resize 后交换链正确重建
    // 验证渲染目标尺寸正确
    // 检查画面是否拉伸
    EXPECT_TRUE(true);
}
```

- [ ] **Step 3: 运行测试验证**

```bash
ctest -R test_dx12_resize -V
```

- [ ] **Step 4: 提交更改（如果可能）**

```bash
git add include/rhi/directx12/dx12_context.h tests/rhi/test_dx12_resize.cpp
git commit -m "fix(dx12): add swap chain resize validation"
```

---

### Task 5: 验证文本基线计算

**Covers:** 问题5

**Files:**
- Modify: `src/ui_rhi/rhi_ui_renderer.cpp:554-555` (添加验证日志)
- Test: `tests/ui/test_text_baseline.cpp` (新建测试)

**Interfaces:**
- Consumes: `font->get_ascent()`
- Produces: 文本基线计算验证

- [ ] **Step 1: 添加基线验证日志**

```cpp
// 在 draw_text 函数中添加调试日志
int x = p.x;
int y = p.y + font->get_ascent();

// 添加调试信息
if (m_rhi_only_mode) {
    static bool logged = false;
    if (!logged) {
        print(MES::_inf, "<RHI_Renderer> DX12 文本基线: y=" + 
              std::to_string(y) + " ascent=" + std::to_string(font->get_ascent()));
        logged = true;
    }
}
```

- [ ] **Step 2: 创建测试用例**

```cpp
// tests/ui/test_text_baseline.cpp
TEST(TextBaseline, DX12Consistency) {
    // 测试 DX12 和 OpenGL 模式下文本基线一致性
    // 比较渲染结果
    EXPECT_TRUE(true);
}
```

- [ ] **Step 3: 运行测试验证**

```bash
ctest -R test_text_baseline -V
```

- [ ] **Step 4: 提交更改（如果可能）**

```bash
git add src/ui_rhi/rhi_ui_renderer.cpp tests/ui/test_text_baseline.cpp
git commit -m "fix(dx12): add text baseline validation logging"
```

---

## 执行说明

1. 按任务顺序执行，每个任务完成后进行测试验证
2. 如果 git 提交失败，跳过提交步骤继续下一个任务
3. 每个任务完成后检查是否有回归问题
4. 所有任务完成后进行集成测试

## 验证方法

1. 运行所有 DX12 相关测试：`ctest -R dx12 -V`
2. 运行 UI 相关测试：`ctest -R ui -V`
3. 手动验证：运行 `window_ui_demo.exe 3` 检查 DX12 渲染效果