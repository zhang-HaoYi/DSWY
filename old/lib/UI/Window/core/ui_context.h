#pragma once

#include "ui_types.h"
#include "ui_device.h"
#include "ui_renderer.h"
#include "ui_event.h"
#include <memory>
#include <functional>

namespace ui {

    // UI 上下文抽象接口
    class ui_context {
    public:
        virtual ~ui_context() = default;

        // ===== 初始化与关闭 =====

        // 初始化上下文（创建新窗口）
        virtual bool initialize(const ui_config& config) = 0;

        // 从原生窗口句柄初始化（接管外部窗口）
        // window_handle: 平台相关的窗口句柄（SDL_Window*, GLFWwindow* 等）
        // context_handle: 平台相关的上下文句柄（SDL_GLContext, HGLRC 等），可为 nullptr
        virtual bool initialize_from_native(void* window_handle, void* context_handle = nullptr) = 0;

        // 关闭上下文
        virtual void shutdown() = 0;

        // 检查是否已初始化
        virtual bool is_initialized() const = 0;

        // 检查是否拥有窗口（外部窗口模式下为 false）
        virtual bool owns_window() const = 0;

        // ===== 帧控制 =====

        // 开始新帧
        virtual void begin_frame() = 0;

        // 结束当前帧
        virtual void end_frame() = 0;

        // 呈现到屏幕
        virtual void present() = 0;

        // ===== 设备访问 =====

        // 获取设备
        virtual ui_device* get_device() = 0;

        // 获取渲染器
        virtual ui_renderer* get_renderer() = 0;

        // ===== 窗口信息 =====

        // 获取窗口宽度
        virtual int get_width() const = 0;

        // 获取窗口高度
        virtual int get_height() const = 0;

        // 获取缩放因子
        virtual float get_scale_factor() const = 0;

        // 获取窗口标题
        virtual const std::string& get_title() const = 0;

        // ===== 窗口控制 =====

        // 设置窗口标题
        virtual void set_title(const std::string& title) = 0;

        // 设置窗口大小
        virtual void set_size(int width, int height) = 0;

        // 设置垂直同步
        virtual void set_vsync(bool enabled) = 0;

        // 检查窗口是否应该关闭
        virtual bool should_close() const = 0;

        // ===== 事件处理 =====

        // 处理事件
        virtual void process_events() = 0;

        // 添加事件监听器
        virtual void add_event_listener(ui_event_type type, ui_event_handler handler) = 0;

        // 移除事件监听器
        virtual void remove_event_listener(ui_event_type type) = 0;

        // ===== 后端信息 =====

        // 获取后端类型
        virtual ui_backend_type get_backend_type() const = 0;

        // ===== 时间信息 =====

        // 获取帧时间（毫秒）
        virtual float get_frame_time() const = 0;

        // 获取 FPS
        virtual float get_fps() const = 0;

        // 获取总运行时间（秒）
        virtual float get_total_time() const = 0;

        // ===== 配置访问 =====

        // 获取配置
        virtual const ui_config& get_config() const = 0;

        // 设置清除颜色
        virtual void set_clear_color(const color& c) = 0;

        // 获取清除颜色
        virtual color get_clear_color() const = 0;
    };

    // 上下文创建器类型
    using ui_context_creator = std::function<std::unique_ptr<ui_context>()>;

    // UI 上下文工厂
    class ui_context_factory {
    public:
        // 注册上下文创建器
        static void register_context(ui_backend_type type, ui_context_creator creator) {
            get_creators()[type] = std::move(creator);
        }

        // 创建上下文
        static std::unique_ptr<ui_context> create_context(ui_backend_type type) {
            auto it = get_creators().find(type);
            if (it != get_creators().end()) {
                return it->second();
            }
            throw ui_error("未注册的 UI 上下文类型: " + std::to_string(static_cast<int>(type)));
        }

        // 检查上下文是否已注册
        static bool is_context_registered(ui_backend_type type) {
            return get_creators().find(type) != get_creators().end();
        }

        // 获取所有已注册的后端类型
        static std::vector<ui_backend_type> get_registered_types() {
            std::vector<ui_backend_type> types;
            for (const auto& [type, _] : get_creators()) {
                types.push_back(type);
            }
            return types;
        }

    private:
        static std::unordered_map<ui_backend_type, ui_context_creator>& get_creators() {
            static std::unordered_map<ui_backend_type, ui_context_creator> creators;
            return creators;
        }
    };

    // 快速创建 UI 上下文的辅助函数
    inline std::unique_ptr<ui_context> create_ui_context(ui_backend_type type) {
        return ui_context_factory::create_context(type);
    }

}
