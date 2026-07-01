#pragma once

/**
 * @file command_queue.h
 * @brief 命令队列
 * 
 * 用于批量处理 WebGL 命令，支持帧批量提交。
 */

#include <nlohmann/json.hpp>
#include <vector>
#include <cstdint>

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
