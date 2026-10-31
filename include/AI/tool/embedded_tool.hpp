#pragma once
// 内嵌工具定义（C++ 内嵌注册通道）
// 脚本工具（res/tools/ 下的 main.py|bat|ps1|exe）依赖子进程与运行环境；
// 内嵌工具则是宿主进程内直接注册的 C++ 回调，无子进程、无 venv 依赖、无外部文件。
//
// 契约（与脚本工具完全一致）：
//   - 入参：模型 args 字段序列化后的 JSON 字符串（非 object 时为 "{}"）；
//   - 返回：结果 JSON 字符串，形状必须与脚本工具 stdout 一致——
//       成功 {"status":"success","data":{...}}
//       失败 {"status":"error","error":"..."}
//
// 注意：内嵌工具回调里抛出的异常由 ToolExecutor 统一兜住并转成 error::fail，
//       绝不穿透到调用方；但回调返回的 JSON 字符串由 ToolExecutor 做有效性校验，
//       非法 JSON 同样会被转成 error::fail。因此回调应“要么返回合法 JSON，要么返回空串”。

#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "../../parser/json/json_value.h"

namespace AI::tool {

    // 内嵌工具回调：入参为参数 JSON 字符串，返回结果 JSON 字符串
    // 返回形状必须与脚本工具 stdout 一致：
    //   成功 {"status":"success","data":{...}}  失败 {"status":"error","error":"..."}
    using embedded_tool_handler = std::function<std::string(std::string_view args_json)>;

    // 内嵌工具描述
    struct EmbeddedTool {
        std::string name;                                       // 工具名称（与脚本工具共用同一命名空间，同名时内嵌优先）
        std::string description;                                // 功能描述（供上层拼装给模型的工具清单）
        std::shared_ptr<parser::json::json_value> parameters;    // 参数描述，形状对齐脚本工具 call_word.parameters
        embedded_tool_handler handler;                          // 执行回调（返回结果 JSON 字符串）
        bool parallel_safe = true;                              // 是否允许在工具块内并行执行
    };

}
