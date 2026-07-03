# RHI 文本渲染增强设计

> **日期**: 2026-06-30
> **范围**: RHI 模块文本渲染管线全面增强

## [S1] 问题

RHI 文本渲染存在 4 个待完成项：
1. `text_metrics.h` 无 word wrap / text alignment — 调用者必须自行计算位置
2. 缺失字形仅绘制占位矩形，无备用字体查找
3. `draw_rounded_rect()` 用 5 矩形+4 角弧三角扇（9 drawcall），性能差
4. stb_truetype 固定分辨率栅格化，缩放时模糊/失真

## [S2] 实施计划（4 项，按依赖顺序）

### 项 1: 文本对齐/自动换行

**目标文件**: `include/UI/Window/core/text_metrics.h`

新增两个静态方法：

```cpp
// 自动换行：将文本按 maxWidth 拆分为多行
// 支持 CJK 感知（CJK 字符前可断行）
static std::vector<std::string> wrap_text(
    ui_font* font, const std::string& text, int max_width, int font_size = 16);

// 文本对齐：返回每行文本的起始 x 坐标
// align: 0=左对齐, 1=居中, 2=右对齐
static int align_x(
    ui_font* font, const std::string& line, int container_width,
    int font_size = 16, int align = 0);
```

**换行算法**:
- 按字符遍历（UTF-8 解码）
- 累计像素宽度，超过 max_width 时在最近的可断点处换行
- 可断点：空格后、CJK 字符后
- 无合适断点时强制在当前字符处断行

### 项 2: 无字体回退

**目标文件**: `include/UI/Window/backend/rhi/rhi_ui_font_impl.h`, `src/ui_rhi/rhi_ui_font_impl.cpp`

在 `rhi_ui_font_impl` 中新增 fallback 字体链：

```cpp
// 设置备用字体链（按优先级排列）
void set_fallback_fonts(std::vector<rhi_ui_font_impl*> fallbacks);

// get_glyph 内部：当前字体 miss 时遍历 fallback 链
```

**改动点**:
- `get_glyph()`: 当 `rasterize_glyph()` 返回 false 时，遍历 fallback 链而非直接 `set_fallback_glyph()`
- 新增成员 `std::vector<rhi_ui_font_impl*> m_fallback_fonts`
- `rasterize_glyph()` 失败时检查 fallback

### 项 3: 圆角矩形 SDF 着色器

**目标文件**: `src/ui_rhi/rhi_ui_renderer.cpp`, `include/UI/Window/backend/rhi/rhi_ui_renderer.h`

新增 SDF 圆角矩形渲染路径：

**GLSL SDF 片段着色器**:
```glsl
float sdRoundedBox(vec2 p, vec2 b, float r) {
    vec2 q = abs(p) - b + vec2(r);
    return min(max(q.x, q.y), 0.0) + length(max(q, 0.0)) - r;
}
```

**渲染流程**:
1. 新增 `sdf_shader_program` 成员（GLuint）
2. `initialize_rhi_resources()` 中编译 SDF 着色器
3. `draw_rounded_rect()` 调用新的 `draw_sdf_rounded_rect()` 路径
4. 每个圆角矩形 = 1 个四边形 + SDF 片段着色器计算圆角

**uniform**: `u_rect_size` (vec2), `u_radius` (float), `u_color` (vec4), `u_border_width` (float), `u_border_color` (vec4)

### 项 4: 文本 SDF 渲染

**目标文件**: `src/ui_rhi/rhi_ui_font_impl.cpp`, `include/UI/Window/backend/rhi/glyph_atlas.h`

**SDF 生成**:
- `rasterize_glyph()` 新增 SDF 模式
- 从 stb_truetype 灰度位图生成 SDF：对每个像素计算到最近边缘的距离
- 使用 8-邻域传播算法（Jump Flooding 简化版）
- SDF 像素值 = clamp(distance / spread, 0, 1)，spread ≈ 8px

**图集集成**:
- `glyph_atlas` 新增 `bool m_sdf_mode` 配置
- SDF 模式下纹理使用 `GL_LINEAR` 过滤（允许缩放）
- 非 SDF 模式保持 `GL_NEAREST`（像素精确）

**渲染修改**:
- `draw_text()` 检测 `use_atlas_uv` 时使用 SDF 着色器
- SDF 文本着色器：`alpha = clamp((distance - 0.5) * scale + 0.5, 0, 1)`
- 通过 uniform 控制缩放因子

## [S3] 文件变更清单

| 文件 | 操作 | 内容 |
|------|------|------|
| `include/UI/Window/core/text_metrics.h` | 编辑 | 新增 wrap_text() + align_x() |
| `include/UI/Window/backend/rhi/rhi_ui_font_impl.h` | 编辑 | 新增 fallback 字体链 |
| `src/ui_rhi/rhi_ui_font_impl.cpp` | 编辑 | get_glyph fallback 逻辑 + SDF 生成 |
| `include/UI/Window/backend/rhi/glyph_atlas.h` | 编辑 | SDF 模式配置 |
| `src/ui_rhi/glyph_atlas.cpp` | 编辑 | SDF 纹理过滤模式 |
| `include/UI/Window/backend/rhi/rhi_ui_renderer.h` | 编辑 | SDF 着色器成员 |
| `src/ui_rhi/rhi_ui_renderer.cpp` | 编辑 | SDF 圆角矩形 + SDF 文本着色器 |

## [S4] 验证

- 编译通过 0 错误 0 警告
- wrap_text 正确处理中英文混排换行
- font fallback 在缺失字形时查找备用字体
- 圆角矩形渲染结果与原几何方案视觉一致
- 文本缩放时保持清晰度
