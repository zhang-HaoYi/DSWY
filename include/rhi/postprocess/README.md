# RHI 后处理模块 (PostProcess)

## 模块概述

后处理模块提供了一套完整的屏幕空间后处理效果系统，支持 HDR 色调映射、泛光、色彩校正等常用效果。模块采用效果链架构，可灵活组合多个后处理效果，并通过 ping-pong 缓冲优化渲染性能。

### 核心特性

- **效果链架构**：支持多个后处理效果的顺序组合与管理
- **参数化控制**：每个效果支持运行时参数调整
- **Ping-Pong 缓冲**：自动管理中间渲染目标，优化内存使用
- **质量级别**：支持低/中/高/超高质量级别设置
- **OpenGL 4.6**：基于现代 OpenGL 着色器实现

---

## 文件说明

| 文件 | 说明 |
|------|------|
| `post_effect.h` | 后处理效果基类，定义参数系统与生命周期接口 |
| `effect_chain.h` | 效果链管理器，管理多个效果的顺序应用 |
| `render_target.h` | 渲染目标，管理离屏 FBO 与纹理 |
| `fullscreen_quad.h` | 全屏四边形，提供屏幕空间渲染几何体 |
| `tone_mapping.h` | 色调映射效果，HDR → LDR 转换 |
| `bloom.h` | 泛光效果，亮部提取 + 高斯模糊 + 合成 |
| `color_correction.h` | 色彩校正，亮度/对比度/饱和度/伽马调整 |
| `postprocess.h` | 聚合头文件，包含便捷初始化函数 |

---

## 后处理效果详解

### 1. 色调映射 (Tone Mapping)

将 HDR 高动态范围颜色映射到 LDR 显示范围，支持多种算法：

| 模式 | 说明 |
|------|------|
| `reinhard` | 经典 Reinhard 算法，简单高效 |
| `reinhard_extended` | Reinhard 扩展版，支持白点调节 |
| `aces` | ACES 电影级色调映射 |
| `uncharted2` | Uncharted 2 Filmic 曲线 |
| `aces_fitted` | ACES 近似拟合版（默认推荐） |

**参数：**
- `exposure`：曝光度 (0.01 ~ 10.0)
- `gamma`：伽马值 (0.5 ~ 4.0)
- `white_point`：白点值 (0.1 ~ 10.0)
- `enable_gamma`：是否启用伽马校正

### 2. 泛光效果 (Bloom)

模拟真实相机的高光溢出效果，通过三步实现：
1. **亮部提取**：根据阈值提取场景亮部区域
2. **高斯模糊**：对亮部进行双向高斯模糊
3. **合成叠加**：将模糊结果叠加回原场景

**参数：**
- `threshold`：亮度提取阈值 (0.0 ~ 5.0)
- `intensity`：泛光强度 (0.0 ~ 3.0)
- `radius`：模糊半径 (1.0 ~ 20.0)
- `soft_knee`：软阈值过渡 (0.0 ~ 1.0)

### 3. 色彩校正 (Color Correction)

提供全面的色彩调整功能：

**参数：**
- `brightness`：亮度偏移 (-1.0 ~ 1.0)
- `contrast`：对比度系数 (0.0 ~ 3.0)
- `saturation`：饱和度系数 (0.0 ~ 3.0)
- `gamma`：伽马值 (0.5 ~ 4.0)
- `hue_shift`：色调偏移 (-1.0 ~ 1.0)
- `enable_gamma`：启用伽马校正
- `enable_hue`：启用色调偏移

---

## 使用示例

### 基础用法：创建默认效果链

```cpp
#include <rhi/postprocess/postprocess.h>

using namespace rhi::postprocess;

// 创建默认效果链（色调映射 → 泛光 → 色彩校正）
auto chain = create_default_chain(1920, 1080);

// 在渲染循环中应用后处理
void render_frame(GLuint scene_texture) {
    // scene_texture: 场景渲染结果纹理
    // 0: 输出到默认帧缓冲区（屏幕）
    chain->process(scene_texture, 0);
}
```

### 自定义效果链

```cpp
#include <rhi/postprocess/postprocess.h>

using namespace rhi::postprocess;

void setup_postprocess() {
    // 创建效果链
    auto chain = std::make_unique<effect_chain>();
    chain->initialize(1920, 1080);

    // 添加色调映射效果
    auto tone_mapping = std::make_shared<tone_mapping_effect>();
    tone_mapping->set_mode(tone_map_mode::aces_fitted);
    tone_mapping->set_param("exposure", 1.2f);
    chain->add_effect(tone_mapping);

    // 添加泛光效果
    auto bloom = std::make_shared<bloom_effect>();
    bloom->set_param("threshold", 0.9f);
    bloom->set_param("intensity", 0.6f);
    bloom->set_param("radius", 8.0f);
    chain->add_effect(bloom);

    // 添加色彩校正效果
    auto color_correction = std::make_shared<color_correction_effect>();
    color_correction->set_param("saturation", 1.1f);
    color_correction->set_param("contrast", 1.05f);
    chain->add_effect(color_correction);
}
```

