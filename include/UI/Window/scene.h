#pragma once

// 场景管理 - 重构版本
// 适配新的抽象接口

#include <memory>
#include <mutex>
#include <string>
#include <vector>
#include <algorithm>
#include <functional>
#include <unordered_map>

#include "control/model.h"
#include "control/model/button.h"
#include "control/model/label.h"
#include "control/model/i18n_label.h"
#include "control/model/panel.h"
#include "control/model/popup.h"
#include "control/model/toolbar.h"
#include "control/model/scroll_list.h"
#include "control/model/context_menu.h"
#include "control/model/checkbox.h"
#include "control/model/progress_bar.h"
#include "control/model/slider.h"
#include "control/model/color_picker.h"
#include "control/model/image_popup.h"
#include "control/model/image.h"
#include "control/model/dropdown.h"
#include "control/model/container.h"
#include "control/model/text_display.h"
#include "control/model/text_editor.h"
#include "control/model/sidebar.h"
#include "control/model/markdown_renderer.h"
#include "control/model/code_renderer.h"
#include "control/model/console_output.h"
#include "control/model/tree_view.h"
#include "control/model/property_grid.h"
#include "control/model/tooltip.h"
#include "control/canvas.h"
#include "control/text_input.h"
#include "core/ui_event.h"
#include "core/ui_renderer.h"
#include "window_id.h"
#include "window_theme.h"
#include "window_titlebar.h"
#include "../../message/print.hpp"

namespace ui {
namespace control {
    // 内置控件工厂注册（S3 线程安全改造）：
    //   * ensure_builtin_controls() 是基于 std::call_once 的一次性注册入口，
    //     保证「首次注册」在后台装配/UI 初始化等多线程首次并发调用时无数据竞争；
    //   * register_builtin_controls() 为保持既有调用方（compiler/materialize/
    //     scene/io loader）不变的向后兼容别名，语义与 ensure_builtin_controls 等价。
    inline void ensure_builtin_controls() {
        // std::call_once 保证注册 lambda 恰好执行一次，且多线程并发首次调用时
        // 同步互斥，避免原来「static bool registered + 写 factory_registry 单例」
        // 在后台/UI 线程并发首次注册时的数据竞争与未定义行为。
        static std::once_flag g_builtin_registered;
        std::call_once(g_builtin_registered, [] {
            auto& reg = factory_registry::instance();
            reg.register_factory(label::get_static_type(), new factory_impl<label>());
            reg.register_factory(button::get_static_type(), new factory_impl<button>());
            reg.register_factory(panel::get_static_type(), new factory_impl<panel>());
            reg.register_factory(split_panel::get_static_type(), new factory_impl<split_panel>());
            reg.register_factory(popup::get_static_type(), new factory_impl<popup>());
            reg.register_factory(toolbar::get_static_type(), new factory_impl<toolbar>());
            reg.register_factory(status_bar::get_static_type(), new factory_impl<status_bar>());
            reg.register_factory(scroll_list::get_static_type(), new factory_impl<scroll_list>());
            reg.register_factory(context_menu::get_static_type(), new factory_impl<context_menu>());
            reg.register_factory(checkbox::get_static_type(), new factory_impl<checkbox>());
            reg.register_factory(progress_bar::get_static_type(), new factory_impl<progress_bar>());
            reg.register_factory(slider::get_static_type(), new factory_impl<slider>());
            reg.register_factory(color_picker::get_static_type(), new factory_impl<color_picker>());
            reg.register_factory(image_popup::get_static_type(), new factory_impl<image_popup>());
            // reg.register_factory(image::get_static_type(), new factory_impl<image>());      // 暂时移除
            // reg.register_factory(dropdown::get_static_type(), new factory_impl<dropdown>()); // 暂时移除
            reg.register_factory(container::get_static_type(), new factory_impl<container>());
            // 新增注册：text_input、text_display、text_editor、i18n_label、i18n_button
            reg.register_factory(text_input::get_static_type(), new factory_impl<text_input>());
            reg.register_factory(text_display::get_static_type(), new factory_impl<text_display>());
            reg.register_factory(text_editor::get_static_type(), new factory_impl<text_editor>());
            reg.register_factory(i18n_label::get_static_type(), new factory_impl<i18n_label>());
            reg.register_factory(i18n_button::get_static_type(), new factory_impl<i18n_button>());
            reg.register_factory(sidebar::get_static_type(), new factory_impl<sidebar>());
            reg.register_factory(markdown_renderer::get_static_type(), new factory_impl<markdown_renderer>());
            reg.register_factory(code_renderer::get_static_type(), new factory_impl<code_renderer>());
            reg.register_factory(console_output::get_static_type(), new factory_impl<console_output>());
            reg.register_factory(tree_view::get_static_type(), new factory_impl<tree_view>());
            reg.register_factory(property_grid::get_static_type(), new factory_impl<property_grid>());
            reg.register_factory(canvas::get_static_type(), new factory_impl<canvas>());
            reg.register_factory(Tooltip::get_static_type(), new factory_impl<Tooltip>());
        });
    }

