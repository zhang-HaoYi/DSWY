# WindowUI 开发方向规划

**文档版本：** 2.6  
**创建日期：** 2026-05-02  
**最后更新：** 2026-06-04  
**核心状态：** SDL2 后端完成，RHI 集成完成，阶段一/二简化完成，VSCode风格文本编辑器完成

**更新记录：**
- v2.6 (2026-06-04): 完成 VSCode 风格文本编辑器控件（text_editor），支持 Dark+ 主题、C++ 语法高亮、行号显示
- v2.5 (2026-06-04): 完成阶段二 控件重构（S6-S10）：样式结构体、移除键值存储、layout_margin 复用、model 纯代理化、工厂注册完善
- v2.4 (2026-06-04): 完成阶段一 API 简化（S1-S5）：移除冗余工厂、统一裁剪/图片绘制 API、修正文件命名
- v2.3 (2026-05-03): 完成 RHI 后端纹理/字体/图片支持（rhi_ui_texture_impl、rhi_ui_device、system_font_scanner、draw_image），新增测试
- v2.2 (2026-05-03): 新增图片加载与显示任务（高优先级），补充图片控件实现规划
- v2.1 (2026-05-02): 精简文档结构，移除与 RHI 文档重复内容，新增交叉引用
- v2.0 (2026-05-02): 优化文档结构，新增字体扫描与加载子任务
- v1.4 (2026-05-02): 记录 WindowUI 与 RHI 渲染测试集成的阻断性问题（5 项）
- v1.3 (2026-05-02): 完成交互式按钮测试、修复编译错误、添加窗口UI测试到导航系统、按钮字体支持
- v1.2 (2026-05-02): 完成 RHI 窗口集成（ui_window_adapter, sdl2_window_adapter, opengl_window_adapter, rhi_ui_renderer, rhi_ui_context, rhi_backend）
- v1.1 (2026-05-02): 完成 SDL2 后端实现（sdl2_context, sdl2_renderer, sdl2_device, sdl2_font, sdl2_texture, sdl2_backend）

---

## 📋 快速导航

