#pragma once
// mylib::error的tool子类
/// 定义 parser::error 领域错误枚举，提供 parser_result<T> 返回值包装。

#include <string>
#include <optional>
#include <utility>
#include "../../mylib/result.hpp"

namespace AI::tool{
    enum class error {
        success, // 成功
        not_found, // 未找到工具
        fail, // 失败
        unknown, // 未知错误
        resident, // 后台运行
        timeout, // 超时错误
    };
    /// error 枚举的文字描述
    inline std::string error_message(error e) {
        switch(e){
            case error::success:
            return"成功";
            case error::not_found:
            return"未找到工具";
            case error::fail:
            return"失败";
            case error::unknown:
            return"未知错误";
            case error::resident:
            return"后台运行";
            case error::timeout:
            return"超时错误";
            default:
            return"未知错误";
        }
    };
    /// 将 tool_error::error 映射到项目级 mylib::error_code
    inline mylib::error_code to_mylib_error(error e) noexcept {
        switch (e) {
            case error::success:   return mylib::error_code::success;
            case error::not_found: return mylib::error_code::not_found;
            case error::fail:      return mylib::error_code::internal_error;
            case error::unknown:   return mylib::error_code::unknown;
            case error::resident:  return mylib::error_code::unavailable;
            case error::timeout:   return mylib::error_code::timeout;
            default:               return mylib::error_code::internal_error;
        }
    }

    /// 模块统一结果类型
    template<typename T>
    using ToolResult = mylib::result<T, error>;
}
