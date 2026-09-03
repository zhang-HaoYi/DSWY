// ============================================================================
// JS 声明式绑定 —— WindowUI 声明式重构 S4 阶段（HTML 语义声明 + JS 声明式绑定）
// ----------------------------------------------------------------------------
// 让声明式 ui_node 能把「事件属性（如 onclick）」或「值属性（如 text / bg /
// x / color 等）」声明为一段 JS 表达式，执行环境为内嵌的 parser::html::js_context
// （非浏览器 webui）。模块不重建内嵌引擎；旧 js_animation_bridge（坐标快照动画桥）已移除。
//
// 绑定标记（写在 ui_node.attrs 中，经 HTML 语义层 / DSL 落地）：
//   * 事件绑定：  onclick="js:handleClick()"           → 接线控件点击事件
//   * 值属性绑定：text="js:getTitle()" / bg="js:getColor()" / x="js:getLeft()" …
//     → 接线时立即 evaluate 求值并写回控件（样式/文本/坐标）。
//
// 与内嵌引擎的交互方式（保持『全局参数/变量桥』套路，不重构引擎；
// 旧 js_animation_bridge 已移除）：
//   * 事件绑定：直接 evaluate_script(表达式)（表达式为 JS 函数调用串）；
//   * 值属性绑定：evaluate_script("__declarative_binding_value = (表达式);")
//     后再 get_global_string("__declarative_binding_value") 取回字符串结果。
//
// 生命周期约定：
//   * bind（引用版）：事件回调以引用捕获 js_context，故 js_context 的存活期
//     必须不短于所接线控件（通常由调用方在应用/窗口层持有）。
//   * bind_shared（共享版）：按 std::shared_ptr 持有 js_context，接线后由
//     回调自身所有权保活，无悬垂风险（用于 js_context 归属不明/生命周期短于
//     控件的异步、委托场景，机制兜底）。
// 匹配约定：JS 绑定按最终（编译后）控件名匹配，声明中的 node_id（与 DOM 的
// id/name 等价）应与其编译后的控件名称保持一致，否则 find_control 找不到并跳过。
// ============================================================================

#pragma once

#include <memory>
#include <string>
#include <vector>

#include "ui_node.h"
#include "parser/html/js_bridge.h"      // parser::html::js_context（纯虚接口）

// 前向声明
namespace ui {
    class scene;
    namespace control { class control_base; }
} // namespace ui

namespace ui {
namespace declarative {
namespace js_binding {

    // ========================================================================
    // 绑定声明
    // ========================================================================
    struct js_spec {
        std::string node_id;      // 目标控件 id（须与编译后控件名一致）
        std::string property;     // 目标属性（"onclick"/"on_click" 事件，或
                                  // "text"/"bg"/"color"/"x"/"y"/"w"/"h" 等值属性）
        std::string expression;   // 已去除 "js:" 前缀的 JS 表达式
    };

    // 判断属性值是否为 JS 绑定标记（以 "js:" 开头）
    bool is_js_binding(const std::string& value);

    // 去除 "js:" 前缀获取表达式（非绑定则原样返回）
    std::string expression_of(const std::string& value);

    // 从声明树（含所有子节点）收集 JS 绑定声明，供接线/测试检查。
    std::vector<js_spec> extract(const ui_node& root);

    // 求值一段 JS 表达式并返回其字符串结果：
    //   * 空表达式 / 上下文不可用 / 引擎未启用 → 返回空串；
    //   * **值绑定表达式必须返回字符串**（结果经全局变量
    //     __declarative_binding_value 桥读取；求值前会先清空该桥的残值，避免
    //     上一次求值留下的非字符串残值在本次求值失败时被误读）；
    //   * 求值失败 → 返回空串（调用方应保留控件现值并记警告日志）。
    std::string evaluate(parser::html::js_context& js, const std::string& expression);

    // ========================================================================
    // 接线入口
    // ========================================================================

    // 便捷接口（与常见 js_binding::bind 语义对齐）：把声明树中所有 JS 绑定
    // 接线到 scene 中已编译的对应控件。
    //   * 事件绑定（onclick/on_click）→ 对 button 安装 on_click 回调，
    //     触发时 evaluate_script(表达式) 派发到 JS；
    //   * 值属性绑定 → 立即 evaluate 求值并写回控件（text/位置/尺寸/颜色）。
    // 控件按 node_id 在场景顶层与容器子级中递归查找；找不到的绑定记日志跳过。
    //
    // **引用版生命周期约束：本接口按引用绑定 js_context，事件回调以引用捕获它，
    //   故 js_context 存活期必须不短于所接线控件（通常由应用/窗口层在控件存活
    //   期间持有）。若无法保证，请改用 bind_shared（按 shared_ptr 持有 js 自动
    //   保活，机制兜底）。**
    // **匹配约定：JS 绑定按最终（编译后）控件名匹配，声明中的 node_id 应与其
    //   编译后的控件名（id/name）保持一致，否则 find_control 找不到并跳过。**
    void bind(scene& sc, parser::html::js_context& js, const ui_node& root);

    // 共享版绑定：按 std::shared_ptr 持有 js_context，接线后由回调自身所有权
    // 保活，避免引用版在 js 存活期短于控件时的悬垂回调（机制兜底）。适用于
    // js_context 归属不明确的异步 / 委托场景。其余接线语义（事件/值属性、
    // 按控件名匹配）与 bind 一致。js 为空时直接返回（不行使任何接线）。
    void bind_shared(scene& sc, std::shared_ptr<parser::html::js_context> js,
                     const ui_node& root);

    // 按 id 在场景（含容器子级）中递归查找控件；未找到返回 nullptr。
    control::control_base* find_control(scene& sc, const std::string& name);

} // namespace js_binding
} // namespace declarative
} // namespace ui