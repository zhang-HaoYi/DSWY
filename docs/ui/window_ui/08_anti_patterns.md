# Window UI 模块：反模式与避坑指南

> 本文档列举 **5 个最常见的严重反模式**，每个反模式包含：错误写法、问题分析、正确重构方案。

---

## 反模式 1：控件所有权管理错误 — 悬空指针

### ❌ 错误写法

```cpp
// 反模式：保存裸指针跨越帧，控件被移除后继续使用
void bad_example(ui::scene& scene) {
    auto* btn = scene.add_control<ui::button>(
        ui::rect{0, 0, 100, 40}, "Delete");

    btn->on_click = [&scene, btn]() {
        // 点击后删除按钮自身
        scene.remove_control(btn);
        // btn 现在是悬空指针!
    };

    // ... 多帧后 ...
    // 某处代码访问 btn → UAF (Use After Free)!
    btn->set_text("Updated");  // 💥 崩溃
}
```

### 问题分析
1. `scene.remove_control()` 释放了 `btn` 指向的内存。
2. `btn` 仍然指向已释放的内存。
3. 后续访问 `btn` 是未定义行为（UAF）。
4. 在 `on_click` 回调中删除自身也会导致回调执行完毕后访问悬空 `this`。

### ✅ 正确重构

```cpp
// 方案1：延迟删除（推荐）
std::vector<ui::control::model*> pending_removals;

auto* btn = scene.add_control<ui::button>(
    ui::rect{0, 0, 100, 40}, "Delete");

btn->on_click = [&scene, btn, &pending_removals]() {
    pending_removals.push_back(
        scene.find_model(btn));  // 收集待删除控件
};

// 在帧末尾安全删除
void end_of_frame() {
    for (auto* m : pending_removals) {
        scene.remove_control(m);
    }
    pending_removals.clear();
}

// 方案2：通过名称查找（最安全）
btn->set_name("delete_btn");
btn->on_click = [&scene]() {
    pending_removals.push_back(scene.get_control("delete_btn"));
};
```

---

## 反模式 2：主题切换时序错误 — 状态不一致

### ❌ 错误写法

```cpp
// 反模式：在渲染循环中直接切换主题
void bad_render_loop(ui::renderer* renderer, ui::scene& scene) {
    auto& tm = ui::theme_manager::get();

    // 每帧切换主题 → palette 引用可能在渲染过程中变化
    if (frame_count % 60 == 0) {
        tm.toggle_light_dark();  // 修改 palette
    }

    // 使用 palette 渲染
    const auto& pal = tm.palette();  // 引用可能指向旧数据
    renderer->draw_rect(bounds, pal.background, ...);
    // 如果此时另一个线程切换了主题 → 竞态!
}
```

### 问题分析
1. `palette()` 返回引用，主题切换后引用可能失效或指向新数据。
2. 如果渲染和主题切换在不同线程，存在数据竞争。
3. 即使单线程，渲染过程中修改主题会导致同一帧内颜色不一致。

### ✅ 正确重构

```cpp
// 方案1：在帧边界切换主题（推荐）
void main_loop() {
    // 1. 事件处理阶段：可能触发主题切换
    process_events();

    // 2. 更新阶段：处理主题切换逻辑
    if (should_switch_theme) {
        tm.toggle_light_dark();
        should_switch_theme = false;
    }

    // 3. 渲染阶段：使用固定的 palette 快照
    const auto& pal = tm.palette();  // 本帧内不会变化
    render_all(pal);
}

// 方案2：渲染前获取 palette 拷贝
void render_scene(ui::renderer* renderer) {
    auto pal = ui::theme_manager::get().palette();  // 值拷贝，非引用
    renderer->draw_rect(bounds, pal.background, ...);
}
```

---

## 反模式 3：事件处理阻塞 — UI 冻结

### ❌ 错误写法

```cpp
// 反模式：在事件回调中执行耗时操作
btn->on_click = [&]() {
    // 同步文件 I/O → UI 冻结
    std::ifstream file("large_file.dat");
    std::string content((std::istreambuf_iterator<char>(file)),
                        std::istreambuf_iterator<char>());

    // 同步网络请求 → UI 冻结数秒
    auto response = http_get("https://api.example.com/data");

    // CPU 密集计算 → UI 冻结
    auto result = heavy_computation(input);

    display->set_text(result);
};

// 反模式：在 mouse_move 事件中触发重绘
bool bad_control::handle_event(ui_event& e) {
    if (e.type == ui_event_type::mouse_motion) {
        update_layout();       // O(n²) 重计算 → 每帧多次调用
        trigger_full_redraw(); // 强制全量重绘
        return true;
    }
    return false;
}
```

