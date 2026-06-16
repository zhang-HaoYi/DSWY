#pragma once

// P3-2: 事件转换器抽象层
// 将后端特定的事件（SDL_Event、Win32 MSG 等）转换为统一的 ui_event
// 消除核心层对 SDL 的直接依赖

#include "ui_event.h"
#include <cstdint>
#include <functional>

namespace ui {

/**
 * @brief 事件转换器接口
 *
 * 各后端实现此接口，将平台原生事件转换为 ui_event：
 * - sdl2_event_converter: SDL_Event → ui_event
 * - win32_event_converter（未来）: MSG → ui_event
 * - glfw_event_converter（未来）: GLFWevent → ui_event
 *
 * 设计原则：
 * - 后端实现者只需提供一个转换函数，无需了解 window_manager 内部
 * - window_manager 通过接口调用，不包含任何 #include <SDL2/SDL.h>
 * - 支持测试时注入 mock 转换器
 */
class event_converter {
public:
    virtual ~event_converter() = default;

    /// 将原生事件转换为 ui_event
    /// @param native_event 指向平台原生事件的 void 指针（如 SDL_Event*）
    /// @param[out] out_event 转换后的 ui_event
    /// @param[out] out_native_id 原生窗口 ID
    /// @return 转换成功返回 true；不识别的事件类型返回 false
    virtual bool convert(const void* native_event,
                         ui_event& out_event,
                         uint32_t& out_native_id) = 0;

    /// 获取原生事件的类型码（用于快速分类）
    virtual uint32_t get_event_type(const void* native_event) const = 0;

    /// 判断事件是否携带窗口 ID
    virtual bool has_window_id(uint32_t event_type) const = 0;

    /// 从事件中提取窗口 ID
    virtual uint32_t extract_window_id(const void* native_event) const = 0;

    /// 判断事件是否为退出事件
    virtual bool is_quit_event(uint32_t event_type) const = 0;

    /// 判断事件是否为文本输入事件
    virtual bool is_text_input_event(uint32_t event_type) const = 0;

    /// 判断事件是否需要特殊路由（如 SDL_TEXTINPUT 没有 windowID）
    virtual bool needs_special_routing(uint32_t event_type) const = 0;

    /// 处理需要特殊路由的事件，直接转换为 ui_event
    /// @param native_event 原生事件指针
    /// @param focused_window 当前焦点窗口
    /// @return 转换后的 ui_event；不需要特殊处理时返回空 event
    virtual ui_event handle_special_event(const void* native_event,
                                          window_id focused_window) const = 0;

    /// 获取转换器名称（用于日志）
    virtual const char* name() const = 0;
};

} // namespace ui
