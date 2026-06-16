# Window UI 模块：架构与设计哲学

## 1. 模块概述与核心痛点

Window UI 模块是一个跨平台的 C++ GUI 框架，旨在解决以下核心痛点：

1. **跨平台窗口管理**：统一 SDL2、OpenGL、DirectX 12 等后端的窗口创建和事件处理。
2. **高性能渲染**：提供批处理渲染管线，支持现代 GPU 加速（OpenGL/DX12）。
3. **灵活的控件系统**：20+ 内置控件，支持主题化、布局和国际化。
4. **多窗口支持**：原生支持多窗口应用，包括焦点管理和跨窗口通信。
5. **可扩展架构**：通过抽象接口和工厂模式，轻松添加新后端或自定义控件。

## 2. 四层架构详解

Window UI 采用分层架构，每层职责清晰，通过抽象接口解耦。

### 架构图（Mermaid）

```mermaid
graph TB
    subgraph "Layer 4: Multi-Window Management"
        WM[window_manager<br/>全局单例]
        WC[window_context<br/>每窗口上下文]
        WID[window_id<br/>唯一标识]
    end

    subgraph "Layer 3: Scene + Controls + Theme"
        SC[scene<br/>控件容器]
        CB[control_base<br/>控件基类]
        TM[theme_manager<br/>主题管理]
        WT[window_theme<br/>窗口主题]
    end

    subgraph "Layer 2: Adapter Layer"
        A[ui_window_adapter<br/>适配器接口]
        SA[sdl2_window_adapter]
        OA[opengl_window_adapter]
        DA[dx12_window_adapter]
    end

    subgraph "Layer 1: Core Abstractions + Backend"
        UR[ui_renderer<br/>渲染接口]
        UC[ui_context<br/>上下文接口]
        UD[ui_device<br/>设备接口]
        UE[ui_event<br/>事件系统]
        BR[ui_backend_registry<br/>后端注册]
    end

    subgraph "Backend Implementations"
        SDL2[SDL2 Backend]
        RHI[RHI Backend]
    end

    WM --> WC
    WC --> SC
    SC --> CB
    TM --> WT
    WC --> A
    A --> SA
    A --> OA
    A --> DA
    SA --> SDL2
    OA --> SDL2
    DA --> RHI
    SDL2 --> UR
    SDL2 --> UC
    SDL2 --> UD
    RHI --> UR
    RHI --> UC
    RHI --> UD
    UR --> UE
    BR --> SDL2
    BR --> RHI
```

### 各层职责

| 层级 | 组件 | 职责 |
|------|------|------|
| **Layer 4** | `window_manager` | 全局窗口管理、SDL 事件泵、焦点路由 |
| | `window_context` | 每窗口状态（适配器、场景、事件队列、渲染管线） |
| | `window_id` | 窗口唯一标识（基于 `uid::UID`） |
| **Layer 3** | `scene` | 控件容器、生命周期钩子（enter/exit/pause/resume） |
| | `control_base` | 所有控件的抽象基类（位置、大小、事件处理、渲染） |
| | `theme_manager` | 控件调色板、字体排版、度量单位 |
| | `window_theme` | 窗口外壳外观（边框、阴影、标题栏） |
| **Layer 2** | `ui_window_adapter` | 平台窗口抽象（CRTP 模式） |
| | SDL2/OpenGL/DX12 适配器 | 具体平台实现 |
| **Layer 1** | `ui_renderer` | 纯虚绘制接口（draw_rect, draw_text 等） |
| | `ui_context` | 纯虚窗口与帧控制接口 |
| | `ui_device` | 纯虚资源创建接口（纹理、字体） |
| | `ui_event` | 类型安全事件系统（std::variant） |
| | `ui_backend_registry` | 后端工厂注册表 |

## 3. 核心设计模式

### 3.1 依赖倒置（Dependency Inversion）
- **应用**：所有核心接口（`ui_renderer`, `ui_context`, `ui_device`）均为纯虚类。
- **优势**：高层模块（控件、场景）不依赖低层模块（SDL2/RHI），均依赖抽象。
- **示例**：`control_base::render(ui_renderer*)` 接受任何渲染器实现。

