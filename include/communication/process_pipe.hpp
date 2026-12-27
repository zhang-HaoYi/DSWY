/**
 * @file process_pipe.hpp
 * @brief 进程管道类
 * 
 * 提供更高级的进程管道通信功能：
 * - 异步IO
 * - 回调机制
 * - 多路复用
 */

#pragma once
// ==============================================================================
// 头文件声明区（DSWY_* 规范宏；导出宏 DSWY_API 来自 include/config.hpp）
// ==============================================================================
#include "../config.hpp"

// ==============================================================================
// 变量别名向后兼容区（MYLIB_* 旧名映射到 DSWY_* 规范名）
// ==============================================================================
#ifndef MYLIB_API
#  define MYLIB_API DSWY_API
#endif

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================


#include <string>
#include <vector>
#include <thread>
#include <mutex>
#include <atomic>
#include <memory>
#include <functional>
#include "communication_error.hpp"

namespace comm {

/**
 * @brief 进程管道类
 * 
 * 高级进程管道管理，支持异步读写和回调
 */
class DSWY_API ProcessPipe {
public:
    using OutputCallback = std::function<void(const std::string&)>;  ///< 输出回调类型
    using ErrorCallback = std::function<void(const std::string&)>;   ///< 错误回调类型
    using ExitCallback = std::function<void(unsigned long)>;         ///< 退出回调类型

    ProcessPipe();
    ProcessPipe(const std::string& executable_path,
               const std::vector<std::string>& args = {},
               const std::string& working_dir = "");
    ~ProcessPipe();

    // 禁止拷贝，允许移动
    ProcessPipe(const ProcessPipe&) = delete;
    ProcessPipe& operator=(const ProcessPipe&) = delete;
    ProcessPipe(ProcessPipe&& other) noexcept;
    ProcessPipe& operator=(ProcessPipe&& other) noexcept;

    /**
     * @brief 初始化进程管道
     * @param executable_path 可执行文件路径
     * @param args 命令行参数
     * @param working_dir 工作目录
     */
    void init(const std::string& executable_path,
             const std::vector<std::string>& args = {},
             const std::string& working_dir = "");

    /**
     * @brief 启动进程
     * @return 启动结果
     */
    comm_result<void> start();

    /**
     * @brief 停止进程
     */
    void stop();

    /**
     * @brief 脱离进程（进程将继续运行，不再受本对象管理）
     *
     * 调用后进程与管道对象解除绑定，进程将继续在后台运行。
     * stop() 将不再影响该进程。
     * 注意：脱离后将无法再通过本对象与进程通信。
     */
    void detach();

    /**
     * @brief 检查进程是否存活
     * @return 是否存活
     */
    bool is_process_alive() const;

    /**
     * @brief 设置最大缓冲区大小
     * @param max_bytes 最大字节数
     */
    void set_max_buffer_size(size_t max_bytes);

    /**
     * @brief 写入数据
     * @param data 数据
     * @return 写入的字节数，-1表示错误
     */
    int write(const std::string& data);

    /**
     * @brief 写入数据
     * @param buffer 数据缓冲区
     * @param size 数据大小
     * @return 写入的字节数，-1表示错误
     */
    int write(const char* buffer, size_t size);

    /**
     * @brief 读取标准输出
     * @param timeout_ms 超时时间
     * @return 输出数据
     */
    std::string read_output(int timeout_ms = 0);

    /**
     * @brief 读取标准错误
     * @param timeout_ms 超时时间
     * @return 错误输出
     */
    std::string read_error(int timeout_ms = 0);

    bool is_running() const;
    unsigned long get_exit_code() const;

    // 回调设置
    void set_output_callback(OutputCallback callback);
    void set_error_callback(ErrorCallback callback);
    void set_exit_callback(ExitCallback callback);
    void set_read_buffer_size(size_t size);

    void* get_process_handle() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;    ///< 实现指针（PIMPL模式）
};

}
