# Window UI 模块：架构与设计哲学

## 1. 模块概述与核心痛点

Window UI 模块是一个**无外部GUI框架依赖**的纯C++窗口化UI框架，旨在解决以下核心痛点：

1. **跨平台窗口管理**：统一 SDL2、DirectX 12 等后端的窗口创建和事件处理，平台适配器通过 `event_converter` 抽象完全解耦。
2. **高性能渲染**：提供批处理渲染管线，支持现代 GPU 加速（OpenGL/DX12）。
3. **灵活的控件系统**：21个内置控件类（含 Sidebar 侧边栏），支持主题化、布局、国际化、折叠面板、焦点导航。
4. **多窗口支持**：原生支持多窗口应用，包括焦点管理和跨窗口通信。
5. **可扩展架构**：通过抽象接口、工厂模式和字符串注册，轻松添加新后端或自定义控件。
6. **可测试性**：`mock_renderer` + `event_converter` 抽象，控件单元测试无需创建窗口。
7. **窗口自适应拉伸布局引擎**：窗口 resize 时控件根据 `stretch_mode` 自动重排，支持 fill/fill_h/fill_v/anchor 等模式。

## 2. 四层架构详解

Window UI 采用分层架构，每层职责清晰，通过抽象接口解耦。

### 架构图（Mermaid）

```mermaid
graph TB
    subgraph "Layer 4: Multi-Window Management"
        WM[window_manager<br/>全局单例]
        WC[window_context<br/>每窗口上下文]
        WID[window_id<br/>唯一标识]
        EC[event_converter<br/>事件转换器接口]
    end

    subgraph "Layer 3: Scene + Controls + Theme"
        SC[scene<br/>控件容器 + 焦点导航]
        CB[control_base<br/>控件基类 (Mixin 组合模式)]
        MIX[mixin模块<br/>property/style/layout<br/>event/hierarchy/animation]
        SID[sidebar<br/>侧边栏控件]
        TM[theme_manager<br/>主题管理]
        WT[window_theme<br/>窗口主题]
        MT[text_metrics<br/>字符度量抽象]
        MR[mock_renderer<br/>Mock 渲染器]
    end

    subgraph "Layer 2: Adapter Layer"
        A[ui_window_adapter<br/>适配器接口]
        SA[sdl2_window_adapter]
        DA[dx12_window_adapter]
    end

    subgraph "Layer 1: Core Abstractions + Backend"
        UR[ui_renderer<br/>渲染接口]
        UC[ui_context<br/>上下文接口]
        UD[ui_device<br/>设备接口]
        UE[ui_event<br/>variant事件系统]
        BR[ui_backend_registry<br/>后端注册]
    end

    subgraph "Backend Implementations"
        SDL2[SDL2 Backend<br/>sdl2_backend / sdl2_event_converter]
        RHI[RHI Backend<br/>rhi_backend / rhi_*]
    end

    WM --> WC
    WC --> SC
    SC --> CB
    CB --> MIX
    SC --> SID
    TM --> WT
    WC --> A
    A --> SA
    A --> DA
    SA --> SDL2
    DA --> RHI
    SDL2 --> UR
    SDL2 --> UC
    SDL2 --> UD
    RHI --> UR
    RHI --> UC
    RHI --> UD
    BR --> SDL2
    BR --> RHI
    EC -.->|解耦| SA
    EC -.->|解耦| DA
```

### 各层职责

