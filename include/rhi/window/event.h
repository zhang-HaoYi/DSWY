#pragma once

// ==============================================================================
// 头文件声明区（DSWY_* 规范名）
// ==============================================================================


// 事件基类
//注意：sdl与glfw有不同且独立的事件模型
//这里只是提供一个基类共rhi封装
//具体由事件分配器将sdl2与glfw的完整事件	向rhi提供

#include <functional>
#include <string>

// ==============================================================================
// 变量别名向后兼容区（旧名由 include/debug/debug_config.hpp 与 include/config.hpp
// 的别名区集中映射；本头无本地别名时此区为空）
// ==============================================================================

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================
namespace win {

    // 事件类型枚举
    enum class event_type {
        // 窗口事件
        window_shown,
        window_hidden,
        window_exposed,
        window_moved,
        window_resized,
        window_size_changed,
        window_minimized,
        window_maximized,
        window_restored,
        window_enter,
        window_leave,
        window_focus_gained,
        window_focus_lost,
        window_close,

        // 键盘事件
        key_down,
        key_up,
        text_input,

        // 鼠标事件
        mouse_motion,
        mouse_button_down,
        mouse_button_up,
        mouse_wheel,

        // 应用事件
        quit,
        app_terminating,
        app_lowmemory,
        app_willenterbackground,
        app_didenterbackground,
        app_willenterforeground,
        app_didenterforeground,

        // 剪贴板事件
        clipboard_update,

        // 拖放事件
        drop_file,
        drop_text,
        drop_begin,
        drop_complete,

        // 自定义事件
        user_event
    };

    // 鼠标按钮枚举
    enum class mouse_button {
        left = 1,
        middle = 2,
        right = 3,
        x1 = 4,
        x2 = 5
    };

    // 基础事件类
    class event {
    public:
        virtual ~event() = default;
        virtual event_type get_type() const = 0;
        virtual const char* get_name() const = 0;
    };

    // 窗口事件基类
    class window_event : public event {
    public:
        window_event() {}
        window_event(int x, int y, int width, int height)
            : m_x(x), m_y(y), m_width(width), m_height(height) {}

        int get_x() const { return m_x; }
        int get_y() const { return m_y; }
        int get_width() const { return m_width; }
        int get_height() const { return m_height; }

    protected:
        int m_x = 0;
        int m_y = 0;
        int m_width = 0;
        int m_height = 0;
    };

    // 窗口大小变更事件
    class window_resize_event : public window_event {
    public:
        window_resize_event(int width, int height)
            : window_event(0, 0, width, height) {}

        event_type get_type() const override { return event_type::window_resized; }
        const char* get_name() const override { return "window_resized"; }
    };

    // 窗口移动事件
    class window_move_event : public window_event {
    public:
        window_move_event(int x, int y)
            : window_event(x, y, 0, 0) {}

        event_type get_type() const override { return event_type::window_moved; }
        const char* get_name() const override { return "window_moved"; }
    };

    // 键盘事件基类
    class keyboard_event : public event {
    public:
        keyboard_event(int keycode, int scancode, int mod, bool repeat)
            : m_keycode(keycode), m_scancode(scancode), m_mod(mod), m_repeat(repeat) {}

        int get_keycode() const { return m_keycode; }
        int get_scancode() const { return m_scancode; }
        int get_mod() const { return m_mod; }
        bool is_repeat() const { return m_repeat; }

    protected:
        int m_keycode = 0;
        int m_scancode = 0;
        int m_mod = 0;
        bool m_repeat = false;
    };

    // 键盘按下事件
    class key_down_event : public keyboard_event {
    public:
        key_down_event(int keycode, int scancode, int mod, bool repeat)
            : keyboard_event(keycode, scancode, mod, repeat) {}

        event_type get_type() const override { return event_type::key_down; }
        const char* get_name() const override { return "key_down"; }
    };

    // 键盘释放事件
    class key_up_event : public keyboard_event {
    public:
        key_up_event(int keycode, int scancode, int mod)
            : keyboard_event(keycode, scancode, mod, false) {}

        event_type get_type() const override { return event_type::key_up; }
        const char* get_name() const override { return "key_up"; }
    };

    // 文本输入事件
    class text_input_event : public event {
    public:
        text_input_event(const std::string& text)
            : m_text(text) {}

        event_type get_type() const override { return event_type::text_input; }
        const char* get_name() const override { return "text_input"; }

        const std::string& get_text() const { return m_text; }

    private:
        std::string m_text;
    };

    // 鼠标事件基类
    class mouse_event : public event {
    public:
        mouse_event(int x, int y)
            : m_x(x), m_y(y) {}

        int get_x() const { return m_x; }
        int get_y() const { return m_y; }

    protected:
        int m_x = 0;
        int m_y = 0;
    };

    // 鼠标移动事件
    class mouse_motion_event : public mouse_event {
    public:
        mouse_motion_event(int x, int y, int rel_x, int rel_y)
            : mouse_event(x, y), m_rel_x(rel_x), m_rel_y(rel_y) {}

        event_type get_type() const override { return event_type::mouse_motion; }
        const char* get_name() const override { return "mouse_motion"; }

