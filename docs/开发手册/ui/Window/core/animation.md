# animation 模块手册

> 模块文件：include/UI/Window/core/animation.h
> 职责：提供缓动函数、四类补间对象与补间管理器
> 交叉链接：[ui_types.md §3](ui_types.md)、[../control/model/animation_mixin.md §5](../control/mixin/animation_mixin.md)、[../../scene.md §5](../scene.md)

animation.h 是阶段 C 的补间动画引擎。apply_easing 提供六种缓动曲线，tween 支持 float、color、point、rect 四种值的插值，animation_manager 驱动一组活跃补间并自动清理完成项。驱动方是 scene 或控件的 update(delta_time)。

> ⚠️ 使用前须知：循环次数的注释与实现相反，loop_count_ 小于 0 才是无限循环、等于 0 不循环；add_tween 返回的指针指向 vector 元素，容器扩容后失效；animate 系列捕获目标变量引用，目标必须比管理器活得久；delay 超时不把余量滚入动画时间。

## 目录

- [1 模块定位](#1-模块定位)
- [2 引入方式与依赖](#2-引入方式与依赖)
- [3 类型定义](#3-类型定义)
- [4 API 参考](#4-api-参考)
- [5 行为详解](#5-行为详解)
- [6 旧版兼容接口](#6-旧版兼容接口)
- [7 完整示例](#7-完整示例)
- [8 常见问题](#8-常见问题)

## 1 模块定位

控件的透明度、位置、颜色过渡如果手写插值，代码会散落且时序难控。animation.h 把补间拆成三层：缓动曲线（纯函数）、补间对象（持有起止值与时间轴）、管理器（批量驱动）。animation_mixin（见 [../control/model/animation_mixin.md](../control/mixin/animation_mixin.md)）就是控件侧的接入层。

## 2 引入方式与依赖

```cpp
#include "UI/Window/core/animation.h"
```

依赖 ui_types.h 与 functional、vector、algorithm、cmath、cstdint。命名空间 ui::animation。

## 3 类型定义

| 类型 | 说明 |
|------|------|
| `enum class easing` | linear、ease_in、ease_out、ease_in_out、bounce、back。 |
| `enum class tween_type` | float_value、color_value、point_value、rect_value。 |
| `tween_callback` | std::function<void()>，完成回调。 |
| `tween_update_callback` | std::function<void(float)>，每帧以缓动后进度回调。 |
| `class tween` | 补间对象，见 4.2。 |
| `class animation_manager` | 补间集合与驱动，见 4.3。 |

## 4 API 参考

### 4.1 缓动

`inline float apply_easing(easing type, float t)`：先把 t 钳到 [0,1]，按曲线返回插值因子。linear 原样；ease_in 为 t²；ease_out 为 t(2-t)；ease_in_out 分段二次；bounce 为四段 7.5625 系数的标准弹跳；back 为 c3t³ - c1t²（c1=1.70158）。

### 4.2 tween

静态工厂：`create_float(float from, to, duration, easing = linear, on_complete = nullptr)`，以及 create_color、create_point、create_rect 同构。

链式配置（返回 tween&）：set_delay(float)、set_loop(int count)、set_ping_pong(bool)、set_update_callback(tween_update_callback)。

| 函数 | 说明 |
|------|------|
| `bool update(float delta_time)` | 推进时间轴，返回 true 表示完成可移除。 |
| `pause()` / `resume()` / `is_paused()` | 暂停控制。 |
| `is_finished()` / `get_progress()` | 状态与进度（钳到 [0,1]）。 |
| `get_float()` / `get_color()` / `get_point()` / `get_rect()` / `get_type()` | 取当前插值。 |
| `reset()` | 清零时间、复位状态，当前值回到起点。 |
| `finish()` | 直接置完成并把当前值设为终点，触发完成回调。 |

### 4.3 animation_manager

| 函数 | 说明 |
|------|------|
| `tween* add_tween(tween tw)` | 存入容器尾部并返回其指针。 |
| `tween* animate(float& target, float to, float duration, easing = linear, on_complete = nullptr)` | 补间过程中写回 target，完成时置为 to。 |
| `tween* animate(color& target, color to, ...)` | 同上，颜色版。 |
| `void update(float delta_time)` | 驱动全部补间，完成的就地 erase。 |
| `remove_tween(tween*)` / `clear()` | 移除单个（按指针比对）或全部。 |
| `has_active_tweens()` / `get_tween_count()` | 状态查询。 |
| `pause_all()` / `resume_all()` | 批量暂停恢复。 |
| `get_tweens()` | const 与非 const 两版引用返回。 |

## 5 行为详解

update 的时间轴：先处理 delay（delay 大于 0 时减掉本次 delta 直接返回，扣穿的余量不滚入 elapsed）；elapsed 累加后 t = elapsed / duration（duration 为 0 时 t 直接为 1）；t 到 1 时按循环设置处理。

循环语义以代码为准：loop_count_ 小于 0 走无限循环分支（elapsed 减 duration 续跑）；大于 0 走有限循环分支（同样续跑并把计数减一）；等于 0 什么都不做，直接进入完成检测。set_loop 的行尾注释写的是 "0=无限循环"，成员声明处的注释写的是 "0=无限循环, >0=循环次数, <0=不循环"，两处都与实现相反，使用时请以实现为准：传 -1 得无限循环，传 0 不循环，传正数是额外循环次数。

ping_pong 的实现是每轮把四组 from 与 to 成对互换（不论当前补间类型）。这让 get_float 等读数在两段间往返。animate 系列的完成与更新回调捕获的是最初的 from 与 to 值，与互换后的内部状态无关，配合 ping_pong 使用时 target 的写回值与 get_float 读数会分叉，不建议组合。

完成回调在 finished_ 置位的那一帧触发，update 对已完成对象直接短路，回调不会重复。finish() 不检查 finished_，连续调用会重复触发完成回调。reset() 复位 elapsed、finished_、paused_ 并把当前值设回起点，但不动 delay_ 与 loop_count_。

update_current_value 的插值：float 直接线性；color、point、rect 按通道线性后 static_cast 截断成整数，小数部分直接丢弃。

animation_manager 的 animate 只有 float 与 color 两版便捷函数，point 与 rect 需手工 create 后 add_tween。便捷函数捕获目标变量的引用与到值，on_update 每帧写 target = 插值，on_complete 再写一次 target = to 兜底。update 用迭代器边遍历边 erase，完成即移除。

指针有效期是使用本管理器的关键约束：tweens_ 是 std::vector，add_tween 会让既有元素地址随扩容失效，remove_tween 或外部持有的 tween* 在扩容后不再可靠。需要稳定句柄时自行改用 deque 或索引。

## 6 旧版兼容接口

无。

## 7 完整示例

以下示例让按钮透明度做一次淡入，并给卡片位置做弹跳。示例未编译运行。

```cpp
#include "UI/Window/core/animation.h"

using namespace ui;
using namespace ui::animation;

struct card {
    float opacity = 0.0f;
    point pos{0, 0};
};

void setup(animation_manager& am, card& c) {
    am.animate(c.opacity, 1.0f, 0.3f, easing::ease_out,
        []() { /* 淡入完成 */ });

    tween move = tween::create_point({0, 0}, {120, 40}, 0.5f, easing::bounce);
    move.set_delay(0.2f)
        .set_update_callback([&c](float t) {
            c.pos = point(static_cast<int>(120 * t), static_cast<int>(40 * t));
        });
    am.add_tween(std::move(move));
}

void frame(animation_manager& am, float dt) {
    am.update(dt);   // scene 或控件的 update 里调用
}
```

## 8 常见问题

**set_loop(0) 为什么动画只跑一次？** 注释写反了。实现里 0 是不循环，-1 才是无限循环，正数是额外循环次数。

**add_tween 返回的指针过一阵子就悬空？** tweens_ 是 vector，追加补间会扩容并搬移元素。要么预先 reserve，要么只在同一次 update 周期内使用指针，长期控制改用 remove_tween 之外的句柄方案。

**animate 的目标变量要注意什么？** 它以引用捕获 target。目标先于管理器销毁会留下悬空引用，每帧 update 时写坏内存。

**ping_pong 加 animate 组合后数值对不上？** ping_pong 互换的是 tween 内部的 from/to，而 animate 的回调仍按最初捕获的 from/to 写 target。两套数值会分叉，避免这种组合。
