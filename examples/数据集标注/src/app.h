#pragma once
// ============================================================================
// @file app.h
// @brief 数据集标注 · 应用组装层
// ----------------------------------------------------------------------------
// 窗口创建（无边框 + 自绘标题栏）、菜单栏 / 左侧图像列表 / 中央标注画布 /
// 右侧标签与标注框面板 / 状态栏，以及开始页、标签管理、导出三个覆盖层。
// ============================================================================

#include "annotation.h"
#include "ai_assist.h"
#include "canvas_view.h"
#include "export.h"

#include <UI/Window/window_manager.h>
#include <UI/Window/window_context.h>
#include <UI/Window/scene.h>
#include <UI/Window/control/model/button.h>
#include <UI/Window/control/model/label.h>
#include <UI/Window/control/model/panel.h>
#include <UI/Window/control/model/checkbox.h>
#include <UI/Window/control/model/scroll_list.h>
#include <UI/Window/control/text_input.h>

#include <memory>
#include <string>
#include <vector>

namespace ui_anno {

// 覆盖层（开始页 / 对话框 / 菜单）：遮罩 + 控件 + 事件兜底
struct overlay_ui {
    ui::control::panel* scrim = nullptr;                 // 半透明遮罩（不消费事件）
    std::vector<ui::control::control_base*> widgets;     // 对话框控件
    ui::control::canvas* sink = nullptr;                 // 事件兜底（点击外部/ESC）
    bool visible = false;
};

class app {
public:
    // startup_folder：可选，启动时直接加载的图片目录（UTF-8）
    bool initialize(const char* startup_folder = nullptr);
    void run();

private:
    // ---- 构建 ----
    void build_menubar();
    void build_rail();
    void build_left_list();
    void build_right_panel();
    void build_statusbar();
    void build_start_overlay();
    void build_label_dialog();
    void build_export_dialog();
    void build_menu_overlay();
    void build_assist_overlay();
    void build_model_dialog();
    void build_context_menu();
    void build_point_context_menu();
    void build_tool_dropdown();
    void build_split_dropdown();

    void relayout_all(int w, int h);
    void relayout_overlay(overlay_ui& ov);

    // ---- 覆盖层 / 模态 ----
    void show_overlay(overlay_ui& ov);
    void hide_overlay(overlay_ui& ov);
    void hide_all_overlays();
    void set_main_enabled(bool on);

    // ---- 动作 ----
    void open_folder();
    void load_folder(const std::string& dir);
    void open_image_files();
    void open_dataset();                 // 打开外部数据集（导入器嗅探格式）
    bool open_dataset_file(const std::string& path);
    void save_project(bool silent);
    void import_annotations();
    void open_export_dialog();
    void do_export();
    void open_label_dialog(bool first_run);
    void load_labels_from_file();
    void show_context_menu(int box_idx, int x, int y);
    void show_point_context_menu(int box_idx, int pt_idx, int x, int y);
    void open_tool_dropdown(int kind, int anchor_x, int anchor_y);
    void open_split_dropdown(int anchor_x, int anchor_y);
    void set_current_split(const std::string& split);
    void activate_box_tool();
    void activate_point_tool();
    void update_tool_buttons();

    void set_current_image(int index);
    // 模型辅助：加载模型弹窗 / 立即辅助标注（合并规则见 assist_apply.h）
    void open_model_dialog();
    void refresh_model_dialog();
    void load_selected_model();
    void run_assist_annotation();
    // 当前标签唯一写入口：同时更新 UI 显示与画布绘制用标签，杜绝两处状态不同步。
    void set_current_label(int label_id);
    bool handle_shortcut(ui::ui_event& e);
    const anno::image_record* current_record() const;
    void refresh_image_list();
    void refresh_image_item(int index);
    void refresh_label_list();
    void refresh_box_list();
    void refresh_status();
    void set_status(const std::string& msg);

    // ---- 数据 ----
    anno::project proj_;
    int current_label_ = -1;
    bool label_dialog_first_run_ = false;

    // ---- 窗口 ----
    ui::window_id wid_{};
    int width_ = 1440, height_ = 900;

