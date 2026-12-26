// ==============================================================================
// examples/Robot Control/src/ui/five_zone_ui.h —— T3 五区布局与面板装配
//
// 对照蓝图 examples/Robot Control/UI参考/屏幕截图 2026-11-26 195332.png：
//   顶部状态条（机器人状态 + 电量）        ← panel + label + progress_bar
//   左侧页签 基本 / rviz / 其他           ← button 组，点击切换页面显隐
//   工具栏 Move Camera…返航               ← button 组，mock 回调打日志
//   右侧页签 基本控制/rviz/快捷指令/终端   ← button 组，点击切换页面显隐
//   右侧页面：property_grid Displays 树（T2）/ console_output / 快捷指令按钮
//   中央：3D 视图占位（T1 spike 场景由 main 在 UI 下层绘制）
//   底部状态栏 Frame/返航 XYZ/状态（§4.8 格式）
//
// 装配风格沿用 examples/数据集标注：全部控件顶层 add_control_model 挂 scene，
// 手动 set_bounds（relayout），页签切换 = 分组 set_visible。
// 数据全部来自 src/ui/mock_data.h（MOCK，T5 一键换真实订阅）；回调只打日志。
// ==============================================================================
#pragma once

#include "UI/Window/scene.h"
#include "UI/Window/control/model/button.h"
#include "UI/Window/control/model/checkbox.h"
#include "UI/Window/control/model/console_output.h"
#include "UI/Window/control/model/label.h"
#include "UI/Window/control/model/panel.h"
#include "UI/Window/control/model/progress_bar.h"
#include "UI/Window/control/model/property_grid.h"
#include "UI/Window/interaction/pick_tool.h"   // T4：视图取点工具状态机（ui 侧）

#include "ros_log.h"
#include "net/data_source.h"                  // T5：MOCK / REAL 数据源标记
#include "ui/mock_data.h"
#include "view/view_format.h"                 // T5：单视图类型

#include <cstdint>
#include <cstdio>
#include <functional>
#include <string>
#include <vector>

namespace robot_control {

class five_zone_ui {
public:
    // ===================== T4 回调接线（main 装配）=====================
    /// 工具栏工具切换（工具状态机在 ui，坐标换算在 engine —— main 侧接线）
    using tool_handler = std::function<void(ui::interaction::pick_tool)>;
    void set_tool_handler(tool_handler h) { tool_handler_ = std::move(h); }

    /// Displays 树「View Layers」行开关（下标 = ui::render::view_layer 序号）
    using layer_handler = std::function<void(int layer_index, bool enabled)>;
    void set_layer_handler(layer_handler h) { layer_handler_ = std::move(h); }

    /// 快捷指令按钮回调（T5：main 侧接「组播下发 quick_cmd 话题」，action 如 goto_dock）
    using quick_cmd_handler = std::function<void(const std::string& action)>;
    void set_quick_cmd_handler(quick_cmd_handler h) { quick_cmd_handler_ = std::move(h); }

    /// 工具栏 Go Home 按钮回调（T5：main 侧接「组播下发 quick_cmd action=go_home」）
    using go_home_handler = std::function<void()>;
    void set_go_home_handler(go_home_handler h) { go_home_handler_ = std::move(h); }

    /// 中央区单视图切换回调（3D / Depth / RGB）
    using view_mode_handler = std::function<void(view_format::view_kind)>;
    void set_view_mode_handler(view_mode_handler h) { view_mode_handler_ = std::move(h); }

    /// 人工绑定视图 ↔ 节点回调（kind, node_name, topic）
    using bind_handler = std::function<void(view_format::view_kind,
                                            const std::string&, const std::string&)>;
    void set_bind_handler(bind_handler h) { bind_handler_ = std::move(h); }

    /// 中央 3D 视口（窗口坐标，原点左上）—— main 用它刷新视口与取点命中
    ui::rect center_view_rect() const { return center_rect_; }

    /// 修复轮 2 探针：打印五区布局几何（取证 ⑤ resize 重排与追加工具栏归属）
    std::string debug_layout() const {
        char b[512];
        const ui::rect g  = grid_     ? grid_->get_bounds()        : ui::rect();
        const ui::rect gc = grid_     ? grid_->content_rect()      : ui::rect();
        const ui::rect rb = right_bg_ ? right_bg_->get_bounds()    : ui::rect();
        const ui::rect lb = left_bg_  ? left_bg_->get_bounds()     : ui::rect();
        std::snprintf(b, sizeof(b),
                      "[layout] w=%d h=%d body_bot=%d "
                      "left_bg=(%d,%d,%dx%d) right_bg=(%d,%d,%dx%d) "
                      "grid=(%d,%d,%dx%d) content=(%d,%d,%dx%d) "
                      "center=(%d,%d,%dx%d)",
                      w_, h_, h_ - 26,
                      lb.x, lb.y, lb.width, lb.height,
                      rb.x, rb.y, rb.width, rb.height,
                      g.x, g.y, g.width, g.height,
                      gc.x, gc.y, gc.width, gc.height,
                      center_rect_.x, center_rect_.y,
                      center_rect_.width, center_rect_.height);
        return std::string(b);
    }

    /// 当前选中的视图工具
    ui::interaction::pick_tool active_tool() const { return tool_; }

    /// 取点回写状态栏（§4.8 格式：Frame: map  X: …  Y: …  Z: …  W: …）
    void show_pick(double x, double y) {
        auto& b = mock::bar();
        b.x = fmt5(x);
        b.y = fmt5(y);
        b.z = "0.000000";      // 取点落在 z=0 平面
        b.w = "1.000000";      // 默认姿态四元数 (x,y,z,w) = (0,0,0,1)
        b.state = data_source::is_real() ? "picked" : "picked (mock)";
        refresh_status_bar();
    }