    // 向后兼容别名：既有调用方保持不变，语义与线程安全的 ensure_builtin_controls 等价。
    inline void register_builtin_controls() {
        ensure_builtin_controls();
    }
}
}

namespace ui {

enum class scene_state {
    inactive,
    active,
    paused,
    transition
};

class scene_manager;

class scene {
public:
    scene() = default;
    virtual ~scene() = default;

    // ===== Phase 2 新增：窗口绑定 =====
    void bind_window(window_id id) { m_bound_window = id; }
    window_id bound_window() const { return m_bound_window; }

    void set_size(int w, int h) {
        m_width = w;
        m_height = h;
        m_tooltip_.set_window_bounds(rect(0, 0, w, h));
    }
    int width() const { return m_width; }
    int height() const { return m_height; }

    /// 窗口 resize 时触发：更新场景尺寸 + 传播布局给所有 stretch 控件，
    /// 并回调声明式视图的重排钩子（使挂载的声明式视图随窗口尺寸重排）。
    void on_resize(int w, int h) {
        m_width = w;
        m_height = h;
        // 更新标题栏宽度（标题栏高度固定，宽度跟随窗口）
        if (m_titlebar) {
            m_titlebar->set_bounds(rect(0, 0, w, m_titlebar->height()));
        }
        m_tooltip_.set_window_bounds(rect(0, 0, w, h));
        layout_all_controls();
        dispatch_declarative_relayout(w, h);
    }

    // ===== 声明式视图 resize 重排钩子（T1）=====
    // 让挂载的声明式视图在窗口尺寸变化时自动用「标题栏之下」的可用视口重排。
    // key 为注册方标识（视图 this 指针），保证按 key 可移除、避免悬垂。
    // 约束：钩子回调须保持简短——不要在回调内增删钩子或抛出异常（本场景未做
    // 防御性异常捕获；回调内增删同类钩子会改变正在遍历的容器导致行为未定义）。
    void add_declarative_relayout(const void* key, std::function<void(int, int)> hook) {
        m_decl_relayouts[key] = std::move(hook);
    }

    void remove_declarative_relayout(const void* key) {
        m_decl_relayouts.erase(key);
    }

    // 返回场景存续令牌：scene 析构期间该 shared_ptr 的弱引用随之失效；
    // declarative::view 用它判读 scene 是否仍存活，避免对已析构的裸 scene*
    // 解引用（多窗口下 scene 先于 view 析构时安全移除钩子）。
    std::weak_ptr<void> lifetime_token() const { return m_lifetime; }

    // ===== Phase 4 新增：标题栏集成 =====
    void init_titlebar(const window_theme& wtheme, const std::string& title, window_context* ctx = nullptr) {
        if (wtheme.titlebar.enabled) {
            m_titlebar = std::make_unique<window_titlebar>();
            m_titlebar->set_theme(wtheme.titlebar);
            m_titlebar->set_title(title);
            m_titlebar->set_window_id(m_bound_window);
            m_titlebar->set_window_context(ctx);
            m_titlebar->set_bounds(rect(0, 0, m_width, wtheme.titlebar.height));
        }
        if (ctx) m_window_context = ctx;
    }

    window_titlebar* get_titlebar() { return m_titlebar.get(); }
    window_titlebar* get_titlebar() const { return m_titlebar.get(); }

    // T6: 悬浮气泡调度器访问（宿主可定制窗口边界与气泡属性）
    control::TooltipManager& get_tooltip_manager() { return m_tooltip_; }
    const control::TooltipManager& get_tooltip_manager() const { return m_tooltip_; }

    // ===== 生命周期 =====
    virtual void on_enter() {
        state_ = scene_state::active;
        print(MES::_inf, "<UI_Scene> 进入场景: " + name_);
    }

    virtual void on_exit() {
        state_ = scene_state::inactive;
        print(MES::_inf, "<UI_Scene> 退出场景: " + name_);
    }

    virtual void on_pause() {
        state_ = scene_state::paused;
    }

    virtual void on_resume() {
        state_ = scene_state::active;
    }

