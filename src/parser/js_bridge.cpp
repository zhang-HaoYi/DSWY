/// @file js_bridge.cpp
/// @brief JS 桥接接口实现
///
/// 通过 MYLIB_PARSER_JS_ENABLED 宏控制条件编译：
/// - 启用时：使用 QuickJS-ng 引擎实现
/// - 未启用时：提供 null 实现（所有操作返回 false）

#include "parser/html/js_bridge.h"
#include "message/print.hpp"

#ifdef MYLIB_PARSER_JS_ENABLED
    #include <parser/html/quickjs_ng_context.h>

namespace parser::html {

std::unique_ptr<js_context> create_js_context() {
    print(MES::_log, "[parser::js] 创建 QuickJS-ng 上下文");
    return std::make_unique<quickjs_ng_context>();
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

#endif // MYLIB_PARSER_JS_ENABLED
