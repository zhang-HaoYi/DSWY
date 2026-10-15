# animation_mixin 开发手册

> 模块文件：`include/UI/Terminal/control/mixin/animation_mixin.h`（声明 + 全部实现内联在该头文件中，无对应 `.cpp`）
> 职责：控件动画 Mixin，持有 `tween` 容器并在 `update(delta_ms)` 中统一推进，结束的补间自动移除。
> 交叉链接：[../../README.md](../../README.md)、[mixin_entry.md](./mixin_entry.md)、[../../animation.md](../../animation.md)

目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [旧版兼容接口](#6-旧版兼容接口)
7. [完整示例](#7-完整示例)
8. [常见问题](#8-常见问题)

## 1. 模块定位

| 模块 | 职责 | 与本模块的关系 |
|---|---|---|
| [../../animation.md](../../animation.md) | 缓动与补间原语 | 容器元素类型就是 `tween` |
| 控件（[../widget.md](../widget.md)、[../spinner.md](../spinner.md)） | 动画消费 | 控件在自己的 `update` 里调用本类并读 `tween::value()` |

设计要点：

1. 帧驱动：控件把每帧的毫秒数传进来，本类只推进时间不渲染。
2. 补间按值存放，注册后由容器独占。
3. `update` 可被控件覆写以扩展自有补间。

## 2. 引入方式与依赖

```cpp
#include "UI/Terminal/control/mixin/animation_mixin.h"
```

头文件内部相对引入：

```text
animation_mixin.h
└── ../../animation.h → include/UI/Terminal/animation.h（tween）
```

标准库依赖：`<vector>`。链接目标：无独立编译单元。

## 3. 类型定义

### 3.1 template<typename Derived> class animation_mixin（受保护成员）

| 成员 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `tweens_` | `std::vector<tween>` | 空 | 活动补间容器 |
| `derived()` | `Derived*` / `const Derived*` | — | CRTP 取派生类指针 |

## 4. API 参考

```cpp
virtual void update(int delta_ms);
void add_tween(tween tw);
bool has_active_tweens() const;
size_t tween_count() const;
```

| 参数 | 说明 |
|---|---|
| `delta_ms` | 本帧时长（毫秒），逐个传给 `tween::update` |
| `tw` | 按值传入的补间，移入容器 |

| 返回值 | 含义 |
|---|---|
| `has_active_tweens` | 容器非空（与实现一致） |
| `tween_count` | 容器内补间个数 |

处理流程（`update`，与实现一致）：

1. 顺序遍历 `tweens_`，对每个补间调 `it->update(delta_ms)`。
2. 返回 `false`（已结束或未运行）就 `erase` 并保留迭代器，否则推进到下一个。
3. 遍历结束，无返回值。

## 5. 行为详解

| 场景 | 行为 | 依据 |
|---|---|---|
| `add_tween` 一个未 `start` 的补间 | 下一帧 `update` 就被移除 | `tween::update` 对 `running == false` 返回 `false` |
| 补间恰好在本帧结束 | 本帧就被移除 | `update` 返回 `false` 即 erase |
| `has_active_tweens` | 只反映容器是否为空，不看 `running` | 与实现一致 |
| `update` 传负 `delta_ms` | 补间时间回退，见 [../../animation.md §5](../../animation.md) | 直接转发 |

> ⚠️ `tween_count()` 统计的是容器内元素数。补间一旦结束就会被移除，想在结束后保留数值，先在覆写的 `update` 里读 `value()` 存到控件成员，再交给容器清除。

## 6. 旧版兼容接口

无。

## 7. 完整示例

```cpp
#include "UI/Terminal/control/mixin/animation_mixin.h"
#include <iostream>

using namespace ui::terminal;

struct my_widget : mixin::animation_mixin<my_widget> {
    float shown = 0.0f;
    void update(int dt) override {
        mixin::animation_mixin<my_widget>::update(dt);
        // 结束的补间被清除，值由控件自己保留
        if (!has_active_tweens() && shown == 0.0f) shown = 1.0f;
    }
};

int main() {
    my_widget w;
    tween tw;
    tw.start(0.0f, 1.0f, 100.0f);
    w.add_tween(std::move(tw));

    std::cout << w.tween_count() << "\n";   // 1
    w.update(50);
    std::cout << w.tween_count() << "\n";   // 1，仍在运行
    w.update(60);
    std::cout << w.tween_count() << "\n";   // 0，结束被移除
    std::cout << w.shown << "\n";           // 1
    return 0;
}
```

预期输出：

```text
1
1
0
1
```

## 8. 常见问题

**容器里能放多个补间吗？** 能。`tweens_` 是 `std::vector<tween>`，多个动画并行推进，各自独立结束。

**覆写 `update` 忘记调基类会怎样？** 补间不再推进也不会被清除，动画停在当前值。正确写法是先调 `mixin::animation_mixin<Derived>::update(delta_ms)`，再做控件自己的逻辑。