| 层级 | 组件 | 职责 |
|------|------|------|
| **Layer 4** | `window_manager` | 全局窗口管理、SDL 事件泵、焦点路由、`shutdown_all` 安全清理 |
| | `window_context` | 每窗口状态（适配器、场景、事件队列、渲染管线） |
| | `window_id` | 窗口唯一标识（基于 `uid::UID`） |
| | `event_converter` | **平台事件→ui_event 转换器接口**（P3-2，解耦核心层与 SDL） |
| **Layer 3** | `scene` | 控件容器、生命周期钩子（enter/exit/pause/resume）、TAB 焦点导航 |
| | `control_base` | **控件基类（Mixin 组合模式 v3.0）**: 6个职责模块(property/style/layout/event/hierarchy/animation)，单一职责，灵活组合，向后兼容 |
| | `mixin` | **职责拆分模块**: property_mixin(基础属性)、style_mixin(样式)、layout_mixin(布局)、event_handler(事件)、hierarchy_mixin(层级)、animation_mixin(动画，按需创建) |
| | `sidebar` | 现代化侧边栏（多级嵌套导航、Tab 栏、搜索、双边缘拖拽、折叠图标） |
| | `theme_manager` | 控件调色板（20+颜色令牌）、主题注册、`toggle_light_dark`、`init` 保护 |
| | `window_theme` | 窗口外壳外观（边框、阴影、标题栏） |
| | `text_metrics` | **字符度量抽象层**（P3-7，消除 12 处硬编码字符宽度） |
| | `mock_renderer` | **Mock 渲染器**（P3-3，无窗口控件单元测试，记录 draw commands） |
| **Layer 2** | `ui_window_adapter` | 平台窗口抽象（CRTP 模式），`set_borderless` 等窗口属性代理 |
| | SDL2/DX12 适配器 | 具体平台实现 |
| **Layer 1** | `ui_renderer` | 纯虚绘制接口（draw_rect, draw_text, draw_rounded_rect 等） |
| | `ui_context` | 纯虚窗口与帧控制接口 |
| | `ui_device` | 纯虚资源创建接口（create_texture → `unique_ptr`，create_font → `unique_ptr`） |
| | `ui_event` | **类型安全事件系统**（`std::variant<monostate, ui_mouse_data, ui_key_data, ui_text_input_data, ui_window_data>`） |
| | `ui_backend_registry` | 后端工厂注册表，`register_all_backends()` + `create_context()` |

## 3. control_base 的 Mixin 组合模式（v3.0 重构）

**设计原则**: 单一职责原则（SRP） + 按需组合 + 向后兼容

**重构动机**: 原 `control_base` 承担过多职责（属性/样式/布局/事件/动画/层级），代码耦合度高，难以维护。

**解决方案**: 采用 **Mixin 组合模式**，将职责拆分为 6 个独立模块：

```cpp
class control_base
    : public mixin::property_mixin<control_base>,      // 基础属性
      public mixin::style_mixin<control_base>,         // 样式管理
      public mixin::layout_mixin<control_base>,        // 布局响应
      public mixin::event_handler<control_base>,       // 事件处理
      public mixin::hierarchy_mixin<control_base>,     // 层级结构
      public mixin::animation_mixin<control_base> {    // 动画系统
```

**职责拆分清单**:

| Mixin 模块 | 职责域 | 核心成员/方法 |
|-----------|--------|--------------|
| `property_mixin` | 基础属性 | `text_`, `name_`, `bounds_`, `visible_`, `enabled_`, `state_` |
| `style_mixin` | 样式管理 | `background_color_`, `text_color_`, `border_color_`, `border_width_` |
| `layout_mixin` | 布局响应 | `stretch_mode_`, `anchor_x_`, `anchor_y_`, `on_parent_resize()` |
| `event_handler` | 事件处理 | `on_mouse_down/up/move()`, `on_key_down/up()`, `hit_test()` |
| `hierarchy_mixin` | 层级结构 | `children()`, `for_each_child()`, `find_child()` |
| `animation_mixin` | 动画系统 | `anim_manager_`（按需创建，无动画控件零开销） |

**优势**:
1. **单一职责**: 每个 Mixin 只负责一个职责域，代码边界清晰
2. **灵活组合**: 控件可按需组合 Mixin（例如 `image` 不继承 `text` 属性）
3. **向后兼容**: 保持原有 API 不变，所有现有控件无需修改
4. **性能优化**: `animation_mixin` 按需创建，无动画控件零内存开销
5. **易于维护**: 职责独立，修改一个模块不影响其他模块

**文件结构**:
```
include/UI/Window/control/
  ├─ base.h（核心基类：组合 6 个 Mixin）
  └─ mixin/
      ├─ property_mixin.h
      ├─ style_mixin.h
      ├─ layout_mixin.h
      ├─ event_handler.h
      ├─ hierarchy_mixin.h
      ├─ animation_mixin.h
      └─ mixin_entry.h
```

## 4. 核心设计模式（16 种）

### 4.1 依赖倒置（Dependency Inversion）
- **应用**：所有核心接口（`ui_renderer`, `ui_context`, `ui_device`）均为纯虚类。
- **优势**：高层模块（控件、场景）不依赖低层模块（SDL2/RHI），均依赖抽象。
- **示例**：`control_base::render(ui_renderer*)` 接受任何渲染器实现。

### 3.2 工厂模式（Factory Pattern）
- **控件工厂**：`factory_registry` 根据类型 **字符串** 创建控件实例（非 enum switch）。
- **后端工厂**：`ui_backend_registry` 根据后端类型创建后端。
- **优势**：解耦控件创建与具体实现，支持运行时注册新控件（字符串注册）。

