# Window UI 阶段 E & F 实施计划

> **For agentic workers:** REQUIRED SUB-SKILL: Use compose:subagent (recommended) or compose:execute to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 完成 Window UI 阶段 E（markdown_renderer 优化 + 视觉效果）和阶段 F（其他控件动画增强）

**Architecture:** 基于已有的动画引擎（阶段 C），优化 markdown_renderer 的代码块渲染和视觉效果，同时为其他控件添加动画增强。

**Tech Stack:** C++20, 现有动画引擎 (core/animation.h), 控件基类 (control_base)

---

## 阶段 E: markdown_renderer 优化

### Task E1: 优化代码块渲染

**Covers:** 阶段 E - 代码块渲染优化

**Files:**
- Modify: `include/UI/Window/control/model/markdown_renderer.h:484-508` (render_code_block 方法)

- [ ] **Step 1: 优化代码块渲染方法**

将 `render_code_block` 方法从"每次创建临时 `code_renderer` 对象"改为调用 `code_renderer::render_block()` 静态方法。

```cpp
// 在 markdown_renderer.h 中添加静态方法
static int render_code_block_static(ui_renderer* renderer, const md_block& block, int x, int y, int max_width, const code_theme& theme) {
    // 计算代码块高度
    int line_count = 0;
    for (char c : block.content) {
        if (c == '\n') line_count++;
    }
    if (!block.content.empty() && block.content.back() != '\n') line_count++;
    
    int code_height = line_count * theme.line_height + 12 * 2;
    
    // 创建 code_renderer 并渲染
    code_renderer temp_renderer;
    temp_renderer.set_code(block.content, block.language);
    temp_renderer.set_theme(theme);
    temp_renderer.set_show_line_numbers(true);
    
    rect code_bounds(x, y, max_width, code_height);
    temp_renderer.set_bounds(code_bounds);
    temp_renderer.render(renderer);
    
    return code_height + 12;
}
```

- [ ] **Step 2: 修改 render_code_block 调用静态方法**

修改 `render_code_block` 方法调用静态方法：

```cpp
int render_code_block(ui_renderer* renderer, const md_block& block, int x, int y, int max_width) {
    return render_code_block_static(renderer, block, x, y, max_width, code_theme_);
}
```

- [ ] **Step 3: 运行测试验证**

运行现有测试确保没有破坏功能。

### Task E2: 添加块展开动画

**Covers:** 阶段 E - 块展开动画

**Files:**
- Modify: `include/UI/Window/control/model/markdown_renderer.h` (添加动画支持)

- [ ] **Step 1: 添加动画相关成员变量**

在 `markdown_renderer` 类中添加动画相关成员变量：

```cpp
// 动画相关
std::vector<float> block_alpha_;        // 每个块的透明度
std::vector<float> block_slide_offset_; // 每个块的滑动偏移
std::vector<bool> block_animated_;      // 是否已动画完成
bool animation_enabled_ = true;         // 是否启用动画
float animation_duration_ = 0.3f;       // 动画持续时间
float animation_timer_ = 0.0f;          // 动画计时器
```

- [ ] **Step 2: 修改 update 方法支持动画**

修改 `update` 方法以支持块展开动画：

```cpp
void update(float dt) {
    // 打字机更新
    if (typewriter_mode_ && !typewriter_complete_ && !markdown_.empty()) {
        elapsed_time_ += dt;
        float interval = 1.0f / typewriter_speed_;
        size_t chars_to_add = static_cast<size_t>(elapsed_time_ / interval);
        
        if (chars_to_add > 0) {
            current_display_length_ = std::min(current_display_length_ + chars_to_add, markdown_.length());
            elapsed_time_ = 0.0f;
            
            if (current_display_length_ >= markdown_.length()) {
                typewriter_complete_ = true;
                if (on_complete_) on_complete_();
            }
        }
    }
    
    // 块展开动画
    if (animation_enabled_) {
        animation_timer_ += dt;
        std::vector<md_block> visible_blocks = get_visible_blocks();
        
        // 确保动画数组大小匹配
        if (block_alpha_.size() != visible_blocks.size()) {
            block_alpha_.resize(visible_blocks.size(), 0.0f);
            block_slide_offset_.resize(visible_blocks.size(), 20.0f);
            block_animated_.resize(visible_blocks.size(), false);
        }
        
        // 更新每个块的动画状态
        for (size_t i = 0; i < visible_blocks.size(); ++i) {
            if (!block_animated_[i]) {
                // 开始动画
                float progress = animation_timer_ / animation_duration_;
                if (progress >= 1.0f) {
                    progress = 1.0f;
                    block_animated_[i] = true;
                }
                
                // 缓动函数
                float eased_progress = ease_out_cubic(progress);
                block_alpha_[i] = eased_progress;
                block_slide_offset_[i] = 20.0f * (1.0f - eased_progress);
            }
        }
    }
}
```