- [一、项目现状分析](#一项目现状分析)
- [二、架构设计问题与建议](#二架构设计问题与建议)
- [三、开发任务规划](#三开发任务规划)
- [四、RHI 集成概览](#四rhi-集成概览)
- [五、风险与里程碑](#五风险与里程碑)

---

## 一、项目现状分析

### 1.1 已完成的核心接口（质量评估：优秀）

| 文件                           | 完成度  | 质量评估  | 备注             |
| ---------------------------- | ---- | ----- | -------------- |
| `core/ui_types.h`            | 100% | ⭐⭐⭐⭐⭐ | 完整的类型系统，设计优秀   |
| `core/ui_renderer.h`         | 100% | ⭐⭐⭐⭐⭐ | 完整的渲染器抽象，支持批处理 |
| `core/ui_context.h`          | 100% | ⭐⭐⭐⭐⭐ | 完整的上下文抽象和工厂模式  |
| `core/ui_device.h`           | 100% | ⭐⭐⭐⭐⭐ | 完整的设备抽象和工厂模式   |
| `core/ui_event.h`            | 100% | ⭐⭐⭐⭐⭐ | 完整的事件系统和工厂方法   |
| `backend/backend_registry.h` | 100% | ⭐⭐⭐⭐⭐ | 与RHI架构对齐的后端注册器 |
| `backend/sdl2/sdl2_context.h` | 100% | ⭐⭐⭐⭐⭐ | SDL2 上下文实现 |
| `backend/sdl2/sdl2_renderer.h` | 100% | ⭐⭐⭐⭐⭐ | SDL2 渲染器实现 |
| `backend/sdl2/sdl2_device.h` | 100% | ⭐⭐⭐⭐⭐ | SDL2 设备实现 |
| `backend/sdl2/sdl2_font.h` | 100% | ⭐⭐⭐⭐⭐ | SDL2 字体系统（含缓存） |
| `backend/sdl2/sdl2_texture.h` | 100% | ⭐⭐⭐⭐⭐ | SDL2 纹理管理 |
| `backend/sdl2/sdl2_backend.h` | 100% | ⭐⭐⭐⭐⭐ | SDL2 后端注册 |
| `adapter/ui_window_adapter.h` | 100% | ⭐⭐⭐⭐⭐ | 窗口适配器接口 |
| `adapter/sdl2_window_adapter.h` | 100% | ⭐⭐⭐⭐⭐ | SDL2 窗口适配器 |
| `adapter/opengl_window_adapter.h` | 100% | ⭐⭐⭐⭐⭐ | OpenGL 窗口适配器 |
| `backend/rhi/rhi_ui_renderer.h` | 100% | ⭐⭐⭐⭐⭐ | RHI 后端渲染器（含纹理/图片绘制） |
| `backend/rhi/rhi_ui_context.h` | 100% | ⭐⭐⭐⭐⭐ | RHI 后端上下文 |
| `backend/rhi/rhi_ui_device.h` | 100% | ⭐⭐⭐⭐⭐ | RHI 设备实现（纹理、字体管理） |
| `backend/rhi/rhi_ui_texture_impl.h` | 100% | ⭐⭐⭐⭐⭐ | RHI 纹理实现（stb_image） |
| `backend/rhi/rhi_ui_font_impl.h` | 100% | ⭐⭐⭐⭐⭐ | RHI 字体实现（含系统字体扫描器） |
| `backend/rhi/rhi_backend.h` | 100% | ⭐⭐⭐⭐⭐ | RHI 后端注册 |
| `control/base.h`             | 100% | ⭐⭐⭐⭐⭐ | 控件基类，已移除SDL2依赖 |
| `control/model.h`            | 100% | ⭐⭐⭐⭐⭐ | 控件模型，包含工厂模式    |
| `control/model/button.h`     | 100% | ⭐⭐⭐⭐⭐ | 按钮实现，已支持字体渲染  |
| `control/model/label.h`     | 100% | ⭐⭐⭐⭐⭐ | 标签实现 |
| `control/model/text_editor.h` | 100% | ⭐⭐⭐⭐⭐ | VSCode风格文本编辑器，Dark+主题，C++语法高亮 |
| `control/model/i18n_label.h` | 100% | ⭐⭐⭐⭐⭐ | 国际化标签实现 |
| `utils/color.h`              | 100% | ⭐⭐⭐⭐⭐ | 颜色工具函数 |
| `utils/geometry.h`           | 100% | ⭐⭐⭐⭐⭐ | 几何工具函数 |
| `scene.h`                   | 100% | ⭐⭐⭐⭐⭐ | 场景管理，已适配抽象接口   |
| `mylib/tests/ui_tests.h`     | 100% | ⭐⭐⭐⭐⭐ | 窗口UI测试（SDL2后端、交互演示） |
| `mylib/tests/rhi_ui_tests.h` | 100% | ⭐⭐⭐⭐⭐ | RHI集成测试 |
| `mylib/tests/rhi_ui_features_tests.h` | 100% | ⭐⭐⭐⭐⭐ | RHI新功能测试（纹理、图片、字体扫描） |
| `mylib/tests/stb_impl.cpp` | 100% | ⭐⭐⭐⭐⭐ | stb_image/stb_truetype 独立实现 |

### 1.2 关键发现

#### ✅ 优点

1. **架构设计优秀**：完全遵循SOLID原则，依赖倒置实现良好
2. **接口设计完整**：所有核心接口定义清晰、完整
3. **与RHI对齐**：架构风格与RHI模块保持一致
4. **代码质量高**：命名规范、注释清晰、结构合理
5. **测试覆盖完善**：导航系统集成测试、交互式演示测试

#### ⚠️ 待完善

1. **批处理渲染器**：Week 2 任务 2.3 尚未实现（可选优化）
2. **resource_manager依赖SDL2**：违反了依赖倒置原则
3. **性能基准测试**：尚未进行系统性能测试

***

## 二、架构设计问题与建议

### 2.1 职责重叠问题

**问题：** `ui_context_factory` 和 `ui_backend_registry` 都有创建上下文的功能

**当前代码：**

```cpp
// ui_context.h
class ui_context_factory {
    static std::unique_ptr<ui_context> create_context(ui_backend_type type);
};

// backend_registry.h
class ui_backend_registry {
    std::unique_ptr<ui_context> create_context(ui_backend_type type);
};
```

**建议：** 统一使用 `ui_backend_registry`，移除 `ui_context_factory`

### 2.2 resource\_manager 违反依赖倒置

**问题：** `resource_manager.h` 直接依赖 `SDL_Renderer`

```cpp
image* load_image(SDL_Renderer* renderer, const std::string& path);
```

**建议：**

1. 将 `resource_manager` 改为使用 `ui_renderer` 抽象
2. 或者将资源管理功能集成到 `ui_device` 中

### 2.3 缺少错误处理机制

**问题：** 只有简单的 `ui_error` 异常类，没有系统的错误处理

**建议：**

1. 添加错误码枚举
2. 实现错误回调机制
3. 集成日志系统

***

## 三、优化后的开发任务

### 3.1 第一阶段修正：架构重构（调整后）

#### Week 1 补充任务（新增，预计 2-3 天）

**目标：** 补充Week 1缺失的实现和测试

- [ ] **创建测试框架**
  - [ ] 在mylib项目中搭建单元测试环境（推荐Catch2或GoogleTest）
  - [ ] 编写核心接口的mock实现
  - [ ] 编写类型系统测试（ui\_types.h）
  - [ ] 编写事件系统测试（ui\_event.h）
  - [ ] 创建测试目录结构：`mylib/tests/UI/Window/`
- [ ] **补充实现文件**
  - [ ] 创建 `core/ui_types.cpp`（如果需要）
  - [ ] 创建测试用的 `mock_renderer.h`
  - [ ] 创建测试用的 `mock_context.h`
- [ ] **验证接口正确性**
  - [ ] 测试控件基类的渲染流程
  - [ ] 测试事件分发机制
  - [ ] 测试场景管理流程

**验收标准：**

- ✅ 所有核心接口有对应的测试用例
- ✅ 测试覆盖率 > 80%
- ✅ 所有测试通过

#### Week 2：SDL2 后端实现（优化后，预计 1 周）

**目标：** 实现完整的SDL2后端，包括字体渲染

##### 任务 2.1：SDL2 基础后端（3天）✅ 已完成

- [x] **实现 SDL2 上下文**
  - [x] 创建 `backend/sdl2/sdl2_context.h`
  - [x] 实现窗口创建和管理
  - [x] 实现事件循环
  - [x] 实现帧控制（begin_frame, end_frame, present）
- [x] **实现 SDL2 渲染器**
  - [x] 创建 `backend/sdl2/sdl2_renderer.h` 
  - [x] 实现基础绘制命令（draw_rect, draw_line, draw_circle）
  - [x] 实现裁剪区域管理
  - [x] 实现混合模式设置
- [x] **实现 SDL2 设备**
  - [x] 创建 `backend/sdl2/sdl2_device.h` 
  - [x] 实现纹理创建和管理
  - [x] 实现资源统计

##### 任务 2.2：字体系统集成（2天）⭐ 关键任务 ✅ 已完成

- [x] **集成 SDL2_ttf**
  - [x] 添加 SDL2_ttf 依赖
  - [x] 创建 `backend/sdl2/sdl2_font.h`
  - [x] 实现 `ui_font` 接口
  - [x] 实现文本测量（measure_text）
  - [x] 实现文本渲染
- [x] **字体管理器**
  - [x] 创建 `backend/sdl2/sdl2_font.h` (sdl2_font_cache)
  - [x] 实现字体缓存
  - [x] 实现默认字体加载
  - [x] 支持多字体大小

##### 任务 2.3：批处理渲染器（2天）

- [ ] **实现批处理优化**
  - [ ] 创建 `backend/sdl2/sdl2_batch_renderer.h`&#x20;
  - [ ] 实现顶点批处理
  - [ ] 实现纹理合批
  - [ ] 实现绘制调用合并
- [ ] **性能优化**
  - [ ] 实现脏矩形渲染
  - [ ] 实现纹理缓存
  - [ ] 性能测试和优化

##### 任务 2.4：字体扫描与加载（2天）✅ 已完成

**目标：** 实现智能字体文件扫描与加载机制

**核心需求：**
1. 扫描程序所在目录下的 `/res` 文件夹中的字体文件
2. 扫描系统默认字体路径（Windows: `C:\Windows\Fonts`，Linux: `/usr/share/fonts`）
3. 实现字体加载机制，默认优先加载宋体（`simsun.ttc`）
4. 复用项目中已有的 `file` 模块功能，确保代码复用性

**实现要点：**

- [x] **字体扫描器**
  - [x] 在 `rhi_ui_font_impl.h` 中实现 `system_font_scanner` 单例类
  - [x] 实现递归目录扫描功能（使用 `std::filesystem`）
  - [x] 支持扫描 `.ttf`、`.otf`、`.ttc`、`.otc`、`.woff`、`.woff2` 格式
  - [x] 支持 Windows/Linux/macOS 三平台字体路径
  - [x] 实现字体元数据提取（字体名称、样式、路径）

- [x] **字体路径管理**
  - [x] 定义字体搜索路径优先级：
    1. 程序目录 `/res/fonts/`
    2. 系统字体目录（Windows: `C:\Windows\Fonts`，Linux: `/usr/share/fonts`，macOS: `/System/Library/Fonts`）
    3. 用户字体目录
  - [x] 实现路径存在性检查
  - [x] 平台宏条件编译隔离

- [x] **默认字体加载**
  - [x] 实现字体优先级排序算法
  - [x] 默认字体加载顺序：
    1. 黑体（`simhei.ttf`）- 中文首选（.ttf 优先）
    2. 宋体（`simsun.ttc`）- 中文备选
    3. 微软雅黑（`msyh.ttc`）- 中文备选
    4. Arial（`arial.ttf`）- 英文备选
  - [x] 实现字体加载失败降级策略（遍历所有候选字体）
  - [x] 记录字体加载日志

- [x] **字体缓存管理**
  - [x] 实现字体文件路径缓存
  - [x] 集成到 `rhi_ui_font_impl.h` 中

**代码示例：**

```cpp
// font_scanner.h
class font_scanner {
public:
    struct font_info {
        std::string name;           // 字体名称
        std::string path;           // 文件路径
        std::string style;          // 样式（Regular、Bold、Italic）
        std::vector<std::string> charsets;  // 支持的字符集
    };
    
    // 扫描所有字体
    std::vector<font_info> scan_all_fonts();
    
    // 查找特定字体
    std::optional<font_info> find_font(const std::string& name);
    
    // 获取默认字体路径
    std::string get_default_font_path();
    
private:
    // 扫描指定目录
    std::vector<font_info> scan_directory(const std::filesystem::path& dir);
    
    // 提取字体元数据（使用 file 模块）
    font_info extract_font_info(const std::filesystem::path& font_path);
};
```

**验收标准：**
- ✅ 成功扫描程序目录 `/res/fonts/` 下的字体文件
- ✅ 成功扫描系统字体目录
- ✅ 默认加载宋体成功
- ✅ 字体加载失败时有降级策略
- ✅ 复用 `file` 模块功能，无重复代码
- ✅ 字体缓存机制工作正常

**依赖模块：**
- `file::file` - 文件读取功能
- `std::filesystem` - 目录遍历
- `stb_truetype.h` - 字体元数据提取

##### 任务 2.5：图片加载与显示（2天）🔴 高优先级

**目标：** 实现图片文件加载和图片控件功能

**核心需求：**
1. 从文件加载图片（支持常见格式：PNG、JPG、BMP 等）
2. 实现图片控件（`image_control`）
3. 支持多种缩放模式（拉伸、保持比例、原始尺寸）

**实现要点：**

- [x] **图片加载器**
  - [x] 在 `ui_texture` 接口中添加 `load_from_file()` 方法
  - [ ] SDL2 后端使用 `SDL_image` 的 `IMG_Load()` 加载图片
  - [x] RHI 后端使用 `stb_image` 加载图片（`rhi_ui_texture_impl.h`）
  - [x] 支持格式：PNG、JPG、BMP、TGA
  - [x] 实现 `draw_image()` 支持 stretch/fit/fill/center 缩放模式
  - [x] 实现 `draw_image_rotated()` 旋转绘制图片

- [ ] **图片控件实现**
  - [ ] 创建 `control/model/image.h`
  - [ ] 实现 `image_control` 类（参考 `old/UI/Window/image.h`）
  - [ ] 支持三种缩放模式：
    - `stretch` - 拉伸填充
    - `keep_aspect` - 保持宽高比
    - `original` - 原始尺寸
  - [ ] 实现图片资源管理

- [ ] **图片资源管理**
  - [ ] 创建 `resource/image_manager.h`
  - [ ] 实现图片缓存机制
  - [ ] 支持异步加载（可选）
  - [ ] 内存使用统计

**代码示例：**

```cpp
// control/model/image.h
class image_control : public control_base {
public:
    enum class scale_mode {
        stretch,       // 拉伸填充
        keep_aspect,   // 保持宽高比
        original       // 原始尺寸
    };

    bool load_image(const std::string& path);
    void set_scale_mode(scale_mode mode);
    void render(ui_renderer* renderer) override;

private:
    std::shared_ptr<ui_texture> m_texture;
    scale_mode m_scale_mode = scale_mode::keep_aspect;
};
```

**验收标准：**
- ✅ 成功从文件加载 PNG/JPG/BMP 图片
- ✅ 图片控件正确显示图片
- ✅ 三种缩放模式工作正常
- ✅ 图片缓存机制工作正常
- ✅ 内存无泄漏

**参考实现：**
- ~~`old/UI/Window/image.h` - 已有完整实现，可参考移植~~
  > 该参考实现已随 `old/` 目录移除；当前实现位于 `include/UI/Window/control/model/image.h`。
  > 如需查阅旧备份，可通过 Git 标签 `archive/old-backups-2026-07-02` 恢复。

**依赖模块：**
- `SDL2_image` - SDL2 后端图片加载
- `stb_image.h` - RHI 后端图片加载（Header-only）

##### 任务 2.6：测试与验证（并行进行）✅ 已完成

- [x] **后端测试**
  - [x] 编写SDL2后端单元测试
  - [x] 编写渲染器测试
  - [x] 编写字体渲染测试
  - [ ] 性能基准测试
- [x] **集成测试**
  - [x] 创建示例应用 (ui_tests.h)
  - [x] 测试按钮点击
  - [x] 测试文本显示
  - [ ] 测试场景切换

**验收标准：**

- ✅ SDL2后端完整实现
- ✅ 文本正确显示（不再使用矩形模拟）
- ✅ 批处理渲染工作正常
- ✅ 所有测试通过
- ✅ 示例应用运行正常

#### Week 3：RHI 窗口兼容（优化后，预计 1 周）

**目标：** 实现WindowUI与RHI窗口的无缝集成

##### 任务 3.1：窗口适配器设计（2天）✅ 已完成

- [x] **设计窗口适配接口**
  - [x] 定义 `ui_window_adapter` 接口
  - [x] 设计窗口共享机制
  - [x] 设计事件转发机制
- [x] **实现 SDL2 窗口适配**
  - [x] 创建 `adapter/sdl2_window_adapter.h`
  - [x] 实现从RHI SDL2窗口创建UI上下文
  - [x] 实现窗口事件转发
- [x] **实现 OpenGL 窗口适配**
  - [x] 创建 `adapter/opengl_window_adapter.h`
  - [x] 实现从RHI OpenGL窗口创建UI上下文
  - [x] 实现UI叠加渲染

##### 任务 3.2：RHI 后端渲染器（3天）✅ 已完成

- [x] **实现 RHI 后端渲染器**
  - [x] 创建 `backend/rhi/rhi_ui_renderer.h`
  - [x] 使用 OpenGL 渲染 API 实现绘制命令
  - [x] 实现纹理管理
  - [x] 实现着色器管理
- [x] **实现 UI 叠加渲染**
  - [x] 实现深度测试配置
  - [x] 实现混合模式配置
  - [x] 测试UI叠加在3D场景上

##### 任务 3.3：测试与优化（2天）✅ 部分完成

- [x] **集成测试**
  - [x] 测试SDL2窗口适配
  - [x] 测试OpenGL窗口适配
  - [x] 测试UI叠加渲染
  - [ ] 性能测试
- [x] **文档和示例**
  - [x] 创建示例代码 (rhi_ui_tests.h)
  - [ ] 编写集成指南
  - [ ] 更新README

**验收标准：**

- ✅ 可从RHI窗口创建UI上下文
- ✅ UI可叠加在3D场景上渲染
- ✅ 事件转发正常工作
- ✅ 性能开销 < 5%

***

### 3.2 第二阶段：布局与样式系统（调整后）

#### Week 4：布局系统（预计 1 周）

**优先级调整：** 布局系统是UI框架的核心功能，优先级提升

##### 任务 4.1：布局引擎核心（3天）

- [ ] **实现布局引擎基础**
  - [ ] 创建 `layout/layout_engine.h` &#x20;
  - [ ] 定义布局参数结构
  - [ ] 实现布局计算算法
- [ ] **实现弹性布局**
  - [ ] 创建 `layout/flex_layout.h`&#x20;
  - [ ] 实现主轴和交叉轴计算
  - [ ] 实现flex-grow和flex-shrink
  - [ ] 实现布局换行

##### 任务 4.2：网格布局（2天）

- [ ] **实现网格布局**
  - [ ] 创建 `layout/grid_layout.h`&#x20;
  - [ ] 实现单元格计算
  - [ ] 支持跨行跨列

##### 任务 4.3：布局缓存与优化（2天）

- [ ] **实现布局缓存**
  - [ ] 创建 `layout/layout_cache.h`&#x20;
  - [ ] 实现增量布局更新
  - [ ] 实现脏标记机制

**验收标准：**

- ✅ 控件可自动布局
- ✅ 支持嵌套布局
- ✅ 布局性能良好

#### Week 5：样式系统（预计 1 周）

##### 任务 5.1：样式定义与管理（3天）

- [ ] **实现样式系统**
  - [ ] 创建 `style/style_system.h`&#x20;
  - [ ] 定义样式结构
  - [ ] 实现样式应用机制
  - [ ] 实现样式继承

##### 任务 5.2：主题管理（2天）

- [ ] **实现主题管理器**
  - [ ] 创建 `style/theme_manager.h`&#x20;
  - [ ] 实现主题加载
  - [ ] 实现主题切换
  - [ ] 预设主题库

##### 任务 5.3：样式序列化（2天）

- [ ] **实现样式序列化**
  - [ ] 创建 `style/style_serializer.h`
  - [ ] 支持JSON样式表
  - [ ] 实现样式导入导出

**验收标准：**

- ✅ 支持主题切换
- ✅ 样式可序列化
- ✅ 状态样式工作正常

***

### 3.3 第三阶段：调试工具与优化（调整后）

#### Week 6：调试工具（预计 1 周）

**优先级调整：** 调试工具对开发效率至关重要，优先级提升

##### 任务 6.1：UI 调试层（3天）

- [ ] **实现调试层**
  - [ ] 创建 `debug/ui_debug_layer.h`&#x20;
  - [ ] 实现控件边界框绘制
  - [ ] 实现布局可视化
  - [ ] 实现事件可视化

##### 任务 6.2：性能分析器（2天）

- [ ] **实现性能分析器**
  - [ ] 创建 `debug/ui_profiler.h`&#x20;
  - [ ] 实现帧时间统计
  - [ ] 实现绘制调用统计
  - [ ] 实现内存使用统计

##### 任务 6.3：RHI 集成（2天）

- [ ] **集成 RHI 调试工具**
  - [ ] 与 RHI profiler 集成
  - [ ] 与 RHI resource\_viewer 集成
  - [ ] 统一调试界面

**验收标准：**

- ✅ 可视化调试信息
- ✅ 性能统计准确
- ✅ 与RHI调试工具集成

***

### 3.4 第四阶段：可访问性与跨平台（调整后）

#### Week 7：可访问性（预计 1 周）

##### 任务 7.1：键盘导航（3天）

- [ ] **实现键盘导航**
  - [ ] 创建 `accessibility/keyboard_navigation.h`
  - [ ] 实现Tab键导航
  - [ ] 实现方向键导航
  - [ ] 实现焦点管理

##### 任务 7.2：屏幕阅读器支持（2天）

- [ ] **实现无障碍支持**
  - [ ] 创建 `accessibility/accessibility_manager.h`&#x20;
  - [ ] 实现无障碍信息接口
  - [ ] 集成系统屏幕阅读器

##### 任务 7.3：高对比度主题（2天）

- [ ] **实现高对比度模式**
  - [ ] 创建 `accessibility/high_contrast_theme.h`&#x20;
  - [ ] 实现高对比度样式
  - [ ] 自动检测系统设置

**验收标准：**

- ✅ 完全支持键盘操作
- ✅ 高对比度模式可用
- ✅ 屏幕阅读器兼容

***

## 四、RHI 集成概览

> **详细说明**：[RHI 开发方向文档 → 五、WindowUI 集成概览](../../rhi/RHI%20开发方向.md#五windowui-集成概览)

### 4.1 集成状态

**结果：** ✅ 已成功完成 WindowUI 与 RHI 的集成

| 功能 | 状态 | 说明 |
|------|------|------|
| 外部窗口模式 | ✅ 完成 | UI 上下文可接管 RHI 窗口 |
| 字体渲染 | ✅ 完成 | 基于 stb_truetype 实现 |
| 系统字体扫描 | ✅ 完成 | system_font_scanner 跨平台扫描 |
| 纹理管理 | ✅ 完成 | rhi_ui_texture_impl 基于 stb_image |
| 图片绘制 | ✅ 完成 | draw_image 支持 4 种缩放模式 |
| 图片旋转绘制 | ✅ 完成 | draw_image_rotated |
| UI 叠加渲染 | ✅ 完成 | UI 可叠加在 3D 场景上 |
| 事件转发 | ✅ 完成 | SDL 事件转发到 UI |
| DirectX 12 后端 | ✅ 完成 | dx12_window_adapter 支持 Windows 平台 |

### 4.2 WindowUI 核心文件

| 文件 | 用途 |
|------|------|
| `backend/rhi/rhi_ui_renderer.h` | RHI 后端 UI 渲染器（含纹理/图片绘制） |
| `backend/rhi/rhi_ui_context.h` | RHI 后端 UI 上下文 |
| `backend/rhi/rhi_ui_device.h` | RHI 设备实现（纹理、字体、默认字体管理） |
| `backend/rhi/rhi_ui_texture_impl.h` | RHI 纹理实现（stb_image 加载） |
| `backend/rhi/rhi_ui_font_impl.h` | 字体渲染实现（含系统字体扫描器） |
| `adapter/ui_window_adapter.h` | 窗口适配器接口 |
| `adapter/sdl2_window_adapter.h` | SDL2 窗口适配器 |
| `adapter/opengl_window_adapter.h` | OpenGL 窗口适配器 |
| `adapter/dx12_window_adapter.h` | DirectX 12 窗口适配器（Windows 平台） |

### 4.3 后续优化

- 字体缓存优化：字形纹理图集
- 事件系统完善：SDL → WindowUI 事件转发
- 性能监控：UI 渲染分析
- 自动布局引擎

***

## 五、风险与里程碑

### 5.1 技术风险

| 风险 | 影响 | 概率 | 应对措施 |
|------|------|------|----------|
| 字体渲染性能问题 | 高 | 中 | 提前进行性能测试，实现文本缓存 |
| RHI 窗口集成复杂 | 高 | 中 | 先实现简单场景，逐步增加复杂度 |
| 批处理渲染实现困难 | 中 | 低 | 参考成熟 UI 框架的实现 |
| 布局算法复杂 | 中 | 中 | 先实现简单布局，逐步完善 |

### 5.2 进度风险

| 风险 | 影响 | 概率 | 应对措施 |
|------|------|------|----------|
| Week 1 补充任务延期 | 高 | 中 | 优先完成核心测试，其他测试可并行 |
| 字体系统集成困难 | 高 | 中 | 预留缓冲时间，准备备选方案（FreeType） |
| RHI 集成调试时间长 | 中 | 高 | 提前准备测试用例，分阶段验证 |

### 5.3 关键里程碑

#### 里程碑 1：基础可用（Week 2 结束）

**目标：** SDL2 后端完整实现，文本正确显示

**验收标准：**
- ✅ SDL2 后端完整实现
- ✅ 文本正确显示
- ✅ 示例应用运行正常
- ✅ 所有测试通过

#### 里程碑 2：RHI 集成（Week 3 结束）

**目标：** WindowUI 可与 RHI 窗口集成

**验收标准：**
- ✅ 可从 RHI 窗口创建 UI 上下文
- ✅ UI 可叠加在 3D 场景上
- ✅ 性能开销 < 5%

#### 里程碑 3：功能完善（Week 5 结束）

**目标：** 布局和样式系统完成

**验收标准：**
- ✅ 自动布局工作正常
- ✅ 主题切换功能完整
- ✅ 样式可序列化

#### 里程碑 4：生产就绪（Week 7 结束）

**目标：** 调试工具和可访问性完成

**验收标准：**
- ✅ 调试工具完整
- ✅ 可访问性达标
- ✅ 文档完善
- ✅ 性能优化完成

### 5.4 核心建议

1. **补充测试框架**：Week 1 的测试缺失是最大风险，必须优先补充
2. **字体系统优先**：文本渲染是 UI 的核心功能，必须优先实现
3. **分阶段验证**：每个阶段都要有可运行的示例和测试
4. **文档同步更新**：开发过程中同步更新文档和示例

### 5.5 预期收益

通过优化后的任务规划，预期可以实现：

1. **更高的代码质量**：通过完善的测试保证
2. **更快的开发速度**：通过明确的任务分解和并行开发
3. **更低的风险**：通过风险识别和应对措施
4. **更好的可维护性**：通过文档同步和代码规范

---

## 六、问题记录

### 6.1 stb_truetype 无法加载 .ttc 字体文件（已修复）

**发现日期**: 2026-05-02

**问题描述**:

`load_default_font` 函数只检查字体文件是否存在，但不验证 `stbtt_InitFont` 能否正确加载。

在 Windows 上：
1. `msyh.ttc`（微软雅黑）通常排在第一位
2. 但它是 **TrueType Collection (.ttc)** 文件
3. `stbtt_InitFont` 使用偏移量 0 无法正确加载 .ttc 文件
4. 导致字体初始化失败，`m_initialized = false`
5. 当 `m_initialized = false` 时，`get_glyph` 返回的字形没有纹理 (`texture = nullptr`)
6. UI 渲染时，字形纹理为 nullptr，所以什么都不绘制

**根本原因**:

`.ttc` 文件包含多个字体，需要在特定偏移量处初始化，而 `stbtt_InitFont(buffer, 0)` 只能加载单个 `.ttf` 文件。

**修复方案**:

修改 `rhi_ui_font_impl.h`：

1. 新增 `find_all_system_fonts` 函数，返回所有可用的系统字体路径
2. **优先级调整**：`.ttf` 字体优先于 `.ttc` 字体（stbtt 兼容性更好）
3. `load_default_font` 遍历所有候选字体，尝试用 `stbtt_InitFont` 加载
4. 找到第一个能加载的字体后停止

**修复代码**:

```cpp
// 按优先级排列：优先 .ttf（stbtt 兼容性好），其次 .ttc
const char* win_fonts[] = {
    "simhei.ttf",    // 黑体 - 支持中文 (.ttf 优先)
    "simsun.ttc",    // 宋体 - 支持中文 (.ttc 备选)
    "msyh.ttc",      // 微软雅黑 - 支持中文 (.ttc 备选)
    "segoeui.ttf",   // Segoe UI - 仅英文
    "arial.ttf",     // Arial - 仅英文
    // ...
};

bool load_default_font() {
    std::vector<std::string> candidate_fonts;
    find_all_system_fonts(candidate_fonts);

    for (const auto& font_path : candidate_fonts) {
        // ... 加载字体文件到 buffer ...
        
        stbtt_fontinfo* font_info = new stbtt_fontinfo();
        if (stbtt_InitFont(font_info, buffer, 0)) {
            // 加载成功！
            m_font_buffer = buffer;
            m_font_info = font_info;
            m_initialized = true;
            return true;
        }
        
        // 加载失败，尝试下一个字体
        delete font_info;
        delete[] buffer;
    }
    
    return false;  // 所有字体都加载失败
}
```

**经验教训**:

1. **验证加载结果**：不能只检查文件是否存在，必须验证库函数能否正确加载
2. **了解库的限制**：`stb_truetype` 对 `.ttc` 文件支持有限，优先使用 `.ttf`
3. **遍历尝试**：当有多个候选资源时，应该遍历尝试直到找到可用的

**相关文件**:
- `mylib_h/UI/Window/backend/rhi/rhi_ui_font_impl.h`

---

**文档维护：** 根据实际开发进度动态调整  
**负责人：** WindowUI 开发团队  
**审核日期：** 2026-05-03
