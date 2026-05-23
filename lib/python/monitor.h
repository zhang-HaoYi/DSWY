#pragma once

#include "service_manager.h"
#include "types.h"
#include "../message/print.h"
#include <thread>
#include <chrono>
#include <functional>

namespace python {

class Monitor {
public:
    using StatusCallback = std::function<void(ServiceStatus, ScriptStatus)>;
    using ResourceCallback = std::function<void(const ResourceUsage&)>;

    Monitor(ServiceManager& service_manager)
        : service_manager_(service_manager),
          is_monitoring_(false) {
    }

    ~Monitor() {
        stop_monitoring();
    }

    // 开始监控
    void start_monitoring(int interval_ms = 1000) {
        if (is_monitoring_) {
            return;
        }

        is_monitoring_ = true;
        monitor_thread_ = std::thread([this, interval_ms]() {
            this->monitor_loop(interval_ms);
        });
    }

    // 停止监控
    void stop_monitoring() {
        if (!is_monitoring_) {
            return;
        }

        is_monitoring_ = false;
        if (monitor_thread_.joinable()) {
            monitor_thread_.join();
        }
    }

    // 设置状态回调
    void set_status_callback(StatusCallback callback) {
        status_callback_ = callback;
    }

    // 设置资源回调
    void set_resource_callback(ResourceCallback callback) {
        resource_callback_ = callback;
    }

    // 获取当前状态
    ServiceStatus get_service_status() const {
        return service_manager_.get_status();
    }

    // 获取脚本状态
    ScriptStatus get_script_status() const {
        return service_manager_.get_script_process_manager().get_status();
    }

    // 获取资源使用情况
    ResourceUsage get_resource_usage() const {
        // 实际应用中，这里应该调用系统API获取真实的资源使用情况
        ResourceUsage usage;
        usage.cpu_usage = 0.0f;
        usage.memory_usage = 0.0f;
        usage.disk_usage = 0.0f;
        usage.network_usage = 0.0f;
        return usage;
    }

private:
    // 监控循环
    void monitor_loop(int interval_ms) {
        while (is_monitoring_) {
            // 检查服务状态
            ServiceStatus service_status = service_manager_.get_status();
            ScriptStatus script_status = service_manager_.get_script_process_manager().get_status();

            // 触发状态回调
            if (status_callback_) {
                status_callback_(service_status, script_status);
            }

            // 获取资源使用情况
            ResourceUsage usage = get_resource_usage();

            // 触发资源回调
            if (resource_callback_) {
                resource_callback_(usage);
            }

            // 休眠指定时间
            std::this_thread::sleep_for(std::chrono::milliseconds(interval_ms));
        }
    }

private:
    ServiceManager& service_manager_;
    std::thread monitor_thread_;
    bool is_monitoring_;
    StatusCallback status_callback_;
    ResourceCallback resource_callback_;
};

} // namespace python