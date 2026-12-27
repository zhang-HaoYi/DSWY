#pragma once

/**
 * @file js_bridge.h
 * @brief JS 接口抽象层
 *
 * 纯虚接口，不依赖任何 JS 引擎头文件。
 * 通过 CMake 选项 DSWY_PARSER_ENABLE_JS 控制是否链接 JS 引擎。
 * 关闭时提供 null 实现（所有操作返回 false）。
 */

// ==============================================================================
// 头文件声明区（DSWY_* 规范宏与 DSWY_API 导出宏）
// ==============================================================================

#include "../../config.hpp"
#include <string>
#include <functional>
#include <memory>
#include <optional>

// ==============================================================================
// 变量别名向后兼容区（MYLIB_* 旧名映射到 DSWY_* 规范名，正文不使用）
// ==============================================================================

#ifndef MYLIB_API
#  define MYLIB_API DSWY_API
#endif

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================

namespace parser::html {

/**
 * @brief JS 执行上下文接口
 *
 * 提供基本的 JS 脚本执行和函数绑定能力。
 * 具体实现通过 CMake 条件编译选择 QuickJS 或 null 后端。
 */
class DSWY_API js_context {
public:
    virtual ~js_context() = default;

    /**
     * @brief 执行 JS 脚本
     * @param code JS 源码
     * @return 执行是否成功
     */
    virtual bool evaluate_script(const std::string& code) = 0;

    /**
     * @brief 绑定 C++ 函数到 JS 全局作用域
     * @param name JS 函数名
     * @param callback C++ 回调
     * @return 绑定是否成功
     */
    virtual bool bind_function(const std::string& name, std::function<void()> callback) = 0;

    /**
     * @brief 绑定带返回值的 C++ 函数到 JS 全局作用域
     * @param name JS 函数名
     * @param callback 返回字符串的 C++ 回调
     * @return 绑定是否成功
     */
    virtual bool bind_function_str(const std::string& name, std::function<std::string()> callback) = 0;

    /**
     * @brief 获取 JS 全局变量的字符串值
     * @param name 变量名
     * @return 变量值，不存在返回 std::nullopt
     */
    virtual std::optional<std::string> get_global_string(const std::string& name) = 0;

    /**
     * @brief 执行待处理的 JS 任务（Promise 微任务等）
     *
     * 无任务时开销可忽略，应每帧调用一次。
     */
    virtual void execute_pending_jobs() {}
};

/**
 * @brief 创建 JS 上下文
 *
 * 如果 CMake 启用了 DSWY_PARSER_ENABLE_JS，返回 QuickJS 实现；
 * 否则返回 null 实现。
 */
DSWY_API std::unique_ptr<js_context> create_js_context();

} // namespace parser::html