- [ ] **Step 3: 修改 render 方法应用动画**

修改 `render` 方法以应用动画效果：

```cpp
void render(ui_renderer* renderer) override {
    if (!visible_ || !renderer || blocks_.empty()) return;
    
    // 同步主题
    sync_theme();
    
    auto* font = font_manager::instance().get_default_font(font_size_);
    
    // 计算已显示的文本长度对应的块
    std::vector<md_block> visible_blocks = get_visible_blocks();
    
    int y = bounds_.y + 8;
    int x = bounds_.x + 8;
    int max_width = bounds_.width - 16;
    
    for (size_t i = 0; i < visible_blocks.size(); ++i) {
        const auto& block = visible_blocks[i];
        
        // 应用动画效果
        if (animation_enabled_ && i < block_alpha_.size()) {
            // 这里简化处理，实际需要根据动画状态调整渲染
            int block_height = render_block(renderer, block, x, y + static_cast<int>(block_slide_offset_[i]), max_width, font);
            y += block_height + block_spacing_;
        } else {
            int block_height = render_block(renderer, block, x, y, max_width, font);
            y += block_height + block_spacing_;
        }
    }
}
```

- [ ] **Step 4: 添加缓动函数**

在 `markdown_renderer` 类中添加缓动函数：

```cpp
// 缓动函数
float ease_out_cubic(float t) {
    return 1.0f - std::pow(1.0f - t, 3.0f);
}

float ease_in_out_cubic(float t) {
    return t < 0.5f ? 4.0f * t * t * t : 1.0f - std::pow(-2.0f * t + 2.0f, 3.0f) / 2.0f;
}
```

- [ ] **Step 5: 运行测试验证动画效果**

运行测试验证动画效果是否正常工作。

### Task E3: 添加视觉效果

**Covers:** 阶段 E - 视觉效果

**Files:**
- Modify: `include/UI/Window/control/model/markdown_renderer.h` (添加视觉效果)

- [ ] **Step 1: 添加标题装饰线**

修改 `render_heading` 方法添加标题装饰线：

```cpp
int render_heading(ui_renderer* renderer, const md_block& block, int x, int y, int max_width, int level) {
    int size = (level == 1) ? h1_size_ : (level == 2) ? h2_size_ : h3_size_;
    auto* font = font_manager::instance().get_default_font(size);
    
    // 标题上方间距
    int top_margin = (level == 1) ? 16 : 12;
    
    // 渲染标题文本
    color heading_color = text_color_;
    if (level == 1) heading_color = color::from_hex(0x1E88E5); // 蓝色
    else if (level == 2) heading_color = color::from_hex(0x43A047); // 绿色
    else heading_color = color::from_hex(0x8E24AA); // 紫色
    
    renderer->draw_text(block.content, point(x, y + top_margin), font, heading_color);
    
    // 标题装饰线
    int line_y = y + top_margin + size + 4;
    int line_width = std::min(static_cast<int>(block.content.length() * size * 0.6), max_width);
    color line_color = heading_color.lighter(0.3f);
    renderer->draw_line(point(x, line_y), point(x + line_width, line_y), line_color, 2);
    
    // 标题下方间距
    int bottom_margin = 8;
    return top_margin + size + bottom_margin + 4; // 加上装饰线高度
}
```

- [ ] **Step 2: 添加代码块阴影和圆角**

修改 `render_code_block` 方法添加代码块阴影和圆角：

```cpp
int render_code_block(ui_renderer* renderer, const md_block& block, int x, int y, int max_width) {
    // 计算代码块高度
    int line_count = 0;
    for (char c : block.content) {
        if (c == '\n') line_count++;
    }
    if (!block.content.empty() && block.content.back() != '\n') line_count++;
    
    int code_height = line_count * code_theme_.line_height + code_padding_ * 2;
    
    // 绘制阴影效果
    rect shadow_bounds(x + 2, y + 2, max_width, code_height);
    renderer->draw_rect(shadow_bounds, color::from_hex(0x000000).with_alpha(0.1f), color::transparent(), code_theme_.border_radius);
    
    // 创建 code_renderer 并渲染
    code_renderer temp_renderer;
    temp_renderer.set_code(block.content, block.language);
    temp_renderer.set_theme(code_theme_);
    temp_renderer.set_show_line_numbers(true);
    
    rect code_bounds(x, y, max_width, code_height);
    temp_renderer.set_bounds(code_bounds);
    temp_renderer.render(renderer);
    
    return code_height + block_spacing_;
}
```

- [ ] **Step 3: 添加引用块左竖线**

