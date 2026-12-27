#pragma once

// ==============================================================================
// 头文件声明区（DSWY_* 规范名）
// ==============================================================================


#include "sdl2/window.h"
#include "glfw/window.h"
#include "window/input.h"
#include "../message/print.hpp"
#include <thread>
#include <chrono>

// ==============================================================================
// 变量别名向后兼容区（旧名由 include/debug/debug_config.hpp 与 include/config.hpp
// 的别名区集中映射；本头无本地别名时此区为空）
// ==============================================================================

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================
namespace rhi {

    inline void run_event_test_sdl2() {
        try {
            // 创建SDL2窗口
            sdl2::window window("Event System Test (SDL2)", 800, 600, SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, 
                               SDL_WINDOW_SHOWN | SDL_WINDOW_RESIZABLE, win::backend_rendering::sdl2);

            print(MES::_inf, "SDL2窗口创建成功");

            // 获取事件分发器
            auto event_dispatcher = window.get_event_dispatcher();

            // 注册键盘事件监听器
            event_dispatcher->on_key_down([](win::key_down_event& event) {
                print(MES::_inf, "[SDL2] 键盘按下: " + std::to_string(event.get_keycode()));
            });

            event_dispatcher->on_key_up([](win::key_up_event& event) {
                print(MES::_inf, "[SDL2] 键盘释放: " + std::to_string(event.get_keycode()));
            });

            event_dispatcher->on_text_input([](win::text_input_event& event) {
                print(MES::_inf, "[SDL2] 文本输入: " + event.get_text());
            });

            // 注册鼠标事件监听器
            event_dispatcher->on_mouse_motion([](win::mouse_motion_event& event) {
                print(MES::_inf, "[SDL2] 鼠标移动: " + std::to_string(event.get_x()) + ", " + std::to_string(event.get_y()));
            });

            event_dispatcher->on_mouse_button_down([](win::mouse_button_down_event& event) {
                print(MES::_inf, "[SDL2] 鼠标按下: " + std::to_string(static_cast<int>(event.get_button())));
            });

            event_dispatcher->on_mouse_button_up([](win::mouse_button_up_event& event) {
                print(MES::_inf, "[SDL2] 鼠标释放: " + std::to_string(static_cast<int>(event.get_button())));
            });

            event_dispatcher->on_mouse_wheel([](win::mouse_wheel_event& event) {
                print(MES::_inf, "[SDL2] 鼠标滚轮: " + std::to_string(event.get_wheel_x()) + ", " + std::to_string(event.get_wheel_y()));
            });

            // 注册窗口事件监听器
            event_dispatcher->on_window_move([](win::window_move_event& event) {
                print(MES::_inf, "[SDL2] 窗口移动: " + std::to_string(event.get_x()) + ", " + std::to_string(event.get_y()));
            });

            event_dispatcher->on_window_resize([](win::window_resize_event& event) {
                print(MES::_inf, "[SDL2] 窗口大小变更: " + std::to_string(event.get_width()) + "x" + std::to_string(event.get_height()));
            });

            event_dispatcher->on_window_close([](win::window_close_event& event) {
                print(MES::_inf, "[SDL2] 窗口关闭事件");
            });

            event_dispatcher->on_quit([](win::quit_event& event) {
                print(MES::_inf, "[SDL2] 退出事件");
            });

            // 事件循环
            bool running = true;
            while (running) {
                // 处理事件
                window.process_events();

                // 检查是否请求退出
                if (win::g_event_manager.is_quit_requested()) {
                    running = false;
                }

                // 检查键盘状态
                if (win::keyboard::is_pressed(27)) { // ESC键
                    print(MES::_inf, "[SDL2] ESC键按下，退出程序");
                    running = false;
                }

                // 检查鼠标状态
                int mouse_x, mouse_y;
                win::mouse::get_position(mouse_x, mouse_y);
                if (win::mouse::is_left_pressed()) {
                    print(MES::_inf, "[SDL2] 鼠标左键按下，位置: " + std::to_string(mouse_x) + ", " + std::to_string(mouse_y));
                }

                // 短暂延迟，避免CPU占用过高
                SDL_Delay(16); // 约60fps
            }

            print(MES::_inf, "[SDL2] 程序退出");

        } catch (const std::exception& e) {
            print(MES::_err, "[SDL2] 错误: " + std::string(e.what()));
        }
    }

