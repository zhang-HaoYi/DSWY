#include"AI/tool/tool_list.hpp"
#include "AI/tool/venv.hpp"
#include "file/path.hpp"
#include "parser/json/json_value.h"
#include "message/print.hpp"
#include "communication/shell.hpp"

#include <array>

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

    // 探测工具入口文件：优先级 main.py > main.bat > main.ps1 > main.exe
    // 返回是否找到；同目录存在多个入口时按优先级取第一个并对被忽略者打 _war
    static bool detect_entry(
        const std::filesystem::path& dir,
        std::filesystem::path& out_path,
        tool_format& out_format)
    {
        static const std::array<std::pair<const char*, tool_format>, 4> k_candidates = {{
            {"main.py",  tool_format::py},
            {"main.bat", tool_format::bat},
            {"main.ps1", tool_format::ps1},
            {"main.exe", tool_format::exe},
        }};

        bool found = false;
        std::string ignored;
        for (const auto& [fname, fmt] : k_candidates) {
            std::filesystem::path p = dir / fname;
            if (!std::filesystem::exists(p)) continue;
            if (!found) {
                found = true;
                out_path = std::move(p);
                out_format = fmt;
            } else {
                ignored += (ignored.empty() ? "" : ", ");
                ignored += fname;
            }
        }
        if (found && !ignored.empty()) {
            print(MES::_war, "<AI_ToolList> 目录 " + dir.filename().string() +
                " 存在多个入口，已按优先级取 " + out_path.filename().string() +
                "，忽略: " + ignored);
        }
        return found;
    }

    // 构造非 py 入口的协议命令（--requirements / --help），返回宽字符串
    // shell_w 内部会再包一层 cmd.exe /c "<cmd>"，此处保持内层最小：
    //   bat/exe: "<entry>" <arg>（cmd 解包外层引号后按带引号程序名执行）
    //   ps1:     powershell -NoProfile -ExecutionPolicy Bypass -File "<entry>" <arg>（cmd 不直接执行 .ps1）
    static std::wstring build_protocol_command(
        const std::filesystem::path& entry_path,
        tool_format format,
        const wchar_t* arg)
    {
        if (format == tool_format::ps1) {
            return L"powershell -NoProfile -ExecutionPolicy Bypass -File \"" +
                entry_path.wstring() + L"\" " + arg;
        }
        return L"\"" + entry_path.wstring() + L"\" " + arg;
    }

    // 执行一个协议参数（--requirements / --help），返回 stdout（UTF-8）
    static std::string run_entry_protocol(
        const std::filesystem::path& entry_path,
        tool_format format,
        const wchar_t* arg)
    {
        std::wstring cmd = build_protocol_command(entry_path, format, arg);
        std::string output;
        try { output = comm::shell_w(cmd); } catch (...) {}
        return output;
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

            std::filesystem::path entry_path;
            tool_format format = tool_format::py;
            if (!detect_entry(entry.path, entry_path, format)) {
                print(MES::_log, "<AI_ToolList> 跳过无入口(main.py/bat/ps1/exe)的目录: " + entry.name);
                continue;
            }

            ToolList tool;
            tool.tool_dir = entry;
            tool.entry = entry_path;
            tool.format = format;

            // 先获取 --requirements（py 走系统 python，其余格式直接执行入口）
            std::string req_output;
            if (format == tool_format::py) {
                std::string req_cmd = "python \"" + entry_path.string() + "\" --requirements";
                try { req_output = comm::shell(req_cmd); } catch (...) {}
            } else {
                req_output = run_entry_protocol(entry_path, format, L"--requirements");
            }
            if (req_output.empty()) {
                print(MES::_war, "<AI_ToolList> 工具 " + entry.name + " --requirements 无输出，跳过");
                continue;
            }

            std::vector<std::string> dependencies;
            bool resident = false;
            std::string python_version;
            parse_requirements(req_output, dependencies, resident, python_version);

            tool.resident = resident;

            if (format == tool_format::py) {
                if (python_version.empty()) python_version = "python3.12";
                tool.python_env = python_version;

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
            } else {
                // 非 py 格式：不建 venv、不装依赖，python_env 置空，venv 保持默认(invalid)
                tool.python_env.clear();
            }

            // 获取 --help（py 用虚拟环境 python，其余直接执行入口）
            std::string help_output;
            if (format == tool_format::py) {
                help_output = python::venv_run(tool.venv, entry_path.string(), {"--help"});
            } else {
                help_output = run_entry_protocol(entry_path, format, L"--help");
            }
            if (!help_output.empty()) {
                tool.call_word = std::make_shared<parser::json::json_value>(
                    parser::json::json_value::parse(help_output));
                if (tool.call_word->is_null()) {
                    print(MES::_war, "<AI_ToolList> 工具 " + entry.name + " --help 输出非有效JSON，call_word 为空");
                }
            }

            tool.name = entry.name;
            if (format == tool_format::py) {
                print(MES::_inf, "<AI_ToolList> 工具就绪: " + tool.name +
                    " (python: " + tool.python_env +
                    ", resident: " + (tool.resident ? "true" : "false") + ")");
            } else {
                print(MES::_inf, "<AI_ToolList> 工具就绪: " + tool.name +
                    " (format: " + entry_path.filename().string() +
                    ", resident: " + (tool.resident ? "true" : "false") + ")");
            }
            tool_list.push_back(std::move(tool));
        }

        print(MES::_inf, "<AI_ToolList> 共加载 " + std::to_string(tool_list.size()) + " 个工具");
    }
}