        int get_rel_x() const { return m_rel_x; }
        int get_rel_y() const { return m_rel_y; }

    private:
        int m_rel_x = 0;
        int m_rel_y = 0;
    };

    // 鼠标按钮事件基类
    class mouse_button_event : public mouse_event {
    public:
        mouse_button_event(int x, int y, mouse_button button, int clicks)
            : mouse_event(x, y), m_button(button), m_clicks(clicks) {}

        mouse_button get_button() const { return m_button; }
        int get_clicks() const { return m_clicks; }

    protected:
        mouse_button m_button = mouse_button::left;
        int m_clicks = 0;
    };

    // 鼠标按钮按下事件
    class mouse_button_down_event : public mouse_button_event {
    public:
        mouse_button_down_event(int x, int y, mouse_button button, int clicks)
            : mouse_button_event(x, y, button, clicks) {}

        event_type get_type() const override { return event_type::mouse_button_down; }
        const char* get_name() const override { return "mouse_button_down"; }
    };

    // 鼠标按钮释放事件
    class mouse_button_up_event : public mouse_button_event {
    public:
        mouse_button_up_event(int x, int y, mouse_button button, int clicks)
            : mouse_button_event(x, y, button, clicks) {}

        event_type get_type() const override { return event_type::mouse_button_up; }
        const char* get_name() const override { return "mouse_button_up"; }
    };

    // 鼠标滚轮事件
    class mouse_wheel_event : public event {
    public:
        mouse_wheel_event(int wheel_x, int wheel_y)
            : m_wheel_x(wheel_x), m_wheel_y(wheel_y) {}

        event_type get_type() const override { return event_type::mouse_wheel; }
        const char* get_name() const override { return "mouse_wheel"; }

        int get_wheel_x() const { return m_wheel_x; }
        int get_wheel_y() const { return m_wheel_y; }

    private:
        int m_wheel_x = 0;
        int m_wheel_y = 0;
    };

    // 退出事件
    class quit_event : public event {
    public:
        quit_event() {}

        event_type get_type() const override { return event_type::quit; }
        const char* get_name() const override { return "quit"; }
    };

    // 窗口关闭事件
    class window_close_event : public event {
    public:
        window_close_event() {}

        event_type get_type() const override { return event_type::window_close; }
        const char* get_name() const override { return "window_close"; }
    };

    // 拖放事件
    class drop_file_event : public event {
    public:
        drop_file_event(const std::string& file_path)
            : m_file_path(file_path) {}

        event_type get_type() const override { return event_type::drop_file; }
        const char* get_name() const override { return "drop_file"; }

        const std::string& get_file_path() const { return m_file_path; }

    private:
        std::string m_file_path;
    };

    // 拖放文本事件
    class drop_text_event : public event {
    public:
        drop_text_event(const std::string& text)
            : m_text(text) {}

        event_type get_type() const override { return event_type::drop_text; }
        const char* get_name() const override { return "drop_text"; }

        const std::string& get_text() const { return m_text; }

    private:
        std::string m_text;
    };

    // 自定义事件
    class user_event : public event {
    public:
        user_event(void* user_data)
            : m_user_data(user_data) {}

        event_type get_type() const override { return event_type::user_event; }
        const char* get_name() const override { return "user_event"; }

        void* get_user_data() const { return m_user_data; }

    private:
        void* m_user_data = nullptr;
    };

    // 事件监听器接口
    class event_listener {
    public:
        virtual ~event_listener() = default;
        virtual bool on_event(event& event) = 0;
    };

    // 事件回调类型
    using event_callback = std::function<bool(event&)>;

    // 事件分发器接口
    class event_dispatcher {
    public:
        virtual ~event_dispatcher() = default;
        virtual void dispatch(event& event) = 0;
        
        // 窗口事件回调
        virtual void on_window_resize(std::function<void(window_resize_event&)> callback) = 0;
        virtual void on_window_move(std::function<void(window_move_event&)> callback) = 0;
        virtual void on_window_close(std::function<void(window_close_event&)> callback) = 0;
        
        // 键盘事件回调
        virtual void on_key_down(std::function<void(key_down_event&)> callback) = 0;
        virtual void on_key_up(std::function<void(key_up_event&)> callback) = 0;
        virtual void on_text_input(std::function<void(text_input_event&)> callback) = 0;
        
        // 鼠标事件回调
        virtual void on_mouse_motion(std::function<void(mouse_motion_event&)> callback) = 0;
        virtual void on_mouse_button_down(std::function<void(mouse_button_down_event&)> callback) = 0;
        virtual void on_mouse_button_up(std::function<void(mouse_button_up_event&)> callback) = 0;
        virtual void on_mouse_wheel(std::function<void(mouse_wheel_event&)> callback) = 0;
        
        // 其他事件回调
        virtual void on_quit(std::function<void(quit_event&)> callback) = 0;
        virtual void on_drop_file(std::function<void(drop_file_event&)> callback) = 0;
        virtual void on_drop_text(std::function<void(drop_text_event&)> callback) = 0;
    };

} // namespace win