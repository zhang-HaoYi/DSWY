// ============================================================================
// 可重排声明式视图实现 —— WindowUI 声明式重构 T1 阶段
// ----------------------------------------------------------------------------
// 见 view.h 顶部说明。实现要点：
//   * mount() 借用 compiler::compile 的重载，编译的同时收集 node→控件 快照
//     （compiler.h 的 node_control_list），以便重排时仅依据同一棵 ui_node 树
//     重新求解并把新 bounds 写回现有控件，无需重建控件/树结构。
//   * relayout() 复用 box_solver::solve（纯函数、只读遍历）求解新视口下的
//     bounds，再经 apply_solved 按快照写回现存控件（仅回填声明布局的节点）。
//   * 标题栏抹除：content_viewport 以窗口画布尺寸扣除自绘标题栏高度，得到
//     「标题栏之下」的可用视口；relayout_in_window 基于它重排，顶层声明式内容
//     落在标题栏区之下。
//   * scene resize 挂接：mount 时以稳定的挂接控制块（view_registration，独立于
//     对象地址存活）注册钩子，视图移动后仍能正确定向到新地址并安全卸载。
// ============================================================================

#include "UI/declarative/view.h"

#include <algorithm>

#include "UI/declarative/compiler.h"
#include "UI/Window/scene.h"
#include "UI/Window/window_titlebar.h"
#include "message/print.hpp"   // LOG_WARN

namespace ui {
namespace declarative {

    // 挂接控制块：持有一个指向「当前实际视图对象」的指针。因 view 支持移动，
    // 对象地址会改变；把视图指针放在堆上并随移动重定向，scene 的钩子闭包捕获
    // 的始终是这一控制块，从而在视图移动后仍能定向到正确地址，销毁时也能以
    // 同一 key 移除钩子（key = 控制块地址，稳定）。
    struct view_registration {
        ui::declarative::view* live = nullptr;      // 指向当前实际视图对象
        ui::scene*             scene = nullptr;     // 挂接的 scene（仅 scene 存活期间有效）
        std::weak_ptr<void>    scene_token;         // scene 存续令牌：lock() 成功才可解引用 scene
    };

    // ========================================================================
    // 生命周期：移动语义 + 挂接控制块迁移
    // ========================================================================
    view::~view() {
        // 携控制块存活的场景内移除钩子，避免悬垂回调；scene 已先于 view 析构时
        // 经令牌检测跳过解引用（此时钩子表亦随 scene 销毁）。（整段逻辑见 detach）
        detach();
    }

    // 安全移除已登记的 resize 钩子：
    //   * 仅当 scene 存续令牌可 lock（scene 仍存活）时才解引用裸 scene* 移除钩子；
    //     scene 已析构时其钩子表也已销毁，无需也无法移除（避免对悬垂指针解引用）。
    //   * 幂等：可被 unmount 与 ~view 叠加调用；scene 失效后亦不产生悬垂访问。
    void view::detach() {
        if (m_reg && m_reg->scene && m_reg->scene_token.lock()) {
            m_reg->scene->remove_declarative_relayout(m_reg.get());
        }
        if (m_reg) m_reg->live = nullptr;
    }

    // 显式卸载：移除 resize 钩子 + 从 scene 摘除根模型（scene 托管其所有权）。
    // 幂等：可多次调用；与 ~view 的自动清理叠加安全。调用后 root_model()==nullptr，
    // view 与 scene 彻底解耦，可随后任意调整 scene 析构顺序。
    void view::unmount() {
        if (!m_scene) return;              // 未挂载或已卸载
        // 先用存续令牌判读 scene 是否仍存活：scene 已先于 view 析构时跳过一切
        // 解引用（此时钩子表与根模型均随 scene 销毁，无法也无需移除）。
        const bool alive = m_reg && m_reg->scene && m_reg->scene_token.lock();
        if (alive) {
            m_reg->scene->remove_declarative_relayout(m_reg.get());   // ① 移除钩子
            if (m_root_model) m_scene->remove_control(m_root_model);  // ② 摘除根模型
        }
        if (m_reg) m_reg->live = nullptr;
        m_root_model = nullptr;            // ③ 清除引用，避免悬垂
        m_scene      = nullptr;            // ④ 解耦，之后的 scene 析构与本视图无关
    }

    view::view(view&& o) noexcept
        : m_root(std::move(o.m_root)),
          m_root_model(o.m_root_model),
          m_fixups(std::move(o.m_fixups)),
          m_scene(o.m_scene),
          m_reg(std::move(o.m_reg)) {
        // 移动后：重定向控制块 live 指针到新地址；旧对象不再持有登记
        if (m_reg) m_reg->live = this;
        o.m_root_model = nullptr;
        o.m_scene = nullptr;
    }