### 3.2 工厂模式（Factory Pattern）
- **控件工厂**：`factory_registry` 根据类型字符串创建控件实例。
- **后端工厂**：`ui_backend_registry` 根据 `ui_backend_type` 枚举创建后端。
- **优势**：解耦控件创建与具体实现，支持运行时注册新控件。

### 3.3 CRTP（奇异递归模板模式）
- **应用**：`ui_window_adapter_base<WindowType>` 提供适配器骨架。
- **优势**：在编译时多态，避免虚函数开销，同时提供通用实现。

### 3.4 单例模式（Singleton）
- **组件**：`theme_manager`, `window_manager`, `font_manager`, `factory_registry`, `ui_backend_registry`, `stylesheet`。
- **优势**：全局访问点，确保状态一致性。
- **注意**：需谨慎管理生命周期，避免静态初始化顺序问题。

### 3.5 Variant 事件（Type-Safe Events）
- **应用**：`ui_event` 使用 `std::variant` 存储事件数据（鼠标、键盘、窗口事件等）。
- **优势**：类型安全，避免联合体（union）的未定义行为，支持 `std::visit` 模式匹配。

### 3.6 场景管理（Scene Management）
- **应用**：`scene` 作为控件容器，绑定到 `window_id`。
- **生命周期**：`enter()`, `exit()`, `pause()`, `resume()` 钩子。
- **优势**：支持多场景切换（如游戏菜单 → 游戏画面）。

### 3.7 主题分离（Theme Separation）
- **双主题系统**：
  - `theme_manager`：控件调色板（背景色、文本色、边框色等）。
  - `window_theme`：窗口外壳外观（边框、阴影、标题栏）。
- **同步机制**：`theme_manager::set_active()` 自动同步窗口主题。
- **优势**：支持运行时主题切换，控件与窗口外观独立定制。

### 3.8 模型-视图代理（Model-View Proxy）
- **应用**：`control::model` 包装 `control_base*`，管理悬停/按下状态。
- **优势**：将交互状态（hover/press）与控件逻辑分离，简化控件实现。

### 3.9 头文件实现（Header-Only Controls）
- **应用**：所有 20 个内置控件均在头文件中完整实现。
- **优势**：简化包含，支持内联优化，便于定制（可直接修改头文件）。

### 3.10 批处理渲染（Batched Rendering）
- **应用**：`rhi_ui_renderer` 使用 OpenGL VAO/VBO 批处理四边形图元。
- **优势**：减少 draw call，提高渲染性能。

## 4. 数据流向图

### 4.1 用户输入到屏幕渲染（Mermaid 流程图）

```mermaid
flowchart TD
    A[用户输入<br/>鼠标/键盘/窗口事件] --> B[SDL 事件泵<br/>window_manager]
    B --> C[事件转换<br/>SDL_Event → ui_event]
    C --> D[事件路由<br/>source_window_id]
    D --> E[窗口上下文<br/>window_context]
    E --> F[场景事件分发<br/>scene::handle_event]
    F --> G[控件事件处理<br/>control_base::handle_event]
    G --> H[状态更新<br/>控件内部状态]
    H --> I[渲染请求<br/>scene::render]
    I --> J[渲染器调用<br/>ui_renderer::draw_*]
    J --> K[GPU 批处理<br/>VAO/VBO]
    K --> L[屏幕显示]
    
    M[主题系统<br/>theme_manager] --> J
    N[字体管理<br/>font_manager] --> J
    O[纹理管理<br/>ui_device] --> J
```

### 4.2 多窗口事件路由

```mermaid
flowchart LR
    subgraph "SDL 事件泵"
        SE[SDL_PollEvent]
    end
    
    subgraph "事件转换"
        EC[SDL_Event → ui_event]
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
    WR -->|window_id 1| WC1
    WR -->|window_id 2| WC2
    WR -->|window_id 3| WC3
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
option(WINDOW_UI_USE_RHI "Enable RHI backend" ON)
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

- **Windows**：支持 DirectX 12 后端，使用 Win32 API 实现剪贴板和文件对话框。
- **Linux**：使用 xclip 实现剪贴板，zenity 实现文件对话框。
- **macOS**：使用 macOS 原生 API 实现剪贴板和文件对话框。

---

**下一步**：请确认本部分内容，我将进入 **Phase 2 续**：生命周期与状态机部分。
