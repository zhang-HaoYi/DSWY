/**
 * @file communication.hpp
 * @brief 进程通信类
 * 
 * 提供进程间通信功能：
 * - 创建子进程
 * - 管道通信
 * - 输入输出重定向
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
#include <functional>
#include "communication_error.hpp"

namespace comm {

/**
 * @brief 进程通信类
 * 
 * 用于创建和管理子进程，通过管道进行双向通信
 */
class DSWY_API Communication {
public:
    /**
     * @brief 构造函数
     * @param exe_path 可执行文件路径
     * @param args 命令行参数
     */
    Communication(const std::wstring& exe_path, const std::wstring& args = L"");
    ~Communication();

    // 禁止拷贝，允许移动
    Communication(const Communication&) = delete;
    Communication& operator=(const Communication&) = delete;
    Communication(Communication&&) = default;
    Communication& operator=(Communication&&) = default;

    /**
     * @brief 读取子进程输出
     * @param timeout_ms 超时时间（毫秒）
     * @param min_bytes 最小读取字节数
     */
    void read(unsigned long timeout_ms = 1000, unsigned long min_bytes = 1);

    /**
     * @brief 向子进程写入数据
     * @param data 要写入的数据
     * @return 写入结果
     */
    comm_result<void> write(const std::string& data);

    /**
     * @brief 获取读取的数据
     * @return 输出数据
     */
    std::string get_data() const;

    /**
     * @brief 检查进程是否正在运行
     * @return 是否运行中
     */
    bool is_process_running() const;

private:
    void initialize_handles();      ///< 初始化句柄
    void safe_close_handle(void*& handle); ///< 安全关闭句柄
    void close_handles();           ///< 关闭所有句柄

    struct Impl;
    Impl* impl_;                    ///< 实现指针（PIMPL模式）
};

}
