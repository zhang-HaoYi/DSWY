// ============================================================================
// 声明式编译器 —— WindowUI 声明式重构 S1 阶段（声明式地基）
// ----------------------------------------------------------------------------
// 把一棵 ui_node 声明树编译为现有控件树（control::model），实现
// 「声明式描述 → 现有控件树」的最小可行闭环：
//   * 按节点类型经 factory_registry 创建对应控件；
//   * 映射属性（text / x/y/w/h / id=name / bg&color 颜色经 S0 theme_tokens 解析）；
//   * 值含 @{state} 时经 data_binding 求值回填（同步求值）；
//   * 值含 ${pal.xxx} 时经 S0 resolve 解析为颜色；
//   * 递归编译子节点并向父容器（container/panel）建立父子关系与所有权托管。
//
// 生命周期约定：根 model 由 scene 持有（materialize → add_control_model_ptr），
// 子节点 model 的所有权由父控件的 child_models_ 托管（adopt_child_model），
// 从而保证整棵树在 scene 卸载前均安全存活。
// ============================================================================

#pragma once

#include <memory>
#include <utility>
#include <vector>

#include "ui_node.h"
#include "data_binding.h"

namespace ui {
class scene;
namespace control { class model; class control_base; }
} // namespace ui

namespace ui {
namespace declarative {

    // ========================================================================
    // 编译入口
    // ========================================================================

    // node → 已编译控件 快照列表。指针指向调用 compile 时传入的原始 ui_node
    // 树内节点（即 view::m_root 持有树），供「重排」按节点指针重新求解并回填。
    using node_control_list = std::vector<std::pair<const ui_node*, control::control_base*>>;

    // 编译单个节点为独立控件模型（不含父子挂载）。若类型未注册/识别失败返回 nullptr。
    std::unique_ptr<control::model> compile_node(const ui_node& n, const state_env& env = state_env{});

    // 编译整棵声明树：根节点编译并递归建立父子关系。
    // env 为可选状态源环境，用于 @{state} 绑定求值回填。
    // out_snapshot 可选：输出 node → 控件 快照，供调用方（如 view）随后仅据同一棵
    // ui_node 树重新求解布局并写回控件 bounds（idempotent relayout，不改树结构）。
    std::unique_ptr<control::model> compile(const ui_node& root, const state_env& env = state_env{},
                                            node_control_list* out_snapshot = nullptr);

    // 便捷挂载：编译根节点并 add_control_model_ptr 到 scene 顶层。
    // 返回挂载后的模型指针（scene 接管所有权）；失败返回 nullptr。
    control::model* materialize(scene& sc, const ui_node& root, const state_env& env = state_env{});

} // namespace declarative
} // namespace ui