### 运行时调整参数

```cpp
// 获取效果并修改参数
auto bloom = std::dynamic_pointer_cast<bloom_effect>(
    chain->get_effect("bloom")
);
if (bloom) {
    bloom->set_param("intensity", 0.8f);
    bloom->set_param("threshold", 1.0f);
}

// 动态启用/禁用效果
auto tone_mapping = chain->get_effect("tone_mapping");
if (tone_mapping) {
    tone_mapping->set_enabled(false);  // 临时禁用
}

// 调整色调映射模式
auto tm = std::dynamic_pointer_cast<tone_mapping_effect>(
    chain->get_effect("tone_mapping")
);
if (tm) {
    tm->set_mode(tone_map_mode::uncharted2);
}
```

### 窗口大小变化处理

```cpp
void on_window_resize(uint32_t width, uint32_t height) {
    chain->on_resize(width, height);
}
```

### 自定义后处理效果

```cpp
class custom_effect : public rhi::postprocess::post_effect {
public:
    custom_effect() : post_effect("custom") {
        register_param(effect_param::make_float("my_param", 1.0f, 0.0f, 2.0f, "自定义参数"));
    }

    bool initialize(fullscreen_quad* quad) override {
        post_effect::initialize(quad);
        // 编译着色器...
        return true;
    }

    void apply(GLuint input_texture, GLuint output_fbo,
               uint32_t width, uint32_t height) override {
        if (!enabled_) return;
        // 应用效果...
    }

    void shutdown() override {
        // 释放资源...
    }
};
```

---

## 效果顺序建议

推荐的后处理效果应用顺序：

1. **色调映射** (Tone Mapping) - HDR → LDR 转换
2. **泛光** (Bloom) - 高光溢出效果
3. **色彩校正** (Color Correction) - 最终色彩调整

> **注意**：色调映射应最先执行，确保后续效果在 LDR 空间工作。

---

## 依赖关系

```
postprocess
├── rhi/opengl/
│   ├── gl_shader.h      着色器编译与管理
│   ├── gl_texture.h     纹理资源
│   ├── gl_utils.h       OpenGL 工具函数
│   └── glew_init.h      GLEW 初始化
├── rhi/types.h          RHI 类型定义
└── message/print.hpp    日志输出
```

### 外部依赖

- **OpenGL 4.6** - 核心图形 API
- **GLEW** - OpenGL 扩展加载器
- **C++17** - 需要 `std::any`、`std::shared_ptr` 等特性

---

## 架构设计

```
┌─────────────────────────────────────────────────────────┐
│                    effect_chain                          │
│  ┌─────────┐    ┌─────────┐    ┌─────────┐             │
│  │ ping    │ ←→ │ pong    │    │ pool    │             │
│  │ target  │    │ target  │    │         │             │
│  └─────────┘    └─────────┘    └─────────┘             │
│       ↓              ↓                                  │
│  ┌─────────────────────────────────────────────────┐   │
│  │              effects_ (效果列表)                  │   │
│  │  ┌──────────┐ ┌──────────┐ ┌──────────┐        │   │
│  │  │tone_map  │→│  bloom   │→│color_corr│ → 输出  │   │
│  │  └──────────┘ └──────────┘ └──────────┘        │   │
│  └─────────────────────────────────────────────────┘   │
└─────────────────────────────────────────────────────────┘
```

### 核心类关系

- **post_effect**：抽象基类，定义效果生命周期与参数系统
- **effect_chain**：管理效果列表，协调 ping-pong 渲染
- **render_target**：封装 FBO + 纹理，支持离屏渲染
- **fullscreen_quad**：提供全屏四边形几何体，简化屏幕空间渲染

---

## 性能优化建议

1. **按需启用效果**：禁用不需要的效果以减少 draw call
2. **降低中间分辨率**：泛光效果可使用 1/2 或 1/4 分辨率
3. **合并简单效果**：将多个简单色彩调整合并到单个着色器
4. **使用质量级别**：在低端设备上降低效果质量

---

## 版本信息

- **版本**：1.0.0
- **最低 OpenGL 版本**：4.6 Core
- **C++ 标准**：C++17
- **最后更新**：2026-06-08
