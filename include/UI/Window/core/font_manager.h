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
    // family 可以是字体族名称（如 "default"、"微软雅黑"）或字体文件路径
    ui_font* get_font(const std::string& family, int size) {
        if (!device_) return nullptr;
        std::string key = make_key(family, size);
        
        // 先检查 owned 缓存
        auto it = cache_.find(key);
        if (it != cache_.end()) {
            // 缓存命中：若之前 device 未就绪时缓存了 null，清除并重试
            if (it->second == nullptr) {
                cache_.erase(it);
            } else {
                return it->second.get();
            }
        }
        
        // 再检查外部引用缓存
        auto ref_it = external_refs_.find(key);
        if (ref_it != external_refs_.end()) {
            return ref_it->second;
        }
        
        // 判断 family 是路径还是字体族名称
        std::unique_ptr<ui_font> font;
        if (is_font_path(family)) {
            // 直接使用路径创建字体
            font = device_->create_font(family, size);
        } else {
            // 字体族名称：尝试映射到系统字体路径
            std::string path = resolve_font_path(family);
            if (!path.empty()) {
                font = device_->create_font(path, size);
            } else {
                // 无法解析，使用默认字体
                font = device_->create_default_font(size);
            }
        }
        
        if (!font) return nullptr;
        auto* ptr = font.get();
        cache_[key] = std::move(font);
        return ptr;
    }

    // 获取默认字体
    ui_font* get_default_font(int size = 16) {
        if (!device_) return nullptr;
        std::string key = make_key("default", size);
        auto it = cache_.find(key);
        if (it != cache_.end()) {
            // 缓存命中：若之前 device 未就绪时缓存了 null，清除并重试
            if (it->second == nullptr) {
                cache_.erase(it);
            } else {
                return it->second.get();
            }
        }
        auto font = device_->create_default_font(size);
        if (!font) return nullptr;
        auto* ptr = font.get();
        cache_[key] = std::move(font);
        return ptr;
    }

    // 注册外部字体（兼容版本：接收原始指针但不接管所有权）
    // 注意：调用者必须确保 font 在使用期间有效，font_manager 不会释放它
    void register_font(const std::string& family, int size, ui_font* font) {
        if (!font) return;
        std::string key = make_key(family, size);
        // 不接管所有权，仅存储指针引用
        external_refs_[key] = font;
    }

    // 注册外部字体（安全版本：接收 unique_ptr，接管所有权）
    void register_font_owned(const std::string& family, int size, std::unique_ptr<ui_font> font) {
        if (!font) return;
        std::string key = make_key(family, size);
        cache_[key] = std::move(font);
    }

    // 清除缓存
    void clear() {
        cache_.clear();
        external_refs_.clear();
    }

private:
    font_manager() = default;

    static std::string make_key(const std::string& family, int size) {
        return family + ":" + std::to_string(size);
    }

    // 判断是否为字体文件路径
    static bool is_font_path(const std::string& family) {
        // 检查是否包含路径分隔符或字体文件扩展名
        return family.find('/') != std::string::npos ||
               family.find('\\') != std::string::npos ||
               family.find(".ttf") != std::string::npos ||
               family.find(".ttc") != std::string::npos ||
               family.find(".otf") != std::string::npos;
    }

    // 将字体族名称映射到系统字体路径
    static std::string resolve_font_path(const std::string& family) {
        // 预定义的字体族映射
        static const std::unordered_map<std::string, std::string> font_map = {
#ifdef _WIN32
            {"default", "C:\\Windows\\Fonts\\msyh.ttc"},
            {"微软雅黑", "C:\\Windows\\Fonts\\msyh.ttc"},
            {"黑体", "C:\\Windows\\Fonts\\simhei.ttf"},
            {"宋体", "C:\\Windows\\Fonts\\simsun.ttc"},
            {"Segoe UI", "C:\\Windows\\Fonts\\segoeui.ttf"},
            {"Arial", "C:\\Windows\\Fonts\\arial.ttf"},
            {"Consolas", "C:\\Windows\\Fonts\\consola.ttf"},
#elif defined(__APPLE__)
            {"default", "/System/Library/Fonts/PingFang.ttc"},
            {"PingFang", "/System/Library/Fonts/PingFang.ttc"},
            {"Helvetica", "/System/Library/Fonts/Helvetica.ttc"},
            {"Arial", "/Library/Fonts/Arial.ttf"},
#else
            {"default", "/usr/share/fonts/truetype/noto/NotoSansCJK-Regular.ttc"},
            {"Noto Sans CJK", "/usr/share/fonts/truetype/noto/NotoSansCJK-Regular.ttc"},
            {"DejaVu Sans", "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf"},
#endif
        };

        auto it = font_map.find(family);
        if (it != font_map.end()) {
            return it->second;
        }
        return "";
    }

    ui_device* device_ = nullptr;
    std::unordered_map<std::string, std::unique_ptr<ui_font>> cache_;
    std::unordered_map<std::string, ui_font*> external_refs_;  // 不拥有所有权
};

} // namespace ui