// ============================================================================
// 可重排声明式视图（view/mounted_view）—— WindowUI 声明式重构 T1 阶段
// ----------------------------------------------------------------------------
// 目标：让声明式布局具备「持有 ui_node + 可重排」的能力，并随窗口 resize 自动
// 用「标题栏之下」的可用视口重排，同时避免顶层内容被自绘标题栏遮挡。
//
// 职责：
//   * mount()：编译一棵 ui_node 树为现有控件树（control::model），挂到 scene
//     顶层，并记录 node → 控件 快照（见 compiler::node_control_list）。
//   * relayout(viewport)：仅对同一棵 ui_node 树重新执行 box_solver 求解并把
//     新 bounds 写回现有控件（idempotent relayout：不新建控件、不改树结构）。
//   * 挂接 scene resize：窗口尺寸变化时自动经 relayout_in_window 重排；viewport
//     从窗口画布尺寸扣除自绘标题栏高度（标题栏之下开始）。
//
// 与 async::mount_view 的关系：本类提供【同步】挂载 + 重排（T1 主用、便于无窗口
// 单测）；relayout 本身是纯函数求解（布局求解可后台执行），可在 UI 线程直接调用
// （快），也可照 async 的 post 思路拆到后台——此处保留同步主路径以满足本测试。
//
// 生命周期约定（强约束）：
//   * 所有权：scene 持有挂载的根模型所有权（via add_control_model_ptr），
//     declarative::view 仅保留对它的引用（root_model）；view 则持有深拷贝的
//     声明式树（ui_node）+ 稳定的挂接控制块（view_registration）。
//   * 析构顺序：scene 必须存续于 view 之后（先声明 scene，后声明 view，保证
//     scene 在后析构）；或由用户在 scene 析构前显式调用 unmount() 解除挂接。
//     若 scene 先于 view 析构，~view 借助 scene 存续令牌检测到 scene 已失效，
//     会跳过对悬垂裸指针的解引用，保证安全（唯一副作用：多窗口下 scene 先灭
//     时根模型随 scene 一并销毁，view.root_model() 变为悬垂，勿再解引用）。
//   * view 为移动语义持有所有权，禁止拷贝；移动后 resize 钩子控制块自动重定向。
// ============================================================================

#pragma once

#include <memory>

#include "ui_node.h"
#include "compiler.h"
#include "layout_solver.h"   // box_solver::bounds_map（apply_solved 签名）
#include "data_binding.h"

namespace ui {
class scene;
struct rect;                 // UI/Window/core/ui_types.h
namespace control { class model; }
namespace declarative {
    struct view_registration;   // 挂接控制块（见 view.cpp），独立于对象地址存活
}
} // namespace ui

namespace ui {
namespace declarative {

    // ========================================================================
    // 可重排声明式视图
    // ========================================================================
    class view {
    public:
        view() = default;
        ~view();

        // 移动语义持有所有权；禁止拷贝
        view(const view&) = delete;
        view& operator=(const view&) = delete;
        view(view&&) noexcept;
        view& operator=(view&&) noexcept;

        // 编译挂载：把 root 编译为控件树并挂到 scene 顶层，同时记录 node→控件
        // 快照供重排复用；并注册 scene resize 重排钩子（窗口尺寸变化时自动重排）。
        // env 为 @{state} 同步求值的状态环境。编译失败返回空视图（root_model()==nullptr）。
        static view mount(scene& sc, const ui_node& root, const state_env& env = state_env{});

        // 根模型（挂载后有效；失败为 nullptr）
        control::model* root_model();
        const control::model* root_model() const;

        // 持有的声明式节点树（重排/查询用；保留给调用方按 id 等复核）
        ui_node* root_node();
        const ui_node* root_node() const;

        // 重排：用 viewport 重新 box_solver 求解并回填现有控件 bounds。
        // 复用 box_solver，不新建控件、不改变树结构（纯 idempotent relayout）。
        // 仅回填「声明了布局」的节点；绝对坐标（硬编码 x/y/w/h）节点不受影响。
        void relayout(const ui::rect& viewport);

        // 便捷：以「窗口内容区」（画布尺寸扣除自绘标题栏占用）重排。
        void relayout_in_window(const ui::scene& sc, int w, int h);

        // 显式卸载：解除与 scene 的所有挂接 —— 移除 resize 钩子，并从 scene
        // 摘除根模型（scene 随后托管销毁）。幂等，可多次调用；调用后 root_model()
        // 返回 nullptr。生命周期约束见顶部说明：不调用 unmount 时需保证 scene
        // 存续于 view 之后，否则 root_model() 因 scene 销毁而悬垂。详见 unmount 命名约定。
        void unmount();

        // 计算声明式布局可用 viewport：从窗口画布尺寸扣除自绘标题栏所占顶部
        // 区域（若该 scene 启用了自绘标题栏）；未启用标题栏时不下移（从 0,0 开始）。
        static ui::rect content_viewport(const ui::scene& sc, int w, int h);

    private:
        // 安全移除已登记的 resize 钩子：借助 scene 存续令牌，scene 已析构则跳过
        //（此时钩子表也随 scene 销毁，无需也无法移除）。
        void detach();

        // 依据 node→控件 快照把求解结果写回控件（仅回填声明了布局的节点）
        void apply_solved(const box_solver::bounds_map& solved);
        std::unique_ptr<ui_node> m_root;              // 持有的声明式树（深拷贝，重排用同一棵）
        control::model* m_root_model = nullptr;       // 挂到 scene 的根模型（scene 托管所有权）
        node_control_list m_fixups;                   // node → 控件 快照
        scene* m_scene = nullptr;                     // 挂接的 scene（用于卸载钩子）
        std::shared_ptr<view_registration> m_reg;     // 稳定挂接控制块（移动后 key 不变）
    };

} // namespace declarative
} // namespace ui