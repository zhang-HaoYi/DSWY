#pragma once

#include "../../core/ui_types.h"
#include "../../core/ui_renderer.h"
#include <vector>
#include <functional>
#include <array>
#include <unordered_map>

namespace ui {
namespace layout {

struct layout_margin {
    int left = 0;
    int top = 0;
    int right = 0;
    int bottom = 0;

    layout_margin() = default;
    layout_margin(int all) : left(all), top(all), right(all), bottom(all) {}
    layout_margin(int h, int v) : left(h), top(v), right(h), bottom(v) {}
    layout_margin(int l, int t, int r, int b) : left(l), top(t), right(r), bottom(b) {}
};

struct layout_spacing {
    int horizontal = 4;
    int vertical = 4;
};

class layout_base {
public:
    virtual ~layout_base() = default;

    virtual void apply(rect& bounds) = 0;
    virtual void reset() = 0;

    void set_margin(const layout_margin& m) { margin_ = m; }
    void set_spacing(const layout_spacing& s) { spacing_ = s; }

protected:
    layout_margin margin_;
    layout_spacing spacing_;
};

class horizontal_layout : public layout_base {
public:
    void add_item(int width, std::function<void(const rect&)> callback = nullptr) {
        items_.push_back({width, callback});
    }

    void apply(rect& bounds) override {
        int x = bounds.x + margin_.left;
        int y = bounds.y + margin_.top;
        int h = bounds.height - margin_.top - margin_.bottom;

        for (auto& item : items_) {
            item.bounds = rect(x, y, item.width, h);
            x += item.width + spacing_.horizontal;
        }

        bounds.width = x - bounds.x - spacing_.horizontal + margin_.right;
    }

    void reset() override {
        items_.clear();
    }

    const std::vector<rect> get_item_bounds() const {
        std::vector<rect> result;
        for (const auto& item : items_) {
            result.push_back(item.bounds);
        }
        return result;
    }

    void for_each_item(std::function<void(int index, const rect& bounds)> callback) const {
        for (size_t i = 0; i < items_.size(); ++i) {
            callback(static_cast<int>(i), items_[i].bounds);
        }
    }

private:
    struct layout_item {
        int width;
        std::function<void(const rect&)> callback;
        rect bounds;
    };
    std::vector<layout_item> items_;
};

class vertical_layout : public layout_base {
public:
    void add_item(int height, std::function<void(const rect&)> callback = nullptr) {
        items_.push_back({height, callback});
    }

    void add_stretch() {
        items_.push_back({-1, nullptr});
    }

    void apply(rect& bounds) override {
        int x = bounds.x + margin_.left;
        int y = bounds.y + margin_.top;
        int w = bounds.width - margin_.left - margin_.right;

        int total_fixed = 0;
        int stretch_count = 0;
        for (const auto& item : items_) {
            if (item.height < 0) {
                stretch_count++;
            } else {
                total_fixed += item.height + spacing_.vertical;
            }
        }
        total_fixed -= spacing_.vertical;

        int stretch_height = 0;
        if (stretch_count > 0) {
            int available = bounds.height - margin_.top - margin_.bottom - total_fixed;
            stretch_height = available / stretch_count;
        }

        for (auto& item : items_) {
            int h = item.height < 0 ? stretch_height : item.height;
            item.bounds = rect(x, y, w, h);
            y += h + spacing_.vertical;
        }

        bounds.height = y - bounds.y - spacing_.vertical + margin_.bottom;
    }

    void reset() override {
        items_.clear();
    }

    const std::vector<rect> get_item_bounds() const {
        std::vector<rect> result;
        for (const auto& item : items_) {
            result.push_back(item.bounds);
        }
        return result;
    }

    void for_each_item(std::function<void(int index, const rect& bounds)> callback) const {
        for (size_t i = 0; i < items_.size(); ++i) {
            callback(static_cast<int>(i), items_[i].bounds);
        }
    }

private:
    struct layout_item {
        int height;
        std::function<void(const rect&)> callback;
        rect bounds;
    };
    std::vector<layout_item> items_;
};

class grid_layout : public layout_base {
public:
    grid_layout(int cols, int rows) : cols_(cols), rows_(rows) {}

    void set_cell_size(int width, int height) {
        cell_width_ = width;
        cell_height_ = height;
    }

    void apply(rect& bounds) override {
        int x = bounds.x + margin_.left;
        int y = bounds.y + margin_.top;

        int cell_w = cell_width_ > 0 ? cell_width_ : (bounds.width - margin_.left - margin_.right) / cols_;
        int cell_h = cell_height_ > 0 ? cell_height_ : (bounds.height - margin_.top - margin_.bottom) / rows_;

        cells_.clear();
        for (int row = 0; row < rows_; ++row) {
            for (int col = 0; col < cols_; ++col) {
                int cx = x + col * (cell_w + spacing_.horizontal);
                int cy = y + row * (cell_h + spacing_.vertical);
                cells_.push_back(rect(cx, cy, cell_w, cell_h));
            }
        }
    }

