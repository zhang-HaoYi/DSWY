// ============================================================================
// @file app.cpp
// @brief 数据集标注 · 应用组装层实现
// ----------------------------------------------------------------------------
// 窗口走 declarative::create_frameless_window（无边框 + 自绘标题栏）。
// 覆盖层（开始页 / 操作菜单 / 标签管理 / 导出）采用「遮罩 + 控件 + 事件兜底」
// 三段式挂载：scrim 先挂（垫底绘制）、widgets 居中、sink 最后挂（兜底消费
// 鼠标事件实现点击外部关闭），覆盖层打开时主界面控件整体禁用（模态）。
// ============================================================================

#include "app.h"
#include "dataset_io.h"
#include "import.h"
#include "paths.h"
#include "theme.h"
#include "video_frame.h"

#include <UI/Window/core/font_manager.h>

#include <UI/declarative/frameless_window.h>
#include <UI/Window/control/file_dialog.h>
#include <UI/Window/control/canvas.h>

#include <SDL2/SDL.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <functional>
#include <map>

namespace ui_anno {

using ui::color;
using ui::rect;
using ui::control::button;
using ui::control::canvas;
using ui::control::checkbox;
using ui::control::label;
using ui::control::list_item;
using ui::control::panel;
using ui::control::scroll_list;
using ui::control::text_input;

namespace {
constexpr int kTitlebarH = 32;
constexpr int kMenuH     = 34;
constexpr int kRailW     = 44;
constexpr int kListW     = 176;
constexpr int kRightW    = 288;
constexpr int kStatusH   = 30;

// 覆盖层壳：scrim（半透明遮罩，panel 不消费事件）
void add_overlay_scrim(ui::scene& sc, overlay_ui& ov) {
    ov.scrim = sc.add_control_model<panel>();
    ov.scrim->set_background_color(color(0, 0, 0, 150));
}

// 覆盖层兜底：透明 canvas 吸收剩余鼠标事件；点击外部 / ESC 触发 on_dismiss
void add_overlay_sink(ui::scene& sc, overlay_ui& ov, std::function<void()> on_dismiss) {
    ov.sink = sc.add_control_model<canvas>();
    ov.sink->set_paint([](ui::ui_renderer*, const rect&, float) {});
    ov.sink->set_on_event([on_dismiss](canvas*, ui::ui_event& e) {
        using et = ui::ui_event_type;
        if (e.type == et::key_down) {
            auto* k = e.key();
            if (k && k->key_code == (int)ui::ui_key_code::escape) {
                if (on_dismiss) on_dismiss();
                return true;
            }
            return false;
        }
        if (e.type == et::mouse_button_down) {
            if (on_dismiss) on_dismiss();
            return true;
        }
        return e.type == et::mouse_button_up || e.type == et::mouse_motion ||
               e.type == et::mouse_wheel;
    });
}

void style_flat_button(button* b, std::uint32_t bg, std::uint32_t hover,
                       std::uint32_t text_c, int font_size = 12) {
    b->set_normal_bg(color::from_hex(bg));
    b->set_hover_bg(color::from_hex(hover));
    b->set_press_bg(color::from_hex(hover));
    b->set_text_color(color::from_hex(text_c));
    b->set_border_width(0);
    b->set_font_size(font_size);
}

void style_outline_button(button* b, std::uint32_t border, std::uint32_t text_c,
                          int font_size = 12) {
    b->set_normal_bg(color::from_hex(theme::surface_2));
    b->set_hover_bg(color::from_hex(theme::border_c));
    b->set_press_bg(color::from_hex(theme::border_light));
    b->set_text_color(color::from_hex(text_c));
    b->set_border_color(color::from_hex(border));
    b->set_border_width(1);
    b->set_border_radius(4);
    b->set_font_size(font_size);
}

void style_primary_button(button* b) {
    b->set_normal_bg(color::from_hex(theme::accent));
    b->set_hover_bg(color::from_hex(theme::accent_light));
    b->set_press_bg(color::from_hex(theme::accent_dark));
    b->set_text_color(color::from_hex(0x062B28));
    b->set_border_width(0);
    b->set_border_radius(4);
    b->set_font_size(12);
}

std::string trim_file_name(const std::string& s, size_t max_chars = 22) {
    size_t chars = 0, cut = s.size();
    for (size_t i = 0; i < s.size(); ++i) {
        if ((unsigned char)s[i] >= 0x80) chars += 2;
        else ++chars;
        if (chars > max_chars * 2) { cut = i; break; }
    }
    if (cut < s.size()) return s.substr(0, cut) + "…";
    return s;
}

std::string join_path(const std::string& dir, const std::string& name) {
    if (dir.empty()) return name;
    char tail = dir.back();
    if (tail == '/' || tail == '\\') return dir + name;
    return dir + "/" + name;
}

} // namespace

// ============================================================================
// 初始化与主循环
// ============================================================================
bool app::initialize(const char* startup_folder) {
    theme::register_theme();
    anno::exp::register_builtin_exporters();
    anno::imp::register_builtin_importers();

    // 窗口：无边框 + 自绘标题栏
    ui::declarative::frameless_spec spec;
    spec.title = "数据集标注工具";
    spec.width = width_;
    spec.height = height_;
    spec.resizable = true;
    spec.titlebar.height = kTitlebarH;
    spec.titlebar.background = color::from_hex(theme::surface);
    spec.titlebar.text_color = color::from_hex(theme::text);

    auto& wm = ui::window_manager::get();
    wid_ = ui::declarative::create_frameless_window(spec);
    if (!wid_.is_valid()) {
        SDL_Log("数据集标注：窗口创建失败");
        return false;
    }
    auto& ctx = wm.get_window(wid_);
    auto& sc = ctx.get_scene();
    sc.on_enter();
    SDL_StartTextInput();

    if (auto* uictx = ctx.adapter()->get_ui_context()) {
        uictx->set_clear_color(color::from_hex(theme::bg));
    }

    // 主界面（scrim 之外的控件，覆盖层打开时整体禁用）
    build_menubar();
    build_rail();
    build_left_list();
    build_right_panel();
    build_statusbar();

    // 画布
    canvas_.build(sc);
    canvas_.set_project(&proj_);
    canvas_.set_device_provider([&ctx]() -> ui::ui_device* {
        auto* ad = ctx.adapter();
        if (!ad) return nullptr;
        auto* uic = ad->get_ui_context();
        return uic ? uic->get_device() : nullptr;
    });
    canvas_.set_key_gate([this]() {
        return proj_name_input_ && proj_name_input_->is_focused();
    });
    canvas_.set_on_change([this] {
        save_project(true);
        refresh_box_list();
        if (canvas_.current_image() >= 0) refresh_image_item(canvas_.current_image());
        refresh_status();
    });
    canvas_.set_on_select([this](int) { refresh_box_list(); });
    canvas_.set_on_zoom([this](float) { refresh_status(); });
    canvas_.set_on_cursor([this](int x, int y) {
        cursor_x_ = x;
        cursor_y_ = y;
        refresh_status();
    });
    canvas_.set_on_create_label([this]() -> int {
        if (!proj_.labels.empty()) return current_label_;
        int id = proj_.add_label("目标" + std::to_string(proj_.labels.size() + 1));
        set_current_label(id);
        save_project(true);
        set_status("已自动创建标签「" + proj_.label_name(id) + "」，可在右侧管理");
        return id;
    });
    canvas_.set_on_key([this](ui::ui_event& e) { return handle_shortcut(e); });
    canvas_.set_on_context_menu([this](int idx, int x, int y) { show_context_menu(idx, x, y); });
    canvas_.set_on_point_context_menu(
        [this](int idx, int pt, int x, int y) { show_point_context_menu(idx, pt, x, y); });
    canvas_.set_on_message([this](const std::string& s) { set_status(s); });

    // 覆盖层
    build_start_overlay();
    build_menu_overlay();
    build_assist_overlay();
    build_model_dialog();
    build_label_dialog();
    build_export_dialog();
    build_context_menu();
    build_point_context_menu();
    build_tool_dropdown();
    build_split_dropdown();

    // 【关键】覆盖层控件创建后默认可见，必须先全部隐藏，
    // 否则启动时开始页/菜单/标签/导出四层叠在一起（初始界面错误）
    hide_overlay(menu_ov_);
    hide_overlay(assist_ov_);
    hide_overlay(model_ov_);
    hide_overlay(label_ov_);
    hide_overlay(export_ov_);
    hide_overlay(ctx_ov_);
    hide_overlay(pt_ctx_ov_);
    hide_overlay(tool_ov_);
    hide_overlay(split_ov_);
    update_tool_buttons();

    // 初始布局 + resize 钩子
    relayout_all(width_, height_);
    sc.add_declarative_relayout(this, [this](int w, int h) {
        width_ = w;
        height_ = h;
        relayout_all(width_, height_);
    });

    // 启动：命令行给了 .json 数据集文件就直接打开数据集，
    // 给了目录就加载图片集，否则显示开始页（模态）
    if (startup_folder && *startup_folder) {
        std::string arg = startup_folder;
        bool is_json = false;
        if (arg.size() > 5) {
            std::string ext = arg.substr(arg.size() - 5);
            for (auto& c : ext) c = (char)std::tolower((unsigned char)c);
            is_json = (ext == ".json");
        }
        if (is_json) {
            if (!open_dataset_file(arg)) show_overlay(start_ov_);
        } else {
            load_folder(startup_folder);
            if (proj_.images.empty()) {
                show_overlay(start_ov_);
                set_status("目录中没有可标注的图片");
            }
        }
    } else {
        show_overlay(start_ov_);
        set_status("请先打开图片集");
    }
    return true;
}

void app::run() {
    auto& wm = ui::window_manager::get();
    auto last = std::chrono::high_resolution_clock::now();
    while (true) {
        wm.process_events();
        if (wm.window_count() == 0) break;
        auto now = std::chrono::high_resolution_clock::now();
        float dt = std::chrono::duration<float>(now - last).count();
        last = now;
        wm.update(dt);
        wm.render_all();
        SDL_Delay(1);
    }
    // 退出序列：字体/纹理的析构依赖 SDL 子系统仍存活，必须先于
    // shutdown_all（其内部会销毁渲染器与 TTF）释放，否则退出段 use-after-free
    assist_model_.unload();
    ui::font_manager::instance().clear();
    canvas_.release_textures();
    wm.shutdown_all();
}

// ============================================================================
// 主界面构建
// ============================================================================
void app::build_menubar() {
    auto& sc = ui::window_manager::get().get_window(wid_).get_scene();

    menubar_bg_ = sc.add_control_model<panel>();
    menubar_bg_->set_background_color(color::from_hex(theme::surface));
    main_controls_.push_back(menubar_bg_);

    auto* title = sc.add_control_model<label>();
    title->set_text("数据集标注工具");
    title->set_font_size(13);
    title->set_text_color(color::from_hex(theme::text_2));
    main_controls_.push_back(title);
    app_title_ = title;

    menu_btn_ = sc.add_control_model<button>();
    menu_btn_->set_text("操作");
    style_flat_button(menu_btn_, theme::surface, theme::surface_2, theme::text, 13);
    menu_btn_->on_click([this] {
        if (menu_ov_.visible) hide_overlay(menu_ov_);
        else { hide_all_overlays(); show_overlay(menu_ov_); }
    });
    main_controls_.push_back(menu_btn_);

    // 辅助（模型辅助）：位于「操作」右侧，下拉为 加载模型 / 切换照片后立刻标注
    assist_btn_ = sc.add_control_model<button>();
    assist_btn_->set_text("辅助");
    style_flat_button(assist_btn_, theme::surface, theme::surface_2, theme::text, 13);
    assist_btn_->on_click([this] {
        if (assist_ov_.visible) { hide_overlay(assist_ov_); return; }
        hide_all_overlays();
        if (assist_auto_item_) {
            assist_auto_item_->set_text(assist_auto_ ? "切换照片后立刻标注：开"
                                                     : "切换照片后立刻标注：关");
        }
        show_overlay(assist_ov_);
    });
    main_controls_.push_back(assist_btn_);

    proj_name_input_ = sc.add_control_model<text_input>();
    proj_name_input_->set_text(proj_.name);
    proj_name_input_->set_placeholder("项目名称（可编辑）");
    proj_name_input_->set_font_size(12);
    proj_name_input_->set_on_change([this](const std::string& s) {
        proj_.name = s;
    });
    proj_name_input_->set_on_submit([this](const std::string& s) {
        proj_.name = s.empty() ? "未命名数据集" : s;
        save_project(true);
    });
    main_controls_.push_back(proj_name_input_);

    save_btn_ = sc.add_control_model<button>();
    save_btn_->set_text("保存");
    style_outline_button(save_btn_, theme::border_light, theme::text, 12);
    save_btn_->on_click([this] { save_project(false); });
    main_controls_.push_back(save_btn_);

    export_btn_ = sc.add_control_model<button>();
    export_btn_->set_text("导出标注");
    style_primary_button(export_btn_);
    export_btn_->on_click([this] { open_export_dialog(); });
    main_controls_.push_back(export_btn_);
}

void app::build_rail() {
    auto& sc = ui::window_manager::get().get_window(wid_).get_scene();

    rail_bg_ = sc.add_control_model<panel>();
    rail_bg_->set_background_color(color::from_hex(theme::surface));
    main_controls_.push_back(rail_bg_);

    auto make = [&](const char* text, std::function<void()> act) {
        auto* b = sc.add_control_model<button>();
        b->set_text(text);
        style_flat_button(b, theme::surface, theme::surface_2, theme::text_2, 11);
        b->on_click(std::move(act));
        main_controls_.push_back(b);
        return b;
    };
    rail_open_   = make("打开", [this] { open_folder(); });
    rail_import_ = make("导入", [this] { import_annotations(); });
    rail_labels_ = make("标签", [this] { open_label_dialog(false); });
    rail_export_ = make("导出", [this] { open_export_dialog(); });
    rail_save_   = make("保存", [this] { save_project(false); });
}

void app::build_left_list() {
    auto& sc = ui::window_manager::get().get_window(wid_).get_scene();

    list_hdr_ = sc.add_control_model<label>();
    list_hdr_->set_text("图像列表");
    list_hdr_->set_font_size(12);
    list_hdr_->set_text_color(color::from_hex(theme::text_2));
    main_controls_.push_back(list_hdr_);

    img_list_ = sc.add_control_model<scroll_list>();
    img_list_->set_on_select([this](int idx) { set_current_image(idx); });
    main_controls_.push_back(img_list_);
}

void app::build_right_panel() {
    auto& sc = ui::window_manager::get().get_window(wid_).get_scene();

    right_bg_ = sc.add_control_model<panel>();
    right_bg_->set_background_color(color::from_hex(theme::surface));
    main_controls_.push_back(right_bg_);

    tool_hdr_ = sc.add_control_model<label>();
    tool_hdr_->set_text("标注工具");
    tool_hdr_->set_font_size(12);
    tool_hdr_->set_text_color(color::from_hex(theme::text_2));
    main_controls_.push_back(tool_hdr_);

    // 数据集划分切换：显示当前图/帧的 split，点击展开 train/val/test 菜单
    split_btn_ = sc.add_control_model<button>();
    split_btn_->set_text("划分：train ▼");
    style_outline_button(split_btn_, theme::border_light, theme::text, 12);
    split_btn_->on_click([this] {
        if (split_ov_.visible) hide_overlay(split_ov_);
        else open_split_dropdown(split_btn_->get_bounds().x, split_btn_->get_bounds().y);
    });
    main_controls_.push_back(split_btn_);

    // 框 / 点分体按钮：主区点击=应用上一次选择的子型，右侧 ^=展开菜单（下拉/上拉）
    auto make_split = [&](button*& main_btn, button*& arrow_btn,
                          std::function<void()> on_main) {
        main_btn = sc.add_control_model<button>();
        style_flat_button(main_btn, theme::accent_bg, theme::accent_bg, theme::accent, 12);
        main_btn->on_click(std::move(on_main));
        main_controls_.push_back(main_btn);

        arrow_btn = sc.add_control_model<button>();
        arrow_btn->set_text("▼");
        style_flat_button(arrow_btn, theme::surface_2, theme::border_c, theme::text_2, 11);
        main_controls_.push_back(arrow_btn);
    };
    make_split(box_tool_btn_, box_tool_arrow_, [this] { activate_box_tool(); });
    make_split(point_tool_btn_, point_tool_arrow_, [this] { activate_point_tool(); });
    box_tool_arrow_->on_click([this] {
        if (tool_ov_.visible && tool_drop_kind_ == 0) hide_overlay(tool_ov_);
        else open_tool_dropdown(0, box_tool_arrow_->get_bounds().x, box_tool_arrow_->get_bounds().y);
    });
    point_tool_arrow_->on_click([this] {
        if (tool_ov_.visible && tool_drop_kind_ == 1) hide_overlay(tool_ov_);
        else open_tool_dropdown(1, point_tool_arrow_->get_bounds().x, point_tool_arrow_->get_bounds().y);
    });

    // 辅助标注：位于关键点（点工具）按钮下方；模型开关为关闭时用按钮或 H 键触发
    assist_run_btn_ = sc.add_control_model<button>();
    assist_run_btn_->set_text("辅助标注（H）");
    style_outline_button(assist_run_btn_, theme::accent, theme::accent, 12);
    assist_run_btn_->on_click([this] { run_assist_annotation(); });
    main_controls_.push_back(assist_run_btn_);

    tool_hint_lbl_ = sc.add_control_model<label>();
    tool_hint_lbl_->set_text("快捷键 W=框 P=点 H=辅助；点工具下 Delete 删点");
    tool_hint_lbl_->set_font_size(11);
    tool_hint_lbl_->set_text_color(color::from_hex(theme::text_3));
    tool_hint_lbl_->set_background_color(color(0, 0, 0, 0));
    main_controls_.push_back(tool_hint_lbl_);

    cur_label_lbl_ = sc.add_control_model<label>();
    cur_label_lbl_->set_text("当前标签：未选择");
    cur_label_lbl_->set_font_size(12);
    cur_label_lbl_->set_text_color(color::from_hex(theme::text_2));
    main_controls_.push_back(cur_label_lbl_);

    label_list_ = sc.add_control_model<scroll_list>();
    label_list_->set_on_select([this](int idx) {
        if (idx < 0 || idx >= (int)proj_.labels.size()) return;
        // 显示与绘制统一走 set_current_label：避免切换后显示 a 但画出 b。
        set_current_label(proj_.labels[idx].id);
    });
    main_controls_.push_back(label_list_);

    add_label_btn_ = sc.add_control_model<button>();
    add_label_btn_->set_text("+ 添加标签");
    style_outline_button(add_label_btn_, theme::border_light, theme::text, 12);
    add_label_btn_->on_click([this] { open_label_dialog(false); });
    main_controls_.push_back(add_label_btn_);

    manage_label_btn_ = sc.add_control_model<button>();
    manage_label_btn_->set_text("管理标签");
    style_outline_button(manage_label_btn_, theme::border_light, theme::text, 12);
    manage_label_btn_->on_click([this] { open_label_dialog(false); });
    main_controls_.push_back(manage_label_btn_);

    boxes_hdr_ = sc.add_control_model<label>();
    boxes_hdr_->set_text("当前图像标注");
    boxes_hdr_->set_font_size(12);
    boxes_hdr_->set_text_color(color::from_hex(theme::text_2));
    main_controls_.push_back(boxes_hdr_);

    box_list_ = sc.add_control_model<scroll_list>();
    box_list_->set_on_select([this](int idx) {
        if (idx < 0) return;
        const auto* rec = current_record();
        if (rec && idx < (int)rec->boxes.size()) canvas_.select_box(idx);
    });
    main_controls_.push_back(box_list_);

    del_box_btn_ = sc.add_control_model<button>();
    del_box_btn_->set_text("删除选中");
    style_outline_button(del_box_btn_, theme::danger, theme::danger, 12);
    del_box_btn_->on_click([this] { canvas_.delete_selected(); });
    main_controls_.push_back(del_box_btn_);
}

void app::build_statusbar() {
    auto& sc = ui::window_manager::get().get_window(wid_).get_scene();

    status_bg_ = sc.add_control_model<panel>();
    status_bg_->set_background_color(color::from_hex(theme::surface));
    main_controls_.push_back(status_bg_);

    prev_btn_ = sc.add_control_model<button>();
    prev_btn_->set_text("<");
    style_flat_button(prev_btn_, theme::surface, theme::surface_2, theme::text_2, 13);
    prev_btn_->on_click([this] {
        if (canvas_.current_image() > 0) set_current_image(canvas_.current_image() - 1);
    });
    main_controls_.push_back(prev_btn_);

    next_btn_ = sc.add_control_model<button>();
    next_btn_->set_text(">");
    style_flat_button(next_btn_, theme::surface, theme::surface_2, theme::text_2, 13);
    next_btn_->on_click([this] {
        if (canvas_.current_image() + 1 < (int)proj_.images.size())
            set_current_image(canvas_.current_image() + 1);
    });
    main_controls_.push_back(next_btn_);

    file_lbl_ = sc.add_control_model<label>();
    file_lbl_->set_text("未选择图像");
    file_lbl_->set_font_size(12);
    file_lbl_->set_text_color(color::from_hex(theme::text));
    main_controls_.push_back(file_lbl_);

    info_lbl_ = sc.add_control_model<label>();
    info_lbl_->set_text("");
    info_lbl_->set_font_size(12);
    info_lbl_->set_text_color(color::from_hex(theme::text_3));
    main_controls_.push_back(info_lbl_);

    msg_lbl_ = sc.add_control_model<label>();
    msg_lbl_->set_text("");
    msg_lbl_->set_font_size(12);
    msg_lbl_->set_text_color(color::from_hex(theme::accent));
    main_controls_.push_back(msg_lbl_);
}

// ============================================================================
// 覆盖层构建
// ============================================================================
void app::build_start_overlay() {
    auto& sc = ui::window_manager::get().get_window(wid_).get_scene();
    add_overlay_scrim(sc, start_ov_);

    auto* card = sc.add_control_model<panel>();
    card->set_background_color(color::from_hex(theme::surface));
    card->set_border_color(color::from_hex(theme::border_c));
    card->set_border_width(1);
    card->set_border_radius(8);
    start_ov_.widgets.push_back(card);
    start_card_ = card;

    start_title_ = sc.add_control_model<label>();
    start_title_->set_text("数据集标注工具");
    start_title_->set_font_size(18);
    start_title_->set_text_color(color::from_hex(theme::text));
    start_ov_.widgets.push_back(start_title_);

    // 虚线感用描边矩形表达（拖放提示区）
    start_zone_ = sc.add_control_model<panel>();
    start_zone_->set_background_color(color::from_hex(theme::surface_2));
    start_zone_->set_border_color(color::from_hex(theme::accent));
    start_zone_->set_border_width(1);
    start_zone_->set_border_radius(6);
    start_ov_.widgets.push_back(start_zone_);

    start_hint_ = sc.add_control_model<label>();
    start_hint_->set_text("点击下方按钮打开图片文件夹或已有数据集，开始标注");
    start_hint_->set_font_size(13);
    start_hint_->set_text_color(color::from_hex(theme::text_2));
    start_hint_->set_background_color(color(0, 0, 0, 0));   // 透明底，避免色条
    start_ov_.widgets.push_back(start_hint_);

    start_hint2_ = sc.add_control_model<label>();
    start_hint2_->set_text("支持 jpg / png / bmp / webp；标注自动保存，可导入/导出 DSWY");
    start_hint2_->set_font_size(11);
    start_hint2_->set_text_color(color::from_hex(theme::text_3));
    start_hint2_->set_background_color(color(0, 0, 0, 0));
    start_ov_.widgets.push_back(start_hint2_);

    start_open_dir_btn_ = sc.add_control_model<button>();
    start_open_dir_btn_->set_text("打开图片文件夹");
    style_primary_button(start_open_dir_btn_);
    start_open_dir_btn_->on_click([this] {
        hide_overlay(start_ov_);
        open_folder();
        if (proj_.images.empty()) show_overlay(start_ov_);
    });
    start_ov_.widgets.push_back(start_open_dir_btn_);

    start_open_files_btn_ = sc.add_control_model<button>();
    start_open_files_btn_->set_text("选择图片文件");
    style_outline_button(start_open_files_btn_, theme::border_light, theme::text, 12);
    start_open_files_btn_->on_click([this] {
        hide_overlay(start_ov_);
        open_image_files();
        if (proj_.images.empty()) show_overlay(start_ov_);
    });
    start_ov_.widgets.push_back(start_open_files_btn_);

    start_open_set_btn_ = sc.add_control_model<button>();
    start_open_set_btn_->set_text("打开数据集");
    style_outline_button(start_open_set_btn_, theme::border_light, theme::text, 12);
    start_open_set_btn_->on_click([this] {
        hide_overlay(start_ov_);
        open_dataset();
        if (proj_.images.empty()) show_overlay(start_ov_);
    });
    start_ov_.widgets.push_back(start_open_set_btn_);

    // 开始页不提供「点击外部关闭」：点外部无操作
    add_overlay_sink(sc, start_ov_, nullptr);
}

void app::build_menu_overlay() {
    auto& sc = ui::window_manager::get().get_window(wid_).get_scene();
    // 轻量叠加不挂 scrim 遮罩：panel 将 alpha==0 视为“未设置”并回填不透明主题色，
    // 整窗 scrim 会把主界面盖死（弹层看起来像单独一页）。背景可辨识由主界面
    // 自身渲染保证，事件兜底（点外部/ESC 关闭）交给 sink。

    auto* card = sc.add_control_model<panel>();
    card->set_background_color(color::from_hex(theme::surface_2));
    card->set_border_color(color::from_hex(theme::border_c));
    card->set_border_width(1);
    card->set_border_radius(6);
    menu_ov_.widgets.push_back(card);
    menu_card_ = card;

    struct item { const char* text; std::function<void()> act; };
    const item items[] = {
        {"打开图片文件夹", [this] { open_folder(); }},
        {"选择图片文件", [this] { open_image_files(); }},
        {"打开数据集（DSWY）", [this] { open_dataset(); }},
        {"编辑标签", [this] { open_label_dialog(false); }},
        {"导入标注", [this] { import_annotations(); }},
        {"导出标注", [this] { open_export_dialog(); }},
        {"保存标注 (Ctrl+S)", [this] { save_project(false); }},
    };
    for (const auto& it : items) {
        auto* b = sc.add_control_model<button>();
        b->set_text(it.text);
        style_flat_button(b, theme::surface_2, theme::border_c, theme::text, 12);
        auto act = it.act;
        b->on_click([this, act] {
            hide_overlay(menu_ov_);
            act();
        });
        menu_items_.push_back(b);
        menu_ov_.widgets.push_back(b);
    }

    add_overlay_sink(sc, menu_ov_, [this] { hide_overlay(menu_ov_); });
}

void app::build_assist_overlay() {
    auto& sc = ui::window_manager::get().get_window(wid_).get_scene();

    auto* card = sc.add_control_model<panel>();
    card->set_background_color(color::from_hex(theme::surface_2));
    card->set_border_color(color::from_hex(theme::border_c));
    card->set_border_width(1);
    card->set_border_radius(6);
    assist_ov_.widgets.push_back(card);
    assist_card_ = card;

    assist_load_item_ = sc.add_control_model<button>();
    assist_load_item_->set_text("加载模型…");
    style_flat_button(assist_load_item_, theme::surface_2, theme::border_c, theme::text, 12);
    assist_load_item_->on_click([this] {
        hide_overlay(assist_ov_);
        open_model_dialog();
    });
    assist_ov_.widgets.push_back(assist_load_item_);

    assist_auto_item_ = sc.add_control_model<button>();
    assist_auto_item_->set_text("切换照片后立刻标注：关");
    style_flat_button(assist_auto_item_, theme::surface_2, theme::border_c, theme::text, 12);
    assist_auto_item_->on_click([this] {
        assist_auto_ = !assist_auto_;
        assist_auto_item_->set_text(assist_auto_ ? "切换照片后立刻标注：开"
                                                 : "切换照片后立刻标注：关");
        hide_overlay(assist_ov_);
        set_status(assist_auto_ ? "已开启：切换照片后立刻辅助标注"
                                : "已关闭：使用 辅助标注 按钮或 H 键触发");
    });
    assist_ov_.widgets.push_back(assist_auto_item_);

    add_overlay_sink(sc, assist_ov_, [this] { hide_overlay(assist_ov_); });
}

void app::build_model_dialog() {
    auto& sc = ui::window_manager::get().get_window(wid_).get_scene();
    add_overlay_scrim(sc, model_ov_);

    auto* card = sc.add_control_model<panel>();
    card->set_background_color(color::from_hex(theme::surface));
    card->set_border_color(color::from_hex(theme::border_c));
    card->set_border_width(1);
    card->set_border_radius(8);
    model_ov_.widgets.push_back(card);
    model_card_ = card;

    model_dlg_title_ = sc.add_control_model<label>();
    model_dlg_title_->set_text("加载模型");
    model_dlg_title_->set_font_size(16);
    model_dlg_title_->set_text_color(color::from_hex(theme::text));
    model_ov_.widgets.push_back(model_dlg_title_);

    model_dlg_desc_ = sc.add_control_model<label>();
    model_dlg_desc_->set_text("模型目录：程序目录/res/models 与 ../model/res/models");
    model_dlg_desc_->set_font_size(12);
    model_dlg_desc_->set_text_color(color::from_hex(theme::text_2));
    model_ov_.widgets.push_back(model_dlg_desc_);

    model_list_ = sc.add_control_model<scroll_list>();
    model_ov_.widgets.push_back(model_list_);

    model_dlg_hint_ = sc.add_control_model<label>();
    model_dlg_hint_->set_text("当前模型：未加载");
    model_dlg_hint_->set_font_size(11);
    model_dlg_hint_->set_text_color(color::from_hex(theme::text_3));
    model_ov_.widgets.push_back(model_dlg_hint_);

    model_cancel_btn_ = sc.add_control_model<button>();
    model_cancel_btn_->set_text("取消");
    style_outline_button(model_cancel_btn_, theme::border_light, theme::text, 12);
    model_cancel_btn_->on_click([this] { hide_overlay(model_ov_); });
    model_ov_.widgets.push_back(model_cancel_btn_);

    model_load_btn_ = sc.add_control_model<button>();
    model_load_btn_->set_text("加载选中");
    style_primary_button(model_load_btn_);
    model_load_btn_->on_click([this] { load_selected_model(); });
    model_ov_.widgets.push_back(model_load_btn_);

    add_overlay_sink(sc, model_ov_, [this] { hide_overlay(model_ov_); });
}

void app::build_label_dialog() {
    auto& sc = ui::window_manager::get().get_window(wid_).get_scene();
    add_overlay_scrim(sc, label_ov_);

    auto* card = sc.add_control_model<panel>();
    card->set_background_color(color::from_hex(theme::surface));
    card->set_border_color(color::from_hex(theme::border_c));
    card->set_border_width(1);
    card->set_border_radius(8);
    label_ov_.widgets.push_back(card);
    label_card_ = card;

    label_dlg_title_ = sc.add_control_model<label>();
    label_dlg_title_->set_text("创建标签");
    label_dlg_title_->set_font_size(16);
    label_dlg_title_->set_text_color(color::from_hex(theme::text));
    label_ov_.widgets.push_back(label_dlg_title_);

    label_dlg_desc_ = sc.add_control_model<label>();
    label_dlg_desc_->set_text("创建一组要分配给目标对象的标签，也可以跳过此步并随时定义标签名。");
    label_dlg_desc_->set_font_size(12);
    label_dlg_desc_->set_text_color(color::from_hex(theme::text_2));
    label_ov_.widgets.push_back(label_dlg_desc_);

    label_name_input_ = sc.add_control_model<text_input>();
    label_name_input_->set_placeholder("输入标签名，如：猫、车辆、缺陷…");
    label_name_input_->set_font_size(12);
    label_ov_.widgets.push_back(label_name_input_);

    label_add_btn_ = sc.add_control_model<button>();
    label_add_btn_->set_text("添加");
    style_primary_button(label_add_btn_);
    label_add_btn_->on_click([this] {
        std::string name = label_name_input_->get_text();
        if (name.empty()) {
            set_status("请输入标签名");
            return;
        }
        int id = proj_.add_label(name);
        set_current_label(id);
        label_name_input_->set_text("");
        refresh_box_list();
        save_project(true);
        set_status("已添加标签「" + name + "」");
    });
    label_ov_.widgets.push_back(label_add_btn_);

    label_dlg_list_ = sc.add_control_model<scroll_list>();
    label_ov_.widgets.push_back(label_dlg_list_);

    label_load_btn_ = sc.add_control_model<button>();
    label_load_btn_->set_text("从文件加载标签");
    style_primary_button(label_load_btn_);
    label_load_btn_->on_click([this] { load_labels_from_file(); });
    label_ov_.widgets.push_back(label_load_btn_);

    label_del_btn_ = sc.add_control_model<button>();
    label_del_btn_->set_text("删除选中");
    style_outline_button(label_del_btn_, theme::danger, theme::danger, 12);
    label_del_btn_->on_click([this] {
        int idx = label_dlg_list_->get_selected_index();
        if (idx < 0 || idx >= (int)proj_.labels.size()) {
            set_status("请先在列表中选择标签");
            return;
        }
        int id = proj_.labels[idx].id;
        proj_.remove_label(id);
        if (current_label_ == id)
            set_current_label(proj_.labels.empty() ? -1 : proj_.labels[0].id);
        else
            refresh_label_list();
        refresh_box_list();
        save_project(true);
    });
    label_ov_.widgets.push_back(label_del_btn_);

    label_done_btn_ = sc.add_control_model<button>();
    label_done_btn_->set_text("开始项目");
    style_outline_button(label_done_btn_, theme::accent, theme::accent, 12);
    label_done_btn_->on_click([this] {
        hide_overlay(label_ov_);
        if (current_label_ < 0 && !proj_.labels.empty())
            set_current_label(proj_.labels[0].id);
        set_status(label_dialog_first_run_ ? "项目就绪，开始标注" : "标签已更新");
    });
    label_ov_.widgets.push_back(label_done_btn_);

    add_overlay_sink(sc, label_ov_, [this] { hide_overlay(label_ov_); });
}

void app::build_export_dialog() {
    auto& sc = ui::window_manager::get().get_window(wid_).get_scene();
    add_overlay_scrim(sc, export_ov_);

    auto* card = sc.add_control_model<panel>();
    card->set_background_color(color::from_hex(theme::surface));
    card->set_border_color(color::from_hex(theme::border_c));
    card->set_border_width(1);
    card->set_border_radius(8);
    export_ov_.widgets.push_back(card);
    export_card_ = card;

    export_dlg_title_ = sc.add_control_model<label>();
    export_dlg_title_->set_text("导出标注");
    export_dlg_title_->set_font_size(16);
    export_dlg_title_->set_text_color(color::from_hex(theme::text));
    export_ov_.widgets.push_back(export_dlg_title_);

    export_dlg_desc_ = sc.add_control_model<label>();
    export_dlg_desc_->set_text("选择导出标注时要使用的标注类型和文件格式。");
    export_dlg_desc_->set_font_size(12);
    export_dlg_desc_->set_text_color(color::from_hex(theme::text_2));
    export_ov_.widgets.push_back(export_dlg_desc_);

    // 数据集名称：导出前必填（输出目录按名称生成）
    export_name_lbl_ = sc.add_control_model<label>();
    export_name_lbl_->set_text("数据集名称（必填）");
    export_name_lbl_->set_font_size(12);
    export_name_lbl_->set_text_color(color::from_hex(theme::text));
    export_ov_.widgets.push_back(export_name_lbl_);

    export_name_input_ = sc.add_control_model<text_input>();
    export_name_input_->set_placeholder("导出前请先为数据集命名");
    export_name_input_->set_font_size(12);
    export_ov_.widgets.push_back(export_name_input_);

    export_out_lbl_ = sc.add_control_model<label>();
    export_out_lbl_->set_text("输出位置：程序目录\\数据集\\<数据集名称>\\");
    export_out_lbl_->set_font_size(11);
    export_out_lbl_->set_text_color(color::from_hex(theme::text_3));
    export_ov_.widgets.push_back(export_out_lbl_);

    // 左侧工具轨（矩形可用，其余为预留扩展位）
    const char* glyphs[4] = {"矩", "点", "线", "面"};
    for (int i = 0; i < 4; ++i) {
        auto* b = sc.add_control_model<button>();
        b->set_text(glyphs[i]);
        if (i == 0) style_flat_button(b, theme::surface_2, theme::surface_2, theme::text, 13);
        else {
            style_flat_button(b, theme::surface, theme::surface, theme::text_3, 13);
            b->set_enabled(false);
        }
        export_type_btns_.push_back(b);
        export_ov_.widgets.push_back(b);
    }

    // 格式复选框：按导出器注册表动态生成（【扩展口】新格式自动出现）
    for (const auto& exp_item : anno::exp::registry::get().list()) {
        auto* cb = sc.add_control_model<checkbox>();
        cb->set_text(exp_item->name());
        cb->set_checked(true);
        export_checks_.push_back(cb);
        export_ov_.widgets.push_back(cb);

        auto* desc = sc.add_control_model<label>();
        desc->set_text(exp_item->description());
        desc->set_font_size(11);
        desc->set_text_color(color::from_hex(theme::text_3));
        export_extra_lbls_.push_back(desc);
        export_ov_.widgets.push_back(desc);
    }

    // coco-pose v 映射反转：默认准确=1/遮挡=2（当前框架约定），勾选后=准确2/遮挡1
    export_v_invert_check_ = sc.add_control_model<checkbox>();
    export_v_invert_check_->set_text(
        "DSWY v 映射反转（默认：准确点=1、遮挡点=2；勾选：准确点=2、遮挡点=1）");
    export_v_invert_check_->set_checked(false);
    export_ov_.widgets.push_back(export_v_invert_check_);

    export_cancel_btn_ = sc.add_control_model<button>();
    export_cancel_btn_->set_text("取消");
    style_outline_button(export_cancel_btn_, theme::border_light, theme::text, 12);
    export_cancel_btn_->on_click([this] { hide_overlay(export_ov_); });
    export_ov_.widgets.push_back(export_cancel_btn_);

    export_ok_btn_ = sc.add_control_model<button>();
    export_ok_btn_->set_text("导出");
    style_primary_button(export_ok_btn_);
    export_ok_btn_->on_click([this] { do_export(); });
    export_ov_.widgets.push_back(export_ok_btn_);

    add_overlay_sink(sc, export_ov_, [this] { hide_overlay(export_ov_); });
}

void app::build_context_menu() {
    auto& sc = ui::window_manager::get().get_window(wid_).get_scene();
    // 同为轻量叠加，不挂 scrim（panel 默认 bounds 为 (0,0,200,300)，
    // 未布局的 scrim 会在左上角渲染出一块多余的面板）

    auto* card = sc.add_control_model<panel>();
    card->set_background_color(color::from_hex(theme::surface_2));
    card->set_border_color(color::from_hex(theme::border_c));
    card->set_border_width(1);
    card->set_border_radius(6);
    ctx_ov_.widgets.push_back(card);
    ctx_card_ = card;

    auto make_item = [&](const char* text, std::uint32_t text_c,
                         std::function<void()> act) {
        auto* b = sc.add_control_model<button>();
        b->set_text(text);
        style_flat_button(b, theme::surface_2, theme::border_c, text_c, 12);
        b->on_click(std::move(act));
        ctx_ov_.widgets.push_back(b);
        return b;
    };

    ctx_relabel_btn_ = make_item("改为当前标签", theme::text, [this] {
        hide_overlay(ctx_ov_);
        if (ctx_box_ >= 0 && current_label_ >= 0)
            canvas_.set_box_label(ctx_box_, current_label_);
    });

    ctx_kind_btn_ = make_item("转为保护框", theme::text, [this] {
        hide_overlay(ctx_ov_);
        if (ctx_box_ >= 0) canvas_.toggle_box_kind(ctx_box_);
    });

    // 点相关操作已迁到关键点自己的右键菜单（画布上直接右键点），
    // 框菜单只保留框级操作
    ctx_dup_btn_ = make_item("复制标注框", theme::text, [this] {
        hide_overlay(ctx_ov_);
        if (ctx_box_ >= 0) canvas_.duplicate_box(ctx_box_);
    });

    ctx_del_btn_ = make_item("删除标注框", theme::danger, [this] {
        hide_overlay(ctx_ov_);
        canvas_.delete_selected();
    });

    ctx_cancel_btn_ = make_item("取消", theme::text_2, [this] { hide_overlay(ctx_ov_); });

    add_overlay_sink(sc, ctx_ov_, [this] { hide_overlay(ctx_ov_); });
}

void app::build_point_context_menu() {
    auto& sc = ui::window_manager::get().get_window(wid_).get_scene();
    // 关键点右键菜单（轻量叠加，同框菜单：不挂 scrim，sink 兜底）

    auto* card = sc.add_control_model<panel>();
    card->set_background_color(color::from_hex(theme::surface_2));
    card->set_border_color(color::from_hex(theme::border_c));
    card->set_border_width(1);
    card->set_border_radius(6);
    pt_ctx_ov_.widgets.push_back(card);
    pt_ctx_card_ = card;

    auto make_item = [&](const char* text, std::uint32_t text_c,
                         std::function<void()> act) {
        auto* b = sc.add_control_model<button>();
        b->set_text(text);
        style_flat_button(b, theme::surface_2, theme::border_c, text_c, 12);
        b->on_click(std::move(act));
        pt_ctx_ov_.widgets.push_back(b);
        return b;
    };

    pt_ctx_kind_btn_ = make_item("切换精度（准确↔遮挡）", theme::text, [this] {
        hide_overlay(pt_ctx_ov_);
        if (pt_ctx_box_ >= 0 && pt_ctx_pt_ >= 0)
            canvas_.toggle_point_kind(pt_ctx_box_, pt_ctx_pt_);
    });

    pt_ctx_role_btn_ = make_item("切换归属（附属↔普通）", theme::text, [this] {
        hide_overlay(pt_ctx_ov_);
        if (pt_ctx_box_ >= 0 && pt_ctx_pt_ >= 0)
            canvas_.toggle_point_role(pt_ctx_box_, pt_ctx_pt_);
    });

    pt_ctx_del_btn_ = make_item("删除该关键点", theme::danger, [this] {
        hide_overlay(pt_ctx_ov_);
        if (pt_ctx_box_ >= 0 && pt_ctx_pt_ >= 0)
            canvas_.delete_point(pt_ctx_box_, pt_ctx_pt_);
    });

    pt_ctx_cancel_btn_ = make_item("取消", theme::text_2, [this] { hide_overlay(pt_ctx_ov_); });

    add_overlay_sink(sc, pt_ctx_ov_, [this] { hide_overlay(pt_ctx_ov_); });
}

void app::build_tool_dropdown() {
    auto& sc = ui::window_manager::get().get_window(wid_).get_scene();
    // 轻量叠加（同操作菜单）：不挂 scrim，sink 兜底点击外部/ESC 关闭

    auto* card = sc.add_control_model<panel>();
    card->set_background_color(color::from_hex(theme::surface_2));
    card->set_border_color(color::from_hex(theme::border_c));
    card->set_border_width(1);
    card->set_border_radius(6);
    tool_ov_.widgets.push_back(card);
    tool_drop_card_ = card;

    // 框下拉用前 2 项；点下拉 4 项 = 归属（附属/普通）× 精度（准确/遮挡）
    for (int i = 0; i < 4; ++i) {
        auto* b = sc.add_control_model<button>();
        style_flat_button(b, theme::surface_2, theme::border_c, theme::text, 12);
        b->on_click([this, i] {
            hide_overlay(tool_ov_);
            if (tool_drop_kind_ == 0) {
                canvas_.set_tool_box_kind(i == 0 ? anno::box_kind::normal
                                                : anno::box_kind::protected_box);
                activate_box_tool();
                set_status(i == 0 ? "框型：普通框（可打点）" : "框型：保护框（禁止打点）");
            } else {
                canvas_.set_tool_point_role(i < 2 ? anno::point_role::attached
                                                  : anno::point_role::normal);
                canvas_.set_tool_point_kind((i % 2) == 0 ? anno::point_kind::accurate
                                                        : anno::point_kind::occluded);
                activate_point_tool();
            }
        });
        tool_drop_items_.push_back(b);
        tool_ov_.widgets.push_back(b);
    }

    add_overlay_sink(sc, tool_ov_, [this] { hide_overlay(tool_ov_); });
}

void app::build_split_dropdown() {
    auto& sc = ui::window_manager::get().get_window(wid_).get_scene();
    // 数据集划分下拉（轻量叠加，同子型下拉：不挂 scrim，sink 兜底点击外部/ESC 关闭）

    auto* card = sc.add_control_model<panel>();
    card->set_background_color(color::from_hex(theme::surface_2));
    card->set_border_color(color::from_hex(theme::border_c));
    card->set_border_width(1);
    card->set_border_radius(6);
    split_ov_.widgets.push_back(card);
    split_drop_card_ = card;

    // train/val/test 三项：点击即写回当前图/帧的 image_record::split 并静默保存
    static const char* kSplitItems[3] = {"train（训练）", "val（验证）", "test（测试）"};
    static const char* kSplitValues[3] = {"train", "val", "test"};
    for (int i = 0; i < 3; ++i) {
        auto* b = sc.add_control_model<button>();
        style_flat_button(b, theme::surface_2, theme::border_c, theme::text, 12);
        b->on_click([this, i] {
            hide_overlay(split_ov_);
            set_current_split(kSplitValues[i]);
        });
        split_drop_items_.push_back(b);
        split_ov_.widgets.push_back(b);
    }

    add_overlay_sink(sc, split_ov_, [this] { hide_overlay(split_ov_); });
}

void app::open_split_dropdown(int anchor_x, int anchor_y) {
    split_drop_x_ = anchor_x;
    split_drop_y_ = anchor_y;
    const std::string cur = current_record() ? current_record()->split : "train";
    static const char* kSplitValues[3] = {"train", "val", "test"};
    for (int i = 0; i < (int)split_drop_items_.size(); ++i) {
        split_drop_items_[i]->set_text(std::string(kSplitValues[i]) +
                                       (kSplitValues[i] == cur ? "  ← 当前" : ""));
        split_drop_items_[i]->set_text_color(
            color::from_hex(kSplitValues[i] == cur ? theme::accent : theme::text));
    }
    hide_all_overlays();
    relayout_all(width_, height_);   // 按锚点计算下拉/上拉位置
    show_overlay(split_ov_);
}

void app::set_current_split(const std::string& split) {
    int cur = canvas_.current_image();
    if (cur < 0 || cur >= (int)proj_.images.size()) {
        set_status("请先选择一张图/帧再设置划分");
        return;
    }
    if (!proj_.set_image_split(cur, split)) return;
    // 划分变更属数据编辑，走既有静默自动保存链路写回 DSWY 的 images[].split。
    save_project(true);
    refresh_image_list();
    refresh_status();
    set_status("已把当前图/帧划分设为 " + split);
}

// ---- 工具激活：主按钮点击=应用“上一次选择”的子型 ----
void app::activate_box_tool() {
    canvas_.set_tool(tool_rect);
    update_tool_buttons();
    set_status(std::string("工具：框标注（") +
               (canvas_.tool_box_kind() == anno::box_kind::normal ? "普通框，可打点）"
                                                                  : "保护框，禁止打点）"));
}

void app::activate_point_tool() {
    canvas_.set_tool(tool_point);
    update_tool_buttons();
    bool attach = canvas_.tool_point_role() == anno::point_role::attached;
    set_status(std::string("工具：点标注（") + (attach ? "附属关键点·" : "普通关键点·") +
               (canvas_.tool_point_kind() == anno::point_kind::accurate ? "准确点，"
                                                                        : "遮挡点，") +
               (attach ? "跟随框，每框 1 个，DSWY 用）"
                       : "不限数量，YOLO 语义，导出待定）"));
}

void app::update_tool_buttons() {
    if (box_tool_btn_)
        box_tool_btn_->set_text(canvas_.tool_box_kind() == anno::box_kind::normal ? "普通框" : "保护框");
    if (point_tool_btn_) {
        bool attach = canvas_.tool_point_role() == anno::point_role::attached;
        point_tool_btn_->set_text(
            std::string(attach ? "附属·" : "普通·") +
            (canvas_.tool_point_kind() == anno::point_kind::accurate ? "准确点" : "遮挡点"));
    }
    bool box_on = canvas_.tool() == tool_rect;
    if (box_tool_btn_)
        style_flat_button(box_tool_btn_, box_on ? theme::accent_bg : theme::surface_2,
                          theme::accent_bg, box_on ? theme::accent : theme::text, 12);
    bool pt_on = canvas_.tool() == tool_point;
    if (point_tool_btn_)
        style_flat_button(point_tool_btn_, pt_on ? theme::accent_bg : theme::surface_2,
                          theme::accent_bg, pt_on ? theme::accent : theme::text, 12);
}

void app::open_tool_dropdown(int kind, int anchor_x, int anchor_y) {
    tool_drop_kind_ = kind;
    tool_drop_x_ = anchor_x;
    tool_drop_y_ = anchor_y;
    static const char* kBoxItems[2] = {"普通框（可打点）", "保护框（禁止打点）"};
    // 点类型 4 项：归属（附属/普通）× 精度（准确/遮挡）
    static const char* kPointItems[4] = {"附属点·准确（每框 1 个）", "附属点·遮挡（每框 1 个）",
                                         "普通点·准确（不限数量）", "普通点·遮挡（不限数量）"};
    tool_drop_count_ = (kind == 0) ? 2 : 4;
    int cur = 0;
    if (kind == 0) {
        cur = (int)canvas_.tool_box_kind();
    } else {
        cur = (canvas_.tool_point_role() == anno::point_role::attached ? 0 : 2) +
              (canvas_.tool_point_kind() == anno::point_kind::occluded ? 1 : 0);
    }
    for (int i = 0; i < (int)tool_drop_items_.size(); ++i) {
        if (kind == 0)
            tool_drop_items_[i]->set_text(i < 2 ? kBoxItems[i] : "");
        else
            tool_drop_items_[i]->set_text(kPointItems[i]);
        tool_drop_items_[i]->set_text_color(
            color::from_hex(i == cur ? theme::accent : theme::text));
    }
    hide_all_overlays();
    relayout_all(width_, height_);   // 按锚点计算下拉/上拉位置
    show_overlay(tool_ov_);
    // 框下拉只显示 2 项（后 2 项是点类型，需在 show_overlay 之后隐藏）
    for (int i = tool_drop_count_; i < (int)tool_drop_items_.size(); ++i)
        tool_drop_items_[i]->set_visible(kind == 1);
}

void app::show_point_context_menu(int box_idx, int pt_idx, int x, int y) {
    pt_ctx_box_ = box_idx;
    pt_ctx_pt_ = pt_idx;
    pt_ctx_x_ = x;
    pt_ctx_y_ = y;
    const auto* rec = current_record();
    const anno::keypoint* kp = nullptr;
    if (rec && box_idx >= 0 && box_idx < (int)rec->boxes.size() && pt_idx >= 0 &&
        pt_idx < (int)rec->boxes[box_idx].points.size())
        kp = &rec->boxes[box_idx].points[pt_idx];
    bool has_pt = kp != nullptr;
    if (pt_ctx_kind_btn_) {
        pt_ctx_kind_btn_->set_enabled(has_pt);
        std::string kind_txt = has_pt
                                   ? (kp->kind == anno::point_kind::accurate ? "准确点" : "遮挡点")
                                   : "?";
        pt_ctx_kind_btn_->set_text("切换精度（当前：" + kind_txt + "）");
    }
    if (pt_ctx_role_btn_) {
        pt_ctx_role_btn_->set_enabled(has_pt);
        std::string role_txt = has_pt
                                  ? (kp->role == anno::point_role::attached ? "附属点" : "普通点")
                                  : "?";
        pt_ctx_role_btn_->set_text("切换归属（当前：" + role_txt + "）");
    }
    if (pt_ctx_del_btn_) pt_ctx_del_btn_->set_enabled(has_pt);
    hide_all_overlays();
    relayout_all(width_, height_);   // 按弹出位置重排菜单卡片
    show_overlay(pt_ctx_ov_);
}

void app::show_context_menu(int box_idx, int x, int y) {
    ctx_box_ = box_idx;
    ctx_x_ = x;
    ctx_y_ = y;
    if (ctx_relabel_btn_) {
        if (current_label_ >= 0) {
            ctx_relabel_btn_->set_text("改为当前标签：" + proj_.label_name(current_label_));
            ctx_relabel_btn_->set_enabled(true);
        } else {
            ctx_relabel_btn_->set_text("改为当前标签（暂无标签）");
            ctx_relabel_btn_->set_enabled(false);
        }
    }
    if (ctx_kind_btn_) {
        bool normal = canvas_.box_kind_at(box_idx) == anno::box_kind::normal;
        ctx_kind_btn_->set_text(normal ? "转为保护框（禁止打点）" : "转为普通框（可打点）");
    }
    hide_all_overlays();
    relayout_all(width_, height_);   // 按弹出位置重排菜单卡片
    show_overlay(ctx_ov_);
}

// ============================================================================
// 覆盖层 / 模态管理
// ============================================================================
void app::show_overlay(overlay_ui& ov) {
    if (ov.scrim) ov.scrim->set_visible(true);
    for (auto* w : ov.widgets)
        if (w) w->set_visible(true);
    if (ov.sink) ov.sink->set_visible(true);
    ov.visible = true;
    set_main_enabled(false);
}

void app::hide_overlay(overlay_ui& ov) {
    if (ov.scrim) ov.scrim->set_visible(false);
    for (auto* w : ov.widgets)
        if (w) w->set_visible(false);
    if (ov.sink) ov.sink->set_visible(false);
    ov.visible = false;
    if (!start_ov_.visible && !menu_ov_.visible && !assist_ov_.visible &&
        !model_ov_.visible && !label_ov_.visible && !export_ov_.visible &&
        !ctx_ov_.visible && !pt_ctx_ov_.visible && !tool_ov_.visible &&
        !split_ov_.visible)
        set_main_enabled(true);
}

void app::hide_all_overlays() {
    if (menu_ov_.visible) hide_overlay(menu_ov_);
    if (assist_ov_.visible) hide_overlay(assist_ov_);
    if (model_ov_.visible) hide_overlay(model_ov_);
    if (label_ov_.visible) hide_overlay(label_ov_);
    if (export_ov_.visible) hide_overlay(export_ov_);
    if (ctx_ov_.visible) hide_overlay(ctx_ov_);
    if (pt_ctx_ov_.visible) hide_overlay(pt_ctx_ov_);
    if (tool_ov_.visible) hide_overlay(tool_ov_);
    if (split_ov_.visible) hide_overlay(split_ov_);
    // 开始页只有在已有图片时才允许隐藏
    if (start_ov_.visible && !proj_.images.empty()) hide_overlay(start_ov_);
}

void app::set_main_enabled(bool on) {
    for (auto* c : main_controls_)
        if (c) c->set_enabled(on);
    canvas_.set_enabled(on);
}

// ============================================================================
// 动作
// ============================================================================
void app::open_folder() {
    std::string dir = ui::file_dialog::select_folder("选择图片集文件夹");
    if (dir.empty()) return;
    load_folder(dir);
}

void app::load_folder(const std::string& dir) {
    std::string err;
    if (!proj_.load_image_dir(dir, &err)) {
        set_status("打开失败: " + err);
        return;
    }
    // 打开文件夹后补扫：load_image_dir 已收录图片，这里把目录内新增视频也补进列表。
    proj_.rescan_image_dir();
    // 已有标注则合并载入：优先 res/temp 工作文件，回退旧位置 <image_dir>/annotations.json
    anno::project tmp;
    bool loaded = tmp.load(proj_.working_file(), nullptr);
    if (!loaded) loaded = tmp.load(proj_.default_project_file(), nullptr);
    if (loaded) {
        proj_.labels = tmp.labels;
        if (!tmp.name.empty()) proj_.name = tmp.name;
        for (auto& img : proj_.images) {
            int j = tmp.find_image(img.file);
            if (j >= 0) {
                img.boxes = tmp.images[j].boxes;
                if (img.width == 0) {
                    img.width = tmp.images[j].width;
                    img.height = tmp.images[j].height;
                }
            }
        }
    }

    current_label_ = proj_.labels.empty() ? -1 : proj_.labels[0].id;
    proj_name_input_->set_text(proj_.name);
    canvas_.set_project(&proj_);
    canvas_.set_current_label(current_label_);
    refresh_image_list();
    refresh_label_list();
    if (!proj_.images.empty()) set_current_image(0);
    else { refresh_box_list(); refresh_status(); }

    hide_overlay(start_ov_);
    set_status("已加载 " + std::to_string(proj_.images.size()) + " 张图片，其中 " +
               std::to_string(proj_.annotated_count()) + " 张已有标注");

    // 首次使用：无标签时引导创建标签（对齐参考流程）
    if (proj_.labels.empty()) open_label_dialog(true);
}

void app::open_image_files() {
    ui::file_dialog_options opt;
    opt.title = "选择图片文件";
    opt.filters.push_back({"图片文件", "*.jpg;*.jpeg;*.png;*.bmp;*.webp;*.tif;*.tiff"});
    opt.filters.push_back({"所有文件", "*.*"});
    opt.allow_multiple = true;
    auto files = ui::file_dialog::open_files(opt);
    if (files.empty()) return;

    std::string err;
    size_t old_count = proj_.images.size();
    proj_.add_image_files(files, &err);

    current_label_ = proj_.labels.empty() ? -1 : proj_.labels[0].id;
    canvas_.set_project(&proj_);
    canvas_.set_current_label(current_label_);
    refresh_image_list();
    refresh_label_list();
    if (old_count < proj_.images.size()) set_current_image((int)old_count);
    else if (canvas_.current_image() < 0 && !proj_.images.empty()) set_current_image(0);

    hide_overlay(start_ov_);
    set_status("已添加图片，当前共 " + std::to_string(proj_.images.size()) + " 张");

    // 首次使用：无标签时引导创建标签
    if (proj_.labels.empty()) open_label_dialog(true);
}

void app::save_project(bool silent) {
    if (proj_.images.empty()) {
        if (!silent) set_status("请先打开图片集");
        return;
    }
    std::string target = proj_.save_target();

    // 从头标注首次保存：弹窗选定输出目录，直接产出完整 DSWY 目录
    // （annotations/instances.json + images/），不再要求人工拼目录。
    // 打开已有数据集的原地保存仍走 save_in_place，守 C3 结构保真，不受此处影响。
    if (target.empty()) {
        if (silent) return;   // 静默自动保存不弹窗，等用户主动保存定路径
        std::string root = ui::file_dialog::select_folder(
            "保存数据集（DSWY 完整目录：annotations/instances.json + images/）");
        if (root.empty()) {
            set_status("已取消保存");
            return;
        }
        proj_.source_is_legacy = false;
        // 从头标注按 DSWY 口径（准确=2/遮挡=1 与官方 COCO 一致）。
        proj_.source_v_accurate = 2;
        proj_.kpt_v_invert = true;

        std::string err;
        if (anno::dsio::save_full_directory(proj_, root, &err)) {
            // 回填 source_path 指向目录内的 instances.json：后续编辑静默原地写回同一文件。
            proj_.source_path = anno::paths::from_fs(
                anno::paths::to_fs(root) / "annotations" / "instances.json");
            set_status("已保存完整目录 → " + root +
                       (err.empty() ? std::string() : std::string("；") + err));
        } else {
            set_status("保存失败: " + err);
        }
        return;
    }

    std::string err;
    if (anno::dsio::save_in_place(proj_, &err)) {
        set_status(silent ? "已自动保存 → " + target : "已保存 → " + target);
    } else {
        set_status("保存失败: " + err);
    }
}

void app::open_dataset() {
    ui::file_dialog_options opt;
    opt.title = "打开数据集（标注 JSON）";
    opt.filters.push_back({"数据集标注", "*.json"});
    opt.filters.push_back({"所有文件", "*.*"});
    std::string path = ui::file_dialog::open_file(opt);
    if (path.empty()) return;
    open_dataset_file(path);
}

bool app::open_dataset_file(const std::string& path) {
    auto* imp = anno::imp::registry::get().sniff(path);
    if (!imp) {
        set_status("无法识别的数据集格式（当前支持 DSWY）");
        return false;
    }
    anno::project tmp;
    std::string err;
    if (!imp->import_from(path, tmp, &err)) {
        set_status("打开数据集失败: " + err);
        return false;
    }
    if (tmp.images.empty()) {
        set_status("数据集中没有图片记录");
        return false;
    }

    // R8 打开即修改现有数据集：旧项目若有源路径则先原地落盘，再整体替换。
    if (!proj_.images.empty() && !proj_.source_path.empty()) save_project(true);
    canvas_.reset_history();
    proj_ = std::move(tmp);
    // 裁定 A：源路径保持被打开的原始 instances.json，保存原地写回该文件本身。
    // 改名仅指协议/称呼命名，不改写磁盘文件名或扩展名。
    // 打开后按 image_dir 增量补扫磁盘：目录新增的图片与视频补入列表（空标注=浅灰）。
    proj_.rescan_image_dir();
    current_label_ = proj_.labels.empty() ? -1 : proj_.labels[0].id;
    proj_name_input_->set_text(proj_.name);
    canvas_.set_project(&proj_);
    canvas_.set_current_label(current_label_);
    refresh_image_list();
    refresh_label_list();
    set_current_image(0);
    // 不在打开时立即写盘：后续编辑经静默自动保存原地写回被打开数据集自身。

    hide_overlay(start_ov_);
    std::string msg = "已打开数据集「" + proj_.name + "」：" +
                      std::to_string(proj_.images.size()) + " 张图片，" +
                      std::to_string(proj_.annotated_count()) + " 张有标注";
    if (!err.empty()) msg += "（" + err + "）";
    set_status(msg);
    return true;
}

void app::import_annotations() {
    if (proj_.images.empty()) {
        // 无图片时「导入标注」退化为「打开数据集」
        open_dataset();
        return;
    }
    ui::file_dialog_options opt;
    opt.title = "导入标注（JSON）";
    opt.filters.push_back({"标注文件", "*.json"});
    opt.filters.push_back({"所有文件", "*.*"});
    std::string path = ui::file_dialog::open_file(opt);
    if (path.empty()) return;

    auto basename = [](const std::string& s) -> std::string {
        size_t p = s.find_last_of("/\\");
        return p == std::string::npos ? s : s.substr(p + 1);
    };

    anno::project tmp;
    std::string err;
    std::string fmt_note;

    // 外部数据集格式（如 COCO-Pose JSON）优先按导入器反解；
    // 否则按本工具的 annotations.json 格式合并
    auto* imp = anno::imp::registry::get().sniff(path);
    if (imp) {
        if (!imp->import_from(path, tmp, &err)) {
            set_status("导入失败: " + err);
            return;
        }
        fmt_note = imp->name();
    } else if (!tmp.load(path, &err)) {
        set_status("导入失败: " + err);
        return;
    }

    // 标签按名称合并，建立 id 映射
    std::map<int, int> id_map;
    for (const auto& l : tmp.labels) {
        int local = -1;
        for (const auto& pl : proj_.labels)
            if (pl.name == l.name) { local = pl.id; break; }
        if (local < 0) local = proj_.add_label(l.name);
        id_map[l.id] = local;
    }
    // 标注框按文件名合并（外部数据集的 file_name 可能带 train/ 等子目录，
    // 先精确匹配再按 basename 兜底）
    int next_pid = 1;   // 点 id 重编号，保证合并后图内/项目内唯一
    for (const auto& im : proj_.images)
        for (const auto& b : im.boxes)
            for (const auto& p : b.points) next_pid = std::max(next_pid, p.id + 1);
    int merged = 0, skipped_imgs = 0;
    for (const auto& timg : tmp.images) {
        int j = proj_.find_image(timg.file);
        if (j < 0) {
            std::string base = basename(timg.file);
            for (int k = 0; k < (int)proj_.images.size(); ++k)
                if (basename(proj_.images[k].file) == base) { j = k; break; }
        }
        if (j < 0) { ++skipped_imgs; continue; }
        auto& target = proj_.images[j];
        if (target.width == 0) {
            target.width = timg.width;
            target.height = timg.height;
        }
        for (auto b : timg.boxes) {
            auto it = id_map.find(b.label_id);
            if (it != id_map.end()) b.label_id = it->second;
            for (auto& p : b.points) p.id = next_pid++;
            target.boxes.push_back(b);
            ++merged;
        }
    }
    // 导入后同样补扫磁盘：目录新增的图片/视频不因 import 的跳过逻辑而漏掉。
    proj_.rescan_image_dir();
    refresh_image_list();
    refresh_label_list();
    refresh_box_list();
    save_project(true);

    std::string msg = "导入完成" + (fmt_note.empty() ? std::string() : "（" + fmt_note + "）") +
                      "：合并 " + std::to_string(merged) + " 个标注框";
    if (skipped_imgs > 0)
        msg += "，" + std::to_string(skipped_imgs) + " 张图片不在当前项目中已跳过";
    if (!err.empty()) msg += "；" + err;
    set_status(msg);
}

void app::open_export_dialog() {
    if (proj_.images.empty()) {
        set_status("请先打开图片集");
        return;
    }
    if (export_name_input_) {
        std::string n = (proj_.name == "未命名数据集") ? "" : proj_.name;
        export_name_input_->set_text(n);
    }
    if (export_v_invert_check_) export_v_invert_check_->set_checked(proj_.kpt_v_invert);
    hide_all_overlays();
    show_overlay(export_ov_);
    if (export_name_input_ && export_name_input_->get_text().empty())
        set_status("导出前请先为数据集命名");
}

void app::do_export() {
    auto& lst = anno::exp::registry::get().list();
    std::vector<size_t> sel;
    for (size_t i = 0; i < export_checks_.size() && i < lst.size(); ++i)
        if (export_checks_[i]->is_checked()) sel.push_back(i);

    if (sel.empty()) {
        set_status("请至少选择一种导出格式");
        return;
    }

    // 数据集名称必填：未命名不允许导出（“保存时一定要提醒命名数据集”）
    std::string raw_name = export_name_input_ ? export_name_input_->get_text() : proj_.name;
    std::string name = anno::paths::sanitize_dataset_name(raw_name);
    if (name.empty() || name == "未命名数据集") {
        set_status("请先为数据集命名，再导出");
        return;
    }
    proj_.name = name;
    if (proj_name_input_) proj_name_input_->set_text(name);
    // v 映射反转开关随项目持久化，仅影响 coco-pose-json 导出
    proj_.kpt_v_invert = export_v_invert_check_ && export_v_invert_check_->is_checked();
    save_project(true);

    // 直出到 <程序目录>/数据集/<数据集名称>/；多格式时各占一个子目录
    std::string root = anno::paths::from_fs(anno::paths::dataset_dir_for(name));
    int ok = 0;
    std::string note;
    for (size_t i : sel) {
        auto& e = lst[i];
        std::string target = (sel.size() == 1) ? root : join_path(root, e->id());
        if (!e->target_is_directory()) {
            target = join_path(target, e->default_target(proj_));
            // 文件型导出器：保障父目录存在（否则内部 write_text 报 not_found）
            anno::paths::ensure_dir(anno::paths::to_fs(target).parent_path());
        } else {
            anno::paths::ensure_dir(anno::paths::to_fs(target));
        }
        std::string err;
        if (e->export_to(proj_, target, &err)) {
            ++ok;
            if (!err.empty()) note += err + "；";
        } else {
            note += e->name() + " 失败: " + err + "；";
        }
    }
    hide_overlay(export_ov_);
    set_status("已导出 " + std::to_string(ok) + "/" + std::to_string(sel.size()) +
               " 种格式 → " + root + (note.empty() ? "" : "；" + note));
}

void app::open_label_dialog(bool first_run) {
    label_dialog_first_run_ = first_run;
    label_dlg_title_->set_text(first_run ? "创建标签" : "编辑标签");
    label_done_btn_->set_text(first_run ? "开始项目" : "完成");
    refresh_label_list();
    hide_all_overlays();
    show_overlay(label_ov_);
}

void app::load_labels_from_file() {
    ui::file_dialog_options opt;
    opt.title = "加载标签表（每行一个标签名）";
    opt.filters.push_back({"文本文件", "*.txt;*.csv;*.names"});
    opt.filters.push_back({"所有文件", "*.*"});
    std::string path = ui::file_dialog::open_file(opt);
    if (path.empty()) return;

    std::string err;
    size_t before = proj_.labels.size();
    if (!anno::project::load_labels_file(path, proj_.labels, &err)) {
        set_status("加载失败: " + err);
        return;
    }
    if (current_label_ < 0 && !proj_.labels.empty())
        set_current_label(proj_.labels[0].id);
    else
        refresh_label_list();
    save_project(true);
    set_status("已加载 " + std::to_string(proj_.labels.size() - before) + " 个标签");
}

// ============================================================================
// 列表与状态刷新
// ============================================================================
const anno::image_record* app::current_record() const {
    int i = canvas_.current_image();
    if (i < 0 || i >= (int)proj_.images.size()) return nullptr;
    return &proj_.images[i];
}

void app::set_current_image(int index) {
    canvas_.set_current_image(index);
    canvas_.set_current_label(current_label_);
    for (size_t i = 0; i < proj_.images.size(); ++i)
        img_list_->set_item_selected(i, (int)i == index);
    refresh_box_list();
    refresh_status();
    // 切换照片后立刻标注（开关开启且已加载模型时触发）
    if (assist_auto_ && assist_model_.loaded() && index >= 0 &&
        index < static_cast<int>(proj_.images.size())) {
        run_assist_annotation();
    }
}

void app::open_model_dialog() {
    refresh_model_dialog();
    show_overlay(model_ov_);
}

void app::refresh_model_dialog() {
    if (!model_list_) return;
    model_entries_ = list_assist_models();
    model_list_->clear_items();
    int select = -1;
    for (int i = 0; i < static_cast<int>(model_entries_.size()); ++i) {
        const auto& e = model_entries_[static_cast<size_t>(i)];
        list_item it;
        it.text = e.name + "  [" + e.source_label + "]";
        it.text_color = color::from_hex(theme::text);
        const bool is_cur = assist_model_.loaded() && assist_model_.model_name() == e.name;
        it.selected = is_cur;
        if (is_cur) select = i;
        model_list_->add_item(it);
    }
    if (model_entries_.empty()) {
        list_item it;
        it.text = "未找到模型（请将模型放入 res/models 或 ../model/res/models）";
        it.text_color = color::from_hex(theme::text_3);
        it.enabled = false;
        model_list_->add_item(it);
    } else if (select >= 0) {
        model_list_->set_item_selected(static_cast<size_t>(select), true);
    }
    if (model_dlg_hint_) {
        model_dlg_hint_->set_text(assist_model_.loaded()
                                      ? "当前模型：" + assist_model_.model_name()
                                      : std::string("当前模型：未加载"));
    }
}

void app::load_selected_model() {
    int idx = model_list_ ? model_list_->get_selected_index() : -1;
    if (idx < 0 || idx >= static_cast<int>(model_entries_.size())) {
        set_status("请先在列表中选择一个模型");
        return;
    }
    const assist_model_entry entry = model_entries_[static_cast<size_t>(idx)];
    std::string err;
    if (!assist_model_.load(entry, &err)) {
        set_status("模型加载失败：" + err);
        return;
    }
    hide_overlay(model_ov_);
    set_status("已加载模型：" + assist_model_.model_name());
}

void app::run_assist_annotation() {
    if (!assist_model_.loaded()) {
        set_status("请先通过 辅助 → 加载模型 选择模型");
        return;
    }
    const int idx = canvas_.current_image();
    if (idx < 0 || idx >= static_cast<int>(proj_.images.size())) {
        set_status("请先选择一张图片");
        return;
    }
    const anno::image_record rec = proj_.images[static_cast<size_t>(idx)];
    std::vector<anno::assist_box> boxes;
    std::string err;
    bool ok = false;
    if (rec.is_frame) {
        std::string vpath = anno::video::video_path_for(proj_, rec.video_id);
        std::vector<unsigned char> rgba;
        int w = 0, h = 0;
        if (!anno::video::decode_frame_rgba(vpath, rec.frame_index, rgba, w, h, &err)) {
            ok = false;
        } else {
            ok = assist_model_.infer_rgba(rgba.data(), w, h, boxes, &err);
        }
    } else {
        const std::string path = join_path(proj_.image_dir, rec.file);
        ok = assist_model_.infer_image(path, boxes, &err);
    }
    // 推理期间若用户已切换照片，丢弃本次结果（避免把旧图框写到新图）
    if (canvas_.current_image() != idx) return;
    if (!ok) {
        set_status("辅助标注失败：" + err);
        return;
    }
    if (boxes.empty()) {
        set_status("辅助标注：未检测到目标");
        return;
    }
    auto stats = canvas_.apply_assist_boxes(boxes, anno::kAssistMergeIou);
    if (stats.labels_created > 0) refresh_label_list();
    if (current_label_ < 0 && !proj_.labels.empty()) set_current_label(proj_.labels[0].id);
    std::string msg = "辅助标注完成：调整 " + std::to_string(stats.adjusted) + " 个，新增 " +
                      std::to_string(stats.added) + " 个";
    if (stats.labels_created > 0)
        msg += "，新建标签 " + std::to_string(stats.labels_created) + " 个";
    set_status(msg);
}

void app::set_current_label(int label_id) {
    // 显示与绘制共用同一真源：先写 app 侧（驱动标签列表/状态栏显示），
    // 再同步画布侧（驱动新框绘制的 label_id），切换后立即一致。
    current_label_ = label_id;
    canvas_.set_current_label(label_id);
    refresh_label_list();
}

bool app::handle_shortcut(ui::ui_event& e) {
    auto* k = e.key();
    if (!k) return false;
    bool ctrl = (k->modifiers & (int)ui::ui_key_mod::ctrl) != 0;
    if (ctrl && k->key_code == (int)ui::ui_key_code::s) {
        save_project(false);
        return true;
    }
    int cur = canvas_.current_image();
    if (k->key_code == (int)ui::ui_key_code::left || k->key_code == (int)ui::ui_key_code::page_up ||
        (k->key_code == (int)ui::ui_key_code::a && !ctrl)) {
        if (cur > 0) set_current_image(cur - 1);
        return true;
    }
    if (k->key_code == (int)ui::ui_key_code::right || k->key_code == (int)ui::ui_key_code::page_down ||
        (k->key_code == (int)ui::ui_key_code::d && !ctrl)) {
        if (cur + 1 < (int)proj_.images.size()) set_current_image(cur + 1);
        return true;
    }
    // 逐帧导航专用键：Q 上一帧 / E 下一帧，按 video_id + frame_index 在同视频帧间切换。
    // 与切图键（←/→、A/D、PgUp/PgDn）分开，保证普通图片导航语义零回归。
    if (k->key_code == (int)ui::ui_key_code::q && !ctrl) {
        if (!canvas_.navigate_frame(-1)) set_status("已经是该视频的第一帧");
        return true;
    }
    if (k->key_code == (int)ui::ui_key_code::e && !ctrl) {
        if (!canvas_.navigate_frame(1)) set_status("已经是该视频的最后一帧");
        return true;
    }
    if (k->key_code == (int)ui::ui_key_code::f) {
        canvas_.zoom_fit();
        return true;
    }
    if (k->key_code == (int)ui::ui_key_code::w) {
        activate_box_tool();
        return true;
    }
    if (k->key_code == (int)ui::ui_key_code::p) {
        activate_point_tool();
        return true;
    }
    if (k->key_code == (int)ui::ui_key_code::h && !ctrl) {
        run_assist_annotation();
        return true;
    }
    return false;
}

void app::refresh_image_list() {
    if (!img_list_) return;
    img_list_->clear_items();
    int cur = canvas_.current_image();
    for (int i = 0; i < (int)proj_.images.size(); ++i) {
        const auto& rec = proj_.images[i];
        list_item it;
        std::string base = rec.is_frame
                               ? anno::video::frame_display_label(proj_, rec)
                               : trim_file_name(rec.file);
        it.text = std::to_string(i + 1) + ". " + base;
        it.text_color = rec.boxes.empty() ? color::from_hex(theme::text_2)
                                          : color::from_hex(theme::ok_green);
        it.selected = (i == cur);
        img_list_->add_item(it);
    }
}

void app::refresh_image_item(int) { refresh_image_list(); }

void app::refresh_label_list() {
    if (label_list_) label_list_->clear_items();
    if (label_dlg_list_) label_dlg_list_->clear_items();
    for (const auto& l : proj_.labels) {
        list_item it;
        it.text = l.name;
        it.text_color = color((uint8_t)((l.color >> 16) & 0xFF), (uint8_t)((l.color >> 8) & 0xFF),
                              (uint8_t)(l.color & 0xFF), 255);
        it.selected = (l.id == current_label_);
        if (label_list_) label_list_->add_item(it);
        if (label_dlg_list_) label_dlg_list_->add_item(it);
    }
    if (cur_label_lbl_) {
        cur_label_lbl_->set_text(current_label_ >= 0
                                     ? "当前标签：" + proj_.label_name(current_label_)
                                     : "当前标签：未选择");
    }
}

void app::refresh_box_list() {
    if (!box_list_) return;
    box_list_->clear_items();
    const auto* rec = current_record();
    if (!rec || rec->boxes.empty()) {
        list_item it;
        it.text = "绘制第一个标注框";
        it.text_color = color::from_hex(theme::text_3);
        it.enabled = false;
        box_list_->add_item(it);
        return;
    }
    int sel = canvas_.selected_box();
    for (int i = 0; i < (int)rec->boxes.size(); ++i) {
        const auto& b = rec->boxes[i];
        list_item it;
        it.text = std::to_string(i + 1) + ". ";
        if (b.kind == anno::box_kind::protected_box) it.text += "[保护]";
        it.text += proj_.label_name(b.label_id) + "  " +
                   std::to_string((int)b.w) + "x" + std::to_string((int)b.h);
        if (b.has_point()) {
            if (b.points.size() == 1) {
                const auto& p = b.points[0];
                it.text += (p.role == anno::point_role::attached) ? "  ·附点" : "  ·普点";
                it.text += (p.kind == anno::point_kind::accurate) ? "(准)" : "(遮)";
            } else {
                int n_att = 0;
                for (const auto& p : b.points)
                    if (p.role == anno::point_role::attached) ++n_att;
                it.text += "  ·点x" + std::to_string((int)b.points.size()) + "(附" +
                           std::to_string(n_att) + ")";
            }
        }
        std::uint32_t rgb = proj_.label_color(b.label_id);
        it.text_color = color((uint8_t)((rgb >> 16) & 0xFF), (uint8_t)((rgb >> 8) & 0xFF),
                              (uint8_t)(rgb & 0xFF), 255);
        it.selected = (i == sel);
        box_list_->add_item(it);
    }
}

void app::refresh_status() {
    const auto* rec = current_record();
    if (file_lbl_) {
        std::string title = rec ? rec->file : "未选择图像";
        if (rec && rec->is_frame) {
            std::string frame_label = anno::video::frame_display_label(proj_, *rec);
            if (!frame_label.empty()) title = frame_label;
        }
        file_lbl_->set_text(title);
    }
    if (info_lbl_) {
        std::string info;
        if (rec) {
            info += std::to_string(rec->width) + "x" + std::to_string(rec->height);
            info += " · 缩放 " + std::to_string((int)canvas_.zoom_percent()) + "%";
            info += " · 标注 " + std::to_string((int)rec->boxes.size());
            info += " · 划分 " + (rec->split.empty() ? "train" : rec->split);
            info += " · 光标(" + std::to_string(cursor_x_) + "," + std::to_string(cursor_y_) + ")";
        }
        info_lbl_->set_text(info);
    }
    // 划分按钮跟随当前图/帧刷新显示真值（缺省按 train）
    if (split_btn_)
        split_btn_->set_text("划分：" + (rec ? (rec->split.empty() ? "train" : rec->split)
                                             : "train") + " ▼");
}

void app::set_status(const std::string& msg) {
    if (msg_lbl_) msg_lbl_->set_text(msg);
}

// ============================================================================
// 布局
// ============================================================================
void app::relayout_overlay(overlay_ui& ov) {
    rect full(0, kTitlebarH, width_, height_ - kTitlebarH);
    if (ov.scrim) ov.scrim->set_bounds(full);
    if (ov.sink) ov.sink->set_bounds(full);
}

void app::relayout_all(int w, int h) {
    const int y1 = kTitlebarH + kMenuH;
    const int y2 = h - kStatusH;

    // ---- 菜单栏 ----
    if (menubar_bg_) menubar_bg_->set_bounds(rect(0, kTitlebarH, w, kMenuH));
    if (app_title_) app_title_->set_bounds(rect(10, kTitlebarH + 8, 130, 18));
    if (menu_btn_) menu_btn_->set_bounds(rect(150, kTitlebarH + 4, 64, 26));
    if (assist_btn_) assist_btn_->set_bounds(rect(218, kTitlebarH + 4, 64, 26));
    if (proj_name_input_) proj_name_input_->set_bounds(rect(w / 2 - 180, kTitlebarH + 4, 360, 26));
    if (save_btn_) save_btn_->set_bounds(rect(w - 208, kTitlebarH + 4, 88, 26));
    if (export_btn_) export_btn_->set_bounds(rect(w - 112, kTitlebarH + 4, 100, 26));

    // ---- 左侧工具轨 ----
    if (rail_bg_) rail_bg_->set_bounds(rect(0, y1, kRailW, y2 - y1));
    button* rail_btns[5] = {rail_open_, rail_import_, rail_labels_, rail_export_, rail_save_};
    int ry = y1 + 8;
    for (auto* b : rail_btns) {
        if (b) b->set_bounds(rect(4, ry, 36, 32));
        ry += 38;
    }

    // ---- 左侧图像列表 ----
    if (list_hdr_) list_hdr_->set_bounds(rect(kRailW + 10, y1 + 8, kListW - 20, 18));
    if (img_list_) img_list_->set_bounds(rect(kRailW + 10, y1 + 30, kListW - 20, y2 - y1 - 38));

    // ---- 中央画布 ----
    canvas_.set_bounds(rect(kRailW + kListW, y1, w - kRailW - kListW - kRightW, y2 - y1));

    // ---- 右侧面板 ----
    const int rx = w - kRightW + 10;
    const int rw = kRightW - 20;
    if (right_bg_) right_bg_->set_bounds(rect(w - kRightW, y1, kRightW, y2 - y1));
    if (tool_hdr_) tool_hdr_->set_bounds(rect(rx, y1 + 10, rw, 18));
    // 数据集划分切换按钮（居首，紧接着是框/点工具）
    if (split_btn_) split_btn_->set_bounds(rect(rx, y1 + 32, rw, 28));
    // 框/点分体按钮：主区 + 30px ^ 展开区；箭头方向随下方空间下拉/上拉
    auto split_row = [&](button* main_btn, button* arrow_btn, int y) {
        if (main_btn) main_btn->set_bounds(rect(rx, y, rw - 30, 28));
        if (arrow_btn) arrow_btn->set_bounds(rect(rx + rw - 30, y, 30, 28));
    };
    split_row(box_tool_btn_, box_tool_arrow_, y1 + 64);
    split_row(point_tool_btn_, point_tool_arrow_, y1 + 96);
    auto arrow_glyph = [&](int row_y, int items) -> const char* {
        int menu_h = items * 32 + 16;
        return (row_y + 30 + menu_h + 8 <= h - kStatusH) ? "▼" : "▲";
    };
    if (box_tool_arrow_) box_tool_arrow_->set_text(arrow_glyph(y1 + 64, 2));
    if (point_tool_arrow_) point_tool_arrow_->set_text(arrow_glyph(y1 + 96, 4));
    if (assist_run_btn_) assist_run_btn_->set_bounds(rect(rx, y1 + 130, rw, 28));
    if (tool_hint_lbl_) tool_hint_lbl_->set_bounds(rect(rx, y1 + 162, rw, 16));
    if (cur_label_lbl_) cur_label_lbl_->set_bounds(rect(rx, y1 + 184, rw, 18));
    if (label_list_) label_list_->set_bounds(rect(rx, y1 + 206, rw, 140));
    if (add_label_btn_) add_label_btn_->set_bounds(rect(rx, y1 + 354, (rw - 8) / 2, 28));
    if (manage_label_btn_) manage_label_btn_->set_bounds(rect(rx + (rw - 8) / 2 + 8, y1 + 354,
                                                              (rw - 8) / 2, 28));
    if (boxes_hdr_) boxes_hdr_->set_bounds(rect(rx, y1 + 394, rw, 18));
    if (box_list_) box_list_->set_bounds(rect(rx, y1 + 416, rw, y2 - y1 - 464));
    if (del_box_btn_) del_box_btn_->set_bounds(rect(rx, y2 - 40, rw, 28));

    // ---- 状态栏 ----
    if (status_bg_) status_bg_->set_bounds(rect(0, y2, w, kStatusH));
    if (prev_btn_) prev_btn_->set_bounds(rect(8, y2 + 3, 26, 24));
    if (file_lbl_) file_lbl_->set_bounds(rect(42, y2 + 6, 300, 18));
    if (next_btn_) next_btn_->set_bounds(rect(348, y2 + 3, 26, 24));
    if (info_lbl_) info_lbl_->set_bounds(rect(388, y2 + 6, 480, 18));
    if (msg_lbl_) msg_lbl_->set_bounds(rect(w - 520, y2 + 6, 512, 18));

    // ---- 覆盖层 ----
    relayout_overlay(start_ov_);
    relayout_overlay(menu_ov_);
    relayout_overlay(assist_ov_);
    relayout_overlay(model_ov_);
    relayout_overlay(label_ov_);
    relayout_overlay(export_ov_);
    relayout_overlay(ctx_ov_);    // 右键菜单 sink 兜底需覆盖整窗（scrim 已不创建）
    relayout_overlay(pt_ctx_ov_); // 点右键菜单同为轻量叠加
    relayout_overlay(tool_ov_);   // 子型下拉同为轻量叠加
    relayout_overlay(split_ov_);  // 划分下拉同为轻量叠加

    // 开始页
    if (start_card_) {
        int cw = 520, ch = 280;
        int cx = (w - cw) / 2, cy = kTitlebarH + (h - kTitlebarH - ch) / 2;
        start_card_->set_bounds(rect(cx, cy, cw, ch));
        if (start_title_) start_title_->set_bounds(rect(cx + 24, cy + 22, 360, 26));
        if (start_zone_) start_zone_->set_bounds(rect(cx + 24, cy + 62, cw - 48, 118));
        if (start_hint_) start_hint_->set_bounds(rect(cx + 48, cy + 96, cw - 96, 18));
        if (start_hint2_) start_hint2_->set_bounds(rect(cx + 48, cy + 126, cw - 96, 16));
        if (start_open_dir_btn_) start_open_dir_btn_->set_bounds(rect(cx + 24, cy + 200, 150, 36));
        if (start_open_files_btn_) start_open_files_btn_->set_bounds(rect(cx + 185, cy + 200, 150, 36));
        if (start_open_set_btn_) start_open_set_btn_->set_bounds(rect(cx + 346, cy + 200, 150, 36));
    }

    // 操作菜单（挂在「操作」按钮下方）
    if (menu_card_) {
        int cx = 150, cy = y1 + 2, cw = 190;
        int ch = (int)menu_items_.size() * 32 + 16;
        menu_card_->set_bounds(rect(cx, cy, cw, ch));
        for (int i = 0; i < (int)menu_items_.size(); ++i)
            menu_items_[i]->set_bounds(rect(cx + 10, cy + 8 + i * 32, cw - 20, 28));
    }

    // 辅助下拉（挂在「辅助」按钮下方）
    if (assist_card_) {
        int cx = 218, cy = y1 + 2, cw = 236;
        int ch = 2 * 32 + 16;
        assist_card_->set_bounds(rect(cx, cy, cw, ch));
        if (assist_load_item_) assist_load_item_->set_bounds(rect(cx + 10, cy + 8, cw - 20, 28));
        if (assist_auto_item_)
            assist_auto_item_->set_bounds(rect(cx + 10, cy + 8 + 32, cw - 20, 28));
    }

    // 加载模型对话框
    if (model_card_) {
        int cw = 600, ch = 470;
        int cx = (w - cw) / 2, cy = kTitlebarH + (h - kTitlebarH - ch) / 2;
        if (cy < kTitlebarH + 8) cy = kTitlebarH + 8;
        model_card_->set_bounds(rect(cx, cy, cw, ch));
        if (model_dlg_title_) model_dlg_title_->set_bounds(rect(cx + 24, cy + 18, 300, 24));
        if (model_dlg_desc_) model_dlg_desc_->set_bounds(rect(cx + 24, cy + 50, cw - 48, 18));
        if (model_list_) model_list_->set_bounds(rect(cx + 24, cy + 84, cw - 48, 272));
        if (model_dlg_hint_) model_dlg_hint_->set_bounds(rect(cx + 24, cy + 368, cw - 48, 16));
        if (model_cancel_btn_)
            model_cancel_btn_->set_bounds(rect(cx + cw - 220, cy + ch - 52, 96, 32));
        if (model_load_btn_)
            model_load_btn_->set_bounds(rect(cx + cw - 112, cy + ch - 52, 96, 32));
    }

    // 标签管理对话框
    if (label_card_) {
        int cw = 520, ch = 420;
        int cx = (w - cw) / 2, cy = kTitlebarH + (h - kTitlebarH - ch) / 2;
        label_card_->set_bounds(rect(cx, cy, cw, ch));
        if (label_dlg_title_) label_dlg_title_->set_bounds(rect(cx + 24, cy + 18, 300, 24));
        if (label_dlg_desc_) label_dlg_desc_->set_bounds(rect(cx + 24, cy + 52, cw - 48, 18));
        if (label_name_input_) label_name_input_->set_bounds(rect(cx + 24, cy + 84, 348, 28));
        if (label_add_btn_) label_add_btn_->set_bounds(rect(cx + 382, cy + 84, 114, 28));
        if (label_dlg_list_) label_dlg_list_->set_bounds(rect(cx + 24, cy + 124, cw - 48, 212));
        if (label_load_btn_) label_load_btn_->set_bounds(rect(cx + 24, cy + 352, 150, 32));
        if (label_del_btn_) label_del_btn_->set_bounds(rect(cx + 186, cy + 352, 110, 32));
        if (label_done_btn_) label_done_btn_->set_bounds(rect(cx + 372, cy + 352, 124, 32));
    }

    // 导出对话框（高度随格式数量动态扩展，兼容后续自定义数据集格式）
    if (export_card_) {
        int rows = (int)export_checks_.size();
        int cw = 560, ch = 122 + rows * 52 + 110;   // +34：v 映射反转行
        if (ch < 340) ch = 340;
        int cx = (w - cw) / 2, cy = kTitlebarH + (h - kTitlebarH - ch) / 2;
        export_card_->set_bounds(rect(cx, cy, cw, ch));
        if (export_dlg_title_) export_dlg_title_->set_bounds(rect(cx + 24, cy + 18, 300, 24));
        if (export_dlg_desc_) export_dlg_desc_->set_bounds(rect(cx + 24, cy + 52, cw - 48, 18));
        if (export_name_lbl_) export_name_lbl_->set_bounds(rect(cx + 24, cy + 80, 130, 22));
        if (export_name_input_) export_name_input_->set_bounds(rect(cx + 158, cy + 78, cw - 182, 26));
        if (export_out_lbl_) export_out_lbl_->set_bounds(rect(cx + 24, cy + 108, cw - 48, 16));
        for (int i = 0; i < (int)export_type_btns_.size(); ++i)
            export_type_btns_[i]->set_bounds(rect(cx + 24, cy + 132 + i * 42, 40, 36));
        for (int i = 0; i < rows; ++i) {
            if (export_checks_[i])
                export_checks_[i]->set_bounds(rect(cx + 84, cy + 132 + i * 52, cw - 108, 22));
            if (i < (int)export_extra_lbls_.size() && export_extra_lbls_[i])
                export_extra_lbls_[i]->set_bounds(rect(cx + 84, cy + 156 + i * 52, cw - 108, 16));
        }
        if (export_v_invert_check_)
            export_v_invert_check_->set_bounds(rect(cx + 84, cy + 132 + rows * 52, cw - 108, 22));
        if (export_cancel_btn_) export_cancel_btn_->set_bounds(rect(cx + 336, cy + ch - 62, 96, 32));
        if (export_ok_btn_) export_ok_btn_->set_bounds(rect(cx + 440, cy + ch - 62, 96, 32));
    }

    // 标注框右键菜单（跟随弹出位置，夹在窗口内；点操作在点菜单）
    if (ctx_card_) {
        button* items[5] = {ctx_relabel_btn_, ctx_kind_btn_, ctx_dup_btn_, ctx_del_btn_,
                            ctx_cancel_btn_};
        int cw = 220, ch = 5 * 32 + 16;
        int cx = ctx_x_, cy = ctx_y_;
        if (cx + cw > w - 8) cx = w - cw - 8;
        if (cy + ch > h - 8) cy = h - ch - 8;
        if (cx < 8) cx = 8;
        if (cy < kTitlebarH + 4) cy = kTitlebarH + 4;
        ctx_card_->set_bounds(rect(cx, cy, cw, ch));
        for (int i = 0; i < 5; ++i)
            if (items[i]) items[i]->set_bounds(rect(cx + 10, cy + 8 + i * 32, cw - 20, 28));
    }

    // 关键点右键菜单（跟随弹出位置，夹在窗口内）
    if (pt_ctx_card_) {
        button* items[4] = {pt_ctx_kind_btn_, pt_ctx_role_btn_, pt_ctx_del_btn_,
                            pt_ctx_cancel_btn_};
        int cw = 240, ch = 4 * 32 + 16;
        int cx = pt_ctx_x_, cy = pt_ctx_y_;
        if (cx + cw > w - 8) cx = w - cw - 8;
        if (cy + ch > h - 8) cy = h - ch - 8;
        if (cx < 8) cx = 8;
        if (cy < kTitlebarH + 4) cy = kTitlebarH + 4;
        pt_ctx_card_->set_bounds(rect(cx, cy, cw, ch));
        for (int i = 0; i < 4; ++i)
            if (items[i]) items[i]->set_bounds(rect(cx + 10, cy + 8 + i * 32, cw - 20, 28));
    }

    // 框/点子型下拉（^ 展开；默认下拉，下方空间不足时上拉）
    if (tool_drop_card_) {
        int n = tool_drop_count_;
        if (n < 2) n = 2;
        if (n > (int)tool_drop_items_.size()) n = (int)tool_drop_items_.size();
        int cw = 190, ch = n * 32 + 16;
        int cx = tool_drop_x_ - (cw - 30);   // 右缘与 ^ 区对齐
        if (cx + cw > w - 8) cx = w - cw - 8;
        if (cx < 8) cx = 8;
        int cy;
        tool_drop_up_ = (tool_drop_y_ + 30 + ch + 8 > h - kStatusH);
        if (tool_drop_up_) {
            cy = tool_drop_y_ - ch - 2;
            if (cy < kTitlebarH + 4) cy = kTitlebarH + 4;
        } else {
            cy = tool_drop_y_ + 30;
        }
        tool_drop_card_->set_bounds(rect(cx, cy, cw, ch));
        for (int i = 0; i < n; ++i)
            tool_drop_items_[i]->set_bounds(rect(cx + 8, cy + 8 + i * 32, cw - 16, 28));
    }

    // 数据集划分下拉（3 项：train/val/test；默认下拉，下方空间不足时上拉）
    if (split_drop_card_) {
        int n = (int)split_drop_items_.size();
        if (n < 1) n = 1;
        int cw = 190, ch = n * 32 + 16;
        int cx = split_drop_x_ - (cw - 30);   // 右缘与按钮右缘对齐
        if (cx + cw > w - 8) cx = w - cw - 8;
        if (cx < 8) cx = 8;
        int cy;
        split_drop_up_ = (split_drop_y_ + 30 + ch + 8 > h - kStatusH);
        if (split_drop_up_) {
            cy = split_drop_y_ - ch - 2;
            if (cy < kTitlebarH + 4) cy = kTitlebarH + 4;
        } else {
            cy = split_drop_y_ + 30;
        }
        split_drop_card_->set_bounds(rect(cx, cy, cw, ch));
        for (int i = 0; i < n; ++i)
            split_drop_items_[i]->set_bounds(rect(cx + 8, cy + 8 + i * 32, cw - 16, 28));
    }
}

} // namespace ui_anno
