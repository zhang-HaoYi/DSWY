#pragma once

// ==============================================================================
// 头文件声明区（DSWY_* 规范名）
// ==============================================================================


/**
 * @file webui_buffer.h
 * @brief WebUI 缓冲区资源
 * 
 * 实现 WebGL 缓冲区资源的本地存储和数据管理。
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

class webui_buffer {
public:
    webui_buffer(uint32_t id, size_t size, const std::string& target, const std::string& usage)
        : id_(id), size_(size), target_(target), usage_(usage) {
        data_.resize(size, 0);
    }
    
    ~webui_buffer() = default;
    
    // 禁止拷贝
    webui_buffer(const webui_buffer&) = delete;
    webui_buffer& operator=(const webui_buffer&) = delete;
    
    uint32_t get_id() const { return id_; }
    size_t get_size() const { return size_; }
    const std::string& get_target() const { return target_; }
    const std::string& get_usage() const { return usage_; }
    
    void* map() { return data_.data(); }
    void unmap() {}
    
    bool upload_data(const void* src, size_t size, size_t offset = 0) {
        if (offset + size > data_.size()) return false;
        std::memcpy(data_.data() + offset, src, size);
        return true;
    }
    
    bool download_data(void* dst, size_t size, size_t offset = 0) const {
        if (offset + size > data_.size()) return false;
        std::memcpy(dst, data_.data() + offset, size);
        return true;
    }
    
    const std::vector<uint8_t>& get_data() const { return data_; }
    
private:
    uint32_t id_;
    size_t size_;
    std::string target_;
    std::string usage_;
    std::vector<uint8_t> data_;
};

} // namespace webui
} // namespace rhi
