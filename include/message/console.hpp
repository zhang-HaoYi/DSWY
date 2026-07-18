#pragma once

/**
 * @file console.hpp
 * @brief 控制台管理类
 * 
 * 提供 ANSI 转义码支持、UTF-8 设置、光标控制等底层功能
 */

#include <iostream>
#include <mutex>
#include <string>
#include <string_view>
#include <locale>

#if defined(_WIN32) || defined(_WIN64)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef _WINSOCKAPI_
#define _WINSOCKAPI_
#endif
#include <windows.h>
#else
#include <unistd.h>
#endif

#include "ansi.hpp"
#include "../config.hpp"

namespace MES {

    class MYLIB_API console_manager {
    public:
        static console_manager& get_instance();

        ~console_manager();

        std::mutex& get_mutex();

        void set_console_utf8();

        void check_TTY();

        [[nodiscard]] bool is_TTY_available() const;

        void set_color(std::string_view color = ansi::reset, bool is_internal = false);
        void set_bg_color(std::string_view color = ansi::reset, bool is_internal = false);
        void clear_screen(bool is_internal = false);

        void set_cursor_pos(int x, int y = 0, bool is_internal = false);
        void move_cursor(int x, int y = 0, bool is_internal = false);
        void cursor_back_to_line_head(bool is_internal = false);
        void save_cursor_pos(bool is_internal = false);
        void restore_cursor_pos(bool is_internal = false);

        std::string_view now_bg_color;
        std::string_view now_color;

    private:
        console_manager();

        std::mutex mtx_;
        bool is_init = false;
        bool is_TTY = false;
    };

    MYLIB_API console_manager& get_console();

}  // namespace MES