在 `markdown_renderer.h` 中添加引用块支持：

```cpp
// Markdown 块类型
enum class md_block_type {
    h1, h2, h3,         // 标题
    paragraph,          // 段落
    code_block,         // 代码块
    list_item,          // 列表项
    horizontal_rule,    // 分隔线
    blank_line,         // 空行
    blockquote          // 引用块
};
```

修改 `parse_markdown` 方法支持引用块：

```cpp
// 引用块
if (line[0] == '>' && line.size() > 1 && line[1] == ' ') {
    md_block block;
    block.type = md_block_type::blockquote;
    block.content = line.substr(2);
    blocks.push_back(block);
    continue;
}
```

添加引用块渲染方法：

```cpp
int render_blockquote(ui_renderer* renderer, const md_block& block, int x, int y, int max_width, ui_font* font) {
    // 绘制左竖线
    int line_x = x + 8;
    int line_height = font_size_ + line_spacing_;
    renderer->draw_line(point(line_x, y), point(line_x, y + line_height), color::from_hex(0x1E88E5), 3);
    
    // 渲染引用文本
    color quote_color = text_color_.lighter(0.2f);
    renderer->draw_text(block.content, point(x + 20, y), font, quote_color);
    
    return line_height;
}
```

修改 `render_block` 方法处理引用块：

```cpp
case md_block_type::blockquote:
    return render_blockquote(renderer, block, x, y, max_width, font);
```

- [ ] **Step 4: 运行测试验证视觉效果**

运行测试验证视觉效果是否正常工作。

---

## 阶段 F: 其他控件动画增强

### Task F1: Button 动画增强

**Covers:** 阶段 F - button 动画

**Files:**
- Modify: `include/UI/Window/control/model/button.h` (添加动画支持)

- [ ] **Step 1: 添加动画相关成员变量**

在 `button` 类中添加动画相关成员变量：

```cpp
// 动画相关
float hover_progress_ = 0.0f;        // hover 进度
float press_scale_ = 1.0f;           // 按下缩放
bool is_hovered_ = false;            // 是否悬停
bool is_pressed_ = false;            // 是否按下
float animation_speed_ = 8.0f;       // 动画速度
```

- [ ] **Step 2: 修改 handle_event 方法支持动画**

修改 `handle_event` 方法以支持动画：

```cpp
bool handle_event(ui_event& e) override {
    if (!enabled_) return false;
    
    // 处理鼠标事件
    if (e.type == ui_event_type::mouse_move) {
        bool was_hovered = is_hovered_;
        is_hovered_ = bounds_.contains(point(e.mouse_x, e.mouse_y));
        
        if (is_hovered_ != was_hovered) {
            // 触发重绘
            invalidate();
        }
    } else if (e.type == ui_event_type::mouse_button_down) {
        if (is_hovered_ && e.mouse_button == 0) {
            is_pressed_ = true;
            press_scale_ = 0.97f;
            invalidate();
        }
    } else if (e.type == ui_event_type::mouse_button_up) {
        if (is_pressed_ && e.mouse_button == 0) {
            is_pressed_ = false;
            press_scale_ = 1.0f;
            
            // 如果仍在按钮上，触发点击
            if (is_hovered_ && on_click_) {
                on_click_();
            }
            invalidate();
        }
    }
    
    return false;
}
```

- [ ] **Step 3: 修改 update 方法支持动画**

修改 `update` 方法以支持动画：

```cpp
void update(float dt) override {
    // 更新 hover 动画
    float target_hover = is_hovered_ ? 1.0f : 0.0f;
    hover_progress_ += (target_hover - hover_progress_) * animation_speed_ * dt;
    
    // 更新 press 动画
    float target_scale = is_pressed_ ? 0.97f : 1.0f;
    press_scale_ += (target_scale - press_scale_) * animation_speed_ * dt;
    
    // 如果动画未完成，触发重绘
    if (std::abs(hover_progress_ - target_hover) > 0.01f || 
        std::abs(press_scale_ - target_scale) > 0.01f) {
        invalidate();
    }
}
```

- [ ] **Step 4: 修改 render 方法应用动画**

修改 `render` 方法以应用动画效果：

