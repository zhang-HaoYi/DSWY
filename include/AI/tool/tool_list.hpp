#pragma once
// 工具列表
// 定义了工具名称，工具位置，工具所需python环境

#include <vector>
#include <string>
#include <memory>
#include "../../file/path.hpp"
#include "../../parser/json/json_value.h"
#include "../../communication/python/venv.hpp"

namespace AI::tool {
    // 工具基础信息
    struct ToolList {
        std::string name;           // 工具名称
        file::dir_entry tool_dir;   // 工具目录
        std::string python_env;     // 所需python版本 (如 "python3.12")
        bool resident = false;      // 是否需要常驻后台
        python::venv_env venv;      // 工具对应的虚拟环境
        std::shared_ptr<parser::json::json_value> call_word; // 调用提示词
    };

    // 初始化工具列表（含虚拟环境检查与依赖安装）
    void init_tool_list(std::vector<ToolList>& tool_list);
}
