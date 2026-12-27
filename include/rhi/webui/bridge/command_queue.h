#pragma once

// ==============================================================================
// 头文件声明区（DSWY_* 规范名）
// ==============================================================================


/**
 * @file command_queue.h
 * @brief 命令队列
 * 
 * 用于批量处理 WebGL 命令，支持帧批量提交。
 */

#include <nlohmann/json.hpp>
#include <vector>
#include <cstdint>

// ==============================================================================
// 变量别名向后兼容区（旧名由 include/debug/debug_config.hpp 与 include/config.hpp
// 的别名区集中映射；本头无本地别名时此区为空）
// ==============================================================================

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================
namespace rhi {
namespace webui {

using json = nlohmann::json;

struct queued_command {
    uint64_t request_id;
    json command;
    bool is_binary = false;
    std::vector<uint8_t> binary_data;
};

class command_queue {
public:
    command_queue() = default;
    ~command_queue() = default;
    
    // 禁止拷贝
    command_queue(const command_queue&) = delete;
    command_queue& operator=(const command_queue&) = delete;
    
    void push(json cmd, uint64_t req_id = 0) {
        queued_command qc;
        qc.request_id = req_id;
        qc.command = std::move(cmd);
        queue_.push_back(std::move(qc));
    }
    
    void push_binary(uint64_t req_id, const std::vector<uint8_t>& data) {
        queued_command qc;
        qc.request_id = req_id;
        qc.is_binary = true;
        qc.binary_data = data;
        queue_.push_back(std::move(qc));
    }
    
    std::vector<queued_command> flush() {
        std::vector<queued_command> result;
        std::swap(result, queue_);
        return result;
    }
    
    void clear() {
        queue_.clear();
    }
    
    size_t size() const { return queue_.size(); }
    bool empty() const { return queue_.empty(); }
    
private:
    std::vector<queued_command> queue_;
};

} // namespace webui
} // namespace rhi
