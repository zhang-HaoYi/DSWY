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
    // 工具入口格式
    enum class tool_format {
        py,   // Python 脚本（main.py，走 venv）
        bat,  // Windows 批处理（main.bat）
        ps1,  // PowerShell 脚本（main.ps1）
        exe,  // 可执行程序（main.exe）
    };

    // 工具基础信息
    struct ToolList {
        std::string name;           // 工具名称
        file::dir_entry tool_dir;   // 工具目录
        tool_format format = tool_format::py; // 入口格式
        std::filesystem::path entry;           // 入口文件绝对路径
        std::string python_env;     // 所需python版本 (如 "python3.12")，仅 format==py 有意义
        bool resident = false;      // 是否需要常驻后台
        python::venv_env venv;      // 工具对应的虚拟环境（仅 format==py 有效）
        std::shared_ptr<parser::json::json_value> call_word; // 调用提示词
    };

    // 初始化工具列表（含虚拟环境检查与依赖安装）
    void init_tool_list(std::vector<ToolList>& tool_list);
}