```cpp
void render(ui_renderer* renderer) override {
    if (!visible_ || !renderer) return;
    
    // 同步主题
    sync_theme();
    
    auto* font = font_manager::instance().get_default_font(font_size_);
    
    // 计算背景颜色（根据 hover 状态渐变）
    color bg = bg_color_;
    if (hover_progress_ > 0.01f) {
        bg = bg_color_.lerp(hover_color_, hover_progress_);
    }
    
    // 计算缩放
    float scale = press_scale_;
    int width = static_cast<int>(bounds_.width * scale);
    int height = static_cast<int>(bounds_.height * scale);
    int x = bounds_.x + (bounds_.width - width) / 2;
    int y = bounds_.y + (bounds_.height - height) / 2;
    
    rect button_rect(x, y, width, height);
    
    // 绘制背景
    renderer->draw_rect(button_rect, bg, border_color_, border_radius_);
    
    // 绘制边框
    if (border_width_ > 0) {
        renderer->draw_rect(button_rect, color::transparent(), border_color_, border_radius_);
    }
    
    // 绘制文本
    color text = text_color_;
    if (!enabled_) text = text_color_.with_alpha(128);
    
    int text_x = x + (width - text_width) / 2;
    int text_y = y + (height - font_size_) / 2;
    
    renderer->draw_text(text_, point(text_x, text_y), font, text);
}
```

- [ ] **Step 5: 运行测试验证按钮动画**

运行测试验证按钮动画是否正常工作。

### Task F2: Checkbox 动画增强

**Covers:** 阶段 F - checkbox 动画

**Files:**
- Modify: `include/UI/Window/control/model/checkbox.h` (添加动画支持)

- [ ] **Step 1: 添加动画相关成员变量**

在 `checkbox` 类中添加动画相关成员变量：

```cpp
// 动画相关
float check_progress_ = 0.0f;        // 勾号出现进度
float check_rotation_ = 0.0f;        // 勾号旋转角度
bool animation_enabled_ = true;      // 是否启用动画
float animation_speed_ = 6.0f;       // 动画速度
```

- [ ] **Step 2: 修改 set_checked 方法支持动画**

修改 `set_checked` 方法以支持动画：

```cpp
void set_checked(bool checked) {
    if (checked_ != checked) {
        checked_ = checked;
        
        if (animation_enabled_) {
            // 重置动画状态
            check_progress_ = 0.0f;
            check_rotation_ = checked ? 0.0f : 90.0f;
        }
        
        if (on_change_) {
            on_change_(checked_);
        }
        invalidate();
    }
}
```

- [ ] **Step 3: 修改 update 方法支持动画**

修改 `update` 方法以支持动画：

```cpp
void update(float dt) override {
    if (!animation_enabled_) return;
    
    // 更新勾号动画
    float target_progress = checked_ ? 1.0f : 0.0f;
    check_progress_ += (target_progress - check_progress_) * animation_speed_ * dt;
    
    // 更新旋转角度
    float target_rotation = checked_ ? 0.0f : 90.0f;
    check_rotation_ += (target_rotation - check_rotation_) * animation_speed_ * dt;
    
    // 如果动画未完成，触发重绘
    if (std::abs(check_progress_ - target_progress) > 0.01f || 
        std::abs(check_rotation_ - target_rotation) > 0.01f) {
        invalidate();
    }
}
```

- [ ] **Step 4: 修改 render 方法应用动画**

修改 `render` 方法以应用动画效果：

```cpp
void render(ui_renderer* renderer) override {
    if (!visible_ || !renderer) return;
    
    // 同步主题
    sync_theme();
    
    auto* font = font_manager::instance().get_default_font(font_size_);
    
    // 绘制复选框背景
    color bg = checked_ ? accent_color_ : bg_color_;
    renderer->draw_rect(bounds_, bg, border_color_, border_radius_);
    
    // 绘制勾号
    if (check_progress_ > 0.01f) {
        // 计算勾号位置和大小
        int check_size = static_cast<int>(std::min(bounds_.width, bounds_.height) * 0.6f);
        int check_x = bounds_.x + (bounds_.width - check_size) / 2;
        int check_y = bounds_.y + (bounds_.height - check_size) / 2;
        
        // 应用旋转
        float rotation = check_rotation_ * M_PI / 180.0f;
        float cos_r = std::cos(rotation);
        float sin_r = std::sin(rotation);
        
        // 绘制勾号线条
        color check_color = color::from_hex(0xFFFFFF);
        int line_width = 2;
        
        // 勾号的三个点
        float points[3][2] = {
            {0.2f, 0.5f},  // 左边
            {0.4f, 0.7f},  // 中间
            {0.8f, 0.3f}   // 右边
        };
        
        // 绘制勾号线条
        for (int i = 0; i < 2; ++i) {
            float x1 = points[i][0] * check_size + check_x;
            float y1 = points[i][1] * check_size + check_y;
            float x2 = points[i + 1][0] * check_size + check_x;
            float y2 = points[i + 1][1] * check_size + check_y;
            
            // 应用旋转
            float rx1 = (x1 - check_x - check_size / 2.0f) * cos_r - (y1 - check_y - check_size / 2.0f) * sin_r + check_x + check_size / 2.0f;
            float ry1 = (x1 - check_x - check_size / 2.0f) * sin_r + (y1 - check_y - check_size / 2.0f) * cos_r + check_y + check_size / 2.0f;
            float rx2 = (x2 - check_x - check_size / 2.0f) * cos_r - (y2 - check_y - check_size / 2.0f) * sin_r + check_x + check_size / 2.0f;
            float ry2 = (x2 - check_x - check_size / 2.0f) * sin_r + (y2 - check_y - check_size / 2.0f) * cos_r + check_y + check_size / 2.0f;
            
            renderer->draw_line(point(static_cast<int>(rx1), static_cast<int>(ry1)), 
                               point(static_cast<int>(rx2), static_cast<int>(ry2)), 
                               check_color, line_width);
        }
    }
    
    // 绘制文本
    color text = text_color_;
    if (!enabled_) text = text_color_.with_alpha(128);
    
    int text_x = bounds_.x + bounds_.width + 8;
    int text_y = bounds_.y + (bounds_.height - font_size_) / 2;
    
    renderer->draw_text(text_, point(text_x, text_y), font, text);
}
```

