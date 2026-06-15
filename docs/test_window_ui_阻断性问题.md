# test_window_ui Phase B 阻断性崩溃分析

> 撰写：2026-06-15 | 状态：未解决 | 优先级：P0

## 一、症状

`test_window_ui.exe`（SDL2 后端）在 Phase B 场景 2 中按 **T 键（主题切换）** 或 **B 键（无边框切换）** 后程序卡死/崩溃。Phase A 80/80 测试全部通过。

## 二、已尝试的修复

| 修复 | 文件位置 | 效果 |
|------|----------|------|
| `A2_on_changed` 悬挂引用 → `shared_ptr<int>` | `test_window_ui.cpp:249` | ❌ 未解决崩溃 |
| 场景4标题栏弃用 `window_titlebar` 类，改用手动绘制 | `test_window_ui.cpp:892-965` | N/A |
| 场景4拖拽改用 `SDL_GetGlobalMouseState()` 帧同步 | `test_window_ui.cpp:1240-1250` | N/A |
| T/B 键添加 console 日志 | `test_window_ui.cpp:1203,1209` | ❌ 仍崩溃 |

## 三、根因排查

### 方向 1：`theme_manager::init()` 未在 Phase B 前调用

```cpp
// theme_manager::toggle_light_dark()
const auto& cur = active();  // active() → *m_active
```

如果 `m_active == nullptr`，访问 `cur.type` 即解引用空指针 → **崩溃**。

`init()` 在 Phase A 的 `A1_init_defaults()` 中调用。Phase B 入口 `run_phase_b()` 未再次调用 `init()`。正常情况下 `m_active` 应仍指向有效主题，但如果：

- **Phase A 测试异常退出**导致 `m_active` 未被正确初始化
- **`m_themes` 向量在 Phase A 的某测试中被修改**（清空或重新分配），导致 `m_active` 指针悬空

**排查方法**：在 `run_phase_b()` 开头添加：

```cpp
if (theme_manager::get().themes().empty())
    theme_manager::get().init();
std::cout << "Active theme: " << theme_manager::get().active().name << "\n";
```

### 方向 2：`set_active()` 传入不存在的主题名

```cpp
// toggle_light_dark()
if (cur.brand == theme_brand::fluent) set_fluent_dark();
else set_material_dark();
```

`set_fluent_dark()` → `set_active("Fluent Dark")` → 在 `m_themes` 中按名称查找。如果主题名有微小差异（空格、大小写），查找失败 → `m_active` 不变 → 不崩溃但无效果。但若 `m_active` 本身无效则仍会崩溃。

**排查方法**：遍历 `tm.themes()` 打印所有注册的主题名，检查 "Fluent Dark" 等名称是否精确匹配。

### 方向 3：`set_active()` 中的 `notify()` 调用已损坏的回调

即使 `A2_on_changed` 改用了 `shared_ptr`，Phase A 中可能还有其他测试注册了带悬挂引用的回调：

- `A8_context_menu` → `cm.add_item("菜单 A", [&] { called++; })` — 捕获栈引用，但 `cm` 是局部变量，函数返回后 `cm` 销毁。不过回调存储在 `context_menu::m_items` 中，而 `cm` 是局部变量，函数结束时 `cm` 也被销毁 → 回调随 `cm` 一起销毁。所以这不是问题。

- 但如果在 `add_item` 中回调被拷贝到全局/静态对象中...需要检查 `context_menu` 的实现。

### 方向 4：主题切换后渲染器状态不一致

```cpp
// 场景 2 渲染函数
color tb_bg = style::default_primary().darker(0.2f);
```

`darker()` 内部：`r * factor, g * factor, b * factor`。如果 `default_primary()` 返回有效颜色，此调用不可能崩溃。

但 `style::default_primary()` 内部：

```cpp
color default_primary() {
    return theme_manager::get().palette().primary;
}
```

如果 `palette()` 返回引用且 `m_active` 有效，此调用安全。

### 方向 5：`SDL_SetWindowBordered()` 破坏渲染器状态

在 Windows 上，`SDL_SetWindowBordered()` 通过 `SetWindowLong` 修改窗口样式。在 SDL 内部，这可能触发窗口重建，使已有的 `SDL_Renderer*` 无效。

`sdl2_context` 持有 `SDL_Renderer*` 指针，如果 SDL 在切换边框时重建了渲染器：

```
第一次调 SDL_SetWindowBordered
  → SDL 内部销毁旧渲染器
  → 创建新渲染器
  → g_ctx->m_renderer 仍指向旧渲染器（已销毁）
  → 下次 begin_frame() 调 SDL_RenderClear → 崩溃
```

**排查方法**：在 `SDL_SetWindowBordered` 调用后添加：

```cpp
SDL_Renderer* check = SDL_GetRenderer(g_sdl_win);
std::cout << "Renderer before: " << (void*)g_ctx->get_renderer()
          << " after: " << (void*)check << "\n";
```

如果地址不同，证明渲染器已被重建。

## 四、推荐的调试步骤

```
Step 1: 在 run_phase_b() 入口检查 theme_manager 状态
Step 2: 在 toggle_light_dark() 前后加 try-catch 定位崩溃现场
Step 3: 注释 toggle_light_dark() 内容，只添加 console 日志，验证是否还崩溃
Step 4: 逐个注释场景 2 渲染函数中的 style::default_*() 调用，定位哪个访问崩溃
Step 5: 检查 SDL_SetWindowBordered 后的渲染器地址变化
```

## 五、相关文件

- `examples/test_window_ui.cpp` — 主测试入口，Phase B 场景 2
- `include/UI/Window/theme.h` — `theme_manager::toggle_light_dark()`
- `src/ui_core/theme.cpp` — `theme_manager` 实现
- `include/UI/Window/core/style.h` — `style::default_*()` 函数
- `include/UI/Window/backend/sdl2/sdl2_context.h` — SDL2 上下文