    // ===== 更新与渲染 =====
    virtual void update(float delta_time) {
        if (state_ != scene_state::active && state_ != scene_state::paused) return;
        for (auto& model : controls_) {
            model->update(delta_time);
        }
        m_tooltip_.update(delta_time);
    }

    // 核心改动：接受渲染器参数
    virtual void render(ui_renderer* renderer) {
        if (state_ != scene_state::active || !renderer) return;
        if (m_titlebar) m_titlebar->render(renderer);
        for (auto& model : controls_) {
            if (model->get_state() != control_state::hidden) {
                model->render(renderer);
            }
        }
        m_tooltip_.render(renderer);
    }

    // ===== 控件管理 =====
    template<typename ControlType, typename... Args>
    ControlType* add_control(Args&&... args) {
        control::register_builtin_controls();
        auto* model = new control::model();
        auto type = ControlType::get_static_type();
        model->load(type);
        auto* ctrl = model->template get<ControlType>();
        if (ctrl) {
            ctrl->set_text(std::forward<Args>(args)...);
            controls_.push_back(std::unique_ptr<control::model>(model));
            return ctrl;
        }
        delete model;
        return nullptr;
    }

    template<typename ControlType>
    ControlType* add_control_model() {
        control::register_builtin_controls();
        auto* model = new control::model();
        auto type = ControlType::get_static_type();
        model->load(type);
        auto* ctrl = model->template get<ControlType>();
        if (ctrl) {
            controls_.push_back(std::unique_ptr<control::model>(model));
            return ctrl;
        }
        delete model;
        return nullptr;
    }

    control::model* add_control_model_ptr(std::unique_ptr<control::model> model) {
        if (!model) return nullptr;
        auto* ptr = model.get();
        controls_.push_back(std::move(model));
        return ptr;
    }

    void remove_control(control::model* model) {
        auto it = std::find_if(controls_.begin(), controls_.end(),
            [model](const std::unique_ptr<control::model>& m) {
                return m.get() == model;
            });
        if (it != controls_.end()) {
            controls_.erase(it);
        }
    }

    control::model* get_control(const std::string& name) {
        for (auto& model : controls_) {
            if (model->get_name() == name) return model.get();
        }
        return nullptr;
    }

    const std::vector<std::unique_ptr<control::model>>& get_controls() const {
        return controls_;
    }

    // ===== 事件处理（使用 UI 事件系统） =====
    // ===== 事件处理（使用 UI 事件系统） =====
    virtual bool handle_event(ui_event& e) {
        if (state_ != scene_state::active) return false;
        // T6: 悬浮气泡事件先于控件消费登记，鼠标移动即隐藏并重新计时
        if (e.mouse()) {
            if (m_titlebar && m_titlebar->is_title_truncated()) {
                m_tooltip_.set_external_hover(m_titlebar->get_title_text_rect(),
                                              m_titlebar->get_title());
            } else {
                m_tooltip_.clear_external_hover();
            }
            std::vector<control::control_base*> roots;
            roots.reserve(controls_.size());
            for (auto& model : controls_)
                if (model) roots.push_back(model->get_control());
            m_tooltip_.handle_event(e, roots);
        }
        // Phase 4: 标题栏优先处理（含边缘缩放）
        if (m_titlebar && m_titlebar->handle_event(e)) return true;

        // 焦点释放：鼠标按下时，若命中点不在当前焦点控件上，先释放焦点。
        // （text_input 等自聚焦控件在自身 on_mouse_down 中重新获得焦点；
        //   若无此步骤，点击其它控件/空白处后旧输入框焦点高亮永不退出。）
        if (e.type == ui_event_type::mouse_button_down) {
            if (auto* m = e.mouse()) {
                for (auto& model : controls_) {
                    if (!model) continue;
                    auto* root = model->get_control();
                    if (!root) continue;
                    root->for_each_child([&](control::control_base* c, int) {
                        if (c->is_focused() && c->is_focusable() && !c->hit_test(m->x, m->y)) {
                            c->set_focused(false);
                        }
                    });
                    if (root->is_focused() && root->is_focusable() && !root->hit_test(m->x, m->y)) {
                        root->set_focused(false);
                    }
                }
            }
        }

        // P3-4: TAB 焦点导航
        if (e.type == ui_event_type::key_down) {
            if (auto* kd = e.key(); kd && kd->key_code == static_cast<int>(ui_key_code::tab)) {
                bool shift = (kd->modifiers & static_cast<int>(ui_key_mod::shift)) != 0;
                navigate_focus(shift);
                return true;
            }
        }

        // 滚轮兜底：控件层无人消费滚轮事件（如自由气泡布局的消息区）时，
        // 交给宿主注册的 on_wheel 回调处理（返回 true 表示已消费）
        bool consumed = dispatch_to_controls(e);
        if (!consumed && e.type == ui_event_type::mouse_wheel && on_wheel) {
            if (on_wheel(e)) return true;
        }
        return consumed;
    }

