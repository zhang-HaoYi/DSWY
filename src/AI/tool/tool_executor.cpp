#include "AI/tool/tool_executor.hpp"
#include "AI/tool/venv.hpp"
#include "parser/json/json_value.h"
#include "communication/shell.hpp"

#include <filesystem>
#include <fstream>
#include <random>

#if defined(_WIN32)
#include <process.h>
#else
#include <unistd.h>
#endif

namespace AI::tool {

    namespace {
        // 当前进程 id（用于临时文件命名）
        unsigned long current_pid() {
#if defined(_WIN32)
            return static_cast<unsigned long>(_getpid());
#else
            return static_cast<unsigned long>(getpid());
#endif
        }

        // 临时参数文件守卫：构造时写入 UTF-8 参数 JSON，析构时自动删除（异常路径同样清理）
        class TempArgFileGuard {
        public:
            explicit TempArgFileGuard(const std::string& content) {
                std::error_code ec;
                std::filesystem::path dir = std::filesystem::temp_directory_path(ec);
                if (ec) return;

                std::random_device rd;
                std::string name = std::to_string(current_pid()) + "_" +
                    std::to_string(static_cast<unsigned long long>(rd())) + ".json";
                path_ = dir / name;

                std::ofstream ofs(path_, std::ios::binary | std::ios::trunc);
                if (!ofs) { path_.clear(); return; }
                ofs.write(content.data(), static_cast<std::streamsize>(content.size()));
                ofs.close();
                if (!ofs) {
                    std::filesystem::remove(path_, ec);
                    path_.clear();
                }
            }

            ~TempArgFileGuard() {
                if (!path_.empty()) {
                    std::error_code ec;
                    std::filesystem::remove(path_, ec);
                }
            }

            TempArgFileGuard(const TempArgFileGuard&) = delete;
            TempArgFileGuard& operator=(const TempArgFileGuard&) = delete;

            // 临时文件是否就绪
            bool valid() const { return !path_.empty(); }
            // 临时文件路径
            const std::filesystem::path& path() const { return path_; }

        private:
            std::filesystem::path path_;
        };

        // 构造非 py 格式的执行命令（路径一律双引号包裹，宽字符经 shell_w 执行）
        // 注意：shell_w 内部会再包一层 cmd.exe /c "<cmd>"，故内层即计划书形态——
        // 经外层引号解包后等价于 cmd /c ""<entry>" "<tmp>""
        //   bat/exe: "<entry>" "<tmp>"
        //   ps1:     powershell -NoProfile -ExecutionPolicy Bypass -File "<entry>" "<tmp>"
        std::wstring build_non_py_command(
            const ToolList& tool,
            const std::filesystem::path& tmp_path)
        {
            const std::wstring entry = tool.entry.wstring();
            const std::wstring tmp = tmp_path.wstring();
            switch (tool.format) {
                case tool_format::bat:
                    return L"\"" + entry + L"\" \"" + tmp + L"\"";
                case tool_format::ps1:
                    return L"powershell -NoProfile -ExecutionPolicy Bypass -File \"" +
                        entry + L"\" \"" + tmp + L"\"";
                case tool_format::exe:
                    return L"\"" + entry + L"\" \"" + tmp + L"\"";
                default:
                    return L"";
            }
        }

        // 执行非 py 入口（bat/ps1/exe）：参数 JSON 写入临时文件，以临时文件路径作为唯一参数
        // 返回 stdout（UTF-8）；临时文件写入失败时 out_error 非空
        std::string run_non_py_tool(
            const ToolList& tool,
            const std::string& args_json,
            std::string& out_error)
        {
            TempArgFileGuard tmp_file(args_json);
            if (!tmp_file.valid()) {
                out_error = "临时参数文件创建失败";
                return {};
            }

            std::wstring cmd = build_non_py_command(tool, tmp_file.path());
            std::string output;
            try { output = comm::shell_w(cmd); } catch (...) {}
            return output;
        }
    }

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

                // 按入口格式分发执行
                std::string output;
                if (tool.format == tool_format::py) {
                    // 原路径不动：venv python 直接执行 main.py，参数 JSON 走 argv
                    std::string script_path = (tool.tool_dir.path / "main.py").string();
                    output = python::venv_run(tool.venv, script_path, {args_json});
                } else {
                    // bat/ps1/exe：参数 JSON 走临时文件，入口以临时文件路径为唯一参数
                    std::string exec_error;
                    output = run_non_py_tool(tool, args_json, exec_error);
                    if (!exec_error.empty()) {
                        return ToolResult<std::shared_ptr<parser::json::json_value>>::failure(
                            error::fail, exec_error);
                    }
                }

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
