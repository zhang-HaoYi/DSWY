#pragma once
#include<iostream>
#include<mutex>
#include<string>
#include<locale>
#include<locale.h>
#if defined(_WIN32) || defined(_WIN64)
#define NOMINMAX
#include <windows.h>
#include <io.h>
#include <fcntl.h>
#else
#include <unistd.h>  // for isatty
#endif

#include"ASNI_Escape_code.h"

namespace MES {

	// 控制台管理类
	class console_manager {
	public:
		// 单例
		static console_manager& get_instance() {
			static console_manager instance;

			if (!instance.is_init) {
				instance.check_TTY();
				instance.set_console_utf8();
				instance.is_init = true;
			}

			return instance;
		}

		// 析构函数
		~console_manager() {
			std::cout << RESET; // 重置颜色
		}

		// 外部获取锁
		std::mutex& get_mutex() {
			return mtx_;
		}

		// utf-8设置		
		void set_console_utf8(){
			#if defined(_WIN32) || defined(_WIN64)
			// 设置控制台代码页为 UTF-8
			SetConsoleCP(CP_UTF8);
			SetConsoleOutputCP(CP_UTF8);
			
			// 启用虚拟终端处理（ANSI 转义码支持）
			HANDLE hOut = GetStdHandle(STD_OUTPUT_HANDLE);
			if (hOut != INVALID_HANDLE_VALUE) {
				DWORD mode;
				if (GetConsoleMode(hOut, &mode)) {
					SetConsoleMode(hOut, mode | ENABLE_VIRTUAL_TERMINAL_PROCESSING);
				}
			}
			
			// 设置 locale 为 UTF-8（明确指定）
			setlocale(LC_ALL, "zh_CN.UTF-8");
			
			#endif
		}
		

		// TTY
		// TTY检查
		void check_TTY() {
			if(!is_init){
				#if defined(_WIN32) || defined(_WIN64) //window
				is_TTY = true;
				#else // linux/unix
				is_TTY = isatty(STDOUT_FILENO) != 0;
				#endif
			}

		}
		// 返回TTY状态
		bool is_TTY_available() {
			return is_TTY;
		}

		// ASNI命令
		// 屏幕
		// 更改颜色
		void set_color(std::string color=RESET, bool is_internal = false) {
			if (!is_internal)std::lock_guard<std::mutex> lock(mtx_);
			std::cout<<color;
			now_color=color;
		}

		// 更改背景颜色
		void set_bg_color(std::string color = RESET, bool is_internal = false) {
			if (!is_internal)std::lock_guard<std::mutex> lock(mtx_);
			std::cout << color;
			now_bg_color = color;
		}

		// 清屏
		void clear_screen(bool is_internal = false) {
			std::cout<<"\033[2J";
			set_cursor_pos(0, 0, true);
		}

		// 光标
		// 设置光标位置
		void set_cursor_pos(int x, int y = 0, bool is_internal = false) {
			if (!is_internal)std::lock_guard<std::mutex> lock(mtx_);
			std::cout << "\033[" << x << ";" << y << "H";
		}

		// 移动光标
		void move_cursor(int x, int y = 0, bool is_internal = false) {
			if (!is_internal)std::lock_guard<std::mutex> lock(mtx_);
			// 纵向移动
			std::cout << "\033[" << x << "B" << "\033[" << y << "C";
		}

		// 回到行首
		void cursor_back_to_line_head(bool is_internal = false) {
			if (!is_internal)std::lock_guard<std::mutex> lock(mtx_);
			std::cout << "\r";
		}

		// 保存光标
		void save_cursor_pos(bool is_internal = false) {
			if (!is_internal)std::lock_guard<std::mutex> lock(mtx_);
			std::cout << "\033[s";
		}

		// 恢复光标
		void restore_cursor_pos(bool is_internal=false) {
			if(!is_internal)std::lock_guard<std::mutex> lock(mtx_);
			std::cout << "\033[u";
		}
		
		std::string now_bg_color = BG_BLACK; // 当前背景颜色
		std::string now_color = WHITE; // 当前前景颜色
	private:
		console_manager() = default;// 禁用构造

		std::mutex mtx_;// 互斥锁

		bool is_init = false; // 是否初始化

		bool is_TTY = false; // TTY标志

		
	};

	inline console_manager& console = console_manager::get_instance(); // 全局便捷函数
}