    // ---- 主界面控件 ----
    std::vector<ui::control::control_base*> main_controls_;
    int cursor_x_ = 0, cursor_y_ = 0;
    ui::control::panel* menubar_bg_ = nullptr;
    ui::control::label* app_title_ = nullptr;
    ui::control::button* menu_btn_ = nullptr;
    ui::control::button* assist_btn_ = nullptr;
    ui::control::text_input* proj_name_input_ = nullptr;
    ui::control::button* save_btn_ = nullptr;
    ui::control::button* export_btn_ = nullptr;

    ui::control::panel* rail_bg_ = nullptr;
    ui::control::button* rail_open_ = nullptr;
    ui::control::button* rail_import_ = nullptr;
    ui::control::button* rail_labels_ = nullptr;
    ui::control::button* rail_export_ = nullptr;
    ui::control::button* rail_save_ = nullptr;

    ui::control::label* list_hdr_ = nullptr;
    ui::control::scroll_list* img_list_ = nullptr;

    canvas_view canvas_;

    ui::control::panel* right_bg_ = nullptr;
    ui::control::label* tool_hdr_ = nullptr;
    // 当前图/帧的数据集划分切换：显示当前值，点击展开 train/val/test 菜单
    ui::control::button* split_btn_ = nullptr;
    // 框/点分体按钮：主区=应用上一次选择，右侧 ^=展开子型菜单（下拉/上拉）
    ui::control::button* box_tool_btn_ = nullptr;
    ui::control::button* box_tool_arrow_ = nullptr;
    ui::control::button* point_tool_btn_ = nullptr;
    ui::control::button* point_tool_arrow_ = nullptr;
    ui::control::button* assist_run_btn_ = nullptr;   // 辅助标注（点工具下方）
    ui::control::label* tool_hint_lbl_ = nullptr;
    ui::control::label* cur_label_lbl_ = nullptr;
    ui::control::scroll_list* label_list_ = nullptr;
    ui::control::button* add_label_btn_ = nullptr;
    ui::control::button* manage_label_btn_ = nullptr;
    ui::control::label* boxes_hdr_ = nullptr;
    ui::control::scroll_list* box_list_ = nullptr;
    ui::control::button* del_box_btn_ = nullptr;

    ui::control::panel* status_bg_ = nullptr;
    ui::control::button* prev_btn_ = nullptr;
    ui::control::button* next_btn_ = nullptr;
    ui::control::label* file_lbl_ = nullptr;
    ui::control::label* info_lbl_ = nullptr;
    ui::control::label* msg_lbl_ = nullptr;

    // ---- 覆盖层 ----
    overlay_ui start_ov_;
    ui::control::panel* start_card_ = nullptr;
    ui::control::panel* start_zone_ = nullptr;
    ui::control::label* start_title_ = nullptr;
    ui::control::label* start_hint2_ = nullptr;
    ui::control::label* start_hint_ = nullptr;
    ui::control::button* start_open_dir_btn_ = nullptr;
    ui::control::button* start_open_files_btn_ = nullptr;
    ui::control::button* start_open_set_btn_ = nullptr;   // 打开外部数据集（COCO-Pose JSON）

    overlay_ui menu_ov_;
    ui::control::panel* menu_card_ = nullptr;
    std::vector<ui::control::button*> menu_items_;

    // 辅助下拉（加载模型 / 切换照片后立刻标注 开/关）
    overlay_ui assist_ov_;
    ui::control::panel* assist_card_ = nullptr;
    ui::control::button* assist_load_item_ = nullptr;
    ui::control::button* assist_auto_item_ = nullptr;

    // 加载模型对话框
    overlay_ui model_ov_;
    ui::control::panel* model_card_ = nullptr;
    ui::control::label* model_dlg_title_ = nullptr;
    ui::control::label* model_dlg_desc_ = nullptr;
    ui::control::scroll_list* model_list_ = nullptr;
    ui::control::label* model_dlg_hint_ = nullptr;
    ui::control::button* model_load_btn_ = nullptr;
    ui::control::button* model_cancel_btn_ = nullptr;
    std::vector<assist_model_entry> model_entries_;

