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

        // ===== Phase 1 新增：窗口属性 =====

        /** @brief 设置窗口位置（-1 表示居中） */
        virtual void set_position(int x, int y) = 0;

        /** @brief 获取窗口位置 */
        virtual void get_position(int& x, int& y) const = 0;

        /** @brief 设置最小尺寸 */
        virtual void set_min_size(int w, int h) = 0;

        /** @brief 设置最大尺寸 */
        virtual void set_max_size(int w, int h) = 0;

        /** @brief 切换全屏 */
        virtual void set_fullscreen(bool enable) = 0;

        /** @brief 设置窗口不透明度 */
        virtual void set_opacity(float opacity) = 0;

        /** @brief 获取窗口不透明度 */
        virtual float get_opacity() const = 0;

        /** @brief 置顶设置 */
        virtual void set_always_on_top(bool enable) = 0;

        /** @brief 切换无边框 */
        virtual void set_borderless(bool enable) = 0;

        /** @brief 最小化窗口 */
        virtual void minimize() = 0;

        /** @brief 获取原生窗口 ID（SDL_GetWindowID） */
        virtual uint32_t get_native_window_id() const = 0;
    };

    // 上下文创建器类型（保留用于向后兼容）
    using ui_context_creator = std::function<std::unique_ptr<ui_context>()>;

}
