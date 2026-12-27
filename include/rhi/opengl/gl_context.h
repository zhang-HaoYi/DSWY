#pragma once

// ==============================================================================
// 头文件声明区（DSWY_* 规范名）
// ==============================================================================


#include "../context.h"
#include "../types.h"
#include "../window/rhi_utils.h"
#include "glew_init.h"
#include "gl_utils.h"
#include "gl_descriptor_set.h"  // reset_gl_bind_state（绑定镜像随上下文重建失效）
#include "gl_submit_executor.h"  // GL 唯一执行线程（上下文初始化登记执行权）
#include "gl_vram_monitor.h"     // capture_gl_context_identity（显存适配器绑定的身份快照）
#include "../../message/print.hpp"

// GLFW支持条件编译
#ifdef USE_GLFW
#include <GLFW/glfw3.h>
#else
// 无GLFW时的前向声明
struct GLFWwindow;
#endif

#include <memory>
#include <string>

// ==============================================================================
// 变量别名向后兼容区（旧名由 include/debug/debug_config.hpp 与 include/config.hpp
// 的别名区集中映射；本头无本地别名时此区为空）
// ==============================================================================

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================
namespace rhi {
namespace opengl {

    // 前向声明
    class gl_device;

#ifdef USE_GLFW
    // GLFW错误回调：记录最后一次错误码与描述，供窗口创建失败时给出可定位的诊断
    // （典型：65542 GLFW_API_UNAVAILABLE = "WGL: The driver does not appear to support OpenGL"，
    //  常见于远程/虚拟屏会话——活动桌面落在虚拟显示适配器上，无 OpenGL ICD 可绑定）
    inline int& glfw_last_error_code() { static int code = 0; return code; }
    inline std::string& glfw_last_error_desc() { static std::string desc; return desc; }
    inline void glfw_error_callback(int code, const char* desc) {
        glfw_last_error_code() = code;
        glfw_last_error_desc() = desc ? desc : "";
    }
#endif

    // OpenGL上下文实现
    class gl_context : public context {
    public:
        gl_context() : m_initialized(false), m_window(nullptr), m_owns_window(true) {}

        ~gl_context() override {
            if (m_initialized) {
                shutdown();
            }
        }

        bool initialize() override {
            if (m_initialized) {
                print(MES::_war, "<OpenGL_Context> 上下文已经初始化");
                return true;
            }

#ifdef USE_GLFW
            print(MES::_inf, "<OpenGL_Context> 开始初始化OpenGL上下文（无窗口模式）...");

            // 初始化GLFW（回调先注册，确保 init/create 阶段错误均被捕获）
            glfwSetErrorCallback(glfw_error_callback);
            if (!glfwInit()) {
                print(MES::_err, "<OpenGL_Context> GLFW初始化失败");
                return false;
            }

            // 配置OpenGL版本 (4.6 Core Profile)
            glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 4);
            glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 6);
            glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
            glfwWindowHint(GLFW_OPENGL_FORWARD_COMPAT, GL_TRUE);
            glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE); // 隐藏窗口

            // 创建隐藏窗口用于OpenGL上下文
            glfw_last_error_code() = 0;
            glfw_last_error_desc().clear();
            m_window = glfwCreateWindow(1, 1, "OpenGL Context", nullptr, nullptr);
            if (!m_window) {
                print(MES::_err, "<OpenGL_Context> 创建GLFW窗口失败");
                print(MES::_err, "<OpenGL_Context> GLFW错误: code=" + std::to_string(glfw_last_error_code()) +
                      " desc=" + (glfw_last_error_desc().empty() ? "<无>" : glfw_last_error_desc()));
                // 65542(GLFW_API_UNAVAILABLE)/65550(GLFW_PLATFORM_UNAVAILABLE)：WGL 无可用 OpenGL 驱动，
                // 典型诱因是活动桌面落在远程/虚拟显示适配器上（如远程控制的虚拟屏）
                const int ec = glfw_last_error_code();
                if (ec == GLFW_API_UNAVAILABLE || ec == GLFW_PLATFORM_UNAVAILABLE) {
                    print(MES::_err, "<OpenGL_Context> 如为虚拟屏，请切换至物理显示器使用");
                }
                glfwTerminate();
                return false;
            }

            // 设置当前上下文
            glfwMakeContextCurrent(m_window);
            m_owns_window = true;