### 3.3 CRTP（奇异递归模板模式）
- **应用**：`ui_window_adapter_base<WindowType>` 提供适配器骨架。
- **优势**：在编译时多态，避免虚函数开销，同时提供通用实现。

### 3.4 单例模式（Singleton）
- **组件**：`theme_manager`, `window_manager`, `font_manager`, `factory_registry`, `ui_backend_registry`。
- **注意**：`window_manager::shutdown_all()` 在 `TTF_Quit()/SDL_Quit()` 之前显式清理 `font_manager` 和 `sdl2_font_cache`，避免静态析构顺序问题。

### 3.5 Variant 事件（Type-Safe Events）
- **应用**：`ui_event` 使用 `std::variant<monostate, ui_mouse_data, ui_key_data, ui_text_input_data, ui_window_data>` 存储事件数据。
- **优势**：类型安全，避免联合体（union）的未定义行为，支持 `std::visit` 模式匹配和 `.mouse()/.key()/.text()/.window()` 类型安全访问器。
- **示例**：`auto* m = event.mouse(); if (m) { /* 处理鼠标事件 */ }`
- **数据成员**：`ui_event_type type`, `window_id source_window_id`, `uint64_t timestamp`。

### 3.6 场景管理（Scene Management）
- **应用**：`scene` 作为控件容器，绑定到 `window_id`。
- **生命周期**：`enter()`, `exit()`, `pause()`, `resume()` 钩子。
- **扩展**：P3-4 TAB 焦点导航（`navigate_focus()` 深度优先遍历）。
- **优势**：支持多场景切换（如游戏菜单 → 游戏画面）。

### 3.7 主题分离（Theme Separation）
- **双主题系统**：
  - `theme_manager`：控件调色板（18个MD3色彩令牌），支持 `toggle_light_dark()` 切换明暗。
  - `window_theme`：窗口外壳外观（边框、阴影、标题栏）。
- **同步机制**：`theme_manager::set_active()` 自动同步窗口主题。
- **保护**：`theme_manager::init()` 有 early-return 保护，多次调用安全。

### 3.8 模型-视图代理（Model-View Proxy）
- **应用**：`control::model` 包装 `control_base*`，管理悬停/按下状态跟踪。
- **优势**：将交互状态（hover/press）与控件逻辑分离，简化控件实现。

### 3.9 头文件实现（Header-Only Controls）
- **应用**：21个内置控件均在头文件中完整实现（`sidebar.h` ~890 行，`text_editor.h` ~1127 行）。
- **优势**：简化包含，支持内联优化，便于定制。

### 3.10 批处理渲染（Batched Rendering）
- **应用**：`rhi_ui_renderer` 使用顶点缓冲区批处理四边形图元。
- **优势**：减少 draw call，提高渲染性能。

### 3.11 事件转换器抽象（Event Converter Abstraction）
- **应用**：`event_converter` 纯虚接口（`convert/get_event_type/has_window_id/extract_window_id/is_quit_event/is_text_input_event`），`sdl2_event_converter` 具体实现。
- **优势**：核心路由不再直接访问 `SDL_Event`，支持注入 mock 转换器，未来可扩展 GLFW/Win32 后端。

### 3.12 Mock 渲染器（Mock Renderer）
- **应用**：`mock_renderer` + `mock_font` + `mock_texture`，记录所有 draw commands，支持 scissor stack 深度追踪。
- **优势**：控件测试无需创建窗口，CI/CD 环境可运行全部控件逻辑测试。

### 3.13 字符度量抽象层（Text Metrics Abstraction）
- **应用**：`text_metrics` 纯静态工具类（`char_width/char_width_utf8/text_width/line_height/is_cjk/decode_utf8/utf8_char_len`）。
- **优势**：零分配、降级安全（`font_size * 3/5` fallback）、CJK 感知，统一等宽/变宽字体度量。

### 3.14 子控件树遍历（Child Tree Traversal）
- **应用**：`control_base` 新增 `children()` / `for_each_child()` / `find_child()` / `find_child_by_name()`。
- **优势**：支持深度优先遍历、按名称查找，为 TAB 焦点导航和控件树调试提供基础设施。

### 3.15 焦点导航（Focus Navigation）
- **应用**：`scene::navigate_focus()` 按 Tab/Shift+Tab 深度优先切换焦点容器内控件。
- **基础**：`control_base` 新增 `is_focusable()` / `set_focused()` / `is_focused()` 虚方法。
- **支持的控件**：`button`, `text_input`, `text_editor`, `dropdown`, `sidebar`。