    /// 设置返航点回写（与状态栏同格式）
    void show_home_point(double x, double y) {
        auto& b = mock::bar();
        b.home_x = fmt5(x);
        b.home_y = fmt5(y);
        b.home_z = "0.000000";
        b.home_w = "1.000000";
        refresh_status_bar();
    }

    /// T5：把数据桥回填后的 mock::status()/mock::bar() 刷到界面
    /// （data_bridge 在订阅线程写快照、主线程 pump 后调用一次）
    void refresh_from_data() {
        refresh_status_bar();
        if (battery_bar_) battery_bar_->set_value(mock::status().battery_percent);
        if (battery_pct_lbl_) {
            battery_pct_lbl_->set_text(std::to_string(mock::status().battery_percent) + "%");
        }
        if (voltage_lbl_) voltage_lbl_->set_text(mock::status().voltage);
        if (robot_state_lbl_) {
            robot_state_lbl_->set_text("Robot State: " + mock::status().state_text +
                                       "   " +
                                       (data_source::is_real() ? "[real]" : "[mock]"));
        }
    }

    /// 挂到 scene（必须在 scene.on_enter 之后、首帧之前调用一次）
    void build(ui::scene& scene) {
        scene_ = &scene;
        using namespace ui::control;

        // ---------- 背景面板（先加：scene 按插入序渲染，背景在下）----------
        top_bar_ = scene.add_control_model<panel>();
        top_bar_->set_show_header(false);
        top_bar_->set_background_color(ui::color::from_hex(0x121A22));
        top_bar_->set_border_color(ui::color::from_hex(0x2A3540));
        top_bar_->set_border_width(1);

        left_bg_ = scene.add_control_model<panel>();
        left_bg_->set_show_header(false);
        left_bg_->set_background_color(ui::color::from_hex(0x161E26));
        left_bg_->set_border_color(ui::color::from_hex(0x2A3540));
        left_bg_->set_border_width(1);

        right_bg_ = scene.add_control_model<panel>();
        right_bg_->set_show_header(false);
        right_bg_->set_background_color(ui::color::from_hex(0x161E26));
        right_bg_->set_border_color(ui::color::from_hex(0x2A3540));
        right_bg_->set_border_width(1);

        bottom_bar_ = scene.add_control_model<panel>();
        bottom_bar_->set_show_header(false);
        bottom_bar_->set_background_color(ui::color::from_hex(0x121A22));
        bottom_bar_->set_border_color(ui::color::from_hex(0x2A3540));
        bottom_bar_->set_border_width(1);

        // ---------- 顶部：机器人状态 / 电量 ----------
        robot_state_lbl_ = mk_label("Robot State: " + mock::status().state_text +
                                    "   [mock]", 0x121A22);
        battery_cap_lbl_ = mk_label("Battery", 0x121A22);
        battery_bar_ = scene.add_control_model<progress_bar>();
        battery_bar_->set_range(0, 100);
        battery_bar_->set_value(mock::status().battery_percent);
        battery_pct_lbl_ = mk_label(std::to_string(mock::status().battery_percent) + "%", 0x121A22);
        voltage_lbl_ = mk_label(mock::status().voltage, 0x121A22);

        // ---------- 左侧页签 ----------
        const char* left_tabs[4] = {"Basic", "rviz", "Others", "Nodes"};
        for (int i = 0; i < 4; ++i) {
            auto* b = scene.add_control_model<button>();
            b->set_text(left_tabs[i]);
            b->set_font_size(14);
            b->on_click([this, i] { set_left_page(i); });
            left_tabs_.push_back(b);
            left_tab_rects_.push_back(ui::rect());
        }

        // ---------- 左侧页面内容（mock）----------
        // 页 0：Basic
        left_pages_[0].push_back(mk_label("Robot Link (multicast)"));
        left_pages_[0].push_back(mk_label("Node: sim_robot_node"));
        left_pages_[0].push_back(mk_label("Topics: odom / scan / battery"));
        {
            auto* cb = scene.add_control_model<checkbox>();
            cb->set_text("Auto Refresh");
            cb->set_checked(true);
            cb->on_change([this](bool on, bool) {
                log("[left] Auto Refresh -> " + std::string(on ? "on" : "off") +
                    " (mock callback)");
            });
            left_pages_[0].push_back(cb);
        }
        // 页 1：rviz
        left_pages_[1].push_back(mk_label("View Settings (mock)"));
        left_pages_[1].push_back(mk_label("Type: Orbit"));
        left_pages_[1].push_back(mk_label("Distance: 12.0"));
        left_pages_[1].push_back(mk_label("Yaw: 0.000  Pitch: -1.260"));
        left_pages_[1].push_back(mk_label("LMB: pan  Wheel: zoom  Ctrl+LMB: orbit"));
        // 页 2：Others
        left_pages_[2].push_back(mk_label("Other Panels (mock)"));
        left_pages_[2].push_back(mk_label("T4 structure + interaction"));
        left_pages_[2].push_back(mk_label(mock::source_note()));

        // 页 3：Nodes（T5 仿 ROS 节点发现与视图人工绑定）
        left_pages_[3].push_back(mk_label("Known Nodes (static + mcast)"));
        nodes_console_ = scene.add_control_model<ui::control::console_output>();
        nodes_console_->set_show_line_numbers(false);
        nodes_console_->set_show_timestamp(false);
        nodes_console_->append("discovering nodes...", ui::control::log_level::info);
        left_pages_[3].push_back(nodes_console_);

        topic_names_ = {"/robot_control/depth", "/robot_control/image_stereo",
                        "/robot_control/image_realsense"};
        node_lbl_ = mk_label("Node: (none)");
        left_pages_[3].push_back(node_lbl_);
        node_prev_ = make_bind_button("<", [this] { cycle_index(node_index_, (int)node_names_.size(), -1); });
        node_next_ = make_bind_button(">", [this] { cycle_index(node_index_, (int)node_names_.size(), +1); });
        left_pages_[3].push_back(node_prev_);
        left_pages_[3].push_back(node_next_);

        topic_lbl_ = mk_label("Topic: /robot_control/depth");
        left_pages_[3].push_back(topic_lbl_);
        topic_prev_ = make_bind_button("<", [this] { cycle_index(topic_index_, (int)topic_names_.size(), -1); });
        topic_next_ = make_bind_button(">", [this] { cycle_index(topic_index_, (int)topic_names_.size(), +1); });
        left_pages_[3].push_back(topic_prev_);
        left_pages_[3].push_back(topic_next_);

        bind_depth_ = make_bind_button("Bind Depth", [this] { fire_bind(view_format::view_kind::depth); });
        bind_rgb_   = make_bind_button("Bind RGB",   [this] { fire_bind(view_format::view_kind::rgb); });
        unbind_     = make_bind_button("Unbind",     [this] { fire_bind(view_format::view_kind::count); });
        left_pages_[3].push_back(bind_depth_);
        left_pages_[3].push_back(bind_rgb_);
        left_pages_[3].push_back(unbind_);

        binding_lbl_ = mk_label("Bindings: none");
        left_pages_[3].push_back(binding_lbl_);

        // ---------- 工具栏（工具 → ui 取点工具状态机，见 set_tool_handler）----------
        const char* tools[6] = {"Move Camera", "Select", "2D Pose Estimate",
                                "2D Nav Goal", "Set Home", "Go Home"};
        for (int i = 0; i < 6; ++i) {
            auto* b = scene.add_control_model<button>();
            b->set_text(tools[i]);
            b->set_font_size(13);
            b->set_normal_bg(ui::color::from_hex(0x25313D));
            b->set_hover_bg(ui::color::from_hex(0x31414F));
            b->set_press_bg(ui::color::from_hex(0x3A5064));
            b->set_text_color(ui::color::from_hex(0xEAF1F7));
            b->set_border_color(ui::color::from_hex(0x4A5A6A));
            b->set_border_width(1);
            b->on_click([this, i, name = std::string(tools[i])] {
                if (i == 5) {
                    // T5：Go Home 不再是 mock 回调 —— 由 main 下发 quick_cmd 话题
                    if (go_home_handler_) {
                        go_home_handler_();
                    } else {
                        log("[tool] Go Home (no multicast handler wired)");
                    }
                    return;
                }
                set_tool(static_cast<ui::interaction::pick_tool>(i + 1), name);
            });
            tool_btns_.push_back(b);
            tool_rects_.push_back(ui::rect());
        }
        set_tool(ui::interaction::pick_tool::move_camera, "Move Camera");

        // 中央区单视图切换（3D / Depth / RGB）
        const char* view_modes[3] = {"3D View", "Depth", "RGB"};
        for (int i = 0; i < 3; ++i) {
            auto* b = scene.add_control_model<button>();
            b->set_text(view_modes[i]);
            b->set_font_size(13);
            b->on_click([this, i] {
                set_active_view_mode(static_cast<view_format::view_kind>(i));
                if (view_mode_handler_) {
                    view_mode_handler_(static_cast<view_format::view_kind>(i));
                }
            });
            view_mode_btns_.push_back(b);
            view_mode_rects_.push_back(ui::rect());
        }
        set_active_view_mode(view_format::view_kind::scene3d);

        // ---------- 右侧页签 ----------
        const char* right_tabs[4] = {"Basic Control", "rviz", "Quick Cmds", "Terminal"};
        for (int i = 0; i < 4; ++i) {
            auto* b = scene.add_control_model<button>();
            b->set_text(right_tabs[i]);
            b->set_font_size(14);
            b->on_click([this, i] { set_right_page(i); });
            right_tabs_.push_back(b);
            right_tab_rects_.push_back(ui::rect());
        }

        // ---------- 右侧页 0：基本控制（mock）----------
        right_pages_[0].push_back(mk_label("Chassis Control (mock)"));
        {
            auto* go = scene.add_control_model<button>();
            go->set_text("Connect Chassis");
            go->set_normal_bg(ui::color::from_hex(0x25313D));
            go->set_hover_bg(ui::color::from_hex(0x31414F));
            go->set_press_bg(ui::color::from_hex(0x3A5064));
            go->set_text_color(ui::color::from_hex(0xEAF1F7));
            go->set_border_color(ui::color::from_hex(0x4A5A6A));
            go->set_border_width(1);
            go->on_click([this] { log("[basic] Connect Chassis (mock callback)"); });
            right_pages_[0].push_back(go);
        }
        {
            auto* estop = scene.add_control_model<button>();
            estop->set_text("E-Stop");
            estop->set_normal_bg(ui::color::from_hex(0x8C2F2F));
            estop->set_hover_bg(ui::color::from_hex(0xA33A3A));
            estop->set_press_bg(ui::color::from_hex(0x701F1F));
            estop->set_text_color(ui::color::from_hex(0xFFEDEC));
            estop->set_border_color(ui::color::from_hex(0xB06060));
            estop->set_border_width(1);
            estop->on_click([this] { log("[basic] E-Stop (mock callback)"); });
            right_pages_[0].push_back(estop);
        }
        right_pages_[0].push_back(mk_label("Speed limit: 0.5 m/s"));

        // ---------- 右侧页 1：rviz → Displays 属性树（T2 property_grid）----------
        // 硬性：必须顶层 add_control_model<property_grid>() 挂 scene，不得挂 container
        grid_ = scene.add_control_model<ui::control::property_grid>();
        {
            using ui::control::property_row;
            const auto& rows = mock::displays_rows();
            std::vector<int> ids(rows.size(), -1);
            for (size_t i = 0; i < rows.size(); ++i) {
                property_row r = rows[i].row;
                r.id = -1;
                r.parent_id = (rows[i].parent >= 0) ? ids[rows[i].parent] : -1;
                ids[i] = grid_->add_row(r);
            }
            grid_->set_label_width(140);
            grid_->set_indent_size(12);
            grid_->set_toolbar_visible(true);
            // Q5 裁定：按目标图 195332 只画 Add / Remove / Rename 三键
            grid_->set_button_visible(ui::control::property_grid_button::duplicate,
                                      false);
            grid_->expand_all();
            grid_->select_row(ids.empty() ? -1 : ids[0]);

            grid_->set_on_value_changed([this](int row_id,
                                               const ui::control::property_value& v) {
                const auto* row = grid_->find_row(row_id);
                // ---- 图层开关行（user_data = 图层序号 + 1，见 mock_data.h）----
                if (row && row->user_data) {
                    const int li = static_cast<int>(
                                       reinterpret_cast<intptr_t>(row->user_data)) - 1;
                    const bool on = v.as_boolean(true);
                    log("[layer] " + std::string(row->label) + " -> " +
                        (on ? "on" : "off"));
                    if (layer_handler_) layer_handler_(li, on);
                    return;
                }
                std::string kind;
                switch (v.kind) {
                    case ui::control::property_value_kind::boolean:
                        kind = v.as_boolean() ? "true" : "false"; break;
                    case ui::control::property_value_kind::integer:
                        kind = std::to_string(v.as_integer()); break;
                    case ui::control::property_value_kind::real:
                        kind = std::to_string(v.as_real()); break;
                    case ui::control::property_value_kind::color: {
                        auto c = v.as_color();
                        kind = std::to_string((int)c.r) + ";" +
                               std::to_string((int)c.g) + ";" +
                               std::to_string((int)c.b);
                        break;
                    }
                    default: kind = v.as_string(); break;
                }
                log("[grid] value changed row=" +
                    std::string(row ? row->label : "?") + " -> " + kind +
                    " (mock)");
            });
            grid_->set_on_select([this](int row_id) {
                const auto* row = grid_->find_row(row_id);
                log("[grid] select row=" +
                    std::string(row ? row->label : "?"));
            });
            grid_->set_on_expand_changed([this](int row_id, bool expanded) {
                const auto* row = grid_->find_row(row_id);
                log("[grid] " + std::string(expanded ? "expand" : "collapse") +
                    " row=" + std::string(row ? row->label : "?"));
            });
            grid_->set_on_add([this](int sel) {
                log("[grid] Add (selected=" + std::to_string(sel) + ", mock)");
            });
            grid_->set_on_remove([this](int row_id) {
                log("[grid] Remove row=" + std::to_string(row_id) + " (mock)");
            });
            grid_->set_on_rename([this](int row_id, const std::string& n) {
                log("[grid] Rename row=" + std::to_string(row_id) + " -> " + n);
            });
        }
        right_pages_[1].push_back(grid_);

        // ---------- 右侧页 2：快捷指令（按钮 → T5 组播下发 quick_cmd）----------
        right_pages_[2].push_back(mk_label("Quick Commands (multicast)"));
        const auto& cmds = mock::quick_commands();
        quick_btn_rects_.clear();
        for (size_t i = 0; i < cmds.size(); ++i) {
            auto* b = scene.add_control_model<button>();
            b->set_text(cmds[i].label);
            b->set_normal_bg(ui::color::from_hex(0x25313D));
            b->set_hover_bg(ui::color::from_hex(0x31414F));
            b->set_press_bg(ui::color::from_hex(0x3A5064));
            b->set_text_color(ui::color::from_hex(0xEAF1F7));
            b->set_border_color(ui::color::from_hex(0x4A5A6A));
            b->set_border_width(1);
            std::string action = cmds[i].action;
            b->on_click([this, action] {
                // T5：快捷指令经组播下发（main 侧 publish quick_cmd 话题并打 [TX]）
                if (quick_cmd_handler_) {
                    quick_cmd_handler_(action);
                } else {
                    log("[quick_cmd] " + action + " fired (no multicast handler wired)");
                }
            });
            quick_btns_.push_back(b);
            quick_btn_rects_.push_back(ui::rect());
        }
        for (auto* b : quick_btns_) right_pages_[2].push_back(b);

        // ---------- 右侧页 3：终端（console_output）----------
        console_ = scene.add_control_model<ui::control::console_output>();
        console_->set_show_line_numbers(false);
        for (const auto& line : mock::terminal_seed_lines()) {
            console_->append("[seed] " + line, ui::control::log_level::info);
        }
        right_pages_[3].push_back(console_);

        // ---------- 底部状态栏（§4.8 格式）----------
        frame_lbl_ = mk_label("", 0x121A22);
        home_lbl_ = mk_label("", 0x121A22);
        state_lbl_ = mk_label("", 0x121A22);
        refresh_status_bar();

        // ---------- 中央视图（T4：真实 3D 视图由 main 在 3D 段绘制）----------
        // 不放占位 label：label 的 on_mouse_down 命中即消费事件，会挡住视口内的
        // 取点与相机拖拽（见 layout_left_page 注释同款坑）
        center_hint_ = nullptr;

        // ---------- 页签初始态 ----------
        set_left_page(1);      // 蓝图：左侧选中 rviz
        set_right_page(1);     // 蓝图：右侧选中 rviz（Displays 树可见）
        log(std::string("five_zone_ui built, ") + mock::source_note());
    }

