/**
 * @file js_bridge.cpp
 * @brief JS Bridge 实现
 *
 * 根据 MYLIB_HAS_JS_ENGINE 宏选择 QuickJS 实现或 null 实现。
 */

#include "parser/html/js_bridge.h"

#ifdef MYLIB_HAS_JS_ENGINE
    // QuickJS 实现
    // #include <quickjs.h>
    // TODO: 当 QuickJS 集成后取消注释并实现 quickjs_context

    namespace parser::html {

    // class quickjs_context : public js_context {
    //     JSRuntime* rt_ = nullptr;
    //     JSContext* ctx_ = nullptr;
    // public:
    //     quickjs_context() { /* 初始化 QuickJS */ }
    //     ~quickjs_context() override { /* 释放 QuickJS */ }
    //     bool evaluate_script(const std::string& code) override { return false; }
    //     bool bind_function(const std::string& name, std::function<void()> callback) override { return false; }
    //     bool bind_function_str(const std::string& name, std::function<std::string()> callback) override { return false; }
    //     std::optional<std::string> get_global_string(const std::string& name) override { return std::nullopt; }
    // };

    // std::unique_ptr<js_context> create_js_context() {
    //     return std::make_unique<quickjs_context>();
    // }

    }

#else

namespace parser::html {

/**
 * @brief null JS 上下文
 *
 * 未启用 JS 引擎时的空实现，所有操作返回 false/nullopt。
 */
class null_js_context : public js_context {
public:
    bool evaluate_script(const std::string&) override { return false; }
    bool bind_function(const std::string&, std::function<void()>) override { return false; }
    bool bind_function_str(const std::string&, std::function<std::string()>) override { return false; }
    std::optional<std::string> get_global_string(const std::string&) override { return std::nullopt; }
};

std::unique_ptr<js_context> create_js_context() {
    return std::make_unique<null_js_context>();
}

}

#endif
