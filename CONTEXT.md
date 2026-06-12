# My_lib 项目上下文

本文档记录项目的当前状态、架构信息和开发上下文。

## 项目概述

**My_lib** 是一个C++工具库，提供AI网络、RHI渲染、计算机视觉、音频系统等功能模块。

### 核心模块
- **AI/network**：神经网络计算模块，支持训练、推理、GPU加速
- **RHI**：渲染硬件接口，支持DirectX 12和OpenGL后端
- **Audio**：音频系统模块，基于工厂模式，支持SDL2后端
- **CV_frame**：计算机视觉模块
- **Compatible**：兼容层，支持YOLOv8等模型
- **UI/Terminal**：终端用户界面模块

## 当前状态 (2026-06-12)

### 最近完成
1. **终端 UI 重构** ✅
   - API 简化：移除 25 个免费函数包装器
   - 代码量 -53%（~3700 行 → ~1750 行）
   - Canvas 单缓冲差异渲染 + 全局背景色
   - OpenCode 风格主题（Catppuccin 配色）
   - 统一原始模式管理，消除 6 处 UTF-8 重复
   - 可视化展示 demo + 8 组逻辑单元测试

2. **RHI计算着色器集成** ✅
   - 新增 `gpu_dispatch.h`
   - 实现池化、拼接、DFL解码GPU加速
   - 预期性能提升10-50倍

3. **YOLOv8功能完善** ✅
   - 训练接入真实数据集
   - 推理接口实现
   - GPU后端支持

### 进行中
- 性能测试与优化
- GPU反向传播实现

### 待完成
- GPU反向传播测试
- 性能基准测试
- 更多终端 UI 控件（进度条动画自动刷新等）

## 技术架构

### 音频模块架构
```
audio_manager (全局管理器)
    ↓ 创建
audio_factory (工厂)
    ↓ 查询
audio_backend_registry (后端注册中心)
    ↓ 创建
audio_system (音频系统)
    ├── audio_device (音频设备)
    ├── audio_mixer (混音器)
    └── audio_clip (音频片段)
```

### GPU加速架构
```
兼容GPU管理器 (compatible_gpu_manager)
    ↓ 初始化
GPU dispatch辅助类 (gpu_dispatch_helper)
    ↓ 使用
RHI计算着色器调度器 (compute_shader_dispatcher)
    ↓ 调度
GPU后端 (DX12/OpenGL)
    ↓ 执行
计算着色器 (GLSL/HLSL)
```

### 终端 UI 架构
```
terminal_ui_manager (全局管理器)
    ↓ 管理
canvas (画布引擎)
    ├── 单缓冲差异渲染
    ├── 全局背景色 (ansi::reset 重定向)
    └── dirty_rect 脏区域追踪
        ↓
primitives (绘制原语)
    ├── 文本对齐 / 多行文本
    ├── 进度条 / 表格
    ├── 边框 / 阴影 / 按钮
    └── 复选框 / 单选框
        ↓
control (交互控件)
    ├── text_input (文本输入)
    └── interactive_menu (菜单)
```

### 关键文件
- `include/audio/audio_types.h` - 音频类型定义
- `include/audio/audio_interface.h` - 音频抽象接口
- `include/audio/audio_factory.h` - 音频工厂与注册中心
- `include/audio/sdl2/sdl2_audio.h` - SDL2音频后端实现
- `include/AI/network/Compatible/gpu_dispatch.h` - GPU dispatch实现
- `include/AI/network/Compatible/compatible_gpu_backend.h` - 兼容GPU管理器
- `include/rhi/compute_shader.h` - RHI计算着色器调度器
- `include/AI/network/gpu/gpu_backend.h` - GPU后端
- `include/UI/Terminal/terminal_ui.h` - 终端UI管理器
- `include/UI/Terminal/canvas.h` - 画布核心
- `include/UI/Terminal/primitives.h` - 绘制原语
- `include/UI/Terminal/color.h` - 颜色系统与多主题
- `include/UI/Terminal/text_utils.h` - UTF-8工具
- `include/UI/Terminal/control/text_input.h` - 文本输入控件
- `include/UI/Terminal/control/interactive_menu.h` - 菜单控件
- `examples/test_terminal_ui.cpp` - 单元测试
- `examples/demo_terminal_ui.cpp` - 可视化展示

## 开发环境

### 编译器
- **MSVC**: D:\Visual Studio\VC\Tools\MSVC\14.44.35207\bin\Hostx64\x64\cl.exe
- **GCC**: D:\Dev-Cpp\MinGW64\bin\g++.exe

### 包管理器
- **vcpkg**: E:\Environment\c++\vcpkg

### 构建系统
- CMake 3.20+
- C++20标准

## 已知问题

### 已修复
1. ✅ YOLOv8训练未接入真实数据集
2. ✅ 模型保存路径未规范化
3. ✅ YOLOv8推理接口缺失
4. ✅ RHI调度器未集成

### 待解决
1. ⏳ 各层backward的GPU实现
2. ⏳ 性能基准测试
3. ⏳ 完整测试覆盖

## 性能指标

### GPU加速效果 (预期)
- 矩阵乘法：10-50倍加速
- 卷积运算：10-50倍加速
- 池化操作：10-50倍加速
- DFL解码：10-50倍加速

### 当前限制
- GPU反向传播未实现，训练仍部分依赖CPU
- 需要完整的性能基准测试验证

## 开发规范

### 代码规范
- 全中文注释和命名
- 关键逻辑必须添加注释
- 遵循项目现有代码风格

### 文档规范
- 任务完成后立即更新README
- 记录上下文变更
- 维护CHANGELOG

### Git规范
- 任务完成且无错误后自动提交
- 提交信息清晰描述变更

## 下一步计划

1. **性能测试**
   - 编写GPU加速性能基准测试
   - 对比CPU和GPU实现性能
   - 优化热点代码

2. **功能完善**
   - 实现GPU反向传播
   - 完善测试覆盖
   - 优化内存管理

3. **终端 UI 完善**
   - 进度条动画自动刷新（spinner 组件）
   - 列表/树形视图控件
   - 终端尺寸变化监听
   - POSIX 兼容原始模式

## 相关文档

- [变更日志](./CHANGELOG.md)
- [阻断性问题记录](./docs/ai_cli_blocking_阻断性问题.md)
- [AI network模块文档](./include/AI/network/README.md)
- [RHI模块文档](./include/rhi/README.md)
- [Audio模块文档](./include/audio/README.md)
