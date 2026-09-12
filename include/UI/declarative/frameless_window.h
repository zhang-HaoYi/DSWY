#pragma once

// ============================================================================
// 无边框（无标题栏）窗口 · 声明式外壳 —— WindowUI 声明式重构 S4.5 阶段
// ----------------------------------------------------------------------------
// 目标：把「无边框窗口 + 自绘标题栏 + 交互接线」收拢为一次高内聚声明，
// 消除原先调用方手动拼 ui_config 多个字段、联动无约束的痛点。
//
// 设计约定：
//   * 命名空间 ui::declarative，面向声明式层，与既有 window_manager / theme 正交。
//   * 提供两个「可单测的纯映射函数」——
//       - make_ui_config(spec)      : frameless_spec → ui::ui_config
//       - make_window_theme(spec,..): frameless_spec → ui::window_theme（标题栏外观）
//     把「难调用」收敛为「声明即用」，纯逻辑不含窗口副作用。
//   * 非纯工厂 create_frameless_window(spec) → ui::window_id：
//       走 window_manager::create_window（设 SDL 无边框 + 相关字段），并临时把
//       spec 推导出的 window_theme 设为活动窗口壳主题，使场景 init_titlebar 按本
//       spec 建出自绘标题栏。标题栏按钮/拖拽/缩放等交互交由既有 window_titlebar +
//       window_context 处理，本接口不重复实现已存在交互。
//   * 保留向后兼容：不破坏 window_manager::create_window 的既有用法。
// ============================================================================

#include <string>

#include "../Window/core/ui_types.h"          // ui::ui_config
#include "../Window/window_theme.h"           // ui::window_theme / ui::window_titlebar_theme
#include "../Window/window_id.h"              // ui::window_id

namespace ui {
namespace declarative {

    // ========================================================================
    // 自绘标题栏描述
    // ========================================================================
    struct frameless_titlebar_spec {
        bool enabled = true;              // 是否启用自绘标题栏
        int height = 32;                  // 标题栏高度（默认 32，与 window_titlebar_theme 一致）
        bool draggable = true;            // 是否可拖拽移动窗口
        bool double_click_maximize = true;// 双击是否最大化/还原

        // 外观色（可覆盖；默认对齐 window_titlebar_theme 的初始值）
        ui::color background = ui::color::from_hex(0x3366CC);
        ui::color text_color  = ui::color::from_hex(0xFFFFFF);
    };

    // ========================================================================
    // 无边框窗口描述 —— 一次声明完成「无边框 + 标题栏 + 阴影/透明度 + 尺寸位置」
    // ========================================================================
    struct frameless_spec {
        // === 基础 ===
        std::string title = "Frameless Window";
        int width = 800;
        int height = 600;
        // 位置：-1 表示由窗口系统居中
        int x = -1;
        int y = -1;

        // === 窗口壳 ===
        bool resizable = true;            // 是否可缩放
        bool shadow_enabled = true;       // 是否启用窗口阴影
        int shadow_radius = 8;            // 阴影半径（映射到 window_theme.shadow_radius）
        float opacity = 1.0f;             // 窗口透明度（映射到 ui_config.opacity / window_theme.opacity）
        bool fullscreen = false;          // 是否全屏

        // === 自绘标题栏 ===
        frameless_titlebar_spec titlebar;

        // === 渲染后端 ===
        // 直映到 ui_config.render_backend；缺省 sdl2 保持历史行为。
        ui::ui_backend_type render_backend = ui::ui_backend_type::sdl2;

        // === 首窗焦点语义 ===
        // 注意：is_main 仅是调用方自用的语义标记，本接口（make_ui_config /
        // make_window_theme / create_frameless_window）【不消费】它，也不参与任何
        // 窗口行为（不驱动 window_manager::set_focus）。首窗自动设焦点由
        // window_manager 内部保证；创建者无需依赖此处。默认单开的无边框窗口即主窗口。
        bool is_main = true;
    };

    // ========================================================================
    // 纯映射 ①：frameless_spec → ui_config
    //   - borderless 恒为 true（无边框窗口核心语义）；
    //   - custom_titlebar 跟随 spec.titlebar.enabled；
    //   - opacity 夹取到 [0,1]（越界值按边界截断，与 rhi setter 行为一致）；
    //     宽/高 ≤0 视为非法，兜底为默认 800×600；
    //   - fullscreen / resizable / title / position 直映。
    // ========================================================================
    ui::ui_config make_ui_config(const frameless_spec& spec);

    // ========================================================================
    // 纯映射 ②：frameless_spec → window_theme（窗口壳主题）
    //   - 基准为传入的 base（通常是当前活动窗口壳主题），仅覆盖 spec 暴露的字段，
    //     保留 base 其余外观；borderless 恒为 true。
    //   - 标题栏：enabled / height / draggable / double_click_maximize / 背景 / 文字色。
    //   - 壳：shadow_enabled / shadow_radius；opacity 夹取到 [0,1]。
    // ========================================================================
    ui::window_theme make_window_theme(const frameless_spec& spec,
                                       const ui::window_theme& base);

    // ========================================================================
    // 非纯工厂：声明式创建无边框窗口
    //   - 内部 = make_ui_config(spec) + RAII 临时设置活动窗口壳主题(make_window_theme)
    //           + window_manager::create_window（作用域结束/异常均无条件还原主题）。
    //   - 返回窗口 ID；失败时返回 window_id::invalid()。
    //
    // 联动约束（S2）：若关闭自绘标题栏（titlebar.enabled=false），调试/使用方需自行
    // 保证 resizable 与 titlebar.draggable 满足可移动/可缩放途径——无边框窗口没有原生
    // 系统标题栏，若既自绘标题栏又 drag/resizable 全关，窗口将无可移动 / 关闭途径
    // （edge 无系统按钮）。本接口将调用方声明的值原样传递，不代做兜底。
    // ========================================================================
    ui::window_id create_frameless_window(const frameless_spec& spec);

} // namespace declarative
} // namespace ui