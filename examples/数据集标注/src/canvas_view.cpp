// ============================================================================
// @file canvas_view.cpp
// @brief 数据集标注 · 图像标注画布实现
// ----------------------------------------------------------------------------

#include "canvas_view.h"
#include "video_frame.h"

#include <UI/Window/core/font_manager.h>

#include <algorithm>
#include <cmath>

namespace ui_anno {

using ui::color;
using ui::point;
using ui::rect;

namespace {
constexpr int kHandlePx = 6;      // 控制点半边长（屏幕像素）
constexpr int kHitTolPx = 6;      // 命中容差（屏幕像素）
constexpr int kPointHitTolPx = 10; // 关键点命中容差（屏幕像素，圆点小故放宽）
constexpr int kMaxUndo = 60;

// 虚线矩形描边：保护框的视觉标识（与普通框实线区分）
void draw_dashed_rect(ui::ui_renderer* r, const rect& rc, const color& c, int dash_px = 8) {
    auto dash = [&](point a, point b) {
        float dx = (float)(b.x - a.x), dy = (float)(b.y - a.y);
        float len = std::sqrt(dx * dx + dy * dy);
        int segs = std::max(1, (int)(len / dash_px));
        for (int i = 0; i < segs; i += 2) {
            float t0 = (float)i / segs;
            float t1 = std::min(1.0f, (float)(i + 1) / segs);
            r->draw_line(point(a.x + (int)std::lround(dx * t0), a.y + (int)std::lround(dy * t0)),
                         point(a.x + (int)std::lround(dx * t1), a.y + (int)std::lround(dy * t1)),
                         c, 2);
        }
    };
    dash(point(rc.x, rc.y), point(rc.x + rc.width, rc.y));
    dash(point(rc.x + rc.width, rc.y), point(rc.x + rc.width, rc.y + rc.height));
    dash(point(rc.x + rc.width, rc.y + rc.height), point(rc.x, rc.y + rc.height));
    dash(point(rc.x, rc.y + rc.height), point(rc.x, rc.y));
}
} // namespace

void canvas_view::build(ui::scene& sc) {
    canvas_ = sc.add_control_model<ui::control::canvas>();
    if (!canvas_) return;
    canvas_->set_paint([this](ui::ui_renderer* r, const rect& content, float dt) {
        paint(r, content, dt);
    });
    canvas_->set_on_event([this](ui::control::canvas*, ui::ui_event& e) {
        return handle_event(e);
    });
    canvas_->set_on_resize([this](ui::control::canvas*, const rect&, const rect& new_c) {
        if (!view_inited_) init_view(new_c);
    });
}

void canvas_view::set_project(anno::project* proj) {
    proj_ = proj;
    current_ = -1;
    selected_ = -1;
    // 先释放当前引用再清缓存：current_tex_ 与 textures_ 共享控制块，
    // 若先清缓存会让 current_tex_ 成为缓存对象析构后的唯一持有者悬垂。
    current_tex_.reset();
    textures_.clear();
    frame_error_reported_.clear();
    undo_stack_.clear();
    redo_stack_.clear();
    view_inited_ = false;
}

void canvas_view::set_device_provider(std::function<ui::ui_device*()> provider) {
    get_device_ = std::move(provider);
}

void canvas_view::clear_texture_cache() {
    // 同 set_project：先卸当前引用，再清缓存，避免双重释放顺序窗口。
    current_tex_.reset();
    textures_.clear();
    frame_error_reported_.clear();
}

void canvas_view::set_bounds(const ui::rect& r) {
    if (canvas_) canvas_->set_bounds(r);
}

void canvas_view::set_enabled(bool on) {
    if (canvas_) canvas_->set_enabled(on);
}

void canvas_view::set_current_image(int index) {
    if (!proj_) return;
    if (index < -1) index = -1;
    if (index >= (int)proj_->images.size()) index = (int)proj_->images.size() - 1;
    current_ = index;
    selected_ = -1;
    current_tex_.reset();
    view_inited_ = false;
    drag_ = drag_mode::none;
    preview_w_ = preview_h_ = 0;
    if (on_select_) on_select_(-1);
}

ui::ui_texture* canvas_view::current_texture() {
    if (!proj_ || current_ < 0 || current_ >= (int)proj_->images.size()) return nullptr;
    if (current_tex_) return current_tex_.get();

    const auto& rec = proj_->images[current_];

    // 视频帧条目：按 video_id + frame_index 解码真实帧（C5），不走 IMG_Load。
    // 帧条目的 file 只是所属视频文件名（静态图路径必然失败），不作为定位依据。
    if (rec.is_frame) {
        // 直接持有 frame_texture 返回的 shared_ptr（与 textures_[key] 共享控制块），
        // 禁止从裸指针另建 shared_ptr，否则同一纹理被两个控制块双重拥有。
        current_tex_ = frame_texture(rec);
        return current_tex_.get();
    }

    // 普通图片：原有 IMG_Load 静态图路径，零回归。
    auto it = textures_.find(rec.file);
    if (it != textures_.end()) {
        current_tex_ = it->second;
    } else {
        if (!get_device_) return nullptr;
        std::string path = proj_->image_dir;
        if (!path.empty() && path.back() != '/' && path.back() != '\\') path += '/';
        path += rec.file;
        try {
            auto tex = get_device_()->load_texture(path);
            current_tex_ = std::shared_ptr<ui::ui_texture>(std::move(tex));
        } catch (const std::exception&) {
            return nullptr;
        }
        textures_[rec.file] = current_tex_;
        // 回填尺寸（导出 YOLO/VOC 依赖）
        auto& mutable_rec = proj_->images[current_];
        mutable_rec.width = current_tex_->get_width();
        mutable_rec.height = current_tex_->get_height();
    }
    return current_tex_.get();
}

std::shared_ptr<ui::ui_texture> canvas_view::frame_texture(const anno::image_record& rec) {
    const int image_index = current_;
    const std::string key = "frame:" + std::to_string(rec.video_id) + ":" +
                            std::to_string(rec.frame_index);
    auto it = textures_.find(key);
    if (it != textures_.end()) return it->second;   // 共享 textures_ 的控制块，不另建

    if (!get_device_) {
        if (on_message_ && frame_error_reported_.insert(key).second)
            on_message_("视频帧解码失败：无可用渲染设备，无法创建纹理");
        return {};
    }

    const std::string video_path = anno::video::video_path_for(*proj_, rec.video_id);
    std::vector<unsigned char> rgba;
    int width = 0, height = 0;
    std::string err;
    if (!anno::video::decode_frame_rgba(video_path, rec.frame_index, rgba, width, height, &err)) {
        if (on_message_ && frame_error_reported_.insert(key).second)
            on_message_(std::string("视频帧解码失败（不作阻断）：") + err);
        return {};
    }

    std::unique_ptr<ui::ui_texture> tex;
    try {
        tex = get_device_()->create_texture(width, height, ui::texture_format::rgba8);
        if (tex && !tex->update_data(rgba.data(), width, height, ui::texture_format::rgba8))
            tex.reset();
    } catch (const std::exception&) {
        tex.reset();
    }
    if (!tex) {
        if (on_message_ && frame_error_reported_.insert(key).second)
            on_message_("视频帧解码失败：纹理创建/上传失败（不作阻断）");
        return {};
    }

    std::shared_ptr<ui::ui_texture> shared(std::move(tex));
    textures_[key] = shared;
    // 回填帧条目尺寸（letterbox 导出与状态栏沿用同一尺寸口径）
    if (image_index >= 0 && image_index < (int)proj_->images.size()) {
        auto& mutable_rec = proj_->images[image_index];
        mutable_rec.width = width;
        mutable_rec.height = height;
    }
    return shared;   // 与 textures_[key] 共享控制块
}

bool canvas_view::navigate_frame(int direction) {
    if (!proj_ || current_ < 0 || direction == 0) return false;
    int target = anno::video::adjacent_frame_index(*proj_, current_, direction);
    if (target < 0) return false;
    set_current_image(target);
    return true;
}

// ---- 坐标变换 ----
ui::point canvas_view::image_to_screen(const rect& content, float ix, float iy) const {
    return point(content.x + (int)std::lround(pan_x_ + ix * scale_),
                 content.y + (int)std::lround(pan_y_ + iy * scale_));
}

void canvas_view::screen_to_image(const rect& content, int sx, int sy, float& ix, float& iy) const {
    ix = (sx - content.x - pan_x_) / scale_;
    iy = (sy - content.y - pan_y_) / scale_;
}

void canvas_view::init_view(const rect& content) {
    ui::ui_texture* tex = current_texture();
    if (!tex || tex->get_width() <= 0 || tex->get_height() <= 0) return;
    float iw = (float)tex->get_width(), ih = (float)tex->get_height();
    float sx = content.width / iw, sy = content.height / ih;
    scale_ = std::min(sx, sy);
    if (scale_ <= 0.0f) scale_ = 1.0f;
    pan_x_ = (content.width - iw * scale_) / 2.0f;
    pan_y_ = (content.height - ih * scale_) / 2.0f;
    view_inited_ = true;
    if (on_zoom_) on_zoom_(zoom_percent());
}

void canvas_view::zoom_at(const rect& content, int sx, int sy, float factor) {
    if (!view_inited_) return;
    float ix = (sx - content.x - pan_x_) / scale_;
    float iy = (sy - content.y - pan_y_) / scale_;
    float ns = scale_ * factor;
    ns = std::max(0.02f, std::min(64.0f, ns));
    pan_x_ = (sx - content.x) - ix * ns;
    pan_y_ = (sy - content.y) - iy * ns;
    scale_ = ns;
    if (on_zoom_) on_zoom_(zoom_percent());
}

void canvas_view::zoom_fit() {
    if (!canvas_) return;
    view_inited_ = false;
    init_view(canvas_->get_bounds());
}

void canvas_view::zoom_step(float factor) {
    if (!canvas_) return;
    rect b = canvas_->get_bounds();
    zoom_at(b, b.x + b.width / 2, b.y + b.height / 2, factor);
}

// ---- 命中检测 ----
int canvas_view::hit_box(float ix, float iy) const {
    if (!proj_ || current_ < 0) return -1;
    const auto& boxes = proj_->images[current_].boxes;
    // 从后往前（后画的在上层）
    for (int i = (int)boxes.size() - 1; i >= 0; --i) {
        const auto& b = boxes[i];
        if (ix >= b.x && ix <= b.x + b.w && iy >= b.y && iy <= b.y + b.h) return i;
    }
    return -1;
}

int canvas_view::hit_point(float ix, float iy, int* pt_idx) const {
    if (pt_idx) *pt_idx = -1;
    if (!proj_ || current_ < 0) return -1;
    const auto& boxes = proj_->images[current_].boxes;
    float tol = kPointHitTolPx / std::max(scale_, 0.01f);
    // 从后往前（后画的在上层），返回点所属框下标 + 框内点下标
    for (int i = (int)boxes.size() - 1; i >= 0; --i) {
        for (int j = 0; j < (int)boxes[i].points.size(); ++j) {
            const auto& p = boxes[i].points[j];
            float dx = ix - p.x, dy = iy - p.y;
            if (dx * dx + dy * dy <= tol * tol) {
                if (pt_idx) *pt_idx = j;
                return i;
            }
        }
    }
    return -1;
}

int canvas_view::hit_handle(float ix, float iy) const {
    if (!proj_ || current_ < 0 || selected_ < 0) return -1;
    const auto& boxes = proj_->images[current_].boxes;
    if (selected_ >= (int)boxes.size()) return -1;
    const auto& b = boxes[selected_];
    float tol = kHitTolPx / std::max(scale_, 0.01f);
    float hs[8][2] = {
        {b.x, b.y}, {b.x + b.w / 2, b.y}, {b.x + b.w, b.y}, {b.x + b.w, b.y + b.h / 2},
        {b.x + b.w, b.y + b.h}, {b.x + b.w / 2, b.y + b.h}, {b.x, b.y + b.h}, {b.x, b.y + b.h / 2}};
    for (int i = 0; i < 8; ++i) {
        if (std::fabs(ix - hs[i][0]) <= tol && std::fabs(iy - hs[i][1]) <= tol) return i;
    }
    return -1;
}

// ---- 选中 / 删除 ----
void canvas_view::select_box(int index) {
    selected_ = index;
    if (on_select_) on_select_(index);
}

void canvas_view::delete_selected() {
    if (!proj_ || current_ < 0 || selected_ < 0) return;
    auto& boxes = proj_->images[current_].boxes;
    if (selected_ >= (int)boxes.size()) return;
    push_undo("删除标注框");
    boxes.erase(boxes.begin() + selected_);
    selected_ = -1;
    if (on_select_) on_select_(-1);
    notify_change();
}

void canvas_view::reset_history() {
    undo_stack_.clear();
    redo_stack_.clear();
    pending_boxes_.clear();
    drag_ = drag_mode::none;
    ctx_candidate_ = -1;
    ctx_point_candidate_ = -1;
    ctx_point_index_ = -1;
    selected_ = -1;
    current_ = -1;
    view_inited_ = false;
}

// ---- 撤销 / 重做 ----
void canvas_view::push_undo(const char* /*desc*/) {
    if (!proj_ || current_ < 0) return;
    undo_item item;
    item.image_index = current_;
    item.boxes = proj_->images[current_].boxes;
    undo_stack_.push_back(std::move(item));
    if ((int)undo_stack_.size() > kMaxUndo) undo_stack_.erase(undo_stack_.begin());
    redo_stack_.clear();
}

bool canvas_view::undo() {
    if (undo_stack_.empty() || !proj_) return false;
    undo_item item = std::move(undo_stack_.back());
    undo_stack_.pop_back();
    if (item.image_index < 0 || item.image_index >= (int)proj_->images.size()) return false;
    if (item.image_index != current_) set_current_image(item.image_index);
    undo_item redo_item;
    redo_item.image_index = item.image_index;
    redo_item.boxes = proj_->images[item.image_index].boxes;
    redo_stack_.push_back(std::move(redo_item));
    proj_->images[item.image_index].boxes = std::move(item.boxes);
    if (selected_ >= (int)proj_->images[item.image_index].boxes.size()) select_box(-1);
    notify_change();
    return true;
}

bool canvas_view::redo() {
    if (redo_stack_.empty() || !proj_) return false;
    undo_item item = std::move(redo_stack_.back());
    redo_stack_.pop_back();
    if (item.image_index < 0 || item.image_index >= (int)proj_->images.size()) return false;
    if (item.image_index != current_) set_current_image(item.image_index);
    undo_item undo_item_bak;
    undo_item_bak.image_index = item.image_index;
    undo_item_bak.boxes = proj_->images[item.image_index].boxes;
    undo_stack_.push_back(std::move(undo_item_bak));
    proj_->images[item.image_index].boxes = std::move(item.boxes);
    if (selected_ >= (int)proj_->images[item.image_index].boxes.size()) select_box(-1);
    notify_change();
    return true;
}

void canvas_view::notify_change() {
    if (on_change_) on_change_();
}

anno::assist_apply_stats canvas_view::apply_assist_boxes(
    const std::vector<anno::assist_box>& boxes, double iou_threshold) {
    anno::assist_apply_stats empty;
    if (!proj_ || current_ < 0 || current_ >= static_cast<int>(proj_->images.size()) ||
        boxes.empty()) {
        return empty;
    }
    push_undo("辅助标注");
    auto stats = anno::apply_assist_boxes(*proj_, proj_->images[current_], boxes, iou_threshold);
    if (stats.adjusted == 0 && stats.added == 0) {
        if (!undo_stack_.empty()) undo_stack_.pop_back();
        return stats;
    }
    selected_ = -1;
    if (on_select_) on_select_(-1);
    notify_change();
    return stats;
}

void canvas_view::set_box_label(int box_idx, int label_id) {
    if (!proj_ || current_ < 0) return;
    auto& boxes = proj_->images[current_].boxes;
    if (box_idx < 0 || box_idx >= (int)boxes.size()) return;
    if (!proj_->find_label(label_id)) return;
    push_undo("修改标签");
    boxes[box_idx].label_id = label_id;
    notify_change();
}

void canvas_view::duplicate_box(int box_idx) {
    if (!proj_ || current_ < 0) return;
    auto& boxes = proj_->images[current_].boxes;
    if (box_idx < 0 || box_idx >= (int)boxes.size()) return;
    push_undo("复制标注框");
    anno::bbox nb = boxes[box_idx];
    nb.x += 8.0f;
    nb.y += 8.0f;
    int base = next_point_id();
    for (int i = 0; i < (int)nb.points.size(); ++i) nb.points[i].id = base + i;
    boxes.push_back(nb);
    select_box((int)boxes.size() - 1);
    notify_change();
}

// ---- 框类型 / 关键点操作 ----
bool canvas_view::box_has_point(int box_idx) const {
    if (!proj_ || current_ < 0) return false;
    const auto& boxes = proj_->images[current_].boxes;
    if (box_idx < 0 || box_idx >= (int)boxes.size()) return false;
    return boxes[box_idx].has_point();
}

anno::box_kind canvas_view::box_kind_at(int box_idx) const {
    if (!proj_ || current_ < 0) return anno::box_kind::normal;
    const auto& boxes = proj_->images[current_].boxes;
    if (box_idx < 0 || box_idx >= (int)boxes.size()) return anno::box_kind::normal;
    return boxes[box_idx].kind;
}

void canvas_view::toggle_box_kind(int box_idx) {
    if (!proj_ || current_ < 0) return;
    auto& boxes = proj_->images[current_].boxes;
    if (box_idx < 0 || box_idx >= (int)boxes.size()) return;
    auto& bx = boxes[box_idx];
    push_undo("切换框类型");
    if (bx.kind == anno::box_kind::normal) {
        bx.kind = anno::box_kind::protected_box;
        bool had = !bx.points.empty();
        bx.points.clear();   // 保护框不允许打点
        if (on_message_)
            on_message_(had ? "已转为保护框，原有关键点已清除（保护框不参与关键点学习）"
                            : "已转为保护框（不允许打点）");
    } else {
        bx.kind = anno::box_kind::normal;
        if (on_message_) on_message_("已转为普通框（可打点）");
    }
    notify_change();
}

int canvas_view::next_point_id() const {
    if (!proj_) return 1;
    int mx = 0;
    for (const auto& im : proj_->images)
        for (const auto& b : im.boxes)
            for (const auto& p : b.points) mx = std::max(mx, p.id);
    return mx + 1;
}

void canvas_view::place_point(int box_idx, float ix, float iy) {
    if (!proj_ || current_ < 0) return;
    auto& boxes = proj_->images[current_].boxes;
    if (box_idx < 0 || box_idx >= (int)boxes.size()) return;
    auto& bx = boxes[box_idx];
    if (bx.kind == anno::box_kind::protected_box) return;
    float iw = (float)proj_->images[current_].width;
    float ih = (float)proj_->images[current_].height;
    if (iw > 0) ix = std::max(0.0f, std::min(iw - 1.0f, ix));
    if (ih > 0) iy = std::max(0.0f, std::min(ih - 1.0f, iy));
    push_undo("打点");
    const char* kind_name = (tool_point_kind_ == anno::point_kind::accurate) ? "准确点" : "遮挡点";
    const bool attach = (tool_point_role_ == anno::point_role::attached);
    // 附属点每框至多 1 个：已存在则原地更新；普通点不限数量，每次新增
    anno::keypoint* existing = nullptr;
    if (attach)
        for (auto& p : bx.points)
            if (p.role == anno::point_role::attached) { existing = &p; break; }
    if (existing) {
        existing->x = ix;
        existing->y = iy;
        existing->kind = tool_point_kind_;
        if (on_message_)
            on_message_(std::string("附属关键点已更新为") + kind_name + "（跟随框，每框 1 个）");
    } else {
        anno::keypoint p;
        p.id = next_point_id();
        p.x = ix;
        p.y = iy;
        p.kind = tool_point_kind_;
        p.role = tool_point_role_;
        bx.points.push_back(p);
        if (on_message_)
            on_message_(std::string("已为「") + proj_->label_name(bx.label_id) + "」添加" +
                        (attach ? "附属关键点" : "普通关键点") + "·" + kind_name +
                        (attach ? "（跟随框，DSWY 用，右键可切换/删除）"
                                : "（不限数量，右键可切换/删除）"));
    }
    notify_change();
}

void canvas_view::delete_point(int box_idx, int pt_idx) {
    if (!proj_ || current_ < 0) return;
    auto& boxes = proj_->images[current_].boxes;
    if (box_idx < 0 || box_idx >= (int)boxes.size()) return;
    auto& bx = boxes[box_idx];
    if (pt_idx < 0 || pt_idx >= (int)bx.points.size()) return;
    push_undo("删除关键点");
    bx.points.erase(bx.points.begin() + pt_idx);
    if (on_message_) on_message_("已删除命中处的关键点");
    notify_change();
}

void canvas_view::delete_all_points(int box_idx) {
    if (!proj_ || current_ < 0) return;
    auto& boxes = proj_->images[current_].boxes;
    if (box_idx < 0 || box_idx >= (int)boxes.size()) return;
    auto& bx = boxes[box_idx];
    if (bx.points.empty()) return;
    push_undo("删除关键点");
    bx.points.clear();
    if (on_message_) on_message_("已删除该框的全部关键点");
    notify_change();
}

void canvas_view::toggle_point_kind(int box_idx, int pt_idx) {
    if (!proj_ || current_ < 0) return;
    auto& boxes = proj_->images[current_].boxes;
    if (box_idx < 0 || box_idx >= (int)boxes.size()) return;
    auto& bx = boxes[box_idx];
    if (pt_idx < 0 || pt_idx >= (int)bx.points.size()) return;
    push_undo("切换关键点精度");
    auto& p = bx.points[pt_idx];
    p.kind = (p.kind == anno::point_kind::accurate) ? anno::point_kind::occluded
                                                    : anno::point_kind::accurate;
    if (on_message_)
        on_message_(p.kind == anno::point_kind::accurate ? "命中点已反转为准确点"
                                                         : "命中点已反转为遮挡点");
    notify_change();
}

void canvas_view::toggle_point_role(int box_idx, int pt_idx) {
    if (!proj_ || current_ < 0) return;
    auto& boxes = proj_->images[current_].boxes;
    if (box_idx < 0 || box_idx >= (int)boxes.size()) return;
    auto& bx = boxes[box_idx];
    if (pt_idx < 0 || pt_idx >= (int)bx.points.size()) return;
    auto& p = bx.points[pt_idx];
    if (p.role == anno::point_role::normal) {
        // 转附属：每框至多 1 个，已有附属点则拒绝（不覆盖数据）
        for (int i = 0; i < (int)bx.points.size(); ++i)
            if (i != pt_idx && bx.points[i].role == anno::point_role::attached) {
                if (on_message_)
                    on_message_("该框已有附属关键点（每框至多 1 个），未转换；可先删除原附属点");
                return;
            }
    }
    push_undo("切换关键点归属");
    p.role = (p.role == anno::point_role::attached) ? anno::point_role::normal
                                                    : anno::point_role::attached;
    if (on_message_)
        on_message_(p.role == anno::point_role::attached
                        ? "命中点已转为附属关键点（DSWY 跟随点）"
                        : "命中点已转为普通关键点（DSWY 不再使用该点）");
    notify_change();
}

// ---- 事件 ----
bool canvas_view::handle_event(ui::ui_event& e) {
    switch (e.type) {
        case ui::ui_event_type::mouse_button_down: return handle_mouse_down(e);
        case ui::ui_event_type::mouse_button_up: return handle_mouse_up(e);
        case ui::ui_event_type::mouse_motion: return handle_mouse_move(e);
        case ui::ui_event_type::mouse_wheel: {
            auto* m = e.mouse();
            if (!m) return false;
            rect b = canvas_->get_bounds();
            if (m->x < b.x || m->x >= b.x + b.width || m->y < b.y || m->y >= b.y + b.height)
                return false;
            if (m->wheel_y != 0) {
                zoom_at(b, m->x, m->y, std::pow(1.15f, (float)m->wheel_y));
                return true;
            }
            return false;
        }
        case ui::ui_event_type::key_down:
            return handle_key(e);
        default:
            return false;
    }
}

bool canvas_view::handle_mouse_down(ui::ui_event& e) {
    auto* m = e.mouse();
    if (!m || !canvas_ || !proj_ || current_ < 0) return false;
    rect b = canvas_->get_bounds();
    bool inside = m->x >= b.x && m->x < b.x + b.width && m->y >= b.y && m->y < b.y + b.height;

    float ix, iy;
    screen_to_image(b, m->x, m->y, ix, iy);

    // 中键 / 右键拖拽平移；右键单击命中框时弹上下文菜单（抬起时判定）
    if ((m->button == 2 || m->button == 3) && inside) {
        drag_ = drag_mode::pan;
        drag_button_ = m->button;
        last_sx_ = m->x;
        last_sy_ = m->y;
        moved_ = false;
        ctx_candidate_ = (m->button == 3) ? hit_box(ix, iy) : -1;
        // 点命中优先：右键落点靠近关键点时弹点菜单，否则弹框菜单
        ctx_point_candidate_ =
            (m->button == 3) ? hit_point(ix, iy, &ctx_point_index_) : -1;
        if (ctx_point_candidate_ < 0) ctx_point_index_ = -1;
        if (ctx_point_candidate_ >= 0) ctx_candidate_ = -1;
        ctx_down_sx_ = (float)m->x;
        ctx_down_sy_ = (float)m->y;
        return true;
    }
    if (m->button != 1 || !inside) return false;

    drag_button_ = 1;
    start_ix_ = ix;
    start_iy_ = iy;
    moved_ = false;

    // 点工具：单击打点（拖框/缩放/画框在框工具下进行）
    if (tool_ == tool_point) {
        drag_ = drag_mode::point_click;
        return true;
    }

    auto& boxes = proj_->images[current_].boxes;

    // 1) 选中框控制点
    int handle = hit_handle(ix, iy);
    if (handle >= 0) {
        drag_ = drag_mode::resize;
        drag_handle_ = handle;
        const auto& bx = boxes[selected_];
        orig_x_ = bx.x; orig_y_ = bx.y; orig_w_ = bx.w; orig_h_ = bx.h;
        pending_boxes_ = boxes;
        return true;
    }
    // 2) 命中已有框 → 选中并准备移动
    int hit = hit_box(ix, iy);
    if (hit >= 0) {
        if (selected_ != hit) select_box(hit);
        drag_ = drag_mode::move;
        const auto& bx = boxes[hit];
        orig_x_ = bx.x; orig_y_ = bx.y; orig_w_ = bx.w; orig_h_ = bx.h;
        pending_boxes_ = boxes;
        return true;
    }
    // 3) 空白处 → 绘制新框
    drag_ = drag_mode::draw;
    preview_x_ = ix;
    preview_y_ = iy;
    preview_w_ = 0;
    preview_h_ = 0;
    pending_boxes_ = boxes;
    return true;
}

bool canvas_view::handle_mouse_move(ui::ui_event& e) {
    auto* m = e.mouse();
    if (!m || !canvas_) return false;
    rect b = canvas_->get_bounds();
    bool inside = m->x >= b.x && m->x < b.x + b.width && m->y >= b.y && m->y < b.y + b.height;

    if (drag_ == drag_mode::none) {
        if (inside && proj_ && current_ >= 0) {
            float ix, iy;
            screen_to_image(b, m->x, m->y, ix, iy);
            if (on_cursor_) on_cursor_((int)ix, (int)iy);
            return true;   // 占住画布内的移动事件
        }
        return false;
    }

    moved_ = true;
    float ix, iy;
    screen_to_image(b, m->x, m->y, ix, iy);

    switch (drag_) {
        case drag_mode::pan:
            pan_x_ += (m->x - last_sx_);
            pan_y_ += (m->y - last_sy_);
            last_sx_ = m->x;
            last_sy_ = m->y;
            break;
        case drag_mode::draw: {
            preview_x_ = std::min(start_ix_, ix);
            preview_y_ = std::min(start_iy_, iy);
            preview_w_ = std::fabs(ix - start_ix_);
            preview_h_ = std::fabs(iy - start_iy_);
            break;
        }
        case drag_mode::move: {
            if (!proj_ || selected_ < 0) break;
            auto& boxes = proj_->images[current_].boxes;
            if (selected_ >= (int)boxes.size()) break;
            auto& bx = boxes[selected_];
            float dx = ix - start_ix_, dy = iy - start_iy_;
            float iw = (float)proj_->images[current_].width;
            float ih = (float)proj_->images[current_].height;
            bx.x = orig_x_ + dx;
            bx.y = orig_y_ + dy;
            if (iw > 0) bx.x = std::max(-bx.w + 2.0, std::min((double)iw - 2.0, bx.x));
            if (ih > 0) bx.y = std::max(-bx.h + 2.0, std::min((double)ih - 2.0, bx.y));
            break;
        }
        case drag_mode::resize: {
            if (!proj_ || selected_ < 0) break;
            auto& boxes = proj_->images[current_].boxes;
            if (selected_ >= (int)boxes.size()) break;
            auto& bx = boxes[selected_];
            float x1 = orig_x_, y1 = orig_y_, x2 = orig_x_ + orig_w_, y2 = orig_y_ + orig_h_;
            // 0=左上 1=上 2=右上 3=右 4=右下 5=下 6=左下 7=左
            if (drag_handle_ == 0 || drag_handle_ == 6 || drag_handle_ == 7) x1 = ix;
            if (drag_handle_ == 2 || drag_handle_ == 3 || drag_handle_ == 4) x2 = ix;
            if (drag_handle_ == 0 || drag_handle_ == 1 || drag_handle_ == 2) y1 = iy;
            if (drag_handle_ == 4 || drag_handle_ == 5 || drag_handle_ == 6) y2 = iy;
            bx.x = std::min(x1, x2);
            bx.y = std::min(y1, y2);
            bx.w = std::fabs(x2 - x1);
            bx.h = std::fabs(y2 - y1);
            break;
        }
        default:
            break;
    }
    if (on_cursor_) on_cursor_((int)ix, (int)iy);
    return true;
}

bool canvas_view::handle_mouse_up(ui::ui_event& e) {
    auto* m = e.mouse();
    if (!m || drag_ == drag_mode::none) return false;

    drag_mode mode = drag_;
    drag_ = drag_mode::none;

    if (mode == drag_mode::pan) {
        // 右键且几乎未移动 → 视为单击：点命中弹点菜单，否则弹标注框菜单
        bool is_click = std::fabs((float)m->x - ctx_down_sx_) < 4.0f &&
                        std::fabs((float)m->y - ctx_down_sy_) < 4.0f;
        if (drag_button_ == 3 && is_click && ctx_point_candidate_ >= 0) {
            select_box(ctx_point_candidate_);
            if (on_point_context_menu_)
                on_point_context_menu_(ctx_point_candidate_, ctx_point_index_, m->x, m->y);
        } else if (drag_button_ == 3 && is_click && ctx_candidate_ >= 0) {
            select_box(ctx_candidate_);
            if (on_context_menu_) on_context_menu_(ctx_candidate_, m->x, m->y);
        }
        ctx_candidate_ = -1;
        ctx_point_candidate_ = -1;
        ctx_point_index_ = -1;
        return true;
    }

    if (!proj_ || current_ < 0) return true;

    if (mode == drag_mode::point_click) {
        float ix, iy;
        rect b = canvas_->get_bounds();
        screen_to_image(b, m->x, m->y, ix, iy);
        if (!moved_) {
            int hit = hit_box(ix, iy);
            if (hit < 0) {
                if (on_message_) on_message_("打点位置不在任何标注框内，请在普通框内打点");
            } else if (proj_->images[current_].boxes[hit].kind == anno::box_kind::protected_box) {
                select_box(hit);
                if (on_message_) on_message_("保护框不允许打点");
            } else {
                place_point(hit, ix, iy);
                select_box(hit);
            }
        }
        return true;
    }

    if (mode == drag_mode::draw) {
        float min_size = 2.0f / std::max(scale_, 0.01f);
        if (preview_w_ >= min_size && preview_h_ >= min_size) {
            // 标签：当前标签无效时请求创建
            int label = current_label_;
            if (!proj_->find_label(label)) {
                label = on_create_label_ ? on_create_label_() : -1;
                if (!proj_->find_label(label)) {
                    preview_w_ = preview_h_ = 0;
                    return true;
                }
                current_label_ = label;
            }
            undo_item item;
            item.image_index = current_;
            item.boxes = pending_boxes_;
            undo_stack_.push_back(std::move(item));
            if ((int)undo_stack_.size() > kMaxUndo) undo_stack_.erase(undo_stack_.begin());
            redo_stack_.clear();

            anno::bbox nb;
            nb.label_id = label;
            nb.kind = tool_box_kind_;
            nb.x = preview_x_;
            nb.y = preview_y_;
            nb.w = preview_w_;
            nb.h = preview_h_;
            auto& boxes = proj_->images[current_].boxes;
            boxes.push_back(nb);
            select_box((int)boxes.size() - 1);
            notify_change();
        }
        preview_w_ = preview_h_ = 0;
        return true;
    }

    // move / resize：有实际改动才入撤销栈
    if (moved_) {
        undo_item item;
        item.image_index = current_;
        item.boxes = pending_boxes_;
        undo_stack_.push_back(std::move(item));
        if ((int)undo_stack_.size() > kMaxUndo) undo_stack_.erase(undo_stack_.begin());
        redo_stack_.clear();
        notify_change();
    } else if (mode == drag_mode::move && m->button == 1) {
        // 单击空白：取消选中
        float ix, iy;
        rect b = canvas_->get_bounds();
        screen_to_image(b, m->x, m->y, ix, iy);
        if (hit_box(ix, iy) < 0) select_box(-1);
    }
    return true;
}

bool canvas_view::handle_key(ui::ui_event& e) {
    if (key_gate_ && key_gate_()) return false;
    auto* k = e.key();
    if (!k) return false;
    int key = k->key_code;
    bool ctrl = (k->modifiers & (int)ui::ui_key_mod::ctrl) != 0;
    bool shift = (k->modifiers & (int)ui::ui_key_mod::shift) != 0;

    if (ctrl && key == (int)ui::ui_key_code::z) {
        return shift ? redo() : undo();
    }
    if (ctrl && key == (int)ui::ui_key_code::y) return redo();
    if (key == (int)ui::ui_key_code::delete_key || key == (int)ui::ui_key_code::backspace) {
        // 点工具下 Delete 只删关键点（该框全部），避免误删整框；框工具下删除选中框
        if (tool_ == tool_point && selected_ >= 0 && box_has_point(selected_))
            delete_all_points(selected_);
        else delete_selected();
        return true;
    }
    if (key == (int)ui::ui_key_code::escape) {
        if (drag_ != drag_mode::none) {
            drag_ = drag_mode::none;
            preview_w_ = preview_h_ = 0;
        } else {
            select_box(-1);
        }
        return true;
    }
    // 其余按键交给宿主快捷键
    if (on_key_) return on_key_(e);
    return false;
}

// ---- 绘制 ----
void canvas_view::paint(ui::ui_renderer* r, const rect& content, float dt) {
    (void)dt;
    if (!r) return;

    // 画布底色
    r->draw_rect(content, color::from_hex(0x232528));

    ui::ui_texture* tex = current_texture();
    if (!proj_ || current_ < 0 || !tex) {
        // 空状态提示
        auto* font = ui::font_manager::instance().get_default_font(15);
        if (font) {
            std::string hint = proj_ ? "选择左侧图片开始标注" : "打开图片集开始标注";
            int w = (int)hint.size() * 8;
            r->draw_text(hint,
                         point(content.x + (content.width - w) / 2, content.y + content.height / 2 - 8),
                         font, color::from_hex(0x8A8F98));
        }
        return;
    }

    // 首次显示（或换图后）自适应缩放：大图完整可见
    if (!view_inited_) init_view(content);

    r->push_scissor(content);

    float iw = (float)tex->get_width(), ih = (float)tex->get_height();
    rect dst(content.x + (int)std::lround(pan_x_), content.y + (int)std::lround(pan_y_),
             (int)std::lround(iw * scale_), (int)std::lround(ih * scale_));
    r->draw_texture(tex, dst, nullptr);

    const auto& boxes = proj_->images[current_].boxes;
    auto* font = ui::font_manager::instance().get_default_font(12);

    for (int i = 0; i < (int)boxes.size(); ++i) {
        const auto& bx = boxes[i];
        std::uint32_t rgb = proj_->label_color(bx.label_id);
        color lc((uint8_t)((rgb >> 16) & 0xFF), (uint8_t)((rgb >> 8) & 0xFF),
                 (uint8_t)(rgb & 0xFF), 255);
        point p1 = image_to_screen(content, bx.x, bx.y);
        point p2 = image_to_screen(content, bx.x + bx.w, bx.y + bx.h);
        rect box_r(p1.x, p1.y, p2.x - p1.x, p2.y - p1.y);

        bool sel = (i == selected_);
        bool prot = (bx.kind == anno::box_kind::protected_box);
        // 半透明填充 + 描边（保护框：虚线边框，与普通框实线区分）
        if (prot) {
            r->draw_rect(box_r, color(lc.r, lc.g, lc.b, sel ? 40 : 22));
            draw_dashed_rect(r, box_r, sel ? color::white() : lc);
        } else {
            r->draw_rect(box_r, color(lc.r, lc.g, lc.b, sel ? 40 : 22), lc, sel ? 3 : 2);
        }

        // 类别标签条（保护框加前缀）
        if (font) {
            std::string name = (prot ? std::string("保护·") : std::string()) +
                               proj_->label_name(bx.label_id);
            int tw = 0;
            for (unsigned char c : name) tw += (c >= 0x80) ? 12 : 7;
            rect tag(p1.x, p1.y - 18, tw + 10, 17);
            if (tag.y < content.y) tag.y = p1.y + 1;
            r->draw_rect(tag, color(lc.r, lc.g, lc.b, 230));
            r->draw_text(name, point(tag.x + 5, tag.y + 2), font, color::white());
        }

        // 选中框控制点
        if (sel) {
            int hs[8][2] = {
                {p1.x, p1.y}, {(p1.x + p2.x) / 2, p1.y}, {p2.x, p1.y}, {p2.x, (p1.y + p2.y) / 2},
                {p2.x, p2.y}, {(p1.x + p2.x) / 2, p2.y}, {p1.x, p2.y}, {p1.x, (p1.y + p2.y) / 2}};
            for (int h = 0; h < 8; ++h) {
                rect hr(hs[h][0] - kHandlePx / 2, hs[h][1] - kHandlePx / 2, kHandlePx, kHandlePx);
                r->draw_rect(hr, color::white(), color::from_hex(0x303236), 1);
            }
        }
    }

    // 关键点：形状=归属（圆=附属点，方=普通点），填充=精度（实=准确，空+叉=遮挡）
    for (int i = 0; i < (int)boxes.size(); ++i) {
        for (const auto& p : boxes[i].points) {
            point sp = image_to_screen(content, p.x, p.y);
            bool acc = (p.kind == anno::point_kind::accurate);
            bool normal = (p.role == anno::point_role::normal);
            color cfill = acc ? color(0, 229, 192, 255) : color(35, 37, 40, 230);
            color cline = acc ? color(8, 20, 18, 255) : color(255, 176, 32, 255);
            if (normal) {
                int half = (i == selected_) ? 6 : 5;
                rect sq(sp.x - half, sp.y - half, half * 2, half * 2);
                r->draw_rect(sq, cfill, cline, 2);
            } else {
                r->draw_circle(sp, (i == selected_) ? 6 : 5, cfill, cline);
            }
            if (!acc) {
                r->draw_line(point(sp.x - 3, sp.y - 3), point(sp.x + 3, sp.y + 3), cline, 2);
                r->draw_line(point(sp.x - 3, sp.y + 3), point(sp.x + 3, sp.y - 3), cline, 2);
            }
        }
    }

    // 绘制中的预览框
    if (drag_ == drag_mode::draw && preview_w_ > 0 && preview_h_ > 0) {
        point p1 = image_to_screen(content, preview_x_, preview_y_);
        point p2 = image_to_screen(content, preview_x_ + preview_w_, preview_y_ + preview_h_);
        rect box_r(p1.x, p1.y, p2.x - p1.x, p2.y - p1.y);
        r->draw_rect(box_r, color(255, 255, 255, 18), color::white(), 2);
    }

    r->pop_scissor();
}

} // namespace ui_anno