    /// 每帧按窗口尺寸重排（w/h 变化也走这里，开销仅 set_bounds）
    void layout(int w, int h) {
        using ui::rect;
        if (w <= 0 || h <= 0) return;
        w_ = w; h_ = h;

        if (top_bar_)    top_bar_->set_bounds(rect(0, 0, w, 44));
        if (bottom_bar_) bottom_bar_->set_bounds(rect(0, h - 26, w, 26));

        // 左侧页签条 y=44..70
        int x = 8;
        for (size_t i = 0; i < left_tabs_.size(); ++i) {
            left_tab_rects_[i] = rect(x, 46, 64, 24);
            left_tabs_[i]->set_bounds(left_tab_rects_[i]);
            x += 68;
        }
        // 右侧页签条 y=44..70（右对齐；宽度按英文文案取）
        int rx = w - 8;
        for (int i = (int)right_tabs_.size() - 1; i >= 0; --i) {
            const int tw = right_tab_w(i);
            rx -= tw;
            right_tab_rects_[i] = rect(rx, 46, tw, 24);
            right_tabs_[i]->set_bounds(right_tab_rects_[i]);
            rx -= 4;
        }

        const int right_w = 320;
        const int right_x = w - right_w;
        const int left_w  = 230;
        const int body_top = 72;                       // 页签条下方
        const int body_bot = h - 26;                   // 状态栏上方

        // 工具栏 y=72..102（左侧区域，止于右面板左缘）
        int tx = 8;
        for (size_t i = 0; i < tool_btns_.size(); ++i) {
            const int tw = tool_w(i);
            tool_rects_[i] = rect(tx, 74, tw, 26);
            tool_btns_[i]->set_bounds(tool_rects_[i]);
            tx += tw + 6;
        }
        tx += 8;
        for (size_t i = 0; i < view_mode_btns_.size(); ++i) {
            const int tw = view_mode_w(i);
            view_mode_rects_[i] = rect(tx, 74, tw, 26);
            view_mode_btns_[i]->set_bounds(view_mode_rects_[i]);
            tx += tw + 6;
        }

        // 面板
        if (left_bg_)  left_bg_->set_bounds(rect(0, body_top, left_w, body_bot - body_top));
        if (right_bg_) right_bg_->set_bounds(rect(right_x, body_top, right_w, body_bot - body_top));

        // 顶部控件
        if (robot_state_lbl_) robot_state_lbl_->set_bounds(rect(12, 12, 340, 22));
        if (battery_cap_lbl_) battery_cap_lbl_->set_bounds(rect(w - 330, 13, 80, 20));
        if (battery_bar_)     battery_bar_->set_bounds(rect(w - 248, 16, 120, 14));
        if (battery_pct_lbl_) battery_pct_lbl_->set_bounds(rect(w - 122, 13, 48, 20));
        if (voltage_lbl_)     voltage_lbl_->set_bounds(rect(w - 68, 13, 64, 20));

        // 左侧页面内容
        layout_left_page();

        // 右侧页面内容
        const int pad = 6;
        const int inner_x = right_x + pad;
        const int inner_w = right_w - pad * 2;
        int y = body_top + 6;
        for (auto* c : right_pages_[right_page_]) {
            if (!c) continue;
            const int ch = (c == grid_) ? (body_bot - y - 4)
                                        : (c == console_ ? (body_bot - y - 6) : 26);
            c->set_bounds(rect(inner_x, y, inner_w, ch > 20 ? ch : 20));
            y += (ch > 20 ? ch : 20) + 6;
        }

        // 快捷指令按钮单独重排（页面内纵向排列）
        if (right_page_ == 2) {
            int qy = body_top + 34;
            for (size_t i = 0; i < quick_btns_.size(); ++i) {
                quick_btn_rects_[i] = rect(inner_x, qy, inner_w, 30);
                quick_btns_[i]->set_bounds(quick_btn_rects_[i]);
                qy += 36;
            }
        }

        // 底部状态栏（三段分宽，避免 Home 段文字压到 State 段）
        if (frame_lbl_) frame_lbl_->set_bounds(rect(8, h - 21, w * 34 / 100, 20));
        if (home_lbl_)  home_lbl_->set_bounds(rect(w * 35 / 100, h - 21,
                                                   w * 34 / 100, 20));
        if (state_lbl_) state_lbl_->set_bounds(rect(w * 70 / 100, h - 21,
                                                    w * 30 / 100 - 8, 20));

        // 中央 3D 视口：左面板右缘 → 右面板左缘，工具栏下方 → 状态栏上方
        center_rect_ = rect(left_w, 106, right_x - left_w, body_bot - 106);

        // 属性树内部滚动布局跟随 bounds（grid 自身 render 时按 bounds 计算）
    }