- [ ] **Step 5: 运行测试验证复选框动画**

运行测试验证复选框动画是否正常工作。

### Task F3: Slider 动画增强

**Covers:** 阶段 F - slider 动画

**Files:**
- Modify: `include/UI/Window/control/model/slider.h` (添加动画支持)

- [ ] **Step 1: 添加动画相关成员变量**

在 `slider` 类中添加动画相关成员变量：

```cpp
// 动画相关
float thumb_scale_ = 1.0f;           // 滑块缩放
bool is_dragging_ = false;           // 是否正在拖拽
float animation_speed_ = 10.0f;      // 动画速度
```

- [ ] **Step 2: 修改 handle_event 方法支持动画**

修改 `handle_event` 方法以支持动画：

```cpp
bool handle_event(ui_event& e) override {
    if (!enabled_) return false;
    
    // 处理鼠标事件
    if (e.type == ui_event_type::mouse_button_down) {
        if (e.mouse_button == 0 && bounds_.contains(point(e.mouse_x, e.mouse_y))) {
            is_dragging_ = true;
            thumb_scale_ = 1.2f; // 拖拽时放大
            
            // 更新值
            update_value_from_mouse(e.mouse_x);
            invalidate();
        }
    } else if (e.type == ui_event_type::mouse_button_up) {
        if (is_dragging_ && e.mouse_button == 0) {
            is_dragging_ = false;
            thumb_scale_ = 1.0f; // 恢复原始大小
            invalidate();
        }
    } else if (e.type == ui_event_type::mouse_move) {
        if (is_dragging_) {
            update_value_from_mouse(e.mouse_x);
            invalidate();
        }
    }
    
    return is_dragging_;
}
```

- [ ] **Step 3: 修改 update 方法支持动画**

修改 `update` 方法以支持动画：

```cpp
void update(float dt) override {
    // 更新滑块缩放动画
    float target_scale = is_dragging_ ? 1.2f : 1.0f;
    thumb_scale_ += (target_scale - thumb_scale_) * animation_speed_ * dt;
    
    // 如果动画未完成，触发重绘
    if (std::abs(thumb_scale_ - target_scale) > 0.01f) {
        invalidate();
    }
}
```

- [ ] **Step 4: 修改 render 方法应用动画**

修改 `render` 方法以应用动画效果：

```cpp
void render(ui_renderer* renderer) override {
    if (!visible_ || !renderer) return;
    
    // 同步主题
    sync_theme();
    
    auto* font = font_manager::instance().get_default_font(font_size_);
    
    // 计算轨道区域
    int track_y = bounds_.y + (bounds_.height - track_height_) / 2;
    rect track_rect(bounds_.x, track_y, bounds_.width, track_height_);
    
    // 绘制轨道背景
    renderer->draw_rect(track_rect, track_color_, color::transparent(), track_height_ / 2);
    
    // 绘制轨道填充
    float fill_ratio = (value_ - min_value_) / (max_value_ - min_value_);
    int fill_width = static_cast<int>(bounds_.width * fill_ratio);
    rect fill_rect(bounds_.x, track_y, fill_width, track_height_);
    renderer->draw_rect(fill_rect, fill_color_, color::transparent(), track_height_ / 2);
    
    // 绘制滑块
    int thumb_x = bounds_.x + fill_width - thumb_size_ / 2;
    int thumb_y = track_y + (track_height_ - thumb_size_) / 2;
    
    // 应用缩放动画
    int thumb_size = static_cast<int>(thumb_size_ * thumb_scale_);
    thumb_x = bounds_.x + fill_width - thumb_size / 2;
    thumb_y = track_y + (track_height_ - thumb_size) / 2;
    
    rect thumb_rect(thumb_x, thumb_y, thumb_size, thumb_size);
    renderer->draw_rect(thumb_rect, thumb_color_, color::transparent(), thumb_size / 2);
    
    // 绘制边框
    renderer->draw_rect(thumb_rect, color::transparent(), thumb_border_color_, thumb_size / 2);
}
```

