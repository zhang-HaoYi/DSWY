#pragma once

// ==============================================================================
// 头文件声明区（DSWY_* 规范名）
// ==============================================================================


// gl_post.h - GL 唯一执行线程（提交执行器）的单函数投递小工具
//
// 供 postprocess 六头、gl_resources / gl_shader / gl_pipeline / gl_descriptor_set /
// gl_device / gl_multi_gpu 等「非 command_buffer / device 成员」的裸调用点使用：
// 这些类没有 device 指针可取三件套，故直接经由 gl_submit_executor 单例投递。
//
// 语义与 gl_command_buffer / gl_device 的三件套实现逐位一致：
//   - 关闭态（RHI_GL_SUBMIT_EXECUTOR=0）或未登记执行线程：原地执行（旧路径）
//   - 执行线程上调用：原地执行（零额外跳转）
//   - 其它线程：投递到执行线程并阻塞等待；闭包内做 GL 调用与错误取走，
//     结果回填调用线程
//
// 注意：本工具只投递「不含 thread_local 绑定态 bs() 读写」的段；含 bs() 的段
// （如 compute_shader.h::ensure_descriptor_set）必须保持在调用线程，不得整段投递。

#include "gl_submit_executor.h"

#include <functional>
#include <utility>

// ==============================================================================
// 变量别名向后兼容区（旧名由 include/debug/debug_config.hpp 与 include/config.hpp
// 的别名区集中映射；本头无本地别名时此区为空）
// ==============================================================================

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================
namespace rhi {
namespace opengl {

    // 把 fn 投递到唯一执行线程执行；返回 false 只在「开启态且有执行线程但投递失败」
    // （上下文撤销）时发生，此时 fn 未执行。其余情形 fn 均执行且返回 true。
    // 执行线程原地执行 / 关闭态原地执行：语义与旧路径逐位一致。
    inline bool gl_post(const std::function<void()>& fn) {
        if (!fn) return true;
        auto& ex = gl_submit_executor::instance();
        if (!ex.enabled() || ex.is_owner_thread()) {
            fn();
            return true;
        }
        return ex.post(std::function<void()>(fn)) || !ex.has_owner();
    }

    // 带返回值的投递：result 在调用线程的栈上，闭包内回填，投递方阻塞等待。
    // 关闭态/执行线程原地执行时直接返回 fn() 的结果。
    template <typename T>
    inline bool gl_post_value(T& result, const std::function<void()>& fn) {
        return gl_post([&] { result = fn(); });
    }

} // namespace opengl
} // namespace rhi
