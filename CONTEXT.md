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

## 当前状态 (2026-06-17)

### 最近完成
11. **Window UI Sidebar 侧边栏控件 + Panel 扩展** ✅
    - `panel.h` 扩展：新增 `add_child()` / `remove_child()` / `clear_children()` / `children()` 重写 — 实现文档承诺的子控件管理
    - `panel.h` 扩展：新增 `set_collapsible()` / `set_collapsed()` / `toggle_collapsed()` — 实现文档承诺的折叠功能
    - `panel.h` 扩展：折叠模式只渲染标题栏 + 折叠指示器（▶/▼），子控件事件转发遵循 container 逆序模式
    - `sidebar.h` 新增：现代化侧边栏控件（~750行 header-only），支持多级嵌套导航
    - `sidebar.h` 新增功能：`sidebar_section` 递归嵌套结构 + `sidebar_item` 导航项 + `sidebar_tab` Tab 页
    - `sidebar.h` 新增功能：双边缘拖拽（左/右均可调整宽度）+ 滚动条 + 搜索过滤 + 键盘导航（↑↓←→Enter/Escape）
    - `sidebar.h` 新增功能：折叠为图标模式（`collapse_to_icons()`）+ Tab 栏切换 + 单选激活回调
    - `sidebar.h` 样式：`sidebar_style` 内嵌结构，20 个颜色字段，`apply_theme()` 从 `theme_palette` 解析
    - `ui_types.h` 新增 `control_type::sidebar` 枚举值
    - `scene.h` 新增 sidebar 工厂注册
    - 设计文档：`docs/sidebar_dock_design.md`（含 4 阶段路线图 + 15 项 API 设计 + Dock 停靠系统预留）
    - 零错误编译通过（mylib_ui_core）

### 最近完成
1. **AI 客户端框架重构 v2** ✅
   - 新增 `llm_http_client` 统一 HTTPS 客户端（强制 `httplib::SSLClient`，编译时检查 OpenSSL）
   - 新增 `llm_sse_parser` 统一 SSE 解析器（自动识别 OpenAI/Anthropic/Ollama/MiMo 格式）
   - 新增 `llm_cache` 线程安全 LRU+TTL+磁盘持久化缓存
   - 新增 `client_pool` 多后端并发池（按名路由/全部查询/竞速模式）
   - 新增 `lmstudio_backend` LM Studio 后端（继承 openai_client + 模型管理）
   - 基类 `llm_client` 新增能力声明系统（`capabilities()/has()`）+ `extended_call()` 消除 downcast
   - `types.h` 增强：`reasoning_content`, `AUDIO_INPUT`, `reasoning_budget`, `error/done` 等
   - `factory.h` 改造为注册式工厂（字符串注册替代枚举 switch）
   - 混合模式：`include/AI/client/` 头文件 ~7 个，`src/AI/client/` 源文件 10 个
   - 所有5个后端（openai/anthropic/ollama/mimo/lmstudio）使用 `llm_http_client` 统一 HTTPS
   - 移除所有 `httplib::Client`（非 SSL）使用，只允许 `httplib::SSLClient`
   - `llm_config` 增加 `extra` 扩展字段 map，支持任意后端自定义配置
   - `chat_mode.h` 适配：`unique_ptr`→`shared_ptr`（工厂新返回类型）
   - `mylib_AI` 从 INTERFACE 改为 STATIC 库，链接 httplib+OpenSSL 为硬性要求
   - 零错误零警告编译通过

1. **RHI 对外抽象去后端特有词汇 — Step 9 (CV_frame GPU 后端重构)** ✅
   - `gpu_backend.h` 公有头去除所有 GL/DX12 后端具体头文件
   - 后端实现完全隔离到 `gpu_backend.cpp` 编译单元（匿名命名空间）
   - `gpu_backend_decl.h` 保持与主头文件一致，删除旧的 `_opengl/_dx12` 私有方法声明
   - 公有头仅依赖 RHI 抽象层（`rhi/rhi.h`, `rhi/compute_shader.h`, `rhi/active_device.h`）
   - `mylib_cv_frame_gpu` 和 `example_cv_frame_gpu` 编译通过
   - 同步修复 `hash_library.cpp` 中 2 处 `directory_iterator::recursive` API 误用及 `print` 格式化调用