    // ===================== 页签切换 =====================
    void set_left_page(int idx) {
        if (idx < 0 || idx > 3) return;
        left_page_ = idx;
        for (int p = 0; p < 4; ++p) {
            for (auto* c : left_pages_[p]) if (c) c->set_visible(p == left_page_);
        }
        for (size_t i = 0; i < left_tabs_.size(); ++i) {
            style_tab(left_tabs_[i], (int)i == left_page_);
        }
        log("[tab] left page -> " + std::string(kLeftNames[left_page_]));
        layout(w_, h_);
    }

    void set_right_page(int idx) {
        if (idx < 0 || idx > 3) return;
        right_page_ = idx;
        for (int p = 0; p < 4; ++p) {
            for (auto* c : right_pages_[p]) if (c) c->set_visible(p == right_page_);
        }
        for (size_t i = 0; i < right_tabs_.size(); ++i) {
            style_tab(right_tabs_[i], (int)i == right_page_);
        }
        log("[tab] right page -> " + std::string(kRightNames[right_page_]));
        layout(w_, h_);
    }

    int left_page() const { return left_page_; }
    int right_page() const { return right_page_; }

    // ===================== 冒烟取点（SDL 合成事件用）=====================
    ui::rect left_tab_rect(int i) const {
        return (i >= 0 && i < (int)left_tab_rects_.size())
                   ? left_tab_rects_[i] : ui::rect();
    }
    ui::rect right_tab_rect(int i) const {
        return (i >= 0 && i < (int)right_tab_rects_.size())
                   ? right_tab_rects_[i] : ui::rect();
    }
    ui::rect tool_rect(int i) const {
        return (i >= 0 && i < (int)tool_rects_.size()) ? tool_rects_[i] : ui::rect();
    }
    ui::rect quick_cmd_rect(int i) const {
        return (i >= 0 && i < (int)quick_btn_rects_.size())
                   ? quick_btn_rects_[i] : ui::rect();
    }

