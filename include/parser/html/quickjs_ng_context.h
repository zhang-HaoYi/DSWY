#pragma once

/// @file quickjs_ng_context.h
/// @brief QuickJS-ng JS 引擎桥接实现
///
/// 当 MYLIB_PARSER_ENABLED 宏启用时，提供 QuickJS-ng 的具体实现。

#ifdef MYLIB_PARSER_JS_ENABLED

#include "js_bridge.h"
#include <quickjs.h>
#include <string>
#include <functional>
#include <memory>

namespace parser::html {

/// QuickJS-ng JS 上下文实现
class quickjs_ng_context : public js_context {
public:
    quickjs_ng_context();
    ~quickjs_ng_context() override;

    /// 执行 JS 脚本
    bool evaluate_script(const std::string& code) override;

    /// 绑定 C++ 函数到 JS 全局作用域
    bool bind_function(const std::string& name, std::function<void()> callback) override;

    /// 绑定带返回值的 C++ 函数到 JS 全局作用域
    bool bind_function_str(const std::string& name, std::function<std::string()> callback) override;

    /// 获取 JS 全局变量的字符串值
    std::optional<std::string> get_global_string(const std::string& name) override;

    /// 执行待处理的 JS 任务（Promise 微任务等）
    void execute_pending_jobs();

private:
    JSRuntime* runtime_ = nullptr;
    JSContext* context_ = nullptr;
};

} // namespace parser::html

#endif // MYLIB_PARSER_JS_ENABLED