    view& view::operator=(view&& o) noexcept {
        if (this != &o) {
            // 先安全移除当前对象已登记的钩子（含 scene 已先析构的防护）
            detach();

            m_root       = std::move(o.m_root);
            m_root_model = o.m_root_model;
            m_fixups     = std::move(o.m_fixups);
            m_scene      = o.m_scene;
            m_reg        = std::move(o.m_reg);
            if (m_reg) m_reg->live = this;
            o.m_root_model = nullptr;
            o.m_scene = nullptr;
        }
        return *this;
    }

    // ========================================================================
    // 编译挂载 + 注册 resize 重排钩子
    // ========================================================================
    view view::mount(scene& sc, const ui_node& root, const state_env& env) {
        view v;
        // 深拷贝声明式树：重排时对同一棵树反复求解，保证快照节点指针稳定
        v.m_root = std::make_unique<ui_node>(root);

        node_control_list snap;
        auto m = ui::declarative::compile(*v.m_root, env, &snap);
        if (!m) {
            LOG_WARN("declarative::view::mount 编译失败，返回空视图");
            return v;   // 空视图（root_model()==nullptr）
        }

        auto* model = sc.add_control_model_ptr(std::move(m));
        v.m_root_model = model;
        v.m_fixups     = std::move(snap);
        v.m_scene      = &sc;

        // 注册稳定挂接控制块并绑定 scene resize 钩子：
        // 窗口尺寸变化 → 用「标题栏之下」视口重排。
        v.m_reg           = std::make_shared<view_registration>();
        v.m_reg->live     = &v;      // 挂载返回值移动后由移动构造重定向
        v.m_reg->scene    = &sc;
        v.m_reg->scene_token = sc.lifetime_token();   // 存续令牌：scene 先灭时安全移除钩子
        const void* key   = v.m_reg.get();
        auto      reg     = v.m_reg;
        sc.add_declarative_relayout(key, [reg](int w, int h) {
            if (!reg->live || !reg->scene) return;
            reg->live->relayout_in_window(*reg->scene, w, h);
        });

        // W2 首帧布局：scene 若已有尺寸，立即按「窗口内容区」视口布局一次，
        // 保证启用自绘标题栏时顶层内容首帧即落在标题栏之下，无需等首个 on_resize。
        if (sc.width() > 0 && sc.height() > 0) {
            v.relayout_in_window(sc, sc.width(), sc.height());
        }
        return v;
    }

    // ========================================================================
    // 访问器
    // ========================================================================
    control::model* view::root_model() { return m_root_model; }
    const control::model* view::root_model() const { return m_root_model; }
    ui_node* view::root_node() { return m_root.get(); }
    const ui_node* view::root_node() const { return m_root.get(); }

    // ========================================================================
    // 重排：复用 box_solver，仅重新求解并回填同一棵树上现有控件的 bounds
    // ========================================================================
    void view::relayout(const ui::rect& viewport) {
        if (!m_root || !m_root_model) return;
        box_solver::bounds_map solved;
        box_solver::solve(*m_root, viewport, solved);
        apply_solved(solved);
    }

    // 便捷：以「窗口内容区」（已扣除标题栏）重排
    void view::relayout_in_window(const ui::scene& sc, int w, int h) {
        relayout(content_viewport(sc, w, h));
    }

    // 标题栏抹除：画布尺寸扣除自绘标题栏高度，得到标题栏之下的可用布局视口。
    // 未启用自绘标题栏（scene::get_titlebar()==nullptr）时不下移，从 (0,0) 开始。
    ui::rect view::content_viewport(const ui::scene& sc, int w, int h) {
        int top = 0;
        if (const auto* tb = sc.get_titlebar()) {
            top = tb->height();
        }
        return ui::rect(0, top, w, (std::max)(h - top, 0));
    }

    // 依据快照把求解结果写回控件：仅回填「声明了布局」的节点（与 compiler
    // apply_layout_to_control 一致），绝对坐标节点保持不变。
    void view::apply_solved(const box_solver::bounds_map& solved) {
        if (!m_root_model) return;
        for (const auto& [node, ctrl] : m_fixups) {
            if (!ctrl) continue;
            if (!node->layout.has_declared()) continue;   // 未声明布局 → 不覆盖
            const auto it = solved.find(node);
            if (it == solved.end()) continue;
            ctrl->set_bounds(it->second);
        }
    }

} // namespace declarative
} // namespace ui