    bool dispatch_to_controls(ui_event& e) {
        for (auto& model : controls_) {
            if (model->handle_event(e)) return true;
        }
        return false;
    }

    // 全局滚轮兜底回调：handle_event 中控件未消费滚轮事件时调用，
    // 回调返回 true 表示已消费（参数为原始事件，wheel 值在 event.mouse()->wheel_y）
    std::function<bool(ui_event&)> on_wheel;

    // ===== 状态管理 =====
    scene_state get_state() const { return state_; }
    void set_state(scene_state s) { state_ = s; }

    // ===== 名称管理 =====
    const std::string& get_name() const { return name_; }
    void set_name(const std::string& name) { name_ = name; }

    // ===== 管理器关联 =====
    scene_manager* get_manager() const { return manager_; }
    void set_manager(scene_manager* manager) { manager_ = manager; }

    /// 窗口 resize 后遍历所有控件，对 stretch!=manual 的控件调用 on_parent_resize
    void layout_all_controls() {
        rect available(0, 0, m_width, m_height);
        for (auto& model : controls_) {
            if (!model) continue;
            auto* root = model->get_control();
            if (!root) continue;
            root->on_parent_resize(available);
            // 递归：如果根控件是容器，通知其子控件
            if (root->get_type() == control_type::container) {
                auto* ct = static_cast<control::container*>(root);
                ct->layout_children();
            }
        }
    }

    /// P3-4: TAB 焦点导航 — 收集所有可聚焦控件，按树顺序切换焦点
    void navigate_focus(bool backward) {
        // 1. 收集所有可聚焦控件（深度优先遍历，按树顺序）
        std::vector<control::control_base*> focusable;
        for (auto& model : controls_) {
            if (!model) continue;
            auto* root = model->get_control();
            if (!root) continue;
            root->for_each_child([&](control::control_base* c, int) {
                if (c->is_focusable()) {
                    focusable.push_back(c);
                }
            });
            // 根控件本身也可能可聚焦
            if (root->is_focusable()) {
                focusable.push_back(root);
            }
        }
        if (focusable.empty()) return;

        // 2. 找到当前焦点控件在列表中的位置
        int current_idx = -1;
        for (int i = 0; i < static_cast<int>(focusable.size()); ++i) {
            if (focusable[i]->is_focused()) {
                current_idx = i;
                break;
            }
        }

        // 3. 计算下一个焦点
        int next_idx;
        if (current_idx < 0) {
            // 没有焦点控件 → 聚焦第一个
            next_idx = 0;
        } else {
            // 取消当前焦点
            focusable[current_idx]->set_focused(false);
            if (backward) {
                next_idx = (current_idx - 1 + static_cast<int>(focusable.size())) % static_cast<int>(focusable.size());
            } else {
                next_idx = (current_idx + 1) % static_cast<int>(focusable.size());
            }
        }

        // 4. 设置新焦点
        focusable[next_idx]->set_focused(true);
    }

protected:
    scene_state state_ = scene_state::inactive;
    std::vector<std::unique_ptr<control::model>> controls_;
    std::string name_;
    scene_manager* manager_ = nullptr;
    control::model* focused_control_ = nullptr;
    control::model* hovered_control_ = nullptr;

    // === Phase 2 新增 ===
    window_id m_bound_window;
    int m_width = 0;
    int m_height = 0;

    // === Phase 4 新增 ===
    std::unique_ptr<window_titlebar> m_titlebar;
    window_context* m_window_context = nullptr;
    control::TooltipManager m_tooltip_;

    // === T1：声明式视图 resize 重排钩子的触发与登记表 ===
    void dispatch_declarative_relayout(int w, int h) {
        for (auto& [key, hook] : m_decl_relayouts) {
            (void)key;
            if (hook) hook(w, h);
        }
    }
    std::unordered_map<const void*, std::function<void(int, int)>> m_decl_relayouts;

    // 场景存续令牌：scene 析构时该 shared_ptr 被释放，使持有其弱引用的
    // declarative::view 能于 scene 先于自身析构时安全跳过挂断钩子的移除。
    std::shared_ptr<void> m_lifetime = std::make_shared<int>(0);
};

} // namespace ui