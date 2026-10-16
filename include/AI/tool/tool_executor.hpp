#pragma once
// 工具执行器顶层协议接口
// 所有工具执行器（外部脚本，支持 py / bat / ps1 / exe 四种入口格式）都必须实现这个接口
// 这个接口定义了工具执行器的基本行为，包括执行工具、获取工具输出等
//
// 执行传参方式：
//   - py 格式：保持原协议，参数 JSON 作为 argv 直接传给 venv 中的 python 脚本；
//   - bat / ps1 / exe 格式：宿主将参数 JSON 写入临时文件（UTF-8），以临时文件路径作为唯一参数传给入口脚本，执行完毕后 RAII 清理。
//
// 外部要求：
// 1.脚本必须支持与库无关的依赖声明打印 要求： 脚本名称 --requirements 输出依赖声明与是否常驻
//   输出要求：
//   依赖声明：工具依赖的python库列表，json格式，每个库占一行，每个库的格式为：库名==版本号
//   是否常驻：是否需要在工具执行器中常驻，同json文本，resident字段，true表示需要，false表示不需要
// 2.脚本必须支持与库无关的调用提示词打印 要求： 脚本名称 --help 输出调用提示词
//   输出要求：
//   调用提示词：工具的调用提示词，json格式，每个参数占一行，每个参数的格式为：参数名 参数描述 参数类型。
//
// 模型输出规范（LLM调用工具时的JSON格式）：
// 输入格式（模型 → 执行器）：
//   {
//     "name": "工具名称",          // 必填，字符串，匹配tool_list中的name字段
//     "args": { ... }              // 可选，对象，工具所需参数，具体格式由各工具--help定义
//   }
// 输出格式（执行器 → 模型）：
//   成功时：
//   {
//     "status": "success",
//     "data": { ... }              // 工具返回数据，格式由各工具定义
//   }
//   失败时：
//   {
//     "status": "error",
//     "error": "错误描述"          // 人类可读的错误信息
//   }


#include"../../message/print.hpp"
#include "../../parser/json/json_value.h"

#include"tool_list.hpp"
#include"tool_error.hpp"

namespace AI::tool {

    /// 工具执行器接口
    class ToolExecutor {
    public:
        /// 构造函数（加载工具列表）
        ToolExecutor();
        /// 析构函数
        ~ToolExecutor();
        /// 执行工具，返回工具输出
        ToolResult<std::shared_ptr<parser::json::json_value>> execute(
            std::shared_ptr<parser::json::json_value> args);
    private:
        std::vector<ToolList> tool_list_info;
    };

}
