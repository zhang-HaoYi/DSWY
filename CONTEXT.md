# My_lib 项目上下文

C++ 工具库，含 AI网络、RHI渲染、Audio音频、CV视觉、兼容层、UI 六大模块。

## 里程碑

| 阶段 | 状态 | 要点 |
|------|------|------|
| AI 客户端框架 v2 | ✅ | 5后端统一HTTPS、SSE解析器、LRU缓存、并发池、注册式工厂 |
| RHI 抽象去后端词汇 | ✅ | Step 9-10：GPU后端隔离、字形图集、公有头GL泄漏修复 |
| Window UI 审查修复 | ✅ | P0-P3共20+项：布局引擎、Sidebar、控件API重构、Mock渲染器 |
| Window UI 动画引擎 | ✅ | 阶段C：easing函数、tween补间、animation_manager，6项引导式测试 |
| Window UI 控制台输出 | ✅ | 阶段D：console_output控件、环形缓冲、ANSI色、精确搜索高亮 |
| Window UI Markdown优化 | ✅ | 阶段E：代码块渲染优化、块展开动画、标题装饰线/阴影/引用块 |
| Window UI 控件动画增强 | ✅ | 阶段F：button/checkbox/slider/progress_bar/popup/text_editor动画 |
| 终端 UI 重构 | ✅ | 代码量-53%，Canvas差异渲染，8组单元测试 |
| CV 图像哈希子模块 | ✅ | 4种哈希算法、二进制持久化、并行搜索、素材库管理 |
| AI CLI 终端UI模式 | ✅ | 交互式主菜单+参数表单，方向键导航 |
| YOLOv8 功能完善 | ✅ | 真实数据集训练、推理接口、GPU后端 |

## 进行中

- **AI 模块 RHI 计算管线兼容** — `compatible_gpu_backend.h` 编译问题，`m_dispatcher` 定义缺失
- **GPU 反向传播实现**

## 待完成

### 高优先
- GPU 反向传播测试 + 性能基准测试
- RHI Phase 4d 命令抽象
- RHI 文本渲染缩放失真修复 + 文本对齐/自动换行
- 统一测试运行器（ctest 聚合）

### 中优先
- text_editor 查找替换（最高优先功能）
- 控件 `model/control_base` 职责分裂重构（建议单独 PR）
- 终端 UI 控件扩展（spinner、列表/树形视图）

### 长期
- popup 多实例支持 / split_panel 完善
- DX12 窗口适配器完善
- 主题动画代码恢复（当前被 HACK 禁用）

## 技术架构

```
音频: audio_manager → audio_factory → audio_backend_registry → audio_system
GPU:  compatible_gpu_manager → gpu_dispatch_helper → compute_shader_dispatcher → GPU后端
Window UI: 窗口适配器 → 核心抽象 → 控件体系 → 主题系统 → 动画引擎
终端 UI: terminal_ui_manager → canvas → primitives → control
```

## 关键文件

| 模块 | 文件 |
|------|------|
| AI客户端 | `include/AI/client/llm_client.h`, `src/AI/client/llm_http_client.cpp` |
| GPU兼容层 | `include/AI/network/Compatible/gpu_dispatch.h`, `compatible_gpu_backend.h` |
| RHI | `include/rhi/compute_shader.h`, `glyph_atlas.h` |
| 音频 | `include/audio/audio_factory.h`, `sdl2/sdl2_audio.h` |
| Window UI | `include/UI/Window/core/animation.h`, `control/base.h`, `scene.h`, `control/model/console_output.h` |
| 终端UI | `include/UI/Terminal/terminal_ui.h`, `canvas.h`, `control/text_input.h` |
| CV哈希 | `include/CV_frame/image_hash/image_hash.h`, `hash_database.h` |
| 测试 | `examples/test_theme.cpp`, `test_controls.cpp`, `test_image_hash.cpp`, `test_window_ui.cpp` |

## 开发环境

- **编译器**: MSVC 14.44 / GCC (MinGW64)
- **包管理**: vcpkg (`E:\Environment\c++\vcpkg`)
- **构建**: CMake 3.20+, C++20
- **规范**: 全中文注释、任务完成即提交、README/CHANGELOG 同步更新

## 相关文档

- [CHANGELOG](./CHANGELOG.md)
- [Window UI 审查报告](./docs/window_ui_code_review_2026-06-16.md)
- [Window UI 开发日志](./docs/window_ui_dev_log.md)
- [Sidebar 设计文档](./docs/sidebar_dock_design.md)
- [AI network](./include/AI/network/README.md) | [RHI](./include/rhi/README.md) | [Audio](./include/audio/README.md) | [Window UI](./include/UI/Window/README.md) | [Terminal UI](./include/UI/Terminal/README.md)
