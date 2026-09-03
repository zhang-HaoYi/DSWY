#pragma once

/**
 * @file widget_factory.h
 * @brief 统一控件树 -> 目标 UI 的路由入口
 *
 * 将 ui::widget 的"控件文本"翻译为 窗口 UI 或 终端 UI 两套不同构型：
 *   - 文本根标签 <window>   -> 窗口 UI（默认）
 *   - 文本根标签 <terminal> -> 终端 UI（默认）
 *   - 根节点 target="window"/"terminal" 属性可强制指定目标
 *   - 调用方显式传入 ui_target 覆盖（例如把编写为 window 的布局解析为终端 UI）
 *
 * 由于 窗口 与 终端 的控件类型不同，各后端各自实现 build_*：
 *   - 窗口：  经 ui::declarative::semantic 语义声明解析（见 UI/declarative/html_semantic.h）；
 *             旧坐标快照 HTML（ui_html_loader/serializer 等）已移除
 *   - 终端：  ui::terminal::html::load_terminal（见 UI/Terminal/html/terminal_html.h）
 * 本文件仅提供统一的目标解析辅助，供两类调用方共享。
 */

#include "widget_tree.h"
#include <optional>

namespace ui::widget {

/// @brief 解析最终目标 UI 类型
/// @param tree            统一控件树
/// @param override_target 调用方显式指定的目标（auto_ 表示不覆盖）
/// @return 决定后的目标类型；无法推断时返回 auto_
inline ui_target resolve_target(const widget_tree& tree, ui_target override_target = ui_target::auto_) {
    if (override_target != ui_target::auto_) return override_target;
    return tree.infer_target();
}

/// @brief 判断文本是否明确声明了目标（便于调用方在未知时提示）
inline bool has_explicit_target(const widget_tree& tree) {
    auto r = tree.root();
    if (!r) return false;
    return r->has_attr("target");
}

} // namespace ui::widget
