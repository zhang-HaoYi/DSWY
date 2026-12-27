#pragma once

// ==============================================================================
// 头文件声明区（DSWY_* 规范名）
// ==============================================================================


#include "../window/context_manager.h"
#include "../window/event.h"
#include "../window/event_manager.h"
#include "../types.h"
#include "../context.h"
#include "../backend_registry.h"
#include "../../message/print.hpp"

#ifdef USE_GLFW
#include <GLFW/glfw3.h>
#endif

#include <string>
#include <functional>
#include <memory>
#include <atomic>
#include <mutex>
#include <queue>

// ==============================================================================
// 变量别名向后兼容区（旧名由 include/debug/debug_config.hpp 与 include/config.hpp
// 的别名区集中映射；本头无本地别名时此区为空）
// ==============================================================================

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================
namespace rhi {

enum class rhi_internal_event_type {
    none,
    window_close,
    window_resize,
    key_down,
    key_up,
    mouse_move,
    mouse_button_down,
    mouse_button_up,
    mouse_wheel,
    framebuffer_resize
};

struct rhi_internal_event {
    rhi_internal_event_type type = rhi_internal_event_type::none;
    int width = 0;
    int height = 0;
    int key_code = 0;
    int scancode = 0;
    int mods = 0;
    double mouse_x = 0.0;
    double mouse_y = 0.0;
    int mouse_button = 0;
    int action = 0;
    double wheel_x = 0.0;
    double wheel_y = 0.0;
};

using rhi_event_callback = std::function<void(const rhi_internal_event&)>;

// GLFW 上下文管理器实现
class glfw_context_manager : public context_manager {
public:
    glfw_context_manager() = default;

    ~glfw_context_manager() override {
        if (initialized_) {
            shutdown();
        }
    }

    glfw_context_manager(const glfw_context_manager&) = delete;
    glfw_context_manager& operator=(const glfw_context_manager&) = delete;
    glfw_context_manager(glfw_context_manager&&) = delete;
    glfw_context_manager& operator=(glfw_context_manager&&) = delete;

    bool initialize(const context_create_desc& desc) override {
        if (initialized_) {
            print(MES::_war, "<GLFW_ContextManager> 已经初始化");
            return true;
        }

        desc_ = desc;

        print(MES::_inf, "<GLFW_ContextManager> 开始创建GLFW上下文..."
              + std::string(desc.mode == context_creation_mode::headless ? " (无窗口模式)" : " (可见窗口模式)"));

        if (!glfwInit()) {
            print(MES::_err, "<GLFW_ContextManager> GLFW初始化失败");
            return false;
        }

        glfwSetErrorCallback(glfw_error_callback);

        glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, desc.opengl_major);
        glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, desc.opengl_minor);
        glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
        glfwWindowHint(GLFW_OPENGL_FORWARD_COMPAT, GL_TRUE);
        glfwWindowHint(GLFW_RESIZABLE, desc.resizable ? GLFW_TRUE : GLFW_FALSE);

        if (desc.mode == context_creation_mode::headless) {
            glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);
        }

        window_ = glfwCreateWindow(desc.width, desc.height, desc.title.c_str(), nullptr, nullptr);
        if (!window_) {
            print(MES::_err, "<GLFW_ContextManager> GLFW窗口创建失败");
            glfwTerminate();
            return false;
        }

        glfwMakeContextCurrent(window_);
        glfwSwapInterval(desc.vsync ? 1 : 0);

        install_glfw_callbacks();

        print(MES::_inf, "<GLFW_ContextManager> 上下文创建成功 (" + std::to_string(desc.width) + "x" + std::to_string(desc.height) + ")");
        initialized_ = true;
        return true;
    }

    void shutdown() override {
        if (!initialized_) {
            return;
        }

        print(MES::_inf, "<GLFW_ContextManager> 关闭GLFW上下文...");

        event_callback_ = nullptr;

        if (window_) {
            glfwDestroyWindow(window_);
            window_ = nullptr;
        }

        glfwTerminate();
        initialized_ = false;
        should_close_.store(false);

        print(MES::_inf, "<GLFW_ContextManager> GLFW上下文已关闭");
    }

    void poll_events() override {
        if (!initialized_ || !window_) {
            return;
        }

        glfwPollEvents();

        if (glfwWindowShouldClose(window_)) {
            should_close_.store(true);
            rhi_internal_event ev;
            ev.type = rhi_internal_event_type::window_close;
            dispatch_event(ev);
        }
    }

    void wait_events() {
        if (!initialized_ || !window_) {
            return;
        }

        glfwWaitEvents();

        if (glfwWindowShouldClose(window_)) {
            should_close_.store(true);
            rhi_internal_event ev;
            ev.type = rhi_internal_event_type::window_close;
            dispatch_event(ev);
        }
    }

    bool should_close() const override {
        return should_close_.load();
    }

    void request_close() {
        should_close_.store(true);
        if (window_) {
            glfwSetWindowShouldClose(window_, GLFW_TRUE);
        }
    }

    void set_event_callback(rhi_event_callback callback) {
        std::lock_guard<std::mutex> lock(event_mutex_);
        event_callback_ = std::move(callback);
    }

    void set_vsync(bool enabled) {
        if (initialized_ && window_) {
            glfwSwapInterval(enabled ? 1 : 0);
        }
    }

    void swap_buffers() override {
        if (initialized_ && window_) {
            glfwSwapBuffers(window_);
        }
    }

    void make_current() {
        if (initialized_ && window_) {
            glfwMakeContextCurrent(window_);
        }
    }

    void done_current() {
        glfwMakeContextCurrent(nullptr);
    }

    GLFWwindow* get_native_window() const {
        return window_;
    }

    bool is_initialized() const {
        return initialized_;
    }

    bool is_headless() const {
        return desc_.mode == context_creation_mode::headless;
    }

    void get_framebuffer_size(int& width, int& height) const {
        if (window_) {
            glfwGetFramebufferSize(window_, &width, &height);
        } else {
            width = 0; height = 0;
        }
    }

    void get_window_size(int& width, int& height) const {
        if (window_) {
            glfwGetWindowSize(window_, &width, &height);
        } else {
            width = 0; height = 0;
        }
    }

    bool is_key_pressed(int key) const {
        return window_ ? glfwGetKey(window_, key) == GLFW_PRESS : false;
    }

    void get_cursor_position(double& x, double& y) const {
        if (window_) {
            glfwGetCursorPos(window_, &x, &y);
        } else {
            x = 0.0; y = 0.0;
        }
    }

    void set_window_title(const std::string& title) {
        if (window_) {
            glfwSetWindowTitle(window_, title.c_str());
            desc_.title = title;
        }
    }

    void set_window_size(int width, int height) {
        if (window_) {
            glfwSetWindowSize(window_, width, height);
        }
    }

