# mock_renderer 模块手册

> 模块文件：include/UI/Window/core/mock_renderer.h
> 职责：提供无窗口测试所需的 mock 字体、mock 纹理与录制式渲染器
> 交叉链接：[ui_renderer.md §4](ui_renderer.md)、[ui_event.md §4](ui_event.md)、[text_metrics.md §2](text_metrics.md)

mock_renderer.h 是 P3-3 阶段的测试支撑件。mock_renderer 实现 ui_renderer 的全部纯虚方法，绘制调用不真正渲染，而是把命令录进列表供断言；mock_font 与 mock_texture 提供固定度量，让控件逻辑可以在没有 SDL 窗口的环境里跑通。

> ⚠️ 使用前须知：verbose 公开字段没有任何代码读取，设为 true 不会打印；push_scissor 只加深度计数不压栈，get_current_scissor 永远返回零值 rect；draw_texture、draw_shadow、draw_gradient_rect 等命令被简化录制，纹理句柄、阴影层级、渐变色信息会丢失。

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

控件的 render 逻辑要测，但不想起窗口。mock_renderer 把每个绘制调用转成 recorded_command 存进 vector，测试可以断言调用次数、命令类型、矩形、文本和颜色。头注释列出的用途包括控件逻辑测试、属性验证、事件模拟与快照回归。配套的 mock_font 返回固定度量，保证 measure_text 在不同机器上结果一致。

## 2 引入方式与依赖

```cpp
#include "UI/Window/core/mock_renderer.h"
```

依赖 ../core/ui_renderer.h（即 [ui_renderer.md](ui_renderer.md)）与 vector、string。没有平台依赖。

## 3 类型定义

| 类型 | 说明 |
|------|------|
| `mock_font` | ui_font 实现。字形宽高等于字号，advance_x 等于字号；measure_text 按 text.size() * 字号 * 3 / 5 估算；行高 = 字号 + 4，ascent = 字号 - 2，descent = 2；字体路径固定 "mock://font.ttf"。 |
| `mock_texture` | ui_texture 实现。记录构造时的宽高，update_data 只更新宽高并返回 true，格式恒为 rgba8，原生句柄为 nullptr。 |
| `mock_renderer` | ui_renderer 实现，录制绘制命令。 |
| `mock_renderer::recorded_command` | 字段 type、bounds、text、fill、border、border_width、radius。 |

## 4 API 参考

### 4.1 录制控制

| 函数 | 说明 |
|------|------|
| `const std::vector<recorded_command>& get_commands()` | 取录制列表。 |
| `void clear_commands()` | 清空录制。 |
| `size_t draw_call_count() const` | 录制条数。 |
| `bool verbose` | 公开字段，当前无任何读取方。 |

### 4.2 ui_renderer 接口行为

| 函数 | 录制结果 |
|------|----------|
| `draw_rect` | type=rect，记录 fill、border、border_width。 |
| `draw_text` | type=text，bounds 为 {p.x, p.y, 0, 0}，记录文本与颜色。 |
| `draw_texture` / `draw_image` | type=rect，只记录 dest，纹理、src、tint、缩放模式、角度全部丢弃。 |
| `draw_line` | type=line，bounds 为两点差值（反向线段会得到负宽高），fill 与 border 都记为线色。 |
| `draw_circle` | type=circle，bounds 为外接方框。 |
| `draw_path` | type=path，仅记录首点，bounds 尺寸 0。 |
| `draw_rounded_rect` | type=rounded_rect，额外记 radius。 |
| `draw_shadow` | type=rect，层级、颜色、偏移全部丢弃。 |
| `draw_gradient_rect` | type=gradient_rect，只记录左上角颜色到 fill。 |
| `set_blend_mode` / `begin_batch` / `end_batch` / `flush` | 空操作。 |
| `get_draw_call_count` | 等于 get_commands().size()。 |
| `get_vertex_count` | 录制条数乘 4。 |
| `reset_stats` | 清空录制列表（同时清掉统计与命令记录）。 |
| `push_scissor` / `pop_scissor` | 只增减 m_scissor_depth；pop 有下限保护。 |
| `get_current_scissor` | m_scissor_stack 恒为空，总是返回零值 rect。 |

`get_scissor_depth()` 是 mock 自有的辅助，返回当前裁剪嵌套深度，可用于断言 push/pop 配平。

## 5 行为详解

录制命令是值语义的副本，与原始绘制参数脱钩。text 命令把点记成零尺寸 bounds，line 把线段记成矩形差值，这两类断言时要按各自的约定取字段。draw_image 与 draw_texture 都退化成 rect，测试无法区分二者，也无法断言纹理指针。

reset_stats 的语义在本实现里等于 clear_commands，统计与录制共用一份列表。get_vertex_count 的乘 4 是固定估算（每命令按四顶点计），不代表真实几何。

scissor 是本 mock 的已知短板：push_scissor 不往 m_scissor_stack 压 rect，get_current_scissor 因此恒为零值。深度计数可靠，内容不可靠。控件里凡是 get_current_scissor 参与的分支，在 mock 下会走零矩形路径。

mock_font 的 measure_text 按字节数算宽，中文会估成三倍宽，与 [text_metrics.md §5](text_metrics.md) 的降级路径口径一致。固定度量（descent=2、ascent=字号-2）让 line_height 恒为字号加 4，适合快照断言，不代表真实字体。

## 6 旧版兼容接口

无。

## 7 完整示例

以下示例断言按钮的绘制命令。示例未编译运行。

```cpp
#include "UI/Window/core/mock_renderer.h"
#include "UI/Window/control/base.h"

using namespace ui;

void test_button_render() {
    mock_renderer renderer;
    // button btn;  // 假定控件已构造
    // btn.set_bounds(rect(10, 10, 100, 30));
    // btn.set_text("Click Me");
    // btn.render(&renderer);

    // 断言录制内容
    // assert(renderer.draw_call_count() == 2);
    // auto& cmds = renderer.get_commands();
    // assert(cmds[0].type == primitive_type::rounded_rect);
    // assert(cmds[1].text == "Click Me");

    renderer.push_scissor(rect(0, 0, 50, 50));
    assert(renderer.get_scissor_depth() == 1);
    renderer.pop_scissor();
    renderer.reset_stats();
}
```

## 8 常见问题

**verbose 打开后为什么没有输出？** 该字段只是预留开关，没有任何代码读取它。需要日志请自己包装 get_commands 遍历打印。

**get_current_scissor 拿到的总是空矩形？** push_scissor 只维护深度计数，不压栈。这是 mock 的已知限制，断言裁剪矩形请改在真实后端做。

**断言里能区分 draw_image 和 draw_texture 吗？** 不能。两者都录制成 type=rect 的普通矩形命令。

**reset_stats 之后命令也没了？** 是的，录制列表与统计共用存储，reset_stats 等价于 clear_commands。只想清统计时请先拷贝 get_commands 的结果。