    void reset() override {
        cells_.clear();
    }

    rect get_cell(int col, int row) const {
        if (col >= 0 && col < cols_ && row >= 0 && row < rows_) {
            return cells_[row * cols_ + col];
        }
        return rect();
    }

    const std::vector<rect>& get_cells() const { return cells_; }

    void for_each_cell(std::function<void(int col, int row, const rect& bounds)> callback) const {
        for (int row = 0; row < rows_; ++row) {
            for (int col = 0; col < cols_; ++col) {
                callback(col, row, cells_[row * cols_ + col]);
            }
        }
    }

private:
    int cols_;
    int rows_;
    int cell_width_ = 0;
    int cell_height_ = 0;
    std::vector<rect> cells_;
};

class border_layout : public layout_base {
public:
    enum class region {
        center = 0,
        top = 1,
        bottom = 2,
        left = 3,
        right = 4
    };

    void set_region(region r, int size) {
        regions_[static_cast<size_t>(r)] = size;
    }

    void apply(rect& bounds) override {
        int x = bounds.x + margin_.left;
        int y = bounds.y + margin_.top;
        int w = bounds.width - margin_.left - margin_.right;
        int h = bounds.height - margin_.top - margin_.bottom;

        int top_h = regions_[static_cast<size_t>(region::top)];
        int bottom_h = regions_[static_cast<size_t>(region::bottom)];
        int left_w = regions_[static_cast<size_t>(region::left)];
        int right_w = regions_[static_cast<size_t>(region::right)];

        region_bounds_[region::top] = rect(x, y, w, top_h);
        region_bounds_[region::bottom] = rect(x, y + h - bottom_h, w, bottom_h);
        region_bounds_[region::left] = rect(x, y + top_h, left_w, h - top_h - bottom_h);
        region_bounds_[region::right] = rect(x + w - right_w, y + top_h, right_w, h - top_h - bottom_h);
        region_bounds_[region::center] = rect(x + left_w, y + top_h, w - left_w - right_w, h - top_h - bottom_h);
    }

    void reset() override {
        for (auto& r : regions_) {
            r = 0;
        }
    }

    rect get_region_bounds(region r) const {
        auto it = region_bounds_.find(r);
        return it != region_bounds_.end() ? it->second : rect();
    }

private:
    std::array<int, 5> regions_ = {0, 0, 0, 0, 0};
    std::unordered_map<region, rect> region_bounds_;
};

class anchor_layout : public layout_base {
public:
    enum class anchor {
        none = 0,
        left = 1 << 0,
        top = 1 << 1,
        right = 1 << 2,
        bottom = 1 << 3,
        fill_horizontal = left | right,
        fill_vertical = top | bottom,
        fill = fill_horizontal | fill_vertical,
        center_horizontal = 0,
        center_vertical = 0
    };

    void set_anchor(int flags) { anchor_flags_ = flags; }
    void set_offset(const layout_margin& offset) { offset_ = offset; }
    void set_preferred_size(const size& s) { preferred_size_ = s; }

    // 实现 layout_base 接口（S14: 统一到 layout_base 体系）
    void apply(rect& bounds) override {
        result_ = calculate(bounds, preferred_size_);
    }

    void reset() override {
        anchor_flags_ = 0;
        offset_ = layout_margin();
        preferred_size_ = size();
        result_ = rect();
    }

    rect get_result() const { return result_; }

    rect calculate(const rect& container, const size& preferred_size) const {
        rect result;

        if (anchor_flags_ & static_cast<int>(anchor::left)) {
            result.x = container.x + offset_.left;
            if (anchor_flags_ & static_cast<int>(anchor::right)) {
                result.width = container.width - offset_.left - offset_.right;
            } else {
                result.width = preferred_size.width;
            }
        } else if (anchor_flags_ & static_cast<int>(anchor::right)) {
            result.x = container.x + container.width - offset_.right - preferred_size.width;
            result.width = preferred_size.width;
        } else {
            result.x = container.x + (container.width - preferred_size.width) / 2;
            result.width = preferred_size.width;
        }

        if (anchor_flags_ & static_cast<int>(anchor::top)) {
            result.y = container.y + offset_.top;
            if (anchor_flags_ & static_cast<int>(anchor::bottom)) {
                result.height = container.height - offset_.top - offset_.bottom;
            } else {
                result.height = preferred_size.height;
            }
        } else if (anchor_flags_ & static_cast<int>(anchor::bottom)) {
            result.y = container.y + container.height - offset_.bottom - preferred_size.height;
            result.height = preferred_size.height;
        } else {
            result.y = container.y + (container.height - preferred_size.height) / 2;
            result.height = preferred_size.height;
        }

        return result;
    }

private:
    int anchor_flags_ = 0;
    layout_margin offset_;
    size preferred_size_;
    rect result_;
};

}
}