    // 模型辅助状态（模型对象本身挂 v3 执行器）
    assist_model assist_model_;
    bool assist_auto_ = false;

    overlay_ui label_ov_;
    ui::control::panel* label_card_ = nullptr;
    ui::control::label* label_dlg_title_ = nullptr;
    ui::control::label* label_dlg_desc_ = nullptr;
    ui::control::text_input* label_name_input_ = nullptr;
    ui::control::button* label_add_btn_ = nullptr;
    ui::control::scroll_list* label_dlg_list_ = nullptr;
    ui::control::button* label_load_btn_ = nullptr;
    ui::control::button* label_del_btn_ = nullptr;
    ui::control::button* label_done_btn_ = nullptr;

    overlay_ui ctx_ov_;                     // 标注框右键菜单（轻量叠加）
    ui::control::panel* ctx_card_ = nullptr;
    ui::control::button* ctx_del_btn_ = nullptr;
    ui::control::button* ctx_relabel_btn_ = nullptr;
    ui::control::button* ctx_dup_btn_ = nullptr;
    ui::control::button* ctx_cancel_btn_ = nullptr;
    ui::control::button* ctx_kind_btn_ = nullptr;      // 普通 ⇄ 保护
    int ctx_box_ = -1;
    int ctx_x_ = 0, ctx_y_ = 0;

    overlay_ui pt_ctx_ov_;                  // 关键点右键菜单（轻量叠加）
    ui::control::panel* pt_ctx_card_ = nullptr;
    ui::control::button* pt_ctx_kind_btn_ = nullptr;   // 精度反转（准确↔遮挡）
    ui::control::button* pt_ctx_role_btn_ = nullptr;   // 归属切换（附属↔普通）
    ui::control::button* pt_ctx_del_btn_ = nullptr;    // 删除命中那一个关键点
    ui::control::button* pt_ctx_cancel_btn_ = nullptr;
    int pt_ctx_box_ = -1;
    int pt_ctx_pt_ = -1;                               // 命中的点在框内下标
    int pt_ctx_x_ = 0, pt_ctx_y_ = 0;

    overlay_ui tool_ov_;                    // 框/点子型下拉（轻量叠加）
    ui::control::panel* tool_drop_card_ = nullptr;
    std::vector<ui::control::button*> tool_drop_items_;
    int tool_drop_kind_ = 0;                // 0=框子型 1=点子型
    int tool_drop_count_ = 2;               // 当前下拉展示项数（框 2 项 / 点 4 项）
    int tool_drop_x_ = 0, tool_drop_y_ = 0;
    bool tool_drop_up_ = false;             // 空间不足时上拉

    overlay_ui split_ov_;                   // 数据集划分下拉（轻量叠加，train/val/test）
    ui::control::panel* split_drop_card_ = nullptr;
    std::vector<ui::control::button*> split_drop_items_;
    int split_drop_x_ = 0, split_drop_y_ = 0;
    bool split_drop_up_ = false;            // 空间不足时上拉

    overlay_ui export_ov_;
    ui::control::panel* export_card_ = nullptr;
    ui::control::label* export_dlg_title_ = nullptr;
    ui::control::label* export_dlg_desc_ = nullptr;
    ui::control::label* export_name_lbl_ = nullptr;         // “数据集名称（必填）”
    ui::control::text_input* export_name_input_ = nullptr;  // 导出前强制命名
    ui::control::label* export_out_lbl_ = nullptr;          // 输出位置提示
    std::vector<ui::control::button*> export_type_btns_;          // 左侧工具轨（装饰）
    std::vector<ui::control::checkbox*> export_checks_;           // 格式复选（按注册表动态生成）
    std::vector<ui::control::label*> export_extra_lbls_;          // 说明行
    ui::control::checkbox* export_v_invert_check_ = nullptr;      // coco-pose v 映射反转
    ui::control::button* export_cancel_btn_ = nullptr;
    ui::control::button* export_ok_btn_ = nullptr;
};

} // namespace ui_anno