            return finish_initialization();
#else
            print(MES::_err, "<OpenGL_Context> GLFW未启用，无法初始化无窗口模式");
            return false;
#endif
        }

        // 使用已有窗口初始化上下文
        bool initialize_with_attachment(const window_attachment& attachment) override {
            if (m_initialized) {
                print(MES::_war, "<OpenGL_Context> 上下文已经初始化");
                return true;
            }

            if (!attachment.is_valid()) {
                print(MES::_err, "<OpenGL_Context> 无效的窗口附件");
                return false;
            }

            print(MES::_inf, "<OpenGL_Context> 开始初始化OpenGL上下文（绑定外部窗口）...");

#ifdef USE_GLFW
            // 确保GLFW已初始化（不额外输出日志，避免重复）
            if (!glfwInit()) {
                print(MES::_err, "<OpenGL_Context> GLFW初始化失败");
                return false;
            }
#endif

            // 使用外部窗口的上下文
            m_attachment = attachment;
            m_window = static_cast<GLFWwindow*>(attachment.window->get_native_window_handle());
            m_owns_window = false;

            // 切换到外部窗口的上下文
            if (!m_attachment.make_current()) {
                print(MES::_err, "<OpenGL_Context> 切换到外部窗口上下文失败");
                return false;
            }

            return finish_initialization();
        }

        // GL 上下文线程亲和：跨线程（如推理 worker）使用前调用，切绑到当前线程。
        // 经提交执行器串行化：接管执行权前先等正在执行的任务结束，防止任务执行到
        // 一半上下文被换绑。
        bool make_current_on_thread() override {
#ifdef USE_GLFW
            if (!m_initialized || !m_window) {
                return false;
            }
            glfwMakeContextCurrent(m_window);
            gl_submit_executor::instance().assume_ownership();
            return true;
#else
            return false;
#endif
        }

        void shutdown() override {
            if (!m_initialized) {
                return;
            }

            // 撤销执行权：在队任务按失败回传，投递方不会永久悬挂
            gl_submit_executor::instance().unregister_owner();

            print(MES::_inf, "<OpenGL_Context> 关闭OpenGL上下文...");

#ifdef USE_GLFW
            // 如果拥有窗口，销毁它
            if (m_owns_window && m_window) {
                glfwDestroyWindow(m_window);
                m_window = nullptr;
                glfwTerminate();
            }
#endif

            m_attachment = window_attachment();
            m_initialized = false;
            print(MES::_inf, "<OpenGL_Context> OpenGL上下文已关闭");
        }

        // 使本上下文成为当前上下文
        bool make_current() override {
            if (m_attachment.is_valid()) {
                if (!m_attachment.make_current()) return false;
                // 外部窗口（SDL2）附件路径：每次重新绑定上下文时同步接管 GL 提交
                // 执行线程，与 done_current() 的 release_ownership() 配对；否则
                // 第二帧起 gl_post 投递被拒，导致缓冲区映射失败。
                gl_submit_executor::instance().assume_ownership();
                return true;
            }
#ifdef USE_GLFW
            if (m_window) {
                glfwMakeContextCurrent(m_window);
                return true;
            }
#endif
            return false;
        }

        // 解除本上下文（同时交还执行权：排队任务保持排队，等待下一位执行线程）
        bool done_current() override {
            gl_submit_executor::instance().release_ownership();
            if (m_attachment.is_valid()) {
                return m_attachment.done_current();
            }
#ifdef USE_GLFW
            glfwMakeContextCurrent(nullptr);
#endif
            return true;
        }

        // 获取窗口附件
        const window_attachment& get_attachment() const {
            return m_attachment;
        }

        std::unique_ptr<device> get_device() override;

        backend_type get_backend_type() const override {
            return backend_type::opengl;
        }

        bool is_valid() const override {
            return m_initialized && (m_window != nullptr || m_attachment.is_valid());
        }

        // 获取GLFW窗口句柄
        GLFWwindow* get_glfw_window() const {
            return m_attachment.is_valid()
                ? static_cast<GLFWwindow*>(m_attachment.window->get_native_window_handle())
                : m_window;
        }

        // 设置垂直同步
        void set_vsync(bool enabled) {
            if (m_attachment.is_valid()) {
                m_attachment.window->set_vsync(enabled);
            }
#ifdef USE_GLFW
            else if (m_window) {
                glfwSwapInterval(enabled ? 1 : 0);
            }
#endif
        }

        // 检查扩展支持
        bool is_extension_supported(const std::string& extension) const {
            if (!m_initialized) return false;
            return glew_manager::get_instance().is_extension_supported(extension.c_str());
        }

        // 获取OpenGL版本
        void get_opengl_version(int& major, int& minor) const {
            glGetIntegerv(GL_MAJOR_VERSION, &major);
            glGetIntegerv(GL_MINOR_VERSION, &minor);
        }

    private:
        // 初始化GLEW和默认状态的公共部分
        bool finish_initialization() {
            // 使用GLEW管理器初始化GLEW
            auto& glew_mgr = glew_manager::get_instance();
            if (!glew_mgr.initialize()) {
                print(MES::_err, "<OpenGL_Context> GLEW初始化失败: " + glew_mgr.get_last_error());
#ifdef USE_GLFW
                if (m_owns_window && m_window) {
                    glfwDestroyWindow(m_window);
                    glfwTerminate();
                }
#endif
                m_window = nullptr;
                return false;
            }

            // 输出OpenGL信息
            print(MES::_inf, "<OpenGL_Context> OpenGL信息:");
            print(MES::_inf, "  - 厂商: " + std::string(glew_manager::get_opengl_vendor() ? glew_manager::get_opengl_vendor() : "未知"));
            print(MES::_inf, "  - 渲染器: " + std::string(glew_manager::get_opengl_renderer() ? glew_manager::get_opengl_renderer() : "未知"));
            print(MES::_inf, "  - 版本: " + std::string(glew_manager::get_opengl_version() ? glew_manager::get_opengl_version() : "未知"));
            print(MES::_inf, "  - GLSL版本: " + std::string(glew_manager::get_glsl_version() ? glew_manager::get_glsl_version() : "未知"));

            // 显存信息（NVX 扩展三枚举原始值，KB）：决定性诊断输出——
            //   DEDICATED_VIDMEM        = 本 GPU 专用显存物理容量（monitor 分母应取此口径）
            //   TOTAL_AVAILABLE         = ded+shared 当前可用（不是容量！误用即错口径）
            //   CURRENT_AVAILABLE_VIDEM = dedicated 当前可用（已用 = DEDICATED - 此值）
            // 若 DEDICATED 与渲染器对应的独显容量吻合而显存告警分母却远小于此，
            // 即可判定 monitor 的 DXGI 回退选错了适配器（未与本上下文按 LUID 对齐）。
            if (glewIsSupported("GL_NVX_gpu_memory_info")) {
                GLint nvx_dedicated_kb = 0, nvx_total_avail_kb = 0, nvx_avail_kb = 0;
                glGetIntegerv(GL_GPU_MEMORY_INFO_DEDICATED_VIDMEM_NVX, &nvx_dedicated_kb);
                glGetIntegerv(GL_GPU_MEMORY_INFO_TOTAL_AVAILABLE_MEMORY_NVX, &nvx_total_avail_kb);
                glGetIntegerv(GL_GPU_MEMORY_INFO_CURRENT_AVAILABLE_VIDMEM_NVX, &nvx_avail_kb);
                print(MES::_inf, "<OpenGL_Context> 显存(NVX): 专用容量=" +
                      std::to_string(nvx_dedicated_kb / 1024) + "MB, ded+shared可用=" +
                      std::to_string(nvx_total_avail_kb / 1024) + "MB, 专用可用=" +
                      std::to_string(nvx_avail_kb / 1024) + "MB");
            } else {
                print(MES::_war, "<OpenGL_Context> 显存: GL_NVX_gpu_memory_info 不可用" +
                      std::string("（非 NVIDIA 驱动或扩展被禁），NVX 口径诊断跳过"));
            }

            // 采集上下文身份快照（渲染器 + 所在 GPU 的 LUID）：此刻上下文必然当前，
            // 是全进程唯一可靠的采集点。gl_vram_monitor 在任意线程（含无当前
            // 上下文的推理线程）初始化时，凭此快照把 DXGI 适配器绑定到本上下文
            // 真实所在 GPU（LUID 精确匹配），修掉「按显存最大猜 → 绑到核显」的
            // 假告警根因（2026-11-01）。
            capture_gl_context_identity();

            // 启用一些默认状态
            glEnable(GL_DEPTH_TEST);
            glEnable(GL_CULL_FACE);
            glCullFace(GL_BACK);
            glFrontFace(GL_CCW);

            // 清空绑定状态镜像：新上下文的 GL 对象句柄可能与旧上下文复用，
            // 残留镜像会导致"该绑而未绑"的误跳（测试隔离 / 设备重建场景）
            reset_gl_bind_state();

            m_initialized = true;
            // 登记本线程为 GL 唯一执行线程：此后跨线程的命令发射经
            // gl_submit_executor 投递到本线程执行，不再各自抢占上下文
            gl_submit_executor::instance().register_owner();
            print(MES::_inf, "<OpenGL_Context> OpenGL上下文初始化成功");
            return true;
        }

        bool m_initialized;
        GLFWwindow* m_window;
        bool m_owns_window;
        window_attachment m_attachment;
    };

} // namespace opengl
} // namespace rhi
