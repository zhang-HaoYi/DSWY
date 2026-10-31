#include "AI/tool/tool_executor.hpp"
#include "AI/tool/venv.hpp"
#include "parser/json/json_value.h"
#include "communication/shell.hpp"

#include <exception>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <random>
#include <string>
#include <utility>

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

    // 接受已扫描列表的构造：清单只扫一次，本构造不再调用 init_tool_list
    ToolExecutor::ToolExecutor(std::vector<ToolList> tools)
        : tool_list_info(std::move(tools)) {}

    ToolExecutor::~ToolExecutor() = default;

    // 注册内嵌工具：同名覆盖（后注册者生效），全程持锁保证表状态一致
    void ToolExecutor::register_embedded_tool(EmbeddedTool tool) {
        std::lock_guard<std::mutex> lock(m_mutex);
        for (auto& existing : m_embedded_tools) {
            if (existing.name == tool.name) {
                print(MES::_war, "<ToolExecutor>内嵌工具 {} 重复注册，后者覆盖前者", tool.name);
                existing = std::move(tool);
                return;
            }
        }
        print(MES::_log, "<ToolExecutor>注册内嵌工具 {}", tool.name);
        m_embedded_tools.push_back(std::move(tool));
    }

    const std::vector<EmbeddedTool>& ToolExecutor::list_embedded_tools() const {
        // 仅用于在返回引用前建立一次锁内同步：迭代该引用期间不得并发注册（见头文件并发策略）
        std::lock_guard<std::mutex> lock(m_mutex);
        return m_embedded_tools;
    }

    const std::vector<ToolList>& ToolExecutor::list_tools() const {
        // 脚本清单构造完成后只读，无需加锁
        return tool_list_info;
    }

    // 执行工具：内嵌通道优先，未命中落回脚本通道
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

        // ── 内嵌通道优先 ──────────────────────────────────────────────
        // 锁内只做查找与 handler 拷贝，出锁后再调用：回调耗时不影响注册，回调内再次访问执行器也不死锁
        bool embedded_hit = false;
        embedded_tool_handler embedded_handler;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            for (const auto& embedded : m_embedded_tools) {
                if (embedded.name == tool_name) {
                    embedded_hit = true;
                    embedded_handler = embedded.handler;
                    break;
                }
            }
        }

        if (embedded_hit) {
            // 同名冲突：内嵌优先，明确告警
            for (const auto& script_tool : tool_list_info) {
                if (script_tool.name == tool_name) {
                    print(MES::_war,
                        "<ToolExecutor>工具名 {} 同时存在于内嵌表与脚本表，已优先使用内嵌工具",
                        tool_name);
                    break;
                }
            }

            // 构造 args JSON（与脚本通道同规则：非 object 用 "{}"）
            std::string args_json;
            const auto& embedded_args = (*args)["args"];
            if (embedded_args.is_object()) {
                args_json = embedded_args.serialize();
            } else {
                args_json = "{}";
            }

            // 参数 JSON 非法：直接失败，不调用 handler
            try {
                auto parsed_args = parser::json::json_value::parse(args_json);
                if (parsed_args.is_null()) {
                    return ToolResult<std::shared_ptr<parser::json::json_value>>::failure(
                        error::fail, "内嵌工具参数JSON非法: " + args_json);
                }
            } catch (const std::exception& e) {
                return ToolResult<std::shared_ptr<parser::json::json_value>>::failure(
                    error::fail, "内嵌工具参数JSON非法: " + std::string(e.what()));
            } catch (...) {
                return ToolResult<std::shared_ptr<parser::json::json_value>>::failure(
                    error::fail, "内嵌工具参数JSON非法: " + args_json);
            }

            // 调用 handler：异常一律兜住，绝不穿透到调用方
            // 空 handler（注册时未提供回调）视同执行异常，避免 std::bad_function_call 语义外泄
            if (!embedded_handler) {
                return ToolResult<std::shared_ptr<parser::json::json_value>>::failure(
                    error::fail, "内嵌工具执行异常: 回调未设置");
            }
            std::string embedded_output;
            try {
                embedded_output = embedded_handler(args_json);
            } catch (const std::exception& e) {
                return ToolResult<std::shared_ptr<parser::json::json_value>>::failure(
                    error::fail, "内嵌工具执行异常: " + std::string(e.what()));
            } catch (...) {
                return ToolResult<std::shared_ptr<parser::json::json_value>>::failure(
                    error::fail, "内嵌工具执行异常: 未知异常");
            }

            if (embedded_output.empty()) {
                return ToolResult<std::shared_ptr<parser::json::json_value>>::failure(
                    error::fail, "内嵌工具无输出");
            }

            // 结果必须是与脚本 stdout 同形状的合法 JSON
            parser::json::json_value embedded_result;
            try {
                embedded_result = parser::json::json_value::parse(embedded_output);
            } catch (...) {
                return ToolResult<std::shared_ptr<parser::json::json_value>>::failure(
                    error::fail, "内嵌工具结果不是有效JSON: " + embedded_output);
            }
            if (embedded_result.is_null()) {
                return ToolResult<std::shared_ptr<parser::json::json_value>>::failure(
                    error::fail, "内嵌工具结果不是有效JSON: " + embedded_output);
            }

            print(MES::_inf, "<ToolExecutor>内嵌工具 {} 执行成功", tool_name);

            return ToolResult<std::shared_ptr<parser::json::json_value>>::success(
                std::make_shared<parser::json::json_value>(std::move(embedded_result)));
        }

        // ── 脚本通道（内嵌未命中时原样沿用）──────────────────────────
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
