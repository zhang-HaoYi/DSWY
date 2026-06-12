#pragma once

/**
 * @file aria2_daemon.hpp
 * @brief aria2c 进程管理器
 * @details 负责 aria2c 进程的启动、停止、检测等生命周期管理
 */

#include "../aria2_rpc.hpp"
#include "../../shared_detail.hpp"
#include <string>
#include <atomic>
#include <httplib.h>

namespace aria2_rpc::detail {

class MYLIB_API daemon_manager {
public:
    daemon_manager(const std::string& rpc_url);
    ~daemon_manager();

    daemon_manager(const daemon_manager&) = delete;
    daemon_manager& operator=(const daemon_manager&) = delete;

    bool detect_and_start();
    void stop();

    static bool is_aria2c_available();
    bool is_service_running() const;
    bool is_process_running() const;

private:
    void start_aria2c(const std::string& aria2c_path);

    std::string rpc_url_;
    std::string host_;
    int port_;
    bool auto_started_ = false;
    std::atomic<bool> stopping_{false};

#ifdef _WIN32
    void* process_handle_ = nullptr;
    uint32_t process_id_ = 0;
#else
    int process_id_ = 0;
#endif
};

} // namespace aria2_rpc::detail