### 3.16 容器控件逆序事件分发
- **应用**：`panel` 和 `container` 的子控件事件分发按 **逆序**（Z-order 覆盖优先），最后添加的子控件先接收到事件。
- **优势**：更符合直觉的叠加层叠顺序。

## 4. 数据流向图

### 4.1 用户输入到屏幕渲染（Mermaid 流程图）

```mermaid
flowchart TD
    A[用户输入<br/>鼠标/键盘/窗口事件] --> B[SDL 事件泵<br/>window_manager]
    B --> C[事件转换<br/>event_converter::convert<br/>SDL_Event → ui_event]
    C --> D[事件路由<br/>source_window_id]
    D --> E[窗口上下文<br/>window_context::push_event]
    E --> F[drain_events<br/>场景事件分发]
    F --> G{Tab 键?}
    G -->|是| H[scene::navigate_focus<br/>焦点导航]
    G -->|否| I[控件事件处理<br/>model::handle_event]
    I --> J[control_base::handle_event<br/>或 容器逆序分发子控件]
    J --> K[状态更新]
    K --> L[scene::render]
    L --> M[控件渲染<br/>control_base::render]
    M --> N[渲染器调用<br/>ui_renderer::draw_*]
    N --> O[GPU 批处理]
    O --> P[屏幕显示]
    
    Q[主题系统<br/>theme_manager] --> M
    R[字体管理<br/>font_manager] --> M
    S[字符度量<br/>text_metrics] --> M
    T[纹理管理<br/>ui_device] --> M
```

### 4.2 多窗口事件路由

```mermaid
flowchart LR
    subgraph "SDL 事件泵"
        SE[SDL_PollEvent]
    end
    
    subgraph "事件转换"
        EC[event_converter::convert]
    end
    
    subgraph "窗口路由"
        WR[window_manager::route_event]
    end
    
    subgraph "窗口上下文"
        WC1[window_context 1]
        WC2[window_context 2]
        WC3[window_context 3]
    end
    
    SE --> EC
    EC --> WR
    WR -->|source_window_id| WC1
    WR -->|source_window_id| WC2
    WR -->|source_window_id| WC3
```

## 5. 构建系统与依赖管理

### 5.1 CMake 目标结构

| 目标 | 类型 | 位置 | 依赖 |
|------|------|------|------|
| `mylib_UI` | INTERFACE | `src/UI/CMakeLists.txt` | `mylib_message`, `mylib_config`, `mylib_rhi` |
| `mylib_ui_core` | STATIC | `src/ui_core/CMakeLists.txt` | `mylib_UI`, `mylib_id`, SDL2（可选） |
| `mylib_ui_rhi` | STATIC | `src/ui_rhi/CMakeLists.txt` | `mylib_UI`, `mylib_rhi`, OpenGL, GLEW |
| `mylib_ui_sdl2` | STATIC | `src/ui_sdl2/CMakeLists.txt` | SDL2 后端注册 |

### 5.2 外部依赖

| 依赖 | 用途 | 版本要求 |
|------|------|----------|
| SDL2 | 窗口管理、事件、渲染 | ≥ 2.0.10 |
| OpenGL | GPU 渲染（RHI 后端） | ≥ 3.3 |
| GLEW | OpenGL 扩展加载 | ≥ 2.0 |
| stb_truetype | 字体渲染 | 最新版 |
| stb_image | 纹理加载 | 最新版 |

### 5.3 编译配置

```cmake
# 示例：启用 RHI 后端
option(WINDOW_UI_USE_RHI "Enable RHI backend" OFF)
if(WINDOW_UI_USE_RHI)
    target_compile_definitions(mylib_ui_rhi PUBLIC WINDOW_UI_USE_RHI)
endif()

# 示例：启用 SDL2 后端
option(WINDOW_UI_USE_SDL2 "Enable SDL2 backend" ON)
if(WINDOW_UI_USE_SDL2)
    target_compile_definitions(mylib_ui_sdl2 PUBLIC WINDOW_UI_USE_SDL2)
endif()
```

### 5.4 平台特定配置

- **Windows**：支持 DirectX 12 后端，使用 Win32 API 实现剪贴板（`CF_UNICODETEXT`，P1 修复）和文件对话框。
- **Linux**：使用 xclip 实现剪贴板，zenity 实现文件对话框。
- **macOS**：使用 macOS 原生 API 实现剪贴板和文件对话框。

---

**下一步**：请确认本部分内容，我将进入 **生命周期与状态机** 部分。
