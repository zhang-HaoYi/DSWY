#pragma once

// ==============================================================================
// 头文件声明区（DSWY_* 规范名）
// ==============================================================================

// glfw window 派生类
#include"../window/window.h"
#include"../window/event.h"
#include"event.h"
#include"../../message/print.hpp"
#include"init.h"
#include<memory>
#include<string>
#include<stdexcept>

// ==============================================================================
// 变量别名向后兼容区（旧名由 include/debug/debug_config.hpp 与 include/config.hpp
// 的别名区集中映射；本头无本地别名时此区为空）
// ==============================================================================

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================
namespace glfw {

	class window :public win::window {
	public:
		window(const std::string& title, int width, int height,
			   [[maybe_unused]] int x = GLFW_DONT_CARE, [[maybe_unused]] int y = GLFW_DONT_CARE,
			   int gl_major = 4, int gl_minor = 6) {
			// 窗口架构填充glfw
			framework_type_ = win::window_framework_type::glfw;
			
			// 检查glfw是否初始化
			if (!init.is_initialized()) {
				print(MES::_err, "<GLFW_WINDOW> GLFW初始化失败");
				return;
			}

			// 设置OpenGL版本
			glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, gl_major);
			glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, gl_minor);
			glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
			glfwWindowHint(GLFW_OPENGL_FORWARD_COMPAT, GL_TRUE);

			// 创建窗口
			m_window = glfwCreateWindow(width, height, title.c_str(), nullptr, nullptr);
			if (!m_window) {
				print(MES::_err, "<GLFW_Window> 创建窗口失败");
				throw std::runtime_error("Failed to create GLFW window");
			}

			// 设置当前OpenGL上下文
			glfwMakeContextCurrent(m_window);
			print(MES::_inf, "<GLFW_Window> 创建窗口成功");

			// 设置垂直同步（0=禁用，1=启用）
			glfwSwapInterval(1);

			// 设置窗口大小变更回调
			glfwSetWindowSizeCallback(m_window, [](GLFWwindow* glfw_window, int width, int height) {
				window* win = static_cast<window*>(glfwGetWindowUserPointer(glfw_window));
				if (win && win->m_event_dispatcher) {
					win::window_resize_event event(width, height);
					win->m_event_dispatcher->dispatch(event);
					win::g_event_manager.dispatch_event(event);
				}
			});

			// 设置窗口移动回调
			glfwSetWindowPosCallback(m_window, [](GLFWwindow* glfw_window, int x, int y) {
				window* win = static_cast<window*>(glfwGetWindowUserPointer(glfw_window));
				if (win && win->m_event_dispatcher) {
					win::window_move_event event(x, y);
					win->m_event_dispatcher->dispatch(event);
					win::g_event_manager.dispatch_event(event);
				}
			});

			// 设置窗口关闭回调
			glfwSetWindowCloseCallback(m_window, [](GLFWwindow* glfw_window) {
				window* win = static_cast<window*>(glfwGetWindowUserPointer(glfw_window));
				if (win && win->m_event_dispatcher) {
					win::window_close_event event;
					win->m_event_dispatcher->dispatch(event);
					win::g_event_manager.dispatch_event(event);
					// 请求退出
					win::g_event_manager.request_quit();
				}
			});

			// 设置键盘回调
			glfwSetKeyCallback(m_window, [](GLFWwindow* glfw_window, int key, int scancode, int action, int mods) {
				window* win = static_cast<window*>(glfwGetWindowUserPointer(glfw_window));
				if (win && win->m_event_dispatcher) {
					if (action == GLFW_PRESS) {
						win::key_down_event event(key, scancode, mods, false);
						win->m_event_dispatcher->dispatch(event);
						win::g_event_manager.dispatch_event(event);
						win::g_event_manager.set_key_state(scancode, true);
					} else if (action == GLFW_RELEASE) {
						win::key_up_event event(key, scancode, mods);
						win->m_event_dispatcher->dispatch(event);
						win::g_event_manager.dispatch_event(event);
						win::g_event_manager.set_key_state(scancode, false);
					}
				}
			});

			// 设置鼠标移动回调
			glfwSetCursorPosCallback(m_window, [](GLFWwindow* glfw_window, double xpos, double ypos) {
				window* win = static_cast<window*>(glfwGetWindowUserPointer(glfw_window));
				if (win && win->m_event_dispatcher) {
					static double last_x = xpos;
					static double last_y = ypos;
					int rel_x = static_cast<int>(xpos - last_x);
					int rel_y = static_cast<int>(ypos - last_y);
					last_x = xpos;
					last_y = ypos;
					win::mouse_motion_event event(static_cast<int>(xpos), static_cast<int>(ypos), rel_x, rel_y);
					win->m_event_dispatcher->dispatch(event);
					win::g_event_manager.dispatch_event(event);
					win::g_event_manager.set_mouse_state(static_cast<int>(xpos), static_cast<int>(ypos));
				}
			});

