#pragma once

// ==============================================================================
// 头文件声明区（DSWY_* 规范名）
// ==============================================================================


/**
 * @file webui_texture.h
 * @brief WebUI 纹理资源
 * 
 * 实现 WebGL 纹理资源的本地存储和像素数据管理。
 */

#include "../core/webui_types.h"
#include <vector>
#include <cstdint>
#include <cstring>
#include <string>

// ==============================================================================
// 变量别名向后兼容区（旧名由 include/debug/debug_config.hpp 与 include/config.hpp
// 的别名区集中映射；本头无本地别名时此区为空）
// ==============================================================================

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================
namespace rhi {
namespace webui {

class webui_texture {
public:
    webui_texture(uint32_t id, int width, int height, const std::string& format)
        : id_(id), width_(width), height_(height), format_(format) {
        size_t bytes_per_pixel = 4; // RGBA
        data_.resize(width * height * bytes_per_pixel, 0);
    }
    
    ~webui_texture() = default;
    
    // 禁止拷贝
    webui_texture(const webui_texture&) = delete;
    webui_texture& operator=(const webui_texture&) = delete;
    
    uint32_t get_id() const { return id_; }
    int get_width() const { return width_; }
    int get_height() const { return height_; }
    const std::string& get_format() const { return format_; }
    
    bool upload_data(const void* src, size_t size) {
        if (size > data_.size()) return false;
        std::memcpy(data_.data(), src, size);
        return true;
    }
    
    bool download_data(void* dst, size_t size) const {
        if (size > data_.size()) return false;
        std::memcpy(dst, data_.data(), size);
        return true;
    }
    
    const std::vector<uint8_t>& get_data() const { return data_; }
    
private:
    uint32_t id_;
    int width_;
    int height_;
    std::string format_;
    std::vector<uint8_t> data_;
};

} // namespace webui
} // namespace rhi