    /// 属性树某可见行的「值列」中心点（用于合成点击行内控件）
    bool grid_value_point(int visible_idx, int& px, int& py) const {
        if (!grid_) return false;
        const auto ids = grid_->visible_row_ids();
        if (visible_idx < 0 || visible_idx >= (int)ids.size()) return false;
        const ui::rect c = grid_->content_rect();
        const int rh = grid_->row_height();
        px = c.x + grid_->label_width() + 40;
        py = c.y + visible_idx * rh - grid_->scroll_offset() + rh / 2;
        return c.contains(px, py);
    }
    /// 属性树某可见行的「展开箭头」中心点（用于合成点击折叠/展开）
    bool grid_arrow_point(int visible_idx, int& px, int& py) const {
        if (!grid_) return false;
        const auto ids = grid_->visible_row_ids();
        if (visible_idx < 0 || visible_idx >= (int)ids.size()) return false;
        const int depth = grid_->depth_of(ids[visible_idx]);
        const ui::rect c = grid_->content_rect();
        const int rh = grid_->row_height();
        px = c.x + (depth < 0 ? 0 : depth) * grid_->indent_size() + 8;
        py = c.y + visible_idx * rh - grid_->scroll_offset() + rh / 2;
        return c.contains(px, py);
    }
    /// 按标签定位并**滚动到可见**，再取值列/箭头中心点（行多时必须先滚动）
    bool grid_row_point(const std::string& label, bool value_col, int& px, int& py) {
        if (!grid_) return false;
        const auto ids = grid_->visible_row_ids();
        int row_id = -1;
        int vis_idx = -1;
        for (size_t i = 0; i < ids.size(); ++i) {
            const auto* r = grid_->find_row(ids[i]);
            if (r && r->label == label) {
                row_id = ids[i];
                vis_idx = (int)i;
                break;
            }
        }
        if (row_id < 0) return false;
        grid_->scroll_to_row(row_id);           // 只在完全不可见时滚动
        const auto ids2 = grid_->visible_row_ids();
        vis_idx = -1;
        for (size_t i = 0; i < ids2.size(); ++i) {
            if (ids2[i] == row_id) { vis_idx = (int)i; break; }
        }
        if (vis_idx < 0) return false;
        return value_col ? grid_value_point(vis_idx, px, py)
                         : grid_arrow_point(vis_idx, px, py);
    }
    /// 按标签找可见行下标（找不到返回 -1）
    int grid_row_index(const std::string& label) const {
        if (!grid_) return -1;
        const auto ids = grid_->visible_row_ids();
        for (size_t i = 0; i < ids.size(); ++i) {
            const auto* r = grid_->find_row(ids[i]);
            if (r && r->label == label) return (int)i;
        }
        return -1;
    }