2. **Window UI 控件 API 审查与重构** ✅
   - 完成三阶段重构：架构统一 → API 对齐 → 透明度与样式统一
   - `text_input` 重写继承 `control_base`，`uint32_t`→`color` 体系
   - `control_base` 新增 `set_font`/`get_font` 虚方法，消除 7 处重复
   - `panel`/`popup` 新增 `set_text`/`get_text`→`title` 转发
   - `text_editor` 新增 `get_text()` 方法
   - `context_menu` 新增 `add_item(text,callback)` 重载
   - 消除 6 处硬编码 RGB 颜色，改为运行时从主题 `pal` 解析
   - 修复 `context_menu::render_scrollbar()` 中 `pal` 未声明的预存 bug
   - `test_theme.cpp` 新增 Group 10（14项 API 一致性测试）
   - 40/40 测试全部通过

2. **终端 UI 重构** ✅
   - API 简化：移除 25 个免费函数包装器
   - 代码量 -53%（~3700 行 → ~1750 行）
   - Canvas 单缓冲差异渲染 + 全局背景色
   - OpenCode 风格主题（Catppuccin 配色）
   - 统一原始模式管理，消除 6 处 UTF-8 重复
   - 可视化展示 demo + 8 组逻辑单元测试

3. **RHI计算着色器集成** ✅
   - 新增 `gpu_dispatch.h`
   - 实现池化、拼接、DFL解码GPU加速
   - 预期性能提升10-50倍

4. **YOLOv8功能完善** ✅
   - 训练接入真实数据集
   - 推理接口实现
   - GPU后端支持

5. **ai_cli 终端 UI 模式** ✅
   - 新增 `ui_mode.h`：10 个命令的交互式主菜单 + 参数表单
   - `main.cpp`：无参数启动自动进入 UI 模式
   - `interactive_menu.h`：新增 `set_background_color()` API
   - `terminal_ui.h`：`read_key()` 改用 `_getch()`，修复箭头键可靠性
   - 方向键 + 数字快捷键导航，Tab 切换表单焦点，q/Esc 退出
   - OpenCode 主题硬编码配色

6. **CV_frame 图像哈希识别子模块** ✅
   - 新增 `image_hash/` 子模块，4 种哈希算法：aHash / dHash / pHash / 颜色直方图
   - `hash_database`：二进制持久化 + unordered_map 索引精确匹配 + 分块并行相似搜索
   - `hash_library`：素材库管理，`library_info.json` 元数据（image_count / categories / viewport）
   - 文件夹批量导入，线程池加速（compute_all 4路并行、find_similar/find_combined 分块扫描）
   - `cv_frame.h` 升级为静态库（INTERFACE → STATIC），链接 mylib_thread / nlohmann_json
   - 8 组单元测试覆盖算法正确性、鲁棒性、CRUD、持久化、素材库、多线程

7. **Window UI 阶段1-3修复与功能补全** ✅ (commit ca5c332)
   - **阶段1关键修复**：
     - `text_input` 添加 `create()`/`get_static_type()`，注册到工厂
     - 5 个控件注册工厂（text_display/text_editor/text_input/i18n_label/i18n_button）
     - `font_manager.h` UAF 风险修复：`register_font()` 改为不接管所有权
     - 新增 6 控件接口修复（checkbox/container/dropdown/image/progress_bar/slider）
     - `SDL_MAIN_HANDLED` 安全定义（`#ifndef` 检查）
     - `text_display.h` 语法修复（成员变量移入类内部）
   - **阶段2测试覆盖**：
     - 新增 `test_controls.cpp`（52 个单元测试）
     - 8 组测试：Checkbox/Progress Bar/Dropdown/Slider/Scroll List/Layout/Text Display/Factory Registration
     - 52/52 全部通过
   - **阶段3功能补全**：
     - `progress_bar` 不确定模式动画：`update(float dt)`、条纹循环移动、尾迹渐变
     - `dropdown` 键盘导航：↑↓箭头/Enter/Esc/Home/End、跳过分隔符、自动上/下展开
     - `text_display` 自动换行：`set_word_wrap()`、中/英文字符宽度区分、多行渲染

