#include"AI/tool/tool_list.hpp"
#include "AI/tool/venv.hpp"
#include "file/path.hpp"
#include "parser/json/json_value.h"
#include "message/print.hpp"

namespace AI::tool{

    // 从 requirements JSON 解析依赖列表
    static void parse_requirements(
        const std::string& json_str,
        std::vector<std::string>& out_deps,
        bool& out_resident,
        std::string& out_python_version)
    {
        auto jv = parser::json::json_value::parse(json_str);
        if (jv.is_null() || !jv.is_object()) return;

        const auto& py_ver = jv["python"];
        if (py_ver.is_string()) out_python_version = py_ver.as_string();

        const auto& deps = jv["dependencies"];
        if (deps.is_array()) {
            for (size_t i = 0; i < deps.size(); ++i) {
                if (deps[i].is_string()) out_deps.push_back(deps[i].as_string());
            }
        }

        const auto& res = jv["resident"];
        if (res.is_boolean()) out_resident = res.as_bool();
    }

    void init_tool_list(std::vector<ToolList>& tool_list){
        init_venv_list();

        std::filesystem::path tool_dir = file::get_executable_path().parent_path() / "res" / "tools";
        if (!std::filesystem::exists(tool_dir)) {
            print(MES::_war, "<AI_ToolList> 工具目录不存在");
            file::mkdir(tool_dir);
            return;
        }

        std::filesystem::path venv_root = file::get_executable_path().parent_path() / "res" / "tools" / "venv";

        for (const auto& entry : file::dir(tool_dir, false)) {
            if (!entry.is_directory || entry.name == "venv") continue;

            std::filesystem::path main_py = entry.path / "main.py";
            if (!std::filesystem::exists(main_py)) {
                print(MES::_log, "<AI_ToolList> 跳过无 main.py 的目录: " + entry.name);
                continue;
            }

            ToolList tool;
            tool.tool_dir = entry;

            // 先用系统 python 获取 --requirements
            std::string req_cmd = "python \"" + main_py.string() + "\" --requirements";
            std::string req_output;
            try { req_output = comm::shell(req_cmd); } catch (...) {}
            if (req_output.empty()) {
                print(MES::_war, "<AI_ToolList> 工具 " + entry.name + " --requirements 无输出，跳过");
                continue;
            }

            std::vector<std::string> dependencies;
            bool resident = false;
            std::string python_version;
            parse_requirements(req_output, dependencies, resident, python_version);
            if (python_version.empty()) python_version = "python3.12";

            tool.python_env = python_version;
            tool.resident = resident;

            // 确保虚拟环境存在
            tool.venv = ensure_venv(python_version, venv_root);
            if (!tool.venv.valid()) {
                print(MES::_war, "<AI_ToolList> 工具 " + entry.name + " 虚拟环境创建失败，跳过");
                continue;
            }

            // 安装依赖
            if (!dependencies.empty()) {
                if (!python::venv_install_deps(tool.venv, dependencies)) {
                    print(MES::_war, "<AI_ToolList> 工具 " + entry.name + " 依赖安装失败，跳过");
                    continue;
                }
            }

            // 用虚拟环境的 python 获取 --help
            std::string help_output = python::venv_run(tool.venv, main_py.string(), {"--help"});
            if (!help_output.empty()) {
                tool.call_word = std::make_shared<parser::json::json_value>(
                    parser::json::json_value::parse(help_output));
            }

            tool.name = entry.name;
            print(MES::_inf, "<AI_ToolList> 工具就绪: " + tool.name +
                " (python: " + tool.python_env +
                ", resident: " + (tool.resident ? "true" : "false") + ")");
            tool_list.push_back(std::move(tool));
        }

        print(MES::_inf, "<AI_ToolList> 共加载 " + std::to_string(tool_list.size()) + " 个工具");
    }
}