    ui::control::property_grid* grid() { return grid_; }
    ui::control::console_output* console() { return console_; }
    int console_line_count() const {
        return console_ ? (int)console_->get_line_count() : 0;
    }

    // ===================== T5：单视图切换与节点绑定 =====================
    void set_active_view_mode(view_format::view_kind kind) {
        view_mode_ = kind;
        for (size_t i = 0; i < view_mode_btns_.size(); ++i) {
            style_tab(view_mode_btns_[i],
                      static_cast<int>(kind) == static_cast<int>(i));
        }
        log("[view] mode -> " + std::string(view_format::view_kind_name(kind)));
    }
    view_format::view_kind active_view_mode() const { return view_mode_; }
    ui::rect view_mode_rect(int i) const {
        return (i >= 0 && i < static_cast<int>(view_mode_rects_.size()))
                   ? view_mode_rects_[i] : ui::rect();
    }
    ui::rect bind_button_rect(int i) const {
        auto* b = (i == 0) ? bind_depth_ : ((i == 1) ? bind_rgb_ : unbind_);
        return b ? b->get_bounds() : ui::rect();
    }
    ui::rect node_cycle_rect(int i) const {
        auto* b = (i == 0) ? node_prev_ : node_next_;
        return b ? b->get_bounds() : ui::rect();
    }
    ui::rect topic_cycle_rect(int i) const {
        auto* b = (i == 0) ? topic_prev_ : topic_next_;
        return b ? b->get_bounds() : ui::rect();
    }

    /// 刷新已知节点清单（静态包 + 运行时发现），同步节点轮选
    void set_nodes(const std::vector<std::string>& names,
                   const std::string& detail = std::string()) {
        const std::string prev = selected_node();
        node_names_ = names;
        if (nodes_console_) {
            nodes_console_->clear();
            nodes_console_->append("Known Nodes (" + std::to_string(names.size()) + ")",
                                   ui::control::log_level::info);
            if (!detail.empty()) {
                size_t pos = 0;
                while (pos <= detail.size()) {
                    const size_t end = detail.find('\n', pos);
                    const std::string piece = detail.substr(
                        pos, end == std::string::npos ? end : end - pos);
                    if (!piece.empty()) {
                        nodes_console_->append(piece, ui::control::log_level::info);
                    }
                    if (end == std::string::npos) break;
                    pos = end + 1;
                }
            }
            for (const auto& n : names) {
                nodes_console_->append(" - " + n, ui::control::log_level::info);
            }
        }
        node_index_ = -1;
        for (size_t i = 0; i < names.size(); ++i) {
            if (names[i] == prev) { node_index_ = static_cast<int>(i); break; }
        }
        if (node_index_ < 0 && !names.empty()) node_index_ = 0;
        sync_selection();
    }

    void set_topics(const std::vector<std::string>& topics) {
        const std::string prev = selected_topic();
        topic_names_ = topics;
        topic_index_ = -1;
        for (size_t i = 0; i < topics.size(); ++i) {
            if (topics[i] == prev) { topic_index_ = static_cast<int>(i); break; }
        }
        if (topic_index_ < 0 && !topics.empty()) topic_index_ = 0;
        sync_selection();
    }

    void set_binding_text(const std::string& text) {
        if (binding_lbl_) binding_lbl_->set_text(text);
    }