8. **Window UI 全面审查（代码+文档+资源生命周期）** ✅
   - 五维度审查：架构设计、功能完整性、代码质量、文档一致性、资源生命周期
   - 发现 P0 阻断性 3 项（Phase B 崩溃、clipboard Shell 注入、TEXTINPUT 路由缺失）
   - 发现资源生命周期 10 项问题（image 悬垂指针、font_manager 静态析构风险、set_borderless 渲染器悬垂等）
   - 提出自动资源释放架构方案（RAII 链 + shared_ptr + 显式 clear 时序）
   - 检查文档-代码一致性 4 处不一致（事件分发顺序、测试文件名、ui_event 签名、backend_registry API）
   - 输出完整审查报告 `docs/ui/window_ui/09_code_review_2026-06-16.md`

9. **Window UI 审查报告修复 — 全部完成** ✅
   - **P0（3项阻断性）**：
     - Phase B 崩溃：添加 `theme_manager::get().init()` 保护 + Scene 5 `mouse_down` → `mouse_move` 事件类型修正
     - clipboard Shell 注入：`system()` 替换为 `popen()` 安全管道写入
     - `SDL_TEXTINPUT` 路由：移除 early return，基于 `m_focused` 直接路由到焦点窗口
   - **P1（4项高优先）**：
     - clipboard Unicode：`CF_TEXT` → `CF_UNICODETEXT`，支持完整 Unicode（copy/paste/has_text 全改）
     - text_editor 渲染顺序：选择区域背景绘制提前到文本绘制之前，解决选区遮盖文本问题
     - font_manager 静态析构：`shutdown_all()` 中添加 `font_manager::instance().clear()` + `sdl2_font_cache::instance().clear()`
     - set_borderless 渲染器悬垂：重建窗口前先 `m_device.reset()`，重建后重新创建 device
   - **P2（5项）**：
     - image 控件裸指针 → `shared_ptr<ui_texture>`，兼容旧接口（`raw_texture_` 不拥有所有权）
     - device 计数器递减：sdl2_texture/sdl2_font 析构回调 `m_on_destroy` 递减 m_texture_count/m_font_count
     - 文档-代码一致性 4 处修复（事件分发顺序、ui_event 签名 win_id 参数、backend_registry API 更新）
     - rhi_ui_texture `create_texture` 返回 `unique_ptr`（替代裸指针）
   - 编译验证通过（UI 全部 target 成功）

10. **Window UI 审查报告 P3 长期优化（6/7 项完成）** ✅
    - **P3-7 字符度量抽象层**：新增 `text_metrics.h`，消除 12 处硬编码字符宽度（`size * 9`、`font_size * 3/5`、`font_size / 2` 等）
    - **P3-5 子控件遍历接口**：`control_base` 新增 `children()` / `for_each_child()` / `find_child()` / `find_child_by_name()`
    - **P3-4 TAB 焦点导航**：`scene::navigate_focus()` 深度优先树顺序焦点切换 + `is_focusable()`/`set_focused()`/`is_focused()` 接口
    - **P3-2 SDL 耦合解耦**：`event_converter.h` 接口 + `sdl2_event_converter.h` 实现，核心路由不再直接访问 SDL_Event
    - **P3-3 Mock 渲染器**：`mock_renderer.h` + `mock_font.h` + `mock_texture.h`，无窗口控件单元测试
    - **P3-1 text_editor 6 项功能**：查找替换、自动缩进、括号匹配、多光标、代码片段、小地图
    - context_menu.h / text_editor.h / text_display.h / window_titlebar.cpp 全面使用 text_metrics
    - `mylib_ui_core` / `mylib_ui_rhi` / `mylib_ui_sdl2` / `test_window_ui` 编译通过

### 进行中
- **AI 模块 RHI 计算管线兼容** — `compatible_gpu_backend.h` 引用 RHI 计算管线时存在编译问题，需修复 `m_dispatcher` 等定义缺失
- GPU反向传播实现

