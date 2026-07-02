# Window UI 模块：动画引擎 API 文档

本文档记录 Window UI 动画引擎的 API，包括 `easing` 缓动函数、`tween` 补间对象、`animation_manager` 动画管理器。

## 1. 概述

动画引擎位于 `core/animation.h`，提供声明式补间动画系统。设计原则：

- **按需创建**：`control_base` 可选持有 `animation_manager`，无动画控件不增加开销
- **由 update() 驱动**：`scene::update(dt)` → `model::update(dt)` → `control_base::update(dt)` → `animation_manager::update(dt)`
- **header-only**：~300 行，零编译依赖

## 2. easing（缓动函数）

**文件**：`core/animation.h`

```cpp
namespace ui::animation {

enum class easing {
    linear,       // 线性
    ease_in,      // 加速（二次）
    ease_out,     // 减速（二次）
    ease_in_out,  // 先加速后减速
    bounce,       // 弹跳
    back          // 回弹（过冲后回退）
};

/// 计算缓动值：输入 t∈[0,1]，输出插值因子
float apply_easing(easing type, float t);

} // namespace ui::animation
```

### 缓动曲线效果

| 缓动类型 | 起始速度 | 结束速度 | 特点 |
|----------|----------|----------|------|
| linear | 恒定 | 恒定 | 匀速 |
| ease_in | 慢 | 快 | 渐入 |
| ease_out | 快 | 慢 | 渐出 |
| ease_in_out | 慢→快→慢 | 慢→快→慢 | S 曲线 |
| bounce | — | — | 末端弹跳 |
| back | — | — | 过冲后回退 |

## 3. tween（补间对象）

```cpp
class tween {
public:
    tween() = default;
    ~tween() = default;

    // ===== 工厂方法 =====
    static tween create_float(float from, float to, float duration,
                              easing ease = easing::linear,
                              tween_callback on_complete = nullptr);

    static tween create_color(color from, color to, float duration,
                              easing ease = easing::linear,
                              tween_callback on_complete = nullptr);

    static tween create_point(point from, point to, float duration,
                              easing ease = easing::linear,
                              tween_callback on_complete = nullptr);

    static tween create_rect(rect from, rect to, float duration,
                             easing ease = easing::linear,
                             tween_callback on_complete = nullptr);

    // ===== 链式配置 =====
    tween& set_delay(float delay);          // 延迟启动（秒）
    tween& set_loop(int count);             // 0=不循环, >0=循环N次, <0=无限循环
    tween& set_ping_pong(bool pp);          // 循环时交换 from/to
    tween& set_update_callback(tween_update_callback cb);  // 每帧回调

    // ===== 更新 =====
    bool update(float delta_time);          // 返回 true 表示已完成

    // ===== 状态控制 =====
    void pause();
    void resume();
    void finish();                          // 立即完成
    void reset();                           // 重置到初始状态

    // ===== 状态查询 =====
    bool is_finished() const;
    bool is_paused() const;
    float get_progress() const;             // 0.0 ~ 1.0

    // ===== 值获取 =====
    float get_float() const;
    color get_color() const;
    point get_point() const;
    rect get_rect() const;
    tween_type get_type() const;
};
```

### 使用示例

```cpp
// 基本补间
auto tw = animation::tween::create_float(0.0f, 100.0f, 2.0f, animation::easing::ease_out);
float value = 0.0f;
tw.set_update_callback([&value](float t) {
    value = 0.0f + 100.0f * t;
});

// 循环 + ping-pong
auto loop_tw = animation::tween::create_float(0.0f, 200.0f, 1.0f, animation::easing::bounce)
    .set_loop(-1)           // 无限循环
    .set_ping_pong(true);   // 往返

// 延迟启动
auto delayed = animation::tween::create_float(0.0f, 100.0f, 1.0f)
    .set_delay(0.5f);       // 0.5秒后开始

// 颜色渐变
auto color_tw = animation::tween::create_color(
    color::red(), color::green(), 3.0f, animation::easing::ease_in_out);
```

## 4. animation_manager（动画管理器）

```cpp
class animation_manager {
public:
    animation_manager() = default;
    ~animation_manager() = default;

    // ===== 添加补间 =====
    tween* add_tween(tween tw);

    // 便捷方法：自动绑定目标变量
    tween* animate(float& target, float to, float duration,
                   easing ease = easing::linear,
                   tween_callback on_complete = nullptr);

    tween* animate(color& target, color to, float duration,
                   easing ease = easing::linear,
                   tween_callback on_complete = nullptr);

    // ===== 更新 =====
    void update(float delta_time);          // 更新所有补间，自动移除已完成项

    // ===== 移除 =====
    void remove_tween(tween* tw);
    void clear();

    // ===== 状态查询 =====
    bool has_active_tweens() const;
    size_t get_tween_count() const;

    // ===== 批量控制 =====
    void pause_all();
    void resume_all();

    // ===== 访问 =====
    const std::vector<tween>& get_tweens() const;
    std::vector<tween>& get_tweens();
};
```

### 使用示例

```cpp
// 在控件中使用
class my_button : public control::control_base {
    float bg_r_ = 0.2f;
    color bg_color_ = color::from_hex(0x333333);

    void on_mouse_enter() override {
        // 使用便捷方法，自动绑定目标变量
        animations().animate(bg_color_, color::from_hex(0x555555), 0.15f,
            animation::easing::ease_out);
    }

    void on_mouse_leave() override {
        animations().animate(bg_color_, color::from_hex(0x333333), 0.15f,
            animation::easing::ease_out);
    }

    void render(ui_renderer* r) override {
        r->draw_rounded_rect(bounds_, 4, bg_color_);
    }
};
```

## 5. control_base 集成

```cpp
class control_base {
public:
    // ===== 动画管理（可选，按需创建） =====
    animation::animation_manager& animations();   // 首次调用自动创建
    bool has_animations() const;                   // 不创建，仅查询
    const animation::animation_manager* get_animations() const;  // 不创建

    // ===== update() 自动驱动动画 =====
    virtual void update(float delta_time) {
        if (anim_manager_) {
            anim_manager_->update(delta_time);
        }
    }

protected:
    std::unique_ptr<animation::animation_manager> anim_manager_;  // 按需创建
};
```

### 设计要点

- **按需创建**：`anim_manager_` 为 `unique_ptr`，首次调用 `animations()` 时才分配
- **零开销**：不使用动画的控件不持有 `animation_manager`，无内存/性能开销
- **自动驱动**：`update()` 方法自动调用 `anim_manager_->update(dt)`
- **场景集成**：`scene::update(dt)` 遍历所有控件调用 `update(dt)`，动画自动运行

## 6. 文件清单

| 文件 | 说明 |
|------|------|
| `core/animation.h` | 动画引擎核心（easing + tween + animation_manager） |
| `control/base.h` | 控件基类（集成 animation_manager） |

## 7. 注意事项

- 动画回调在 `update()` 中执行，不要在回调中执行耗时操作
- `tween` 对象被 `animation_manager` 持有后，不要直接修改其内部状态
- `add_tween()` 返回的指针在 `animation_manager` 有效期间有效，但 `remove_tween()` 或 `clear()` 后失效
- 循环动画的 `set_loop(0)` 表示不循环，`set_loop(-1)` 表示无限循环
- `ping_pong` 模式在每次循环结束时交换 from/to 值
