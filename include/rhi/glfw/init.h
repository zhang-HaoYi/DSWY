#pragma once

// GLFW 库初始化
// 负责整个 GLFW 库的生命周期管理（glfwInit 和 glfwTerminate）

// 首先包含GLEW以获取OpenGL定义
#include "../opengl/glew_init.h"

// 阻止GLFW自动包含OpenGL头文件，由GLEW管理OpenGL
#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>
#include "../../message/print.hpp"

namespace glfw {

    // GLFW 库初始化类
    // 采用 RAII 设计，构造时初始化，析构时清理
    // 内部使用静态引用计数，避免重复初始化和重复日志
    class glfw_init {
    public:
        inline glfw_init() {
            if (s_ref_count == 0) {
                if (!glfwInit()) {
                    print(MES::_err, "<GLFW> GLFW初始化失败");
                    throw std::runtime_error("Failed to initialize GLFW");
                }
                print(MES::_inf, "<GLFW> GLFW初始化成功");
            }
            s_ref_count++;
        }

        inline ~glfw_init() {
            s_ref_count--;
            if (s_ref_count == 0) {
                glfwTerminate();
                print(MES::_inf, "<GLFW> GLFW关闭成功");
            }
        }

        // 检查是否初始化成功
        bool is_initialized() const {
            return s_ref_count > 0;
        }

        // 获取 GLFW 版本信息
        static void get_version(int* major, int* minor, int* rev) {
            glfwGetVersion(major, minor, rev);
        }

        // 检查是否支持 Vulkan
        static bool is_vulkan_supported() {
            return glfwVulkanSupported();
        }

    private:
        inline static int s_ref_count = 0;
    };

} // namespace glfw