### 待完成
- GPU反向传播测试
- 性能基准测试
- **Window UI P2（1 项未完成）**：
  - model/control_base 职责分裂（架构重构，建议单独 PR）
- **Window UI RHI 后端**：
  - RHI 文本渲染缩放失真 + 临时方案 FIXME
  - RHI Phase 4d 命令抽象
  - RHI 文本对齐/自动换行
  - 主题动画代码被 HACK 禁用
- **Window UI 基础设施**：
  - 统一测试运行器（ctest 聚合）
- **Window UI P3（1 项未完成）**：
  - popup 多实例支持 / split_panel 完善（长期优化）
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

### Window UI 架构
```
窗口适配器 (SDL2/GLFW/DX12)
    ↓
核心抽象 (ui_renderer / ui_context / ui_event)
    ↓
控件体系 (control_base)
    ├── button / label / text_display / text_editor
    ├── panel / split_panel / popup
    ├── toolbar / status_bar / scroll_list
    └── context_menu / text_input
        ↓
主题系统 (theme_manager + theme_palette)
    ├── Fluent 主题
    └── Material 主题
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
- `include/CV_frame/image_hash/hash_algorithms.h` - 图像哈希算法
- `include/CV_frame/image_hash/hash_database.h` - 哈希数据库索引
- `include/CV_frame/image_hash/hash_library.h` - 素材库管理
- `include/CV_frame/image_hash/image_hash.h` - 图像哈希主入口
- `src/CV_frame/hash_algorithms.cpp` - 哈希算法实现
- `src/CV_frame/hash_database.cpp` - 数据库实现
- `src/CV_frame/hash_library.cpp` - 素材库实现
- `examples/test_terminal_ui.cpp` - 单元测试
- `examples/demo_terminal_ui.cpp` - 可视化展示
- `examples/test_theme.cpp` - Window UI 主题与 API 一致性单元测试
- `examples/test_theme_window.cpp` - Window UI 控件可视化测试
- `examples/test_image_hash.cpp` - 图像哈希单元测试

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

1. **Window UI P0 修复 — 阻断性问题**
   - 修复 Phase B 崩溃（theme_manager::init 保护 + set_borderless 安全重建 + Scene 5 事件修正）
   - clipboard Shell 注入修复（popen/临时文件方案）
   - SDL_TEXTINPUT 路由修复
   - CONTEXT.md 同步最新状态 ✅

2. **Window UI P1 修复 — 资源生命周期与高优先**
   - clipboard Unicode 修复（CF_UNICODETEXT）
   - text_editor 渲染顺序修正
   - font_manager 静态析构风险（shutdown_all 中显式 clear）
   - set_borderless 渲染器悬垂修复

3. **Window UI 阶段2b — 补全功能**
   - RHI Phase 4d 命令抽象
   - RHI 文本对齐/自动换行
   - text_editor 6 功能（优先级：查找替换 > 自动缩进 > 括号匹配 > 多光标 > 代码片段 > 代码小地图）

4. **Window UI 阶段3 — 基础设施改进**
   - 统一测试运行器（ctest 聚合多个 exe）
   - 焦点管理（TAB 导航）
   - 子控件遍历接口 `for_each_child`/`children()`
   - Mock 渲染器（无窗口控件单元测试）
   - 字符度量抽象层（消除所有硬编码字符宽度）

5. **Window UI 阶段4 — 长期优化**
   - popup 多实例支持
   - split_panel 独立实现
   - DX12 窗口适配器完善
   - SDF 圆角矩形着色器
   - 核心层 SDL 耦合解耦（事件转换器抽象）

6. **性能测试**
   - 编写GPU加速性能基准测试
   - 对比CPU和GPU实现性能
   - 优化热点代码

7. **功能完善**
   - 实现GPU反向传播
   - 完善测试覆盖
   - 优化内存管理

8. **终端 UI 完善**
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
- [Window UI模块文档](./include/UI/Window/README.md)
- [Window UI全面审查报告](./docs/window_ui_code_review_2026-06-16.md)
- [Terminal UI模块文档](./include/UI/Terminal/README.md)