			// 设置鼠标按钮回调
			glfwSetMouseButtonCallback(m_window, [](GLFWwindow* glfw_window, int button, int action, [[maybe_unused]] int mods) {
				window* win = static_cast<window*>(glfwGetWindowUserPointer(glfw_window));
				if (win && win->m_event_dispatcher) {
					double xpos, ypos;
					glfwGetCursorPos(glfw_window, &xpos, &ypos);
					win::mouse_button mouse_button;
					switch (button) {
					case GLFW_MOUSE_BUTTON_LEFT:
						mouse_button = win::mouse_button::left;
						break;
					case GLFW_MOUSE_BUTTON_MIDDLE:
						mouse_button = win::mouse_button::middle;
						break;
					case GLFW_MOUSE_BUTTON_RIGHT:
						mouse_button = win::mouse_button::right;
						break;
					case GLFW_MOUSE_BUTTON_4:
						mouse_button = win::mouse_button::x1;
						break;
					case GLFW_MOUSE_BUTTON_5:
						mouse_button = win::mouse_button::x2;
						break;
					default:
						return;
					}
					if (action == GLFW_PRESS) {
						win::mouse_button_down_event event(static_cast<int>(xpos), static_cast<int>(ypos), mouse_button, 1);
						win->m_event_dispatcher->dispatch(event);
						win::g_event_manager.dispatch_event(event);
						win::g_event_manager.set_mouse_button_state(mouse_button, true);
					} else if (action == GLFW_RELEASE) {
						win::mouse_button_up_event event(static_cast<int>(xpos), static_cast<int>(ypos), mouse_button, 1);
						win->m_event_dispatcher->dispatch(event);
						win::g_event_manager.dispatch_event(event);
						win::g_event_manager.set_mouse_button_state(mouse_button, false);
					}
				}
			});

			// 设置鼠标滚轮回调
			glfwSetScrollCallback(m_window, [](GLFWwindow* glfw_window, double xoffset, double yoffset) {
				window* win = static_cast<window*>(glfwGetWindowUserPointer(glfw_window));
				if (win && win->m_event_dispatcher) {
					win::mouse_wheel_event event(static_cast<int>(xoffset), static_cast<int>(yoffset));
					win->m_event_dispatcher->dispatch(event);
					win::g_event_manager.dispatch_event(event);
				}
			});

			// 设置窗口用户指针
			glfwSetWindowUserPointer(m_window, this);

			// 初始化事件分发器
			m_event_dispatcher = std::make_unique<event_dispatcher>();
			
			// 设置窗口大小变更回调
			m_event_dispatcher->on_window_resize([this](win::window_resize_event& event) {
				this->w = event.get_width();
				this->h = event.get_height();
				print(MES::_inf, "<GLFW_Window> 窗口大小变更: " + std::to_string(this->w) + "x" + std::to_string(this->h));
			});

			// 设置窗口移动回调
			m_event_dispatcher->on_window_move([this](win::window_move_event& event) {
				print(MES::_inf, "<GLFW_Window> 窗口移动: " + std::to_string(event.get_x()) + ", " + std::to_string(event.get_y()));
			});

			// 设置窗口关闭回调
			m_event_dispatcher->on_window_close([this]([[maybe_unused]] win::window_close_event& event) {
				print(MES::_inf, "<GLFW_Window> 窗口关闭事件");
			});

			// 设置退出回调
			m_event_dispatcher->on_quit([this]([[maybe_unused]] win::quit_event& event) {
				print(MES::_inf, "<GLFW_Window> 退出事件");
			});
		}

		// 处理事件
		void process_events() {
			glfwPollEvents();
			win::g_event_manager.update_key_states();
		}

		// 获取事件分发器
		event_dispatcher* get_event_dispatcher() {
			return m_event_dispatcher.get();
		}

		// 获取GLFW窗口句柄
		GLFWwindow* get_window() const {
			return m_window;
		}

		// 检查窗口是否应该关闭
		bool should_close() const {
			return glfwWindowShouldClose(m_window);
		}

		// ===== 实现 win::window 虚函数接口 =====

		// 使OpenGL上下文成为当前上下文
		bool make_context_current() override {
			if (m_window) {
				glfwMakeContextCurrent(m_window);
				return true;
			}
			return false;
		}

		// 解除当前上下文绑定
		bool release_context() override {
			glfwMakeContextCurrent(nullptr);
			return true;
		}

		// 交换前后缓冲区（双缓冲）
		void swap_buffers() override {
			glfwSwapBuffers(m_window);
		}

		// 获取原生窗口平台句柄
		void* get_native_window_handle() override {
			return static_cast<void*>(m_window);
		}

		// 获取原生渲染上下文句柄（GLFW中窗口句柄即上下文句柄）
		void* get_native_context_handle() override {
			return static_cast<void*>(m_window);
		}

		// 设置垂直同步
		void set_vsync(bool enabled) override {
			glfwSwapInterval(enabled ? 1 : 0);
		}

		// 获取窗口宽度
		int get_width() const {
			int width, height;
			glfwGetWindowSize(m_window, &width, &height);
			return width;
		}

		// 获取窗口高度
		int get_height() const {
			int width, height;
			glfwGetWindowSize(m_window, &width, &height);
			return height;
		}

		// 获取窗口尺寸
		void get_size(int* width, int* height) const {
			glfwGetWindowSize(m_window, width, height);
		}

	protected:
		glfw::glfw_init init;// glfw初始化类(rall)
		GLFWwindow* m_window = nullptr;//glfw窗口句柄
		std::unique_ptr<event_dispatcher> m_event_dispatcher;// 事件分发器
	};
}