- [ ] **Step 5: 运行测试验证滑块动画**

运行测试验证滑块动画是否正常工作。

### Task F4: Progress Bar 动画增强

**Covers:** 阶段 F - progress_bar 动画

**Files:**
- Modify: `include/UI/Window/control/model/progress_bar.h` (添加动画支持)

- [ ] **Step 1: 添加动画相关成员变量**

在 `progress_bar` 类中添加动画相关成员变量：

```cpp
// 动画相关
float animated_value_ = 0.0f;        // 动画值
float animation_speed_ = 3.0f;       // 动画速度
bool animation_enabled_ = true;      // 是否启用动画
```

- [ ] **Step 2: 修改 set_value 方法支持动画**

修改 `set_value` 方法以支持动画：

```cpp
void set_value(float value) {
    float clamped = std::clamp(value, min_value_, max_value_);
    if (std::abs(value_ - clamped) > 0.001f) {
        value_ = clamped;
        
        if (!animation_enabled_) {
            animated_value_ = value_;
        }
        
        if (on_change_) {
            on_change_(value_);
        }
        invalidate();
    }
}
```

- [ ] **Step 3: 修改 update 方法支持动画**

修改 `update` 方法以支持动画：

```cpp
void update(float dt) override {
    if (!animation_enabled_) return;
    
    // 更新动画值
    animated_value_ += (value_ - animated_value_) * animation_speed_ * dt;
    
    // 如果动画未完成，触发重绘
    if (std::abs(animated_value_ - value_) > 0.001f) {
        invalidate();
    }
}
```

- [ ] **Step 4: 修改 render 方法应用动画**

修改 `render` 方法以应用动画效果：

```cpp
void render(ui_renderer* renderer) override {
    if (!visible_ || !renderer) return;
    
    // 同步主题
    sync_theme();
    
    auto* font = font_manager::instance().get_default_font(font_size_);
    
    // 计算进度条区域
    int bar_y = bounds_.y + (bounds_.height - bar_height_) / 2;
    rect bar_rect(bounds_.x, bar_y, bounds_.width, bar_height_);
    
    // 绘制背景
    renderer->draw_rect(bar_rect, bg_color_, color::transparent(), bar_height_ / 2);
    
    // 绘制填充（使用动画值）
    float fill_ratio = (animated_value_ - min_value_) / (max_value_ - min_value_);
    int fill_width = static_cast<int>(bounds_.width * fill_ratio);
    rect fill_rect(bounds_.x, bar_y, fill_width, bar_height_);
    renderer->draw_rect(fill_rect, fill_color_, color::transparent(), bar_height_ / 2);
    
    // 绘制边框
    renderer->draw_rect(bar_rect, color::transparent(), border_color_, bar_height_ / 2);
    
    // 绘制文本（如果启用）
    if (show_text_) {
        std::string text = std::to_string(static_cast<int>(value_)) + "%";
        color text_color = text_color_;
        int text_x = bounds_.x + (bounds_.width - text_width) / 2;
        int text_y = bounds_.y + (bounds_.height - font_size_) / 2;
        
        renderer->draw_text(text, point(text_x, text_y), font, text_color);
    }
}
```

- [ ] **Step 5: 运行测试验证进度条动画**

运行测试验证进度条动画是否正常工作。

### Task F5: Popup 动画增强

**Covers:** 阶段 F - popup 动画

**Files:**
- Modify: `include/UI/Window/control/model/popup.h` (添加动画支持)

- [ ] **Step 1: 添加动画相关成员变量**

在 `popup` 类中添加动画相关成员变量：

```cpp
// 动画相关
float open_progress_ = 0.0f;         // 打开进度
float open_scale_ = 0.9f;            // 打开缩放
bool is_opening_ = false;            // 是否正在打开
bool is_closing_ = false;            // 是否正在关闭
float animation_speed_ = 5.0f;       // 动画速度
```

- [ ] **Step 2: 修改 open 方法支持动画**

修改 `open` 方法以支持动画：

```cpp
void open() {
    if (!is_open_) {
        is_open_ = true;
        is_opening_ = true;
        is_closing_ = false;
        open_progress_ = 0.0f;
        open_scale_ = 0.9f;
        
        if (on_open_) {
            on_open_();
        }
        invalidate();
    }
}
```

- [ ] **Step 3: 修改 close 方法支持动画**

修改 `close` 方法以支持动画：

