#pragma once

#include "../config.hpp"

#include <vector>
#include <string>
#include <cstddef>

namespace debug {

/// 调用栈帧
struct stack_frame {
    void*       address       = nullptr;
    std::string function_name;
    std::string file_name;
    unsigned    line          = 0;
};

/// 调用栈快照：捕获 + 惰性符号解析
class DSWY_API stack_trace {
public:
    /// 捕获当前调用栈
    /// @param skip_frames  跳过栈顶 N 帧（0=当前函数）
    /// @param max_frames   最大捕获帧数
    explicit stack_trace(int skip_frames = 0, int max_frames = 62);

    /// 获取捕获的原始帧（未填充 symbol）
    const std::vector<stack_frame>& frames() const noexcept { return frames_; }

    /// 惰性解析所有符号并格式化为字符串
    std::string to_string() const;

    /// 惰性解析所有符号并输出到 stderr
    void print() const;

private:
    std::vector<stack_frame> frames_;
};

/// 便利函数：快速打印调用栈到 stderr
DSWY_API void print_stack_trace(int skip_frames = 0);

// ── crash-safe 输出工具（用于断言 / 信号处理器等危险上下文） ──
namespace detail {
    /// 直接写 stderr，不进行任何堆分配 / 加锁操作
    DSWY_API void crash_safe_print(const char* msg);
    DSWY_API void crash_safe_vprintf(const char* fmt, ...);
} // namespace detail

} // namespace debug
