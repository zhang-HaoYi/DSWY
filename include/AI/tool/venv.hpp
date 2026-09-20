#pragma once
// 虚拟环境管理层
// 使用 python::venv_env 多环境 API 管理工具的虚拟环境

#include "../../message/print.hpp"
#include "../../communication/python/uv.hpp"
#include "../../communication/python/venv.hpp"
#include "../../communication/shell.hpp"
#include "../../file/path.hpp"

#include <string>
#include <vector>
#include <filesystem>

namespace AI::tool {
    // 初始化虚拟环境列表（含 uv 发现 + 系统 python 检测）
    void init_venv_list();

    // 确保指定版本的虚拟环境存在，不存在则创建
    // 返回虚拟环境句柄，valid() 为 false 表示失败
    python::venv_env ensure_venv(
        const std::string& python_version,
        const std::filesystem::path& venv_root);

    // 使用环境执行命令（传入python路径+脚本位置+参数列表）
    std::string run_python_in_venv(
        const std::filesystem::path& python_path,
        const std::filesystem::path& script_path,
        const std::vector<std::string>& args);
}
