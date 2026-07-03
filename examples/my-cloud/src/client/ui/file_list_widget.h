#pragma once

#include <vector>
#include <string>
#include <functional>
#include <set>
#include <chrono>
#include "common/types.h"
#include "UI/Window/control/base.h"
#include "UI/Window/core/ui_renderer.h"
#include "UI/Window/core/ui_event.h"
#include "UI/Window/core/font_manager.h"
#include "UI/Window/theme.h"

namespace mycloud {

struct FileItemClickEvent {
    size_t index;
    const FileMetadata* file;
    bool is_double_click;
    bool is_right_click;
};

struct FileListStyle {
    ui::color background = ui::color::transparent();
    ui::color header_bg = ui::color::transparent();
    ui::color header_text = ui::color::transparent();
    ui::color row_bg = ui::color::transparent();
    ui::color row_hover_bg = ui::color::transparent();
    ui::color row_selected_bg = ui::color::transparent();
    ui::color row_text = ui::color::transparent();
    ui::color row_selected_text = ui::color::transparent();
    ui::color dir_icon_color = ui::color::transparent();
    ui::color file_icon_color = ui::color::transparent();
    ui::color border_color = ui::color::transparent();
    ui::color scrollbar_track = ui::color::transparent();
    ui::color scrollbar_thumb = ui::color::transparent();

    int row_height = 36;
    int header_height = 32;
    int column_padding = 12;

    void apply_theme() {
        auto& pal = ui::theme_manager::get().palette();
        if (background.a == 0) background = pal.surface;
        if (header_bg.a == 0) header_bg = pal.surface_variant;
        if (header_text.a == 0) header_text = pal.on_surface_variant;
        if (row_bg.a == 0) row_bg = pal.surface;
        if (row_hover_bg.a == 0) row_hover_bg = pal.primary_container.with_alpha(40);
        if (row_selected_bg.a == 0) row_selected_bg = pal.primary_container.with_alpha(80);
        if (row_text.a == 0) row_text = pal.on_surface;
        if (row_selected_text.a == 0) row_selected_text = pal.primary;
        if (dir_icon_color.a == 0) dir_icon_color = ui::color(255, 193, 7);
        if (file_icon_color.a == 0) file_icon_color = pal.on_surface_variant;
        if (border_color.a == 0) border_color = pal.outline_variant;
        if (scrollbar_track.a == 0) scrollbar_track = pal.outline_variant.with_alpha(40);
        if (scrollbar_thumb.a == 0) scrollbar_thumb = pal.outline_variant;
    }
};

class FileListWidget : public ui::control::control_base {
public:
    static constexpr ui::control_type get_static_type() {
        return ui::control_type::list_view;
    }
    static ui::control::control_base* create() { return new FileListWidget(); }

    FileListWidget() { bounds_ = ui::rect(0, 0, 600, 400); }
    ui::control_type get_type() const override { return ui::control_type::list_view; }

    void set_files(const std::vector<FileMetadata>& files);
    void clear();

    const std::vector<FileMetadata>& get_files() const { return files_; }

    std::vector<FileMetadata> get_selected_files() const;
    void select_all();
    void deselect_all();
    void select_index(size_t index);
    void deselect_index(size_t index);
    bool is_selected(size_t index) const;

    enum class ViewMode { List, Grid };
    void set_view_mode(ViewMode mode) { view_mode_ = mode; }
    ViewMode get_view_mode() const { return view_mode_; }

    enum class FileFilter { All, Image, Video, Document, Music };
    void set_filter(FileFilter filter);
    FileFilter get_filter() const { return current_filter_; }

    void set_on_item_click(std::function<void(const FileItemClickEvent&)> cb) {
        on_item_click_ = std::move(cb);
    }
    void set_on_item_double_click(std::function<void(size_t, const FileMetadata*)> cb) {
        on_item_double_click_ = std::move(cb);
    }
    void set_on_selection_changed(std::function<void(const std::set<size_t>&)> cb) {
        on_selection_changed_ = std::move(cb);
    }

    void set_style(const FileListStyle& style) { style_ = style; }
    FileListStyle& get_style() { return style_; }

    void set_column_widths(int name_width, int size_width, int time_width) {
        col_name_width_ = name_width;
        col_size_width_ = size_width;
        col_time_width_ = time_width;
    }

    void render(ui::ui_renderer* renderer) override;
    bool handle_event(ui::ui_event& e) override;
    bool is_focusable() const override { return true; }
    void set_focused(bool focused) override { has_focus_ = focused; }
    bool is_focused() const override { return has_focus_; }

    static ui::color get_type_color(const std::string& ext);
    static std::string format_file_size(uint64_t size);
    static std::string format_time(uint64_t timestamp);

private:
    struct SortColumn {
        enum Col { Name, Size, Time } col = Name;
        bool ascending = true;
    };

    std::vector<FileMetadata> files_;
    std::vector<FileMetadata> filtered_files_;
    std::set<size_t> selected_indices_;
    int scroll_offset_ = 0;
    int hovered_index_ = -1;
    ViewMode view_mode_ = ViewMode::List;
    FileFilter current_filter_ = FileFilter::All;
    FileListStyle style_;
    bool has_focus_ = false;
    SortColumn sort_;

    int col_name_width_ = 300;
    int col_size_width_ = 100;
    int col_time_width_ = 180;

    bool is_dragging_scrollbar_ = false;
    int scrollbar_drag_start_y_ = 0;
    int scrollbar_drag_start_offset_ = 0;

    std::chrono::steady_clock::time_point last_click_time_;
    size_t last_click_index_ = static_cast<size_t>(-1);

    std::function<void(const FileItemClickEvent&)> on_item_click_;
    std::function<void(size_t, const FileMetadata*)> on_item_double_click_;
    std::function<void(const std::set<size_t>&)> on_selection_changed_;

    void sort_files();
    void apply_filter();
    bool matches_filter(const FileMetadata& file) const;
    int get_content_height() const;
    int get_row_index_at_y(int y) const;
    void render_header(ui::ui_renderer* renderer);
    void render_row(ui::ui_renderer* renderer, size_t index, int y);
    void render_scrollbar(ui::ui_renderer* renderer);
    std::string get_file_icon_text(const FileMetadata& file) const;
    ui::color get_file_icon_color(const FileMetadata& file) const;
};

} // namespace mycloud
