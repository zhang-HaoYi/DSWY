#pragma once

/**
 * @file resource_manager.h
 * @brief 资源生命周期管理器
 * 
 * 线程安全的资源注册、注销和查询。
 */

#include "webui_types.h"
#include <unordered_map>
#include <string>
#include <shared_mutex>
#include <atomic>

namespace rhi {
namespace webui {

struct resource_info {
    uint32_t id;
    resource_type type;
    std::string description;
};

class resource_manager {
public:
    resource_manager() = default;
    ~resource_manager() = default;
    
    // 禁止拷贝
    resource_manager(const resource_manager&) = delete;
    resource_manager& operator=(const resource_manager&) = delete;
    
    uint32_t register_resource(resource_type type, const std::string& desc = "") {
        std::unique_lock lock(mutex_);
        uint32_t id = next_id_++;
        resources_[id] = {id, type, desc};
        return id;
    }
    
    void unregister_resource(uint32_t id) {
        std::unique_lock lock(mutex_);
        resources_.erase(id);
    }
    
    bool is_resource_valid(uint32_t id) const {
        std::shared_lock lock(mutex_);
        return resources_.find(id) != resources_.end();
    }
    
    resource_info get_resource(uint32_t id) const {
        std::shared_lock lock(mutex_);
        auto it = resources_.find(id);
        if (it != resources_.end()) {
            return it->second;
        }
        return {0, resource_type::buffer, ""};
    }
    
    size_t get_resource_count() const {
        std::shared_lock lock(mutex_);
        return resources_.size();
    }
    
    void clear() {
        std::unique_lock lock(mutex_);
        resources_.clear();
    }
    
private:
    mutable std::shared_mutex mutex_;
    std::unordered_map<uint32_t, resource_info> resources_;
    std::atomic<uint32_t> next_id_{1};
};

} // namespace webui
} // namespace rhi
