#pragma once

// 字体管理器（S11: 统一字体生命周期管理）
// 控件通过 family+size 标识符获取字体，不再直接持有 ui_font* 指针

#include "ui_renderer.h"
#include "ui_device.h"
#include <string>
#include <memory>
#include <unordered_map>

namespace ui {

class font_manager {
public:
    static font_manager& instance() {
        static font_manager mgr;
        return mgr;
    }

    // 设置设备（用于创建字体）
    void set_device(ui_device* device) { device_ = device; }
    ui_device* get_device() const { return device_; }

    // 获取字体（按 family + size 查找，不存在则通过 device 创建）
    ui_font* get_font(const std::string& family, int size) {
        if (!device_) return nullptr;
        std::string key = make_key(family, size);
        auto it = cache_.find(key);
        if (it != cache_.end()) {
            return it->second.get();
        }
        auto font = device_->create_font(family, size);
        if (!font) return nullptr;
        auto* ptr = font.get();
        cache_[key] = std::move(font);
        return ptr;
    }

    // 获取默认字体
    ui_font* get_default_font(int size = 16) {
        if (!device_) return nullptr;
        if (!default_font_ || default_font_size_ != size) {
            default_font_ = device_->create_default_font(size);
            default_font_size_ = size;
        }
        return default_font_.get();
    }

    // 注册外部字体（用于 set_font(ui_font*) 兼容）
    void register_font(const std::string& family, int size, ui_font* font) {
        if (!font) return;
        std::string key = make_key(family, size);
        cache_[key] = std::unique_ptr<ui_font>(font); // 接管所有权
    }

    // 清除缓存
    void clear() {
        cache_.clear();
        default_font_.reset();
        default_font_size_ = 0;
    }

private:
    font_manager() = default;

    static std::string make_key(const std::string& family, int size) {
        return family + ":" + std::to_string(size);
    }

    ui_device* device_ = nullptr;
    std::unordered_map<std::string, std::unique_ptr<ui_font>> cache_;
    std::unique_ptr<ui_font> default_font_;
    int default_font_size_ = 0;
};

} // namespace ui