#pragma once
// ============================================================================
// @file canvas_view.h
// @brief 数据集标注 · 图像标注画布
// ----------------------------------------------------------------------------
// 封装 ui::control::canvas：图像纹理加载与缓存、缩放平移视图变换、
// 矩形标注框的绘制 / 选中 / 移动 / 边角缩放、撤销重做、快捷键转发。
// ============================================================================

#include <UI/Window/control/canvas.h>
#include <UI/Window/scene.h>

#include "annotation.h"
#include "assist_apply.h"

#include <functional>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

namespace ui_anno {

// 标注工具（预留扩展：点 / 线 / 多边形后续开放）
enum tool_type {
    tool_rect = 0,
    tool_point = 1,
    tool_line = 2,
    tool_polygon = 3
};

class canvas_view {
public:
    // 挂载画布控件到场景
    void build(ui::scene& sc);

    // 数据绑定
    void set_project(anno::project* proj);
    void set_device_provider(std::function<ui::ui_device*()> provider);

    // 图像切换（index 为 project::images 下标，-1 清空）
    void set_current_image(int index);
    int current_image() const { return current_; }

    // 逐帧导航：按当前帧 video_id 在 project.images 找同视频相邻 frame_index 条目并切换。
    // direction = -1 上一帧，+1 下一帧；返回是否切换成功。普通图片条目返回 false。
    bool navigate_frame(int direction);

    // 标签
    void set_current_label(int label_id) { current_label_ = label_id; }
    int current_label() const { return current_label_; }

    // 工具
    void set_tool(int t) { tool_ = t; }
    int tool() const { return tool_; }

    // 工具子型（框：普通/保护；点：归属 附属/普通 × 精度 准确/遮挡）
    // ——分体按钮的“上一次选择”
    void set_tool_box_kind(anno::box_kind k) { tool_box_kind_ = k; }
    anno::box_kind tool_box_kind() const { return tool_box_kind_; }
    void set_tool_point_kind(anno::point_kind k) { tool_point_kind_ = k; }
    anno::point_kind tool_point_kind() const { return tool_point_kind_; }
    void set_tool_point_role(anno::point_role r) { tool_point_role_ = r; }
    anno::point_role tool_point_role() const { return tool_point_role_; }

    // 选中
    void select_box(int index);
    int selected_box() const { return selected_; }
    void delete_selected();

    // 视图
    void zoom_fit();
    void zoom_step(float factor);          // 以画布中心为锚缩放
    float zoom_percent() const { return scale_ * 100.0f; }

    // 撤销 / 重做（跨图像生效）
    bool undo();
    bool redo();
    // 重置撤销/选中状态（切换项目/导入外部数据集后必须调用，防止旧快照回写）
    void reset_history();

    // 释放纹理缓存（退出前必须在渲染器销毁前调用）
    void release_textures() { clear_texture_cache(); }

    // 布局
    void set_bounds(const ui::rect& r);

    // 启用/禁用（模态对话框期间禁用）
    void set_enabled(bool on);

    // ---- 回调 ----
    void set_on_change(std::function<void()> cb) { on_change_ = std::move(cb); }
    void set_on_select(std::function<void(int)> cb) { on_select_ = std::move(cb); }
    void set_on_cursor(std::function<void(int, int)> cb) { on_cursor_ = std::move(cb); }
    void set_on_zoom(std::function<void(float)> cb) { on_zoom_ = std::move(cb); }
    // 画布未消费的键盘事件转发（快捷键总入口），返回 true 表示已处理
    void set_on_key(std::function<bool(ui::ui_event&)> cb) { on_key_ = std::move(cb); }
    // 键盘闸门：返回 true 时画布不处理按键（如输入框正在输入）
    void set_key_gate(std::function<bool()> gate) { key_gate_ = std::move(gate); }
    // 当前无可用标签且开始画框时请求创建标签，返回新标签 id；负数取消
    void set_on_create_label(std::function<int()> cb) { on_create_label_ = std::move(cb); }
    // 右键点击标注框（未拖拽）：弹出框上下文菜单，参数 = (框下标, 屏幕x, 屏幕y)
    void set_on_context_menu(std::function<void(int, int, int)> cb) { on_context_menu_ = std::move(cb); }
    // 右键点击关键点（命中优先于框）：弹出点上下文菜单，
    // 参数 = (所属框下标, 框内点下标, 屏幕x, 屏幕y)
    void set_on_point_context_menu(std::function<void(int, int, int, int)> cb) {
        on_point_context_menu_ = std::move(cb);
    }
    // 打点被拒绝等提示（转发到状态栏）
    void set_on_message(std::function<void(const std::string&)> cb) { on_message_ = std::move(cb); }

    // 框操作（自带撤销快照 + 变更通知）
    void set_box_label(int box_idx, int label_id);
    void duplicate_box(int box_idx);
    void toggle_box_kind(int box_idx);      // 普通 ⇄ 保护（转保护时清空其关键点）

    // 关键点操作（pt_idx = 框内点下标；归属×精度 两维正交）
    void delete_point(int box_idx, int pt_idx);       // 只删命中那一个
    void delete_all_points(int box_idx);              // 删该框全部关键点
    void toggle_point_kind(int box_idx, int pt_idx);  // 精度：准确 ⇄ 遮挡
    void toggle_point_role(int box_idx, int pt_idx);  // 归属：附属 ⇄ 普通
    bool box_has_point(int box_idx) const;
    anno::box_kind box_kind_at(int box_idx) const;

