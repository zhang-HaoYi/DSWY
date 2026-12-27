#pragma once

// ==============================================================================
// 头文件声明区（DSWY_* 规范名）
// ==============================================================================


// sdl2 窗口派生类
#include"../window/window.h"
#include"init.h"
#include"event.h"
#include<memory>
#include<string>
#include<stdexcept>

#ifdef _WIN32
#include <SDL_syswm.h>
#endif

// ==============================================================================
// 变量别名向后兼容区（旧名由 include/debug/debug_config.hpp 与 include/config.hpp
// 的别名区集中映射；本头无本地别名时此区为空）
// ==============================================================================

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================
namespace sdl2 {

	class window :public win::window {
	public:
		window(const std::string& title, int width, int height,
			   int x = SDL_WINDOWPOS_UNDEFINED, int y = SDL_WINDOWPOS_UNDEFINED,
			   Uint32 flags = SDL_WINDOW_SHOWN,
			   win::backend_rendering backend= win::backend_rendering::none) {
			// 窗口架构填充sdl2
			framework_type_ = win::window_framework_type::sdl2;
			// 保存窗口尺寸到基类成员
			this->w = width;
			this->h = height;
			this->x = x;
			this->y = y;
			// 检查sdl2是否初始化
			if (init.is_initialized() == false) {
				print(MES::_err, "<SDL2_WINDOW> SDL2初始化失败");
				return;
			}

			// 后端选择
			switch (backend) {
			case win::backend_rendering::none:
				print(MES::_err, "<SDL2_WINDOW> 未指定渲染后端");
				return;
			case win::backend_rendering::sdl2:
				print(MES::_inf, "<SDL2_WINDOW> 选择sdl2渲染后端");
				break;
			case win::backend_rendering::opengl:
				SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 4);
				SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 6);
				SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
				SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
				flags |= SDL_WINDOW_OPENGL;
				break;
			case win::backend_rendering::vulkan:
				print(MES::_err, "<SDL2_WINDOW> 未实现");
				return;
#ifdef _WIN32
			case win::backend_rendering::directx12:
				print(MES::_inf, "<SDL2_WINDOW> 选择DirectX 12渲染后端");
				flags |= SDL_WINDOW_RESIZABLE;
				break;
#endif
			default:
				print(MES::_err, "<SDL2_WINDOW> 未知渲染后端");
				return;
			}

			// 创建窗口
			m_window = SDL_CreateWindow(title.c_str(), x, y, width, height, flags);
			if (!m_window) {
				print(MES::_err, "<SDL2_Window> 创建窗口失败: " + std::string(SDL_GetError()));
				throw std::runtime_error("Failed to create SDL2 window: " + std::string(SDL_GetError()));
			}

#ifdef _WIN32
			// 获取Windows原生窗口句柄
			SDL_SysWMinfo wmInfo;
			SDL_VERSION(&wmInfo.version);
			if (SDL_GetWindowWMInfo(m_window, &wmInfo)) {
				m_hwnd = wmInfo.info.win.window;
				print(MES::_inf, "<SDL2_Window> 获取Windows原生窗口句柄成功");
			} else {
				print(MES::_war, "<SDL2_Window> 获取Windows原生窗口句柄失败: " + std::string(SDL_GetError()));
			}
#endif

			// 创建渲染器
			switch (backend) {
			case win::backend_rendering::opengl:
				m_gl_context = SDL_GL_CreateContext(m_window);
				if (!m_gl_context) {
					print(MES::_err, "<SDL2_Window> 创建 OpenGL 上下文失败: " + std::string(SDL_GetError()));
					SDL_DestroyWindow(m_window);
					throw std::runtime_error("Failed to create OpenGL context: " + std::string(SDL_GetError()));
				}
				break;
			case win::backend_rendering::vulkan:
				break;
			case win::backend_rendering::sdl2:
				// sdl2 模式：创建渲染器
				m_renderer = SDL_CreateRenderer(m_window, -1, SDL_RENDERER_ACCELERATED);
				if (!m_renderer) {
					print(MES::_war, "<SDL2_Window> 创建硬件加速渲染器失败，使用软件渲染");
					m_renderer = SDL_CreateRenderer(m_window, -1, SDL_RENDERER_SOFTWARE);
				}
				if (!m_renderer) {
					print(MES::_err, "<SDL2_Window> 创建渲染器失败: " + std::string(SDL_GetError()));
					SDL_DestroyWindow(m_window);
					throw std::runtime_error("Failed to create SDL2 renderer: " + std::string(SDL_GetError()));
				}
				break;
#ifdef _WIN32
			case win::backend_rendering::directx12:
				// DirectX 12 不需要SDL渲染器，由DX12上下文处理
				print(MES::_inf, "<SDL2_Window> DirectX 12模式，跳过SDL渲染器创建");
				break;
#endif
			}
			print(MES::_inf, "<SDL2_Window> 创建窗口成功");