    std::string selected_node() const {
        return (node_index_ >= 0 && node_index_ < static_cast<int>(node_names_.size()))
                   ? node_names_[node_index_] : std::string();
    }
    std::string selected_topic() const {
        return (topic_index_ >= 0 && topic_index_ < static_cast<int>(topic_names_.size()))
                   ? topic_names_[topic_index_] : std::string();
    }

    /// 统一日志：落文件（ros_log）+ 终端页（若已建）
    void log(const std::string& text) {
        log_info(text);
        if (console_) console_->append(text, ui::control::log_level::info);
    }

private:
    ui::control::label* mk_label(const std::string& text,
                                 uint32_t bg = 0x161E26) {
        auto* l = scene_->add_control_model<ui::control::label>();
        l->set_text(text);
        l->set_color(ui::color::from_hex(0xEAF1F7));
        l->set_font_size(14);
        // 说明（T5 更新）：label::render 每帧会调 apply_label_theme()。
        // 【修复前】那里会把透明 bg_color 回填成不透明主题表面色（白），第二帧起
        // 就画白底 + 浅字 —— 这是「人工测试问题 2」的根因之一，示例侧只能逐个
        // label 手动给暗底规避。
        // 【T5 起】库级缺陷已在 include/UI/Window/control/model/label.h 修复：
        // apply_label_theme 不再回填 bg_color（只回填 text/border 色）。因此下面这行
        // 规避不再是必需，但仍保留 —— 显式暗底让 label 与其所在面板同色，
        // 视觉与既有截图基线一致（方案硬约束：不为让规避失效而改示例既有行为）。
        l->set_background_color(ui::color::from_hex(bg));
        all_labels_.push_back(l);
        return l;
    }

    void style_tab(ui::control::button* b, bool active) {
        if (!b) return;
        if (active) {
            b->set_normal_bg(ui::color::from_hex(0x2F6FB2));
            b->set_hover_bg(ui::color::from_hex(0x3B7FC4));
            b->set_press_bg(ui::color::from_hex(0x28609D));
            b->set_text_color(ui::color::from_hex(0xFFFFFF));
        } else {
            b->set_normal_bg(ui::color::from_hex(0x25313D));
            b->set_hover_bg(ui::color::from_hex(0x31414F));
            b->set_press_bg(ui::color::from_hex(0x3A5064));
            b->set_text_color(ui::color::from_hex(0xE6EDF3));
        }
        b->set_border_color(ui::color::from_hex(0x4A5A6A));
        b->set_border_width(1);
    }

    int tool_w(int i) const {
        static const int widths[6] = {110, 78, 138, 116, 104, 74};
        return widths[i];
    }

    int view_mode_w(int i) const {
        static const int widths[3] = {76, 64, 56};
        return widths[i];
    }

    ui::control::button* make_bind_button(const std::string& text,
                                          std::function<void()> on_click) {
        auto* b = scene_->add_control_model<ui::control::button>();
        b->set_text(text);
        b->set_font_size(12);
        b->set_normal_bg(ui::color::from_hex(0x25313D));
        b->set_hover_bg(ui::color::from_hex(0x31414F));
        b->set_press_bg(ui::color::from_hex(0x3A5064));
        b->set_text_color(ui::color::from_hex(0xEAF1F7));
        b->set_border_color(ui::color::from_hex(0x4A5A6A));
        b->set_border_width(1);
        b->on_click([on_click] { on_click(); });
        return b;
    }

    static void cycle_index(int& idx, int n, int delta) {
        if (n <= 0) { idx = -1; return; }
        idx = (idx + delta + n) % n;
    }

    void sync_selection() {
        if (node_lbl_) node_lbl_->set_text("N: " + selected_node());
        if (topic_lbl_) topic_lbl_->set_text("T: " + selected_topic());
        log("[bind] selection node=" + selected_node() +
            " topic=" + selected_topic());
    }

    void fire_bind(view_format::view_kind kind) {
        const std::string node = selected_node();
        const std::string topic = selected_topic();
        if (kind == view_format::view_kind::count) {
            log("[bind] unbind all views");
            if (bind_handler_) bind_handler_(view_format::view_kind::count, node, topic);
            return;
        }
        log("[bind] " + std::string(view_format::view_kind_name(kind)) +
            " <- " + node + " " + topic);
        if (bind_handler_) bind_handler_(kind, node, topic);
    }

    int right_tab_w(int i) const {
        static const int widths[4] = {104, 56, 92, 78};   // Basic/rviz/Quick/Terminal
        return widths[i];
    }

    void layout_left_page() {
        using ui::rect;
        // 内容从 y=106 起：工具栏占 74..100，label 默认 on_mouse_down 命中即
        // 消费事件（event_handler.h:23），若与工具按钮重叠会吞掉按钮点击。
        int y = 106;
        if (left_page_ == 3) {
            const int lx = 10;
            const int lw = 210;
            int cy = y;
            for (auto* c : left_pages_[3]) {
                if (!c) continue;
                if (c == nodes_console_) {
                    c->set_bounds(rect(lx, cy, lw, 190));
                    cy += 196;
                } else if (c == node_lbl_ || c == topic_lbl_) {
                    c->set_bounds(rect(lx, cy, 158, 26));
                    cy += 30;
                } else if (c == node_prev_ || c == node_next_ ||
                           c == topic_prev_ || c == topic_next_) {
                    const bool first = (c == node_prev_ || c == topic_prev_);
                    c->set_bounds(rect(lx + (first ? 162 : 188), cy - 30, 24, 26));
                } else if (c == bind_depth_ || c == bind_rgb_ || c == unbind_) {
                    const int idx = (c == bind_depth_) ? 0 : (c == bind_rgb_ ? 1 : 2);
                    c->set_bounds(rect(lx + idx * 70, cy, 66, 26));
                    if (idx == 2) cy += 32;
                } else {
                    c->set_bounds(rect(lx, cy, lw, 24));
                    cy += 28;
                }
            }
            return;
        }
        for (auto* c : left_pages_[left_page_]) {
            if (!c) continue;
            c->set_bounds(rect(10, y, 210, 24));
            y += 30;
        }
    }