```cpp
void close() {
    if (is_open_) {
        is_opening_ = false;
        is_closing_ = true;
        
        if (on_close_) {
            on_close_();
        }
        invalidate();
    }
}
```

- [ ] **Step 4: 修改 update 方法支持动画**

修改 `update` 方法以支持动画：

```cpp
void update(float dt) override {
    if (is_opening_) {
        open_progress_ += animation_speed_ * dt;
        if (open_progress_ >= 1.0f) {
            open_progress_ = 1.0f;
            is_opening_ = false;
        }
        open_scale_ = 0.9f + 0.1f * open_progress_;
        invalidate();
    } else if (is_closing_) {
        open_progress_ -= animation_speed_ * dt;
        if (open_progress_ <= 0.0f) {
            open_progress_ = 0.0f;
            is_closing_ = false;
            is_open_ = false;
        }
        open_scale_ = 0.9f + 0.1f * open_progress_;
        invalidate();
    }
}
```

- [ ] **Step 5: 修改 render 方法应用动画**

修改 `render` 方法以应用动画效果：

```cpp
void render(ui_renderer* renderer) override {
    if (!visible_ || !renderer || !is_open_) return;
    
    // 同步主题
    sync_theme();
    
    auto* font = font_manager::instance().get_default_font(font_size_);
    
    // 绘制遮罩层（淡入动画）
    if (open_progress_ > 0.01f) {
        color mask_color = color::from_hex(0x000000);
        mask_color = mask_color.with_alpha(static_cast<int>(128 * open_progress_));
        renderer->draw_rect(bounds_, mask_color, color::transparent(), 0);
    }
    
    // 计算弹窗区域（缩放动画）
    int popup_width = static_cast<int>(popup_width_ * open_scale_);
    int popup_height = static_cast<int>(popup_height_ * open_scale_);
    int popup_x = bounds_.x + (bounds_.width - popup_width) / 2;
    int popup_y = bounds_.y + (bounds_.height - popup_height) / 2;
    
    rect popup_rect(popup_x, popup_y, popup_width, popup_height);
    
    // 绘制弹窗背景
    renderer->draw_rect(popup_rect, bg_color_, border_color_, border_radius_);
    
    // 绘制标题
    if (!title_.empty()) {
        color text_color = text_color_;
        int text_x = popup_x + 12;
        int text_y = popup_y + 12;
        
        renderer->draw_text(title_, point(text_x, text_y), font, text_color);
    }
    
    // 绘制内容
    if (content_control_) {
        content_control_->set_bounds(rect(popup_x + 12, popup_y + 40, popup_width - 24, popup_height - 52));
        content_control_->render(renderer);
    }
    
    // 绘制按钮
    if (show_buttons_) {
        int button_y = popup_y + popup_height - 40;
        int button_x = popup_x + popup_width - 200;
        
        // 确定按钮
        rect ok_rect(button_x, button_y, 80, 28);
        renderer->draw_rect(ok_rect, accent_color_, color::transparent(), 4);
        
        color ok_text = color::from_hex(0xFFFFFF);
        int ok_text_x = button_x + (80 - text_metrics::text_width(font, "确定", font_size_)) / 2;
        int ok_text_y = button_y + (28 - font_size_) / 2;
        renderer->draw_text("确定", point(ok_text_x, ok_text_y), font, ok_text);
        
        // 取消按钮
        rect cancel_rect(button_x + 90, button_y, 80, 28);
        renderer->draw_rect(cancel_rect, bg_color_, border_color_, 4);
        
        color cancel_text = text_color_;
        int cancel_text_x = button_x + 90 + (80 - text_metrics::text_width(font, "取消", font_size_)) / 2;
        int cancel_text_y = button_y + (28 - font_size_) / 2;
        renderer->draw_text("取消", point(cancel_text_x, cancel_text_y), font, cancel_text);
    }
}
```

- [ ] **Step 6: 运行测试验证弹窗动画**

运行测试验证弹窗动画是否正常工作。

### Task F6: Text Editor 动画增强

**Covers:** 阶段 F - text_editor 动画

**Files:**
- Modify: `include/UI/Window/control/model/text_editor.h` (添加动画支持)

- [ ] **Step 1: 添加动画相关成员变量**

在 `text_editor` 类中添加动画相关成员变量：

```cpp
// 动画相关
float scrollbar_opacity_ = 1.0f;     // 滚动条透明度
float scrollbar_timer_ = 0.0f;       // 滚动条计时器
float scrollbar_hide_delay_ = 2.0f;  // 滚动条隐藏延迟
bool scrollbar_visible_ = true;      // 滚动条是否可见
float animation_speed_ = 3.0f;       // 动画速度
```

- [ ] **Step 2: 修改 handle_event 方法支持动画**

