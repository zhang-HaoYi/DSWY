#include "file_list_widget.h"
#include <algorithm>
#include <ctime>
#include <chrono>
#include <sstream>
#include <iomanip>

namespace mycloud {

ui::color FileListWidget::get_type_color(const std::string& ext) {
    static const std::set<std::string> image_exts = {"jpg", "jpeg", "png", "gif", "bmp", "webp", "svg", "ico"};
    static const std::set<std::string> video_exts = {"mp4", "avi", "mkv", "mov", "wmv", "flv", "webm", "m4v"};
    static const std::set<std::string> audio_exts = {"mp3", "wav", "flac", "aac", "ogg", "wma", "m4a"};
    static const std::set<std::string> doc_exts = {"txt", "doc", "docx", "pdf", "xls", "xlsx", "ppt", "pptx", "md"};
    static const std::set<std::string> code_exts = {"cpp", "h", "hpp", "c", "cs", "js", "ts", "py", "java", "go", "rs"};
    static const std::set<std::string> archive_exts = {"zip", "rar", "7z", "tar", "gz"};

    std::string lower_ext = ext;
    std::transform(lower_ext.begin(), lower_ext.end(), lower_ext.begin(), ::tolower);

    if (image_exts.count(lower_ext)) return ui::color(76, 175, 80);
    if (video_exts.count(lower_ext)) return ui::color(244, 67, 54);
    if (audio_exts.count(lower_ext)) return ui::color(156, 39, 176);
    if (doc_exts.count(lower_ext)) return ui::color(33, 150, 243);
    if (code_exts.count(lower_ext)) return ui::color(0, 150, 136);
    if (archive_exts.count(lower_ext)) return ui::color(121, 85, 72);
    return ui::color(158, 158, 158);
}

void FileListWidget::set_files(const std::vector<FileMetadata>& files) {
    files_ = files;
    selected_indices_.clear();
    hovered_index_ = -1;
    scroll_offset_ = 0;
    sort_files();
}

void FileListWidget::clear() {
    files_.clear();
    filtered_files_.clear();
    selected_indices_.clear();
    hovered_index_ = -1;
    scroll_offset_ = 0;
}

std::vector<FileMetadata> FileListWidget::get_selected_files() const {
    std::vector<FileMetadata> selected;
    for (size_t idx : selected_indices_) {
        if (idx < filtered_files_.size()) {
            selected.push_back(filtered_files_[idx]);
        }
    }
    return selected;
}

void FileListWidget::select_all() {
    selected_indices_.clear();
    for (size_t i = 0; i < filtered_files_.size(); ++i) {
        selected_indices_.insert(i);
    }
}

void FileListWidget::deselect_all() {
    selected_indices_.clear();
}

void FileListWidget::select_index(size_t index) {
    if (index < filtered_files_.size()) {
        selected_indices_.insert(index);
    }
}

void FileListWidget::deselect_index(size_t index) {
    selected_indices_.erase(index);
}

bool FileListWidget::is_selected(size_t index) const {
    return selected_indices_.count(index) > 0;
}

void FileListWidget::set_filter(FileFilter filter) {
    current_filter_ = filter;
    apply_filter();
}

void FileListWidget::sort_files() {
    std::stable_sort(files_.begin(), files_.end(), [this](const FileMetadata& a, const FileMetadata& b) {
        if (a.type != b.type) return a.type == FileType::DIRECTORY;
        bool cmp = a.name < b.name;
        return sort_.ascending ? cmp : !cmp;
    });
    apply_filter();
}

void FileListWidget::apply_filter() {
    filtered_files_.clear();
    for (const auto& file : files_) {
        if (matches_filter(file)) {
            filtered_files_.push_back(file);
        }
    }
}

bool FileListWidget::matches_filter(const FileMetadata& file) const {
    if (current_filter_ == FileFilter::All) return true;
    if (file.type == FileType::DIRECTORY) return true;
    std::string ext = file.name.substr(file.name.find_last_of('.') + 1);
    std::transform(ext.begin(), ext.end(), ext.begin(), ::tolower);
    static const std::set<std::string> image_exts = {"jpg", "jpeg", "png", "gif", "bmp", "webp", "svg"};
    static const std::set<std::string> video_exts = {"mp4", "avi", "mkv", "mov", "wmv", "flv", "webm"};
    static const std::set<std::string> doc_exts = {"txt", "doc", "docx", "pdf", "xls", "xlsx", "ppt", "pptx", "md", "json", "xml", "csv"};
    static const std::set<std::string> music_exts = {"mp3", "wav", "flac", "aac", "ogg", "wma", "m4a"};
    switch (current_filter_) {
        case FileFilter::Image: return image_exts.count(ext) > 0;
        case FileFilter::Video: return video_exts.count(ext) > 0;
        case FileFilter::Document: return doc_exts.count(ext) > 0;
        case FileFilter::Music: return music_exts.count(ext) > 0;
        default: return true;
    }
}

int FileListWidget::get_content_height() const {
    return static_cast<int>(filtered_files_.size()) * style_.row_height + style_.header_height;
}

int FileListWidget::get_row_index_at_y(int y) const {
    int relative_y = y - bounds_.y - style_.header_height + scroll_offset_;
    if (relative_y < 0) return -1;
    int idx = relative_y / style_.row_height;
    if (idx >= 0 && idx < static_cast<int>(filtered_files_.size())) return idx;
    return -1;
}

std::string FileListWidget::format_file_size(uint64_t size) {
    if (size < 1024) return std::to_string(size) + " B";
    if (size < 1024 * 1024) {
        std::ostringstream oss;
        oss << std::fixed << std::setprecision(1) << (size / 1024.0) << " KB";
        return oss.str();
    }
    if (size < 1024ULL * 1024 * 1024) {
        std::ostringstream oss;
        oss << std::fixed << std::setprecision(1) << (size / (1024.0 * 1024.0)) << " MB";
        return oss.str();
    }
    std::ostringstream oss;
    oss << std::fixed << std::setprecision(2) << (size / (1024.0 * 1024.0 * 1024.0)) << " GB";
    return oss.str();
}

std::string FileListWidget::format_time(uint64_t timestamp) {
    if (timestamp == 0) return "-";
    time_t t = static_cast<time_t>(timestamp);
    struct tm* tm_info = localtime(&t);
    if (!tm_info) return "-";
    char buffer[64];
    strftime(buffer, sizeof(buffer), "%Y-%m-%d %H:%M", tm_info);
    return std::string(buffer);
}

void FileListWidget::render(ui::ui_renderer* renderer) {
    if (!visible_ || !renderer) return;
    style_.apply_theme();
    renderer->draw_rect(bounds_, style_.background);
    render_header(renderer);
    ui::rect content_area(bounds_.x, bounds_.y + style_.header_height,
                          bounds_.width, bounds_.height - style_.header_height);
    renderer->push_scissor(content_area);
    int y = content_area.y - scroll_offset_;
    int visible_rows = content_area.height / style_.row_height + 2;
    int start_idx = scroll_offset_ / style_.row_height;
    for (int i = start_idx; i < static_cast<int>(filtered_files_.size()) && i < start_idx + visible_rows; ++i) {
        if (y + style_.row_height > content_area.y && y < content_area.get_bottom()) {
            render_row(renderer, i, y);
        }
        y += style_.row_height;
    }
    renderer->pop_scissor();
    render_scrollbar(renderer);
    renderer->draw_rect(bounds_, ui::color::transparent(), style_.border_color, 1);
}

void FileListWidget::render_header(ui::ui_renderer* renderer) {
    ui::rect header_rect(bounds_.x, bounds_.y, bounds_.width, style_.header_height);
    renderer->draw_rect(header_rect, style_.header_bg);
    auto* font = ui::font_manager::instance().get_default_font();
    if (!font) return;
    int text_y = header_rect.y + (style_.header_height - 14) / 2;
    renderer->draw_text("名称", ui::point(bounds_.x + style_.column_padding + 28, text_y), font, style_.header_text);
    int size_x = bounds_.x + col_name_width_ + style_.column_padding;
    renderer->draw_text("大小", ui::point(size_x, text_y), font, style_.header_text);
    int time_x = size_x + col_size_width_ + style_.column_padding;
    renderer->draw_text("修改时间", ui::point(time_x, text_y), font, style_.header_text);
    int act_x = time_x + col_time_width_ + style_.column_padding;
    renderer->draw_text("操作", ui::point(act_x, text_y), font, style_.header_text);
    renderer->draw_line(ui::point(header_rect.x, header_rect.get_bottom()),
                        ui::point(header_rect.get_right(), header_rect.get_bottom()),
                        style_.border_color);
}

void FileListWidget::render_row(ui::ui_renderer* renderer, size_t index, int y) {
    if (index >= filtered_files_.size()) return;
    const auto& file = filtered_files_[index];
    ui::rect row_rect(bounds_.x + 2, y, bounds_.width - 4, style_.row_height);
    bool is_selected = selected_indices_.count(index) > 0;
    ui::color bg = style_.row_bg;
    if (is_selected) {
        bg = style_.row_selected_bg;
    } else if (static_cast<int>(index) == hovered_index_) {
        bg = style_.row_hover_bg;
    }
    if (bg.a > 0) renderer->draw_rect(row_rect, bg);
    auto* font = ui::font_manager::instance().get_default_font();
    if (!font) return;
    int text_y = row_rect.y + (style_.row_height - 14) / 2;
    std::string icon_text = get_file_icon_text(file);
    ui::color icon_color = get_file_icon_color(file);
    renderer->draw_text(icon_text, ui::point(bounds_.x + style_.column_padding, text_y), font, icon_color);
    ui::color text_color = is_selected ? style_.row_selected_text : style_.row_text;
    renderer->draw_text(file.name, ui::point(bounds_.x + style_.column_padding + 28, text_y), font, text_color);
    int size_x = bounds_.x + col_name_width_ + style_.column_padding;
    std::string size_text = (file.type == FileType::DIRECTORY) ? "-" : format_file_size(file.size);
    renderer->draw_text(size_text, ui::point(size_x, text_y), font, style_.row_text);
    int time_x = size_x + col_size_width_ + style_.column_padding;
    std::string time_text = format_time(file.modified_time);
    renderer->draw_text(time_text, ui::point(time_x, text_y), font, style_.row_text);
    int act_x = time_x + col_time_width_ + style_.column_padding;
    renderer->draw_text("[下载]", ui::point(act_x, text_y), font, style_.header_text);
}

void FileListWidget::render_scrollbar(ui::ui_renderer* renderer) {
    int content_height = get_content_height() - style_.header_height;
    if (content_height <= bounds_.height - style_.header_height) return;
    int track_height = bounds_.height - style_.header_height;
    int thumb_height = std::max(20, track_height * (bounds_.height - style_.header_height) / content_height);
    int max_scroll = content_height - (bounds_.height - style_.header_height);
    int thumb_y = bounds_.y + style_.header_height +
                  (max_scroll > 0 ? (track_height - thumb_height) * scroll_offset_ / max_scroll : 0);
    ui::rect track_rect(bounds_.get_right() - 10, bounds_.y + style_.header_height, 8, track_height);
    renderer->draw_rect(track_rect, style_.scrollbar_track);
    ui::rect thumb_rect(bounds_.get_right() - 10, thumb_y, 8, thumb_height);
    renderer->draw_rect(thumb_rect, style_.scrollbar_thumb);
}

std::string FileListWidget::get_file_icon_text(const FileMetadata& file) const {
    if (file.type == FileType::DIRECTORY) return "\xE2\x96\xA1";
    std::string ext = file.name.substr(file.name.find_last_of('.') + 1);
    std::transform(ext.begin(), ext.end(), ext.begin(), ::tolower);
    static const std::set<std::string> image_exts = {"jpg", "jpeg", "png", "gif", "bmp", "webp", "svg", "ico"};
    static const std::set<std::string> audio_exts = {"mp3", "wav", "flac", "aac", "ogg"};
    static const std::set<std::string> doc_exts = {"txt", "md", "pdf", "doc", "docx"};
    if (image_exts.count(ext)) return "\xE2\x97\x8B";
    if (audio_exts.count(ext)) return "\xE2\x99\xAB";
    if (doc_exts.count(ext)) return "\xE2\x96\xAD";
    return "\xE2\x96\xB6";
}

ui::color FileListWidget::get_file_icon_color(const FileMetadata& file) const {
    if (file.type == FileType::DIRECTORY) return style_.dir_icon_color;
    std::string ext = file.name.substr(file.name.find_last_of('.') + 1);
    return get_type_color(ext);
}

bool FileListWidget::handle_event(ui::ui_event& e) {
    if (!enabled_ || !visible_) return false;
    auto* m = e.mouse();
    auto* kd = e.key();

    if (e.type == ui::ui_event_type::key_down && has_focus_ && kd) {
        switch (static_cast<ui::ui_key_code>(kd->key_code)) {
            case ui::ui_key_code::up:
                if (!selected_indices_.empty()) {
                    size_t idx = *selected_indices_.rbegin();
                    if (idx > 0) { selected_indices_.clear(); selected_indices_.insert(idx - 1); }
                } else if (!filtered_files_.empty()) { selected_indices_.insert(0); }
                if (on_selection_changed_) on_selection_changed_(selected_indices_);
                return true;
            case ui::ui_key_code::down:
                if (!selected_indices_.empty()) {
                    size_t idx = *selected_indices_.begin();
                    if (idx < filtered_files_.size() - 1) { selected_indices_.clear(); selected_indices_.insert(idx + 1); }
                } else if (!filtered_files_.empty()) { selected_indices_.insert(0); }
                if (on_selection_changed_) on_selection_changed_(selected_indices_);
                return true;
            case ui::ui_key_code::enter:
                if (!selected_indices_.empty()) {
                    size_t idx = *selected_indices_.begin();
                    if (idx < filtered_files_.size() && on_item_double_click_) {
                        on_item_double_click_(idx, &filtered_files_[idx]);
                    }
                }
                return true;
            case ui::ui_key_code::escape:
                selected_indices_.clear();
                if (on_selection_changed_) on_selection_changed_(selected_indices_);
                return true;
            default: break;
        }
        return false;
    }
    if (!m) return false;
    if (!bounds_.contains(m->x, m->y)) {
        hovered_index_ = -1;
        return false;
    }

    if (e.type == ui::ui_event_type::mouse_wheel) {
        int content_height = get_content_height() - style_.header_height;
        int max_scroll = std::max(0, content_height - (bounds_.height - style_.header_height));
        scroll_offset_ = std::clamp(scroll_offset_ - m->wheel_y * style_.row_height * 3, 0, max_scroll);
        return true;
    }

    if (e.type == ui::ui_event_type::mouse_motion) {
        if (is_dragging_scrollbar_) {
            int content_height = get_content_height() - style_.header_height;
            int track_height = bounds_.height - style_.header_height;
            int max_scroll = std::max(0, content_height - track_height);
            int delta = m->y - scrollbar_drag_start_y_;
            scroll_offset_ = std::clamp(scrollbar_drag_start_offset_ + delta, 0, max_scroll);
            return true;
        }
        hovered_index_ = get_row_index_at_y(m->y);
        return true;
    }

    if (e.type == ui::ui_event_type::mouse_button_down) {
        ui::rect scrollbar_area(bounds_.get_right() - 12, bounds_.y + style_.header_height,
                                12, bounds_.height - style_.header_height);
        if (scrollbar_area.contains(m->x, m->y)) {
            is_dragging_scrollbar_ = true;
            scrollbar_drag_start_y_ = m->y;
            scrollbar_drag_start_offset_ = scroll_offset_;
            return true;
        }

        int clicked_idx = get_row_index_at_y(m->y);
        if (clicked_idx >= 0 && clicked_idx < static_cast<int>(filtered_files_.size())) {
            bool is_right_click = (m->button == 2);
            if (is_right_click) {
                if (selected_indices_.count(clicked_idx) == 0) {
                    selected_indices_.clear();
                    selected_indices_.insert(clicked_idx);
                }
                if (on_selection_changed_) on_selection_changed_(selected_indices_);
                if (on_item_click_) {
                    FileItemClickEvent event{static_cast<size_t>(clicked_idx), &filtered_files_[clicked_idx], false, true};
                    on_item_click_(event);
                }
                return true;
            }

            bool ctrl_pressed = false;
            if (kd && kd->modifiers) {
                ctrl_pressed = (kd->modifiers & static_cast<int>(ui::ui_key_mod::ctrl)) != 0;
            }
            if (ctrl_pressed) {
                if (selected_indices_.count(clicked_idx)) selected_indices_.erase(clicked_idx);
                else selected_indices_.insert(clicked_idx);
            } else {
                selected_indices_.clear();
                selected_indices_.insert(clicked_idx);
            }
            if (on_selection_changed_) on_selection_changed_(selected_indices_);

            int now_ms = static_cast<int>(std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now() - last_click_time_).count());
            if (last_click_index_ == static_cast<size_t>(clicked_idx) && now_ms < 500 && now_ms > 0) {
                if (on_item_double_click_) {
                    on_item_double_click_(clicked_idx, &filtered_files_[clicked_idx]);
                }
                last_click_time_ = std::chrono::steady_clock::time_point();
                last_click_index_ = static_cast<size_t>(-1);
            } else {
                last_click_time_ = std::chrono::steady_clock::now();
                last_click_index_ = clicked_idx;
                if (on_item_click_) {
                    FileItemClickEvent event{static_cast<size_t>(clicked_idx), &filtered_files_[clicked_idx], false, false};
                    on_item_click_(event);
                }
            }
            return true;
        }
        return true;
    }

    if (e.type == ui::ui_event_type::mouse_button_up) {
        is_dragging_scrollbar_ = false;
        return true;
    }

    return false;
}

} // namespace mycloud
