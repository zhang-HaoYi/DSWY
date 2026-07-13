/// @file js_bridge.cpp
/// @brief JS 桥接接口实现
///
/// 通过 MYLIB_HAS_JS_ENGINE 宏控制条件编译：
/// - 启用时：使用 QuickJS 引擎实现
/// - 未启用时：提供 null 实现（所有操作返回 false）

#include "parser/html/js_bridge.h"
#include "message/print.hpp"

#ifdef MYLIB_HAS_JS_ENGINE
    #include <quickjs.h>

namespace parser::html {

/// QuickJS 引擎上下文实现
class quickjs_context : public js_context {
public:
    quickjs_context() {
        rt_ = JS_NewRuntime();
        ctx_ = JS_NewContext(rt_);
        print(MES::_log, "[parser::js] QuickJS 上下文已创建");
    }

    ~quickjs_context() override {
        if (ctx_) JS_FreeContext(ctx_);
        if (rt_) JS_FreeRuntime(rt_);
    }

    quickjs_context(const quickjs_context&) = delete;
    quickjs_context& operator=(const quickjs_context&) = delete;

    bool evaluate_script(const std::string& code) override {
        print(MES::_log, "[parser::js] 执行脚本, 长度={}", code.size());
        JSValue result = JS_Eval(ctx_, code.c_str(), code.size(),
                                 "<input>", JS_EVAL_TYPE_GLOBAL);
        bool ok = !JS_IsException(result);
        if (!ok) {
            print(MES::_war, "[parser::js] 脚本执行失败");
        }
        JS_FreeValue(ctx_, result);
        return ok;
    }

    bool bind_function(const std::string& name, std::function<void()> callback) override {
        (void)name;
        (void)callback;
        return false;
    }

    bool bind_function_str(const std::string& name, std::function<std::string()> callback) override {
        (void)name;
        (void)callback;
        return false;
    }

    std::optional<std::string> get_global_string(const std::string& name) override {
        JSValue global = JS_GetGlobalObject(ctx_);
        JSValue val = JS_GetPropertyStr(ctx_, global, name.c_str());
        std::optional<std::string> result;
        if (JS_IsString(val)) {
            const char* str = JS_ToCString(ctx_, val);
            if (str) {
                result = std::string(str);
                JS_FreeCString(ctx_, str);
            }
        }
        JS_FreeValue(ctx_, val);
        JS_FreeValue(ctx_, global);
        return result;
    }

private:
    JSRuntime* rt_ = nullptr;
    JSContext* ctx_ = nullptr;
};

std::unique_ptr<js_context> create_js_context() {
    print(MES::_log, "[parser::js] 创建 QuickJS 上下文");
    return std::make_unique<quickjs_context>();
}

} // namespace parser::html

#else

namespace parser::html {

/// 空实现：未启用 JS 引擎时使用
class null_js_context : public js_context {
public:
    bool evaluate_script(const std::string&) override { return false; }
    bool bind_function(const std::string&, std::function<void()>) override { return false; }
    bool bind_function_str(const std::string&, std::function<std::string()>) override { return false; }
    std::optional<std::string> get_global_string(const std::string&) override { return std::nullopt; }
};

std::unique_ptr<js_context> create_js_context() {
    print(MES::_log, "[parser::js] JS 引擎未启用, 返回 null 上下文");
    return std::make_unique<null_js_context>();
}

} // namespace parser::html

#endif // MYLIB_HAS_JS_ENGINE