private:
    void install_glfw_callbacks() {
        glfwSetWindowUserPointer(window_, this);

        glfwSetFramebufferSizeCallback(window_, [](GLFWwindow* w, int width, int height) {
            auto* self = static_cast<glfw_context_manager*>(glfwGetWindowUserPointer(w));
            if (self) {
                rhi_internal_event ev;
                ev.type = rhi_internal_event_type::framebuffer_resize;
                ev.width = width;
                ev.height = height;
                self->dispatch_event(ev);
            }
        });

        glfwSetWindowSizeCallback(window_, [](GLFWwindow* w, int width, int height) {
            auto* self = static_cast<glfw_context_manager*>(glfwGetWindowUserPointer(w));
            if (self) {
                rhi_internal_event ev;
                ev.type = rhi_internal_event_type::window_resize;
                ev.width = width;
                ev.height = height;
                self->dispatch_event(ev);
            }
        });

        glfwSetWindowCloseCallback(window_, [](GLFWwindow* w) {
            auto* self = static_cast<glfw_context_manager*>(glfwGetWindowUserPointer(w));
            if (self) {
                self->should_close_.store(true);
                rhi_internal_event ev;
                ev.type = rhi_internal_event_type::window_close;
                self->dispatch_event(ev);
            }
        });

        glfwSetKeyCallback(window_, [](GLFWwindow* w, int key, int scancode, int action, int mods) {
            auto* self = static_cast<glfw_context_manager*>(glfwGetWindowUserPointer(w));
            if (self) {
                rhi_internal_event ev;
                ev.type = (action == GLFW_PRESS || action == GLFW_REPEAT)
                    ? rhi_internal_event_type::key_down
                    : rhi_internal_event_type::key_up;
                ev.key_code = key;
                ev.scancode = scancode;
                ev.action = action;
                ev.mods = mods;
                self->dispatch_event(ev);
            }
        });

        glfwSetCursorPosCallback(window_, [](GLFWwindow* w, double x, double y) {
            auto* self = static_cast<glfw_context_manager*>(glfwGetWindowUserPointer(w));
            if (self) {
                rhi_internal_event ev;
                ev.type = rhi_internal_event_type::mouse_move;
                ev.mouse_x = x;
                ev.mouse_y = y;
                self->dispatch_event(ev);
            }
        });

        glfwSetMouseButtonCallback(window_, [](GLFWwindow* w, int button, int action, int mods) {
            auto* self = static_cast<glfw_context_manager*>(glfwGetWindowUserPointer(w));
            if (self) {
                rhi_internal_event ev;
                ev.type = (action == GLFW_PRESS)
                    ? rhi_internal_event_type::mouse_button_down
                    : rhi_internal_event_type::mouse_button_up;
                ev.mouse_button = button;
                ev.action = action;
                ev.mods = mods;
                self->dispatch_event(ev);
            }
        });

        glfwSetScrollCallback(window_, [](GLFWwindow* w, double xoffset, double yoffset) {
            auto* self = static_cast<glfw_context_manager*>(glfwGetWindowUserPointer(w));
            if (self) {
                rhi_internal_event ev;
                ev.type = rhi_internal_event_type::mouse_wheel;
                ev.wheel_x = xoffset;
                ev.wheel_y = yoffset;
                self->dispatch_event(ev);
            }
        });
    }

    void dispatch_event(const rhi_internal_event& ev) {
        rhi_event_callback cb;
        {
            std::lock_guard<std::mutex> lock(event_mutex_);
            cb = event_callback_;
        }
        if (cb) {
            cb(ev);
        }
    }

    static void glfw_error_callback(int error, const char* description) {
        print(MES::_err, "<GLFW_ContextManager> GLFW错误 [" + std::to_string(error) + "]: " + std::string(description));
    }

    GLFWwindow* window_ = nullptr;
    context_create_desc desc_;
    std::atomic<bool> initialized_{false};
    std::atomic<bool> should_close_{false};
    rhi_event_callback event_callback_;
    mutable std::mutex event_mutex_;
};

} // namespace rhi