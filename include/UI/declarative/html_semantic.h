// ============================================================================
// HTML 语义声明 —— WindowUI 声明式重构 S4 阶段（HTML 语义声明 + JS 声明式绑定）
// ----------------------------------------------------------------------------
// 把「语义声明式 HTML」解析为 S1 的 ui_node 声明树，与代码内联 DSL / 手写
// 树走同一棵 IR、同一 compiler + box_solver（即『HTML 与代码内联殊途同归』）。
//
// 语义标签：
//   * <column>/<row>          → container，并映射 flex 方向/间隙/内边距/对齐；
//   * <button>/<label>/<container>/<panel>/<text-input>（别名 textbox/input）
//     → 对应 S1 factory 类型；
// 属性统一落到 ui_node 的 text / id / attrs / layout 字段：
//   * id / text（含内联文本与 text 属性）、主题令牌 ${pal.primary}、
//     数据绑定标记 @{state} 原样保留在 attrs / text；由 compiler 求值；
//   * 布局属性（gap / padding / flex / align / margin / minmax / 百分比 /
//     像素尺寸）解析进 layout.layout_descriptor，交由 box_solver 求解。
//
// 与旧「坐标快照」loader(ui_html_loader) 的关系：
//   * 本模块输出 ui_node 树，经 compiler+layout 复用声明式布局，不再依赖
//     硬编码坐标；旧坐标快照 HTML（ui_html_loader/serializer 等）已移除。
// ============================================================================

#pragma once

#include <functional>
#include <memory>
#include <string>
#include <string_view>

#include "ui_node.h"
#include "data_binding.h"
#include "../Window/window_id.h"

// 前向声明
namespace ui {
    class scene;
    struct rect;
    namespace control { class model; }
} // namespace ui

namespace ui {
namespace declarative {
namespace semantic {

    // ========================================================================
    // 语义解析入口
    // ========================================================================

    // 把语义声明式 HTML 解析为 ui_node 声明树（纯数据，可继续传给 compiler /
    // box_solver / async::mount_view）。失败时返回 type==undefined 的空节点，
    // 并（若 error 非空）写入人读错误信息。
    ui_node load(std::string_view html, std::string* error = nullptr);

    // 便捷：HTML → 直接编译为控件树。根类型未识别/编译失败返回 nullptr。
    std::unique_ptr<control::model> build(std::string_view html,
                                          const state_env& env = state_env{});

    // 便捷挂载：编译根节点并 add_control_model_ptr 到场景顶层，返回挂载后指针。
    control::model* mount(scene& sc, std::string_view html,
                          const state_env& env = state_env{});

    // 异步冒烟入口（无阻塞执行）：后台解析→编译→布局求解，再经 post_to_ui
    // 回投 UI 线程交付 on_mounted。沿用 S3 async::mount_view 通道；
    // wid 可为 window_id::invalid()（全局队列，便于无窗口测试）。
    // 返回 true=已提交后台。on_mounted 在 UI 线程（drain_ui_tasks）执行。
    //
    // **异步契约（使用前必读）：**
    //   * **异步路径不做数据（@{...}）/ JS（js:...）绑定**：mount_async 只完成
    //     HTML→IR→编译→布局的纯数据装配；'@{...}' 按默认空环境求值（未绑定状态
    //     原样保留），'js:...' 绑定的接线需在 on_mounted 之后按需调用
    //     js_binding::bind / bind_shared 完成。
    //   * on_mounted 在 UI 线程被异步回调，其捕获的外部对象（场景/窗口上下文等）
    //     须在对应窗口存活期内有效，不得悬垂；关窗前应先 drain 干净回投队列。
    bool mount_async(const ui::window_id& wid, std::string_view html,
                     std::function<void(ui::control::model*)> on_mounted = {},
                     const ui::rect* viewport = nullptr);

} // namespace semantic
} // namespace declarative
} // namespace ui