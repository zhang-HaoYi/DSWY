#pragma once

#include <iostream>
#include <thread>
#include <mutex>
#include <sstream>
#include <string>
#include <cstdint>
#include <limits>

#ifdef _WIN32
    #include <windows.h>
#else
    #include <unistd.h>  // for isatty
#endif

// 日志类型定义
enum mess_type {
    _out, // 控制台输出（绿色）
    _log, // 日志输出（黄色，可开关）
    _err  // 错误输出（红色）
};

namespace MES {

class message {
public:
    // 单例
    static message& get_instance() {
        static message instance;
        return instance;
    }

    void EnableUTF8AndANSI() {
#ifdef _WIN32
        SetConsoleCP(CP_UTF8);
        SetConsoleOutputCP(CP_UTF8);
        HANDLE hOut = GetStdHandle(STD_OUTPUT_HANDLE);
        DWORD mode;
        if (GetConsoleMode(hOut, &mode)) {
            SetConsoleMode(hOut, mode | ENABLE_VIRTUAL_TERMINAL_PROCESSING);
        }
        std::locale::global(std::locale(".utf8"));
        // Windows 假设是 TTY（因为通常在控制台运行）
        is_stdout_tty = true;
        is_stderr_tty = true;
#else
        is_stdout_tty = isatty(STDOUT_FILENO) != 0;
        is_stderr_tty = isatty(STDERR_FILENO) != 0;
#endif
    }

    unsigned int print(mess_type type, const std::string& msg, bool is_internally = false) {
        if (!is_internally) std::lock_guard<std::mutex> lock(mtx);
        ++cursor_count;
        output_message(type, cursor_count, msg);
        std::cout << std::endl;
        return cursor_count;
    }

    unsigned int print_on_line(mess_type type, const std::string& msg, unsigned int line) {
        std::lock_guard<std::mutex> lock(mtx);
        if (line == 0 || line > cursor_count) {
            print(_err, "目标行号超出范围（当前最大行: " + std::to_string(cursor_count) + ")", true);
            return UINT32_MAX;
        }
        saveCursor(true);
        move_cursor_to(line, 0, true);
        output_message(type, line, msg);
        std::cout << std::endl;
        restoreCursor(true);
        return cursor_count;
    }

    void set_log(bool enable) {
        std::lock_guard<std::mutex> lock(mtx);
        is_log = enable;
        print(_log, "日志模式 " + std::string(enable ? "开启" : "关闭"));
    }

    unsigned int get_cursor_count() const {
        std::lock_guard<std::mutex> lock(mtx);
        return cursor_count;
    }

    void clear() {
        std::lock_guard<std::mutex> lock(mtx);
#ifdef _WIN32
        system("cls");
#else
        system("clear");
#endif
        cursor_count = 0;
        print(_out, "屏幕已清屏");
    }

    void saveCursor(bool /*is_internally*/ = false) {
        std::cout << "\033[s";
    }

    void restoreCursor(bool /*is_internally*/ = false) {
        std::cout << "\033[u";
    }

private:
    message()
        : is_log(true)
        , cursor_count(0)
        , is_stdout_tty(false)
        , is_stderr_tty(false)
    {}

    ~message() = default;

    void output_message(mess_type type, unsigned int line, const std::string& msg) {
        std::ostringstream oss;

            oss << "[" << std::this_thread::get_id() << "]";


        switch (type) {
            case _out: {
                std::string prefix = use_color(is_stdout_tty) ? "\033[32m|INF|\033[0m" : "|INF|";
                std::cout << oss.str() << prefix << msg;
                break;
            }
            case _log: {
                if (is_log) {
                    std::string prefix = use_color(is_stdout_tty) ? "\033[33m|LOG|\033[0m" : "|LOG|";
                    std::clog << oss.str() << prefix << msg;
                }
                break;
            }
            case _err: {
                std::string prefix = use_color(is_stderr_tty) ? "\033[31m|ERR|\033[0m" : "|ERR|";
                std::cerr << oss.str() << prefix << msg;
                break;
            }
        }
    }

    void move_cursor_to(unsigned int line, int col, bool /*is_internally*/ = false) {
        std::cout << "\033[" << line << ";" << (col + 1) << "H";
    }

    inline bool use_color(bool is_tty) const {
        return is_tty;
    }   

    bool is_log = true;
    unsigned int cursor_count = 0;
    bool is_stdout_tty = false;   // 所有平台都声明
    bool is_stderr_tty = false;   // 所有平台都声明
    mutable std::mutex mtx;
};

} // namespace MES

// 全局快捷函数
inline MES::message& mes = MES::message::get_instance();

inline void print(mess_type type, const std::string& msg) {
    mes.print(type, msg);
}

inline void set_log(bool is_log) {
    mes.set_log(is_log);
}

inline void clear_screen() {  // 修正拼写：clearsceen → clearscreen
    mes.clear();
}

inline void mes_init() {
    mes.EnableUTF8AndANSI();
}