### 问题分析
1. `on_click` 回调在主线程执行，耗时操作阻塞事件循环。
2. `mouse_move` 事件每秒触发数百次，每次触发重绘会导致严重卡顿。
3. 同步 I/O 和网络请求是 UI 应用的天敌。

### ✅ 正确重构

```cpp
// 方案1：异步执行耗时操作
btn->on_click = [&]() {
    btn->set_enabled(false);
    btn->set_text("Loading...");

    // 异步执行，不阻塞 UI
    std::async(std::launch::async, [&, btn]() {
        auto result = heavy_computation(input);

        // 回到主线程更新 UI
        ctx.push_event(ui::ui_event::text_input(result));
    });
};

// 方案2：防抖 mouse_move
class debounced_control : public ui::control_base {
    bool handle_event(ui_event& e) override {
        if (e.type == ui_event_type::mouse_motion) {
            auto now = clock::now();
            if (now - last_mouse_move_ < 16ms) return true;  // 节流到 60fps
            last_mouse_move_ = now;

            // 仅更新轻量状态，延迟布局计算
            needs_layout_update_ = true;
            return true;
        }
        return false;
    }

    void update(float dt) override {
        if (needs_layout_update_) {
            update_layout();  // 每帧最多执行一次
            needs_layout_update_ = false;
        }
    }
};
```

---

## 反模式 4：渲染管线状态污染 — OpenGL 状态泄漏

### ❌ 错误写法

```cpp
// 反模式：自定义绘制后不恢复 OpenGL 状态
void custom_control::render(ui_renderer* renderer) {
    // 直接操作 OpenGL 绕过渲染器
    GLenum old_blend;
    glGetIntegerv(GL_BLEND, &old_blend);

    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

    // 自定义绘制...
    glBegin(GL_TRIANGLES);
    // ... 绘制 ...
    glEnd();

    // 忘记恢复 → 后续所有控件渲染异常!
    // glDisable(GL_BLEND);  // ← 遗漏!
    // glBlendFunc(old_src, old_dst);  // ← 遗漏!

    // 继续使用渲染器绘制
    renderer->draw_rect(bounds_, bg, border, 1);
    // 由于 GL 状态被污染，这个绘制可能显示异常
}
```

### 问题分析
1. 直接操作 OpenGL 状态会破坏 `ui_renderer` 的内部状态机。
2. 渲染器的批处理机制假设状态一致，状态污染会导致批处理失效或渲染错误。
3. 恢复代码遗漏是常见错误，尤其在异常路径中。

### ✅ 正确重构

```cpp
// 方案1：始终通过 ui_renderer 接口绘制（推荐）
void custom_control::render(ui_renderer* renderer) {
    // 使用渲染器 API，自动管理状态
    renderer->draw_rounded_rect(bounds_, radius_, bg, border, border_width);
    renderer->draw_text(text_, text_pos, font_, text_color);

    // 如果需要自定义绘制，使用 draw_path
    std::vector<ui::point> triangle = {
        {bounds_.x + 20, bounds_.y + 10},
        {bounds_.x + 10, bounds_.y + 30},
        {bounds_.x + 30, bounds_.y + 30}
    };
    renderer->draw_path(triangle, ui::color::red(), 2);
}

// 方案2：如果必须直接操作 GL，使用 RAII 状态守卫
struct gl_state_guard {
    gl_state_guard() {
        glGetIntegerv(GL_BLEND, &old_blend_);
        glGetIntegerv(GL_SCISSOR_TEST, &old_scissor_);
        // 保存其他状态...
    }
    ~gl_state_guard() {
        if (old_blend_) glEnable(GL_BLEND); else glDisable(GL_BLEND);
        if (old_scissor_) glEnable(GL_SCISSOR_TEST); else glDisable(GL_SCISSOR_TEST);
        // 恢复其他状态...
    }
private:
    GLint old_blend_, old_scissor_;
};

void custom_control::render(ui_renderer* renderer) {
    gl_state_guard guard;  // RAII：自动保存和恢复

    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE);
    // ... 自定义绘制 ...
    // guard 析构时自动恢复所有状态
}
```

---

## 反模式 5：静态单例析构顺序 — TTF_Quit 崩溃

### ❌ 错误写法

```cpp
// 反模式：在 font_manager 清理之前调用 TTF_Quit
int main() {
    // ... 应用逻辑 ...

    // 错误：TTF_Quit 在 font_manager 析构之前
    TTF_Quit();
    SDL_Quit();

    // font_manager 的 Meyer's singleton 在程序退出时析构
    // sdl2_font 调用 TTF_CloseFont → 访问已释放资源 → 崩溃
    return 0;
}
```

