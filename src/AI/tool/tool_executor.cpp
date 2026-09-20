#include "AI/tool/tool_executor.hpp"
#include "AI/tool/venv.hpp"
#include "parser/json/json_value.h"

namespace AI::tool {
    ToolExecutor::ToolExecutor() {
        init_tool_list(tool_list_info);
    }
    ToolExecutor::~ToolExecutor() = default;

    // 执行工具
    ToolResult<std::shared_ptr<parser::json::json_value>> ToolExecutor::execute(
        std::shared_ptr<parser::json::json_value> args)
    {
        if (!args || !args->is_object()) {
            return ToolResult<std::shared_ptr<parser::json::json_value>>::failure(
                error::fail, "参数必须是JSON对象");
        }

        const auto& name_val = (*args)["name"];
        if (!name_val.is_string()) {
            return ToolResult<std::shared_ptr<parser::json::json_value>>::failure(
                error::fail, "缺少name字段或类型错误");
        }
        const auto& tool_name = name_val.as_string();

        for (auto& tool : tool_list_info) {
            if (tool.name == tool_name) {
                // 构造 args JSON
                std::string args_json;
                const auto& tool_args = (*args)["args"];
                if (tool_args.is_object()) {
                    args_json = tool_args.serialize();
                } else {
                    args_json = "{}";
                }

                // 通过 venv_env 执行
                std::string script_path = (tool.tool_dir.path / "main.py").string();
                std::string output = python::venv_run(tool.venv, script_path, {args_json});

                if (output.empty()) {
                    return ToolResult<std::shared_ptr<parser::json::json_value>>::failure(
                        error::fail, "工具执行无输出");
                }

                auto result = parser::json::json_value::parse(output);
                if (result.is_null()) {
                    return ToolResult<std::shared_ptr<parser::json::json_value>>::failure(
                        error::fail, "工具输出不是有效JSON: " + output);
                }

                print(MES::_inf,"<ToolExecutor>工具 {} 执行成功，输出: {}", tool_name, output);

                return ToolResult<std::shared_ptr<parser::json::json_value>>::success(
                    std::make_shared<parser::json::json_value>(std::move(result)));
            }
        }

        return ToolResult<std::shared_ptr<parser::json::json_value>>::failure(
            error::not_found, "未找到工具: " + tool_name);
    }
}