    void refresh_status_bar() {
        const auto& b = mock::bar();
        if (frame_lbl_) {
            // §4.8 格式：Frame: map  X: …  Y: …  Z: …  W: …
            frame_lbl_->set_text("Frame: " + b.frame + "  X: " + b.x +
                                 "  Y: " + b.y + "  Z: " + b.z +
                                 "  W: " + b.w);
        }
        if (home_lbl_) {
            home_lbl_->set_text("Home X: " + b.home_x + "  Y: " + b.home_y +
                                "  Z: " + b.home_z + "  W: " + b.home_w);
        }
        if (state_lbl_) state_lbl_->set_text("State: " + b.state);
    }

    /// 工具切换：高亮工具栏按钮 + 通知 main（工具状态机在 ui 侧）
    void set_tool(ui::interaction::pick_tool t, const std::string& name) {
        tool_ = t;
        for (size_t i = 0; i < tool_btns_.size(); ++i) {
            const bool active = (static_cast<int>(t) == static_cast<int>(i) + 1);
            auto* b = tool_btns_[i];
            if (!b) continue;
            if (active) {
                b->set_normal_bg(ui::color::from_hex(0x2F6FB2));
                b->set_hover_bg(ui::color::from_hex(0x3B7FC4));
                b->set_press_bg(ui::color::from_hex(0x28609D));
                b->set_text_color(ui::color::from_hex(0xFFFFFF));
            } else {
                b->set_normal_bg(ui::color::from_hex(0x25313D));
                b->set_hover_bg(ui::color::from_hex(0x31414F));
                b->set_press_bg(ui::color::from_hex(0x3A5064));
                b->set_text_color(ui::color::from_hex(0xEAF1F7));
            }
            b->set_border_color(ui::color::from_hex(0x4A5A6A));
            b->set_border_width(1);
        }
        log("[tool] active tool -> " + name);
        if (tool_handler_) tool_handler_(t);
    }

    /// 状态栏坐标格式（与参考截图一致的定点小数）
    static std::string fmt5(double v) {
        char buf[48];
        std::snprintf(buf, sizeof(buf), "%.5f", v);
        return std::string(buf);
    }

    static constexpr const char* kLeftNames[4] = {"Basic", "rviz", "Others", "Nodes"};
    static constexpr const char* kRightNames[4] = {"Basic Control", "rviz",
                                                   "Quick Cmds", "Terminal"};

    ui::scene* scene_ = nullptr;
    int w_ = 1280, h_ = 800;
    int left_page_ = 1;
    int right_page_ = 1;

    // 背景
    ui::control::panel* top_bar_ = nullptr;
    ui::control::panel* left_bg_ = nullptr;
    ui::control::panel* right_bg_ = nullptr;
    ui::control::panel* bottom_bar_ = nullptr;

    // 顶部
    ui::control::label* robot_state_lbl_ = nullptr;
    ui::control::label* battery_cap_lbl_ = nullptr;
    ui::control::progress_bar* battery_bar_ = nullptr;
    ui::control::label* battery_pct_lbl_ = nullptr;
    ui::control::label* voltage_lbl_ = nullptr;

    // 页签
    std::vector<ui::control::button*> left_tabs_;
    std::vector<ui::control::button*> right_tabs_;
    std::vector<ui::rect> left_tab_rects_;
    std::vector<ui::rect> right_tab_rects_;

    // 页面分组（索引 = 页号；元素为顶层控件，set_visible 切换）
    std::vector<ui::control::control_base*> left_pages_[4];
    std::vector<ui::control::control_base*> right_pages_[4];

    // 工具栏
    std::vector<ui::control::button*> tool_btns_;
    std::vector<ui::rect> tool_rects_;

    // 右侧专属
    ui::control::property_grid* grid_ = nullptr;
    ui::control::console_output* console_ = nullptr;
    std::vector<ui::control::button*> quick_btns_;
    std::vector<ui::rect> quick_btn_rects_;

    // ---- T5：单视图切换与节点绑定 ----
    std::vector<ui::control::button*> view_mode_btns_;
    std::vector<ui::rect> view_mode_rects_;
    view_format::view_kind view_mode_ = view_format::view_kind::scene3d;
    view_mode_handler view_mode_handler_;
    bind_handler bind_handler_;

    ui::control::console_output* nodes_console_ = nullptr;
    ui::control::label* node_lbl_ = nullptr;
    ui::control::label* topic_lbl_ = nullptr;
    int node_index_ = -1;
    int topic_index_ = 0;
    ui::control::button* node_prev_ = nullptr;
    ui::control::button* node_next_ = nullptr;
    ui::control::button* topic_prev_ = nullptr;
    ui::control::button* topic_next_ = nullptr;
    ui::control::button* bind_depth_ = nullptr;
    ui::control::button* bind_rgb_ = nullptr;
    ui::control::button* unbind_ = nullptr;
    ui::control::label* binding_lbl_ = nullptr;
    std::vector<std::string> node_names_;
    std::vector<std::string> topic_names_;

    // 底部
    ui::control::label* frame_lbl_ = nullptr;
    ui::control::label* home_lbl_ = nullptr;
    ui::control::label* state_lbl_ = nullptr;

    // 中央占位
    ui::control::label* center_hint_ = nullptr;

    // ---- T4：视口 / 工具 / 回调 ----
    ui::rect center_rect_;
    ui::interaction::pick_tool tool_ = ui::interaction::pick_tool::move_camera;
    tool_handler tool_handler_;
    layer_handler layer_handler_;
    quick_cmd_handler quick_cmd_handler_;
    go_home_handler go_home_handler_;

    std::vector<ui::control::label*> all_labels_;
};

} // namespace robot_control