			// 初始化事件分发器
			m_event_dispatcher = std::make_unique<event_dispatcher>();
			
			// 设置窗口大小变更回调
			m_event_dispatcher->on_window_resize([this](win::window_resize_event& event) {
				this->w = event.get_width();
				this->h = event.get_height();
				print(MES::_inf, "<SDL2_Window> 窗口大小变更: " + std::to_string(this->w) + "x" + std::to_string(this->h));
			});

			// 设置窗口关闭回调
			m_event_dispatcher->on_window_close([this]([[maybe_unused]] win::window_close_event& event) {
				print(MES::_inf, "<SDL2_Window> 窗口关闭事件");
			});

			// 设置退出回调
			m_event_dispatcher->on_quit([this]([[maybe_unused]] win::quit_event& event) {
				print(MES::_inf, "<SDL2_Window> 退出事件");
			});
		}

		// 析构函数 - 清理资源
		~window() {
			// 1. 清理事件分发器
			m_event_dispatcher.reset();
			
			// 2. 清理OpenGL上下文
			if (m_gl_context) {
				SDL_GL_DeleteContext(m_gl_context);
				m_gl_context = nullptr;
			}
			
			// 3. 清理渲染器
			if (m_renderer) {
				SDL_DestroyRenderer(m_renderer);
				m_renderer = nullptr;
			}
			
			// 4. 销毁窗口
			if (m_window) {
				SDL_DestroyWindow(m_window);
				m_window = nullptr;
			}
			
			print(MES::_inf, "<SDL2_Window> 窗口资源已释放");
		}

		// 处理事件
		void process_events() {
			if (m_event_dispatcher) {
				m_event_dispatcher->process_sdl_events();
			}
		}

		// 获取事件分发器
		event_dispatcher* get_event_dispatcher() {
			return m_event_dispatcher.get();
		}

		// 获取SDL2窗口句柄
		SDL_Window* get_window() const {
			return m_window;
		}

		// 获取SDL2渲染器句柄
		SDL_Renderer* get_renderer() const {
			return m_renderer;
		}

		// 获取OpenGL上下文
		SDL_GLContext get_gl_context() const {
			return m_gl_context;
		}

		// ===== 实现 win::window 虚函数接口 =====

		// 使OpenGL上下文成为当前上下文
		bool make_context_current() override {
			if (m_window && m_gl_context) {
				return SDL_GL_MakeCurrent(m_window, m_gl_context) == 0;
			}
			return false;
		}

		// 解除当前上下文绑定
		bool release_context() override {
			return SDL_GL_MakeCurrent(nullptr, nullptr) == 0;
		}

		// 交换前后缓冲区（双缓冲）
		void swap_buffers() override {
			if (m_window) {
				SDL_GL_SwapWindow(m_window);
			}
		}

		// 获取原生窗口平台句柄
		void* get_native_window_handle() override {
#ifdef _WIN32
			return static_cast<void*>(m_hwnd);
#else
			return static_cast<void*>(m_window);
#endif
		}

		// 获取原生渲染上下文句柄
		void* get_native_context_handle() override {
			return static_cast<void*>(m_gl_context);
		}

		// 设置垂直同步
		void set_vsync(bool enabled) override {
			SDL_GL_SetSwapInterval(enabled ? 1 : 0);
		}

	protected:
		sdl2_init init;//sdl2初始化
		SDL_Window* m_window = nullptr;//sdl2窗口句柄
		SDL_Renderer* m_renderer = nullptr;//sdl2渲染器句柄
		SDL_GLContext m_gl_context = nullptr;//sdl2+opengl句柄
		std::unique_ptr<event_dispatcher> m_event_dispatcher;// 事件分发器
#ifdef _WIN32
		HWND m_hwnd = nullptr;//Windows原生窗口句柄
#endif
	private:
	};

} // namespace sdl2