    // 模型辅助标注结果合并（自带撤销快照 + 变更通知）：
    // 与人工框 IoU >= threshold 调整人工框坐标并保留其标签，否则新增模型框
    anno::assist_apply_stats apply_assist_boxes(
        const std::vector<anno::assist_box>& boxes,
        double iou_threshold = anno::kAssistMergeIou);

private:
    // 事件入口（canvas 回调）
    bool handle_event(ui::ui_event& e);
    bool handle_mouse_down(ui::ui_event& e);
    bool handle_mouse_move(ui::ui_event& e);
    bool handle_mouse_up(ui::ui_event& e);
    bool handle_key(ui::ui_event& e);

    // 绘制
    void paint(ui::ui_renderer* r, const ui::rect& content, float dt);

    // 坐标变换（屏幕窗口坐标 <-> 图像像素坐标）
    ui::point image_to_screen(const ui::rect& content, float ix, float iy) const;
    void screen_to_image(const ui::rect& content, int sx, int sy, float& ix, float& iy) const;
    void init_view(const ui::rect& content);
    void zoom_at(const ui::rect& content, int sx, int sy, float factor);

    // 标注框命中（返回下标，-1 未命中）；handle 命中返回控制点序号
    int hit_box(float ix, float iy) const;
    int hit_handle(float ix, float iy) const;
    // 关键点命中（返回所属框下标，-1 未命中，pt_idx 出参给框内点下标）；
    // 点半径命中容差按屏幕像素折算
    int hit_point(float ix, float iy, int* pt_idx = nullptr) const;

    // 打点（含撤销快照）：附属点每框至多 1 个（重复打=移动覆盖），
    // 普通点不限数量（每次点击新增一个）
    void place_point(int box_idx, float ix, float iy);
    int next_point_id() const;

    // 撤销快照
    void push_undo(const char* desc);
    void notify_change();

    // 纹理
    ui::ui_texture* current_texture();
    void clear_texture_cache();
    // 视频帧取纹理：video_id + frame_index 解码 RGBA 像素经设备 create_texture/update_data
    // 直接生成纹理（不落临时图片文件）；命中缓存时返回与 textures_[key] 共享控制块的 shared_ptr，
    // 调用方直接持有它，不得从裸指针另建 shared_ptr，否则会双重拥有导致悬垂/重复释放。
    // 失败返回空 shared_ptr 并经 on_message_ 给出降级提示。
    std::shared_ptr<ui::ui_texture> frame_texture(const anno::image_record& rec);


    anno::project* proj_ = nullptr;
    std::function<ui::ui_device*()> get_device_;

    ui::control::canvas* canvas_ = nullptr;
    int current_ = -1;
    int selected_ = -1;
    int current_label_ = -1;
    int tool_ = tool_rect;
    anno::box_kind tool_box_kind_ = anno::box_kind::normal;
    anno::point_kind tool_point_kind_ = anno::point_kind::accurate;
    anno::point_role tool_point_role_ = anno::point_role::attached;

    // 纹理缓存（普通图片按 file 键；视频帧按 video_id/frame_index 键，避免与同名视频静态条目冲突）
    std::map<std::string, std::shared_ptr<ui::ui_texture>> textures_;
    std::shared_ptr<ui::ui_texture> current_tex_;
    // 帧解码失败去重：同一失败帧只提示一次，避免每帧重绘刷屏；换项目/清缓存时重置。
    std::set<std::string> frame_error_reported_;

    // 视图变换
    float scale_ = 1.0f;
    float pan_x_ = 0.0f, pan_y_ = 0.0f;
    bool view_inited_ = false;

    // 交互状态
    enum class drag_mode { none, draw, move, resize, pan, point_click };
    drag_mode drag_ = drag_mode::none;
    int drag_handle_ = -1;
    float start_ix_ = 0, start_iy_ = 0;      // 拖拽起点（图像坐标）
    float orig_x_ = 0, orig_y_ = 0, orig_w_ = 0, orig_h_ = 0;
    float preview_x_ = 0, preview_y_ = 0, preview_w_ = 0, preview_h_ = 0;
    int last_sx_ = 0, last_sy_ = 0;
    bool moved_ = false;
    std::vector<anno::bbox> pending_boxes_;   // 拖拽开始时的快照（撤销用）

    // 撤销 / 重做
    struct undo_item {
        int image_index;
        std::vector<anno::bbox> boxes;
    };
    std::vector<undo_item> undo_stack_;
    std::vector<undo_item> redo_stack_;

    // 回调
    std::function<void()> on_change_;
    std::function<void(int)> on_select_;
    std::function<void(int, int)> on_cursor_;
    std::function<void(float)> on_zoom_;
    std::function<bool(ui::ui_event&)> on_key_;
    std::function<bool()> key_gate_;
    std::function<int()> on_create_label_;
    std::function<void(int, int, int)> on_context_menu_;
    std::function<void(int, int, int, int)> on_point_context_menu_;
    std::function<void(const std::string&)> on_message_;

    // 右键候选（区分单击弹菜单与拖拽平移）
    int drag_button_ = 0;
    int ctx_candidate_ = -1;          // 右键单击的框候选
    int ctx_point_candidate_ = -1;    // 右键单击的点候选（所属框下标，命中优先于框）
    int ctx_point_index_ = -1;        // 命中的点在框内的下标
    float ctx_down_sx_ = 0, ctx_down_sy_ = 0;
};

} // namespace ui_anno
