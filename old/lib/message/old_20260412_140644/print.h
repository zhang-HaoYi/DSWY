#pragma once

#include<mutex>
#include<sstream>
#include<thread>
#include <stdexcept>
#include <cstdint>
#include <functional>
#include"console.h"

namespace MES {
    // 输出类型定义
    enum print_type {
        _inf, // 信息输出（表示绿色）
        _log, // 日志输出（标识黄色，可开关）
        _war, // 警告输出（黄色）
        _err  // 错误输出（红色）
    };

    // MES全局变量（使用inline避免多重定义）
    inline bool log_enable = true;                   // 日志输出开关
    inline bool thread_id_enable = true;             // 线程id输出开关
    inline bool is_TTY = console.is_TTY_available(); // 运行方式
    inline uint64_t count = 0;                       // 输出计数（使用uint64_t避免溢出）
    inline uint64_t cursor_pos = 0;                  // 输出位置

    // 输出回调机制
    // 全局输出回调函数指针（使用inline避免多重定义）
    inline std::function<void(MES::print_type, const std::string&)> output_callback = nullptr;

    /**
     * @brief 设置全局输出回调函数
     * @param callback 回调函数，接收两个参数：print_type（输出类型）和 const std::string&（格式化后的完整输出字符串）
     *                 设置为 nullptr 可禁用回调
     * @note 回调函数在持有 console 互斥锁期间调用，保证线程安全且与输出原子性一致
     *       回调只是"监听"即将输出的内容，不能阻止或修改原输出流程
     */
    inline void set_output_callback(std::function<void(MES::print_type, const std::string&)> callback) {
        output_callback = std::move(callback);
    }

    // 辅助函数（使用inline避免多重定义）
    inline void make_print_string(print_type type, std::string& out_str,std::ostringstream& oss) {
        // 预分配缓冲区：线程ID(约30) + 类型标记(5) + 输出字符串 + 颜色码(约20)
        size_t estimated_size = 55 + out_str.size();
        oss.str(""); // 清空
        oss.str().reserve(estimated_size);

        // 获取打印线程id
        if(thread_id_enable) oss << "[" << std::this_thread::get_id() << "] ";

        // 拼接字符串
        switch (type) {
            case _inf:
                if (is_TTY) oss << GREEN << "|INF|" <<  console.now_color << out_str;
                else oss << "|INF|" << out_str;
                break;
            case _log:
                if (log_enable) {
                    if(is_TTY) oss << YELLOW << "|LOG|" << console.now_color << out_str;
                    else oss << "|LOG|" << out_str;
                }
                else
                {
                    oss.str("");
                }
                break;
            case _war:
                if (is_TTY) oss << YELLOW << "|WAR|" <<  out_str << console.now_color;
                else oss << "|WAR|" << out_str;
                break;
            case _err:
                if (is_TTY) oss << RED << "|ERR|" <<  out_str << console.now_color;
                else oss << "|ERR|" << out_str;
                break;
            default:
                throw std::runtime_error("不支持的输出类型！");
                break;
        }
    }


}

// 输出函数（使用inline避免多重定义）
inline unsigned int print(MES::print_type type, std::string str, bool is_internal = false) {
    if (!is_internal) std::lock_guard<std::mutex> lock(MES::console.get_mutex());

    std::ostringstream oss;
    try {
        make_print_string(type, str, oss);
    }
    catch (const std::exception& e) {
        print(MES::_err, "MES::print() 异常：" + std::string(e.what()), true);
        return MES::count;
    }

    // 输出到控制台
    if (!oss.str().empty()) {
        // 调用输出回调（如果已注册）
        if (MES::output_callback) {
            MES::output_callback(type, oss.str());
        }
        
        std::cout << oss.str() << std::endl;
    }

    if (MES::log_enable) {
        if (MES::count == MES::cursor_pos) {
            MES::cursor_pos = ++MES::count;
        }
        else {
            ++MES::cursor_pos;
        }
    }

    // 智能溢出检测和警告（uint64_t最大值约为1.8e19）
    const uint64_t warning_threshold = UINT64_MAX - 1000000000; // 提前10亿行警告
    if (MES::count >= warning_threshold) {
        // 输出警告（仅一次）
        static bool overflow_warned = false;
        if (!overflow_warned) {
            std::ostringstream oss;
            oss << YELLOW << "[警告] 输出行计数接近溢出！" << RESET;
            std::cout << oss.str() << std::endl;
            overflow_warned = true;
        }
    }

    // 仅在真正溢出时才清屏（这种情况在实际使用中几乎不会发生）
    if (MES::count == UINT64_MAX) {
        MES::count = 0;
        MES::cursor_pos = 0;
        static bool overflow_cleared = false;
        if (!overflow_cleared) {
            std::ostringstream oss;
            oss << YELLOW << "[警告] 输出行计数溢出，已重置！" << RESET;
            std::cout << oss.str() << std::endl;
            overflow_cleared = true;
        }
    }

    return MES::cursor_pos;
}

// 在指定行输出（使用inline避免多重定义）
inline unsigned int print_at(unsigned int row, MES::print_type type, std::string str, bool is_internal = false) {
    // 获取控制台锁（统一使用console的锁）
    if (!is_internal) std::lock_guard<std::mutex> lock(MES::console.get_mutex());

    //处理指定行超出范围
    if (row > MES::count) {
        // 移动到最后一行
        MES::console.move_cursor(MES::cursor_pos, 0, true);
        print(MES::_err, "MES::print_at() 行号超出范围！", true);
        print(type, str, true);

        return MES::cursor_pos;
    }

    // 保存光标位置
    MES::console.save_cursor_pos(true);

    // 移动光标
    MES::console.set_cursor_pos(row, 0, true);

    std::ostringstream oss;
    try {
        make_print_string(type, str, oss);
    }
    catch (const std::exception& e) {
        print(MES::_err, "MES::print() 异常：" + std::string(e.what()), true);
        return MES::count;
    }

    // 输出到控制台
    if (!oss.str().empty()) {
        // 调用输出回调（如果已注册）
        if (MES::output_callback) {
            MES::output_callback(type, oss.str());
        }
        
        std::cout << oss.str();
    }

    // 恢复光标位置
    MES::console.restore_cursor_pos(true);

    return row;
}

// 输入函数（使用inline避免多重定义）
inline std::string input(std::string prompt = "") {

    if (prompt != "") {
        std::ostringstream oss;
        try {
            MES::make_print_string(MES::_inf, prompt, oss);
        }
        catch (const std::exception& e) {
            print(MES::_err, "MES::print() 异常：" + std::string(e.what()), true);
            return "";
        }

        // 输出到控制台
        if (!oss.str().empty()) {
            std::cout << oss.str()<<">";
        }
    }
    std::string input_str;

    std::getline(std::cin, input_str);
    return input_str;
}