    inline void run_event_test_glfw() {
        try {
            // 创建GLFW窗口
            glfw::window window("Event System Test (GLFW)", 800, 600);

            print(MES::_inf, "GLFW窗口创建成功");

            // 获取事件分发器
            auto event_dispatcher = window.get_event_dispatcher();

            // 注册键盘事件监听器
            event_dispatcher->on_key_down([](win::key_down_event& event) {
                print(MES::_inf, "[GLFW] 键盘按下: " + std::to_string(event.get_keycode()));
            });

            event_dispatcher->on_key_up([](win::key_up_event& event) {
                print(MES::_inf, "[GLFW] 键盘释放: " + std::to_string(event.get_keycode()));
            });

            // 注册鼠标事件监听器
            event_dispatcher->on_mouse_motion([](win::mouse_motion_event& event) {
                print(MES::_inf, "[GLFW] 鼠标移动: " + std::to_string(event.get_x()) + ", " + std::to_string(event.get_y()));
            });

            event_dispatcher->on_mouse_button_down([](win::mouse_button_down_event& event) {
                print(MES::_inf, "[GLFW] 鼠标按下: " + std::to_string(static_cast<int>(event.get_button())));
            });

            event_dispatcher->on_mouse_button_up([](win::mouse_button_up_event& event) {
                print(MES::_inf, "[GLFW] 鼠标释放: " + std::to_string(static_cast<int>(event.get_button())));
            });

            event_dispatcher->on_mouse_wheel([](win::mouse_wheel_event& event) {
                print(MES::_inf, "[GLFW] 鼠标滚轮: " + std::to_string(event.get_wheel_x()) + ", " + std::to_string(event.get_wheel_y()));
            });

            // 注册窗口事件监听器
            event_dispatcher->on_window_move([](win::window_move_event& event) {
                print(MES::_inf, "[GLFW] 窗口移动: " + std::to_string(event.get_x()) + ", " + std::to_string(event.get_y()));
            });

            event_dispatcher->on_window_resize([](win::window_resize_event& event) {
                print(MES::_inf, "[GLFW] 窗口大小变更: " + std::to_string(event.get_width()) + "x" + std::to_string(event.get_height()));
            });

            event_dispatcher->on_window_close([](win::window_close_event& event) {
                print(MES::_inf, "[GLFW] 窗口关闭事件");
            });

            event_dispatcher->on_quit([](win::quit_event& event) {
                print(MES::_inf, "[GLFW] 退出事件");
            });

            // 事件循环
            bool running = true;
            while (running) {
                // 处理事件
                window.process_events();

                // 检查是否请求退出
                if (win::g_event_manager.is_quit_requested()) {
                    running = false;
                }

                // 检查键盘状态 (使用GLFW的键码)
                if (win::keyboard::is_pressed(256)) { // ESC键
                    print(MES::_inf, "[GLFW] ESC键按下，退出程序");
                    running = false;
                }

                // 检查鼠标状态
                int mouse_x, mouse_y;
                win::mouse::get_position(mouse_x, mouse_y);
                if (win::mouse::is_left_pressed()) {
                    print(MES::_inf, "[GLFW] 鼠标左键按下，位置: " + std::to_string(mouse_x) + ", " + std::to_string(mouse_y));
                }

                // 短暂延迟，避免CPU占用过高
                std::this_thread::sleep_for(std::chrono::milliseconds(16)); // 约60fps
            }

            print(MES::_inf, "[GLFW] 程序退出");

        } catch (const std::exception& e) {
            print(MES::_err, "[GLFW] 错误: " + std::string(e.what()));
        }
    }

    inline void run_event_test() {
        print(MES::_inf, "====================================");
        print(MES::_inf, "         事件系统测试菜单           ");
        print(MES::_inf, "====================================");
        print(MES::_inf, "1. 测试SDL2事件系统");
        print(MES::_inf, "2. 测试GLFW事件系统");
        print(MES::_inf, "0. 返回主菜单");
        print(MES::_inf, "====================================");
        print(MES::_inf, "请输入您的选择 (0-2): ");
        
        int choice;
        std::cin >> choice;
        
        switch (choice) {
        case 1:
            run_event_test_sdl2();
            break;
        case 2:
            run_event_test_glfw();
            break;
        case 0:
            print(MES::_inf, "返回主菜单");
            break;
        default:
            print(MES::_err, "无效的选择，请重新输入！");
            break;
        }
    }

} // namespace rhi