修改 `handle_event` 方法以支持动画：

```cpp
bool handle_event(ui_event& e) override {
    if (!enabled_) return false;
    
    // 处理鼠标事件
    if (e.type == ui_event_type::mouse_move) {
        // 重置滚动条隐藏计时器
        scrollbar_timer_ = 0.0f;
        scrollbar_visible_ = true;
        scrollbar_opacity_ = 1.0f;
    } else if (e.type == ui_event_type::mouse_scroll) {
        // 滚动事件
        scrollbar_timer_ = 0.0f;
        scrollbar_visible_ = true;
        scrollbar_opacity_ = 1.0f;
        
        // 更新滚动位置
        scroll_y_ -= e.scroll_delta * scroll_speed_;
        scroll_y_ = std::clamp(scroll_y_, 0, max_scroll_y_);
        invalidate();
    }
    
    return false;
}
```

- [ ] **Step 3: 修改 update 方法支持动画**

修改 `update` 方法以支持动画：

```cpp
void update(float dt) override {
    // 更新滚动条隐藏计时器
    scrollbar_timer_ += dt;
    if (scrollbar_timer_ >= scrollbar_hide_delay_ && scrollbar_visible_) {
        scrollbar_visible_ = false;
    }
    
    // 更新滚动条透明度动画
    float target_opacity = scrollbar_visible_ ? 1.0f : 0.0f;
    scrollbar_opacity_ += (target_opacity - scrollbar_opacity_) * animation_speed_ * dt;
    
    // 如果动画未完成，触发重绘
    if (std::abs(scrollbar_opacity_ - target_opacity) > 0.01f) {
        invalidate();
    }
}
```

- [ ] **Step 4: 修改 render 方法应用动画**

修改 `render` 方法以应用动画效果：

```cpp
void render(ui_renderer* renderer) override {
    if (!visible_ || !renderer) return;
    
    // 同步主题
    sync_theme();
    
    auto* font = font_manager::instance().get_default_font(font_size_);
    
    // 绘制背景
    renderer->draw_rect(bounds_, bg_color_, border_color_, border_radius_);
    
    // 绘制文本内容
    // ... 现有代码 ...
    
    // 绘制滚动条（带透明度动画）
    if (max_scroll_y_ > 0 && scrollbar_opacity_ > 0.01f) {
        // 计算滚动条区域
        int scrollbar_x = bounds_.x + bounds_.width - scrollbar_width_;
        int scrollbar_y = bounds_.y + 4;
        int scrollbar_height = bounds_.height - 8;
        
        rect scrollbar_bg_rect(scrollbar_x, scrollbar_y, scrollbar_width_, scrollbar_height);
        renderer->draw_rect(scrollbar_bg_rect, scrollbar_bg_color_, color::transparent(), scrollbar_width_ / 2);
        
        // 计算滑块位置和大小
        float scroll_ratio = static_cast<float>(scroll_y_) / max_scroll_y_;
        int thumb_height = std::max(20, scrollbar_height * visible_lines_ / total_lines_);
        int thumb_y = scrollbar_y + static_cast<int>((scrollbar_height - thumb_height) * scroll_ratio);
        
        rect thumb_rect(scrollbar_x, thumb_y, scrollbar_width_, thumb_height);
        
        // 应用透明度动画
        color thumb_color = scrollbar_color_;
        thumb_color = thumb_color.with_alpha(static_cast<int>(255 * scrollbar_opacity_));
        
        renderer->draw_rect(thumb_rect, thumb_color, color::transparent(), scrollbar_width_ / 2);
    }
}
```

- [ ] **Step 5: 运行测试验证文本编辑器动画**

运行测试验证文本编辑器动画是否正常工作。

---

## 阶段依赖关系

```
阶段 E ──→ 阶段 F
  │         │
  └──→ E1 ──→ E2 ──→ E3
  └──→ F1 ──→ F2 ──→ F3 ──→ F4 ──→ F5 ──→ F6
```

阶段 E 和阶段 F 可以并行开发，因为它们都依赖于阶段 C（动画引擎），而阶段 C 已经完成。

---

## 验证计划

1. **单元测试**: 为每个任务编写单元测试
2. **集成测试**: 测试所有控件的动画效果
3. **性能测试**: 确保动画不影响性能
4. **视觉测试**: 验证动画效果符合设计要求

---

## 提交计划

每个任务完成后进行提交，提交信息格式：
```
feat(Window UI): [阶段] [任务] - [简要描述]

- 详细描述改动
- 相关测试结果
```

示例：
```
feat(Window UI): E1 - 优化代码块渲染

- 将 render_code_block 从临时对象改为静态方法调用
- 保持相同功能，提高代码复用性
- 所有现有测试通过
```