### 问题分析

1. `font_manager` 和 `sdl2_font_cache` 都是 Meyer's singleton，析构时机不确定。
2. `sdl2_font` 析构调用 `TTF_CloseFont`，`sdl2_texture` 析构调用 `SDL_DestroyTexture`。
3. 如果 `TTF_Quit()` / `SDL_Quit()` 在单例析构之前执行 → **访问已释放资源**。
4. Windows 上是**确定性崩溃**，Linux 上可能静默损坏内存。

### ✅ 正确重构

```cpp
// ✅ 正确：显式清理，确保顺序
int main() {
    auto& wm = ui::window_manager::get();
    // ... 应用逻辑 ...

    // shutdown_all 内部执行顺序：
    // 1. font_manager::instance().clear()    — 释放缓存字体（TTF_CloseFont）
    // 2. sdl2_font_cache::instance().clear()  — 释放 LRU 字体缓存
    // 3. 逆序关闭所有窗口（触发 ui_renderer 析构）
    wm.shutdown_all();

    // 此时所有字体/纹理资源已释放，可以安全调用 Quit
    TTF_Quit();
    SDL_Quit();
    return 0;
}
```

---

## 反模式 6：跨窗口焦点管理错误 — 焦点丢失

### ❌ 错误写法

```cpp
// 反模式：多窗口焦点管理混乱
void bad_multi_window() {
    auto& wm = ui::window_manager::get();
    auto win1 = wm.create_window(cfg1);
    auto win2 = wm.create_window(cfg2);

    auto& ctx1 = wm.get_window(win1);
    auto& ctx2 = wm.get_window(win2);

    // 在窗口1的输入框获取焦点后，切换到窗口2
    auto* input1 = ctx1.get_scene().get_control("input");
    ctx1.set_focused_control(input1->model());

    // 用户点击窗口2 → SDL 事件路由到窗口2
    // 窗口1的焦点状态未清除!
    // input1 仍然认为自己有焦点 → 继续接收键盘事件 → 混乱

    // 反模式：手动管理焦点而不清除旧焦点
    auto* input2 = ctx2.get_scene().get_control("input");
    ctx2.set_focused_control(input2->model());
    // ctx1 的焦点状态仍然指向 input1 → 跨窗口焦点冲突!
}
```

### 问题分析
1. `window_context` 的焦点状态是独立的，切换窗口不会自动清除旧焦点。
2. SDL 的键盘事件会路由到当前活跃窗口，但旧窗口的焦点控件状态未同步。
3. 多窗口同时有焦点控件会导致键盘输入混乱。

### ✅ 正确重构

```cpp
// 方案1：使用 window_manager::set_focus 统一管理
void proper_focus_management() {
    auto& wm = ui::window_manager::get();

    // 切换焦点窗口时，清除所有窗口的焦点
    wm.on_focus_change = [&](ui::window_id new_focus) {
        for (auto& [id, ctx] : wm.all_windows()) {
            if (id != new_focus) {
                // 清除非焦点窗口的控件焦点
                auto* old_focused = ctx.focused_control();
                if (old_focused) {
                    old_focused->get_control()->set_state(
                        ui::control_state::normal);
                    ctx.set_focused_control(nullptr);
                }
            }
        }
    };

    wm.set_focus(win1);  // 统一通过 manager 切换
}

// 方案2：使用 TAB 导航时同步焦点
void tab_navigation(ui::window_context& ctx) {
    auto* current = ctx.focused_control();
    auto& scene = ctx.get_scene();
    auto* next = scene.find_next_focusable(current);

    // 清除旧焦点
    if (current) {
        current->get_control()->set_state(ui::control_state::normal);
    }

    // 设置新焦点
    ctx.set_focused_control(next);
    if (next) {
        next->get_control()->set_state(ui::control_state::focused);
    }
}
```

---

## 总结：反模式速查表

| # | 反模式 | 后果 | 核心原则 |
|---|---|---|---|
| 1 | 控件悬空指针 | UAF 崩溃 | 使用延迟删除或名称查找 |
| 2 | 主题切换时序 | 颜色不一致/竞态 | 在帧边界切换，渲染前快照 |
| 3 | 事件处理阻塞 | UI 冻结 | 异步 + 防抖/节流 |
| 4 | 渲染状态污染 | 渲染异常 | 仅通过 ui_renderer 接口 |
| 5 | 静态单例析构顺序 | 析构时崩溃 | shutdown_all() 中显式 clear()，在 TTF_Quit() 之前 |
| 6 | 焦点管理混乱 | 键盘输入混乱 | 统一通过 window_manager |
