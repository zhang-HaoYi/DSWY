#pragma once

#include <string>
#include <memory>

namespace rhi {

    // 上下文创建模式
    enum class context_creation_mode {
        headless,
        visible
    };

    // 上下文创建描述
    struct context_create_desc {
        std::string title = "RHI";
        int width = 800;
        int height = 600;
        context_creation_mode mode = context_creation_mode::headless;
        int opengl_major = 4;
        int opengl_minor = 6;
        bool vsync = true;
        bool resizable = true;
    };

    /**
     * @brief 上下文管理器抽象接口
     * 
     * 负责 RHI 上下文的创建、管理和销毁。
     * 具体实现（GLFW、SDL2 等）由各后端提供。
     */
    class context_manager {
    public:
        context_manager() = default;
        virtual ~context_manager() = default;

        context_manager(const context_manager&) = delete;
        context_manager& operator=(const context_manager&) = delete;
        context_manager(context_manager&&) = delete;
        context_manager& operator=(context_manager&&) = delete;

        // 初始化上下文
        virtual bool initialize(const context_create_desc& desc) = 0;

        // 关闭上下文
        virtual void shutdown() = 0;

        // 轮询事件
        virtual void poll_events() = 0;

        // 是否应关闭
        virtual bool should_close() const = 0;

        // 交换缓冲区
        virtual void swap_buffers() = 0;
    };

}