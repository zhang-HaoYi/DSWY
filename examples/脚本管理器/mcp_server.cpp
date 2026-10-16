// examples/脚本管理器/mcp_server.cpp
// --server 模式：MCP stdio 服务（newline-delimited JSON-RPC 2.0）
//
// stdout 纪律（关键，对应计划书 1.3 坑 1 / 3.2）：
//   print() 无条件写 std::cout（src/message/print.cpp make_print_string 仅受 TTY 门控着色、
//   不受 TTY 门控写出），set_output_callback 只是附加回调不阻止 stdout 写出。
//   因此本函数【最先】做 fd 级 stdout 改道，【之后】才构造 ToolExecutor：
//   构造期 _inf/_war 日志全部落 stderr，协议应答经 saved fd 精确写 stdout。
//
// 协议方法：initialize / notifications/initialized(忽略) / ping / tools/list / tools/call；
// 未知已知 id 方法 -32601、参数非法 -32602、内部失败 -32603。

#include "mcp_server.h"

#include "AI/tool/tool_executor.hpp"
#include "parser/json/json_value.h"
#include "message/print.hpp"

#include <string>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <utility>
#include <vector>

#if defined(_WIN32)
#include <io.h>
#include <fcntl.h>
#else
#include <unistd.h>
#endif

namespace {

    using parser::json::json_value;

    // 协议输出目标：stdout 已改道，应答写 saved fd（原 stdout）
    int g_saved_stdout = -1;

    // 协议版本回显协商（请求带 protocolVersion 则回显，否则用本服务支持的版本）
    constexpr const char* k_protocol_version = "2024-11-05";
    constexpr const char* k_server_name = "script-manager";
    constexpr const char* k_server_version = "0.1.0";

    // 向协议流（原 stdout）写一行 JSON 应答
    void reply_line(const std::string& line) {
        std::string out = line;
        if (out.empty() || out.back() != '\n') out += '\n';
#if defined(_WIN32)
        _write(g_saved_stdout, out.data(), static_cast<unsigned int>(out.size()));
#else
        ssize_t n = ::write(g_saved_stdout, out.data(), out.size());
        (void)n;
#endif
    }

    // 构造 JSON-RPC 应答（result）
    json_value make_result(const json_value& id, json_value result) {
        json_value resp;
        resp["jsonrpc"] = std::string("2.0");
        resp["id"] = id;
        resp["result"] = std::move(result);
        return resp;
    }

    // 构造 JSON-RPC 错误应答
    json_value make_error(const json_value& id, int code, const std::string& message) {
        json_value err;
        err["code"] = code;
        err["message"] = message;

        json_value resp;
        resp["jsonrpc"] = std::string("2.0");
        resp["id"] = id;
        resp["error"] = std::move(err);
        return resp;
    }

    // call_word.parameters 中单参数 → MCP inputSchema property（计划书 3.2 映射公式）
    json_value build_property(const json_value& param) {
        json_value prop;

        std::string type_str = "string";
        if (param["type"].is_string()) type_str = param["type"].as_string();
        prop["type"] = type_str;

        if (param["description"].is_string())
            prop["description"] = param["description"].as_string();

        // default 原样携带（存在即带出，类型跟随原值）
        const json_value& def = param["default"];
        if (!def.is_null()) prop["default"] = def;

        return prop;
    }

    // 单个工具 call_word → MCP tools 数组元素
    json_value build_tool_entry(const std::string& fallback_name,
                                const json_value& call_word) {
        const json_value& params = call_word["parameters"];

        json_value properties;
        json_value required;
        if (params.is_object()) {
            for (const auto& [pname, pdef] : params.as_object()) {
                if (!pdef.is_object()) continue;
                properties[pname] = build_property(pdef);

                // required：无 default 且未显式 optional 的参数（计划书 3.2）
                const json_value& opt = pdef["optional"];
                bool is_optional = opt.is_boolean() && opt.as_bool();
                bool has_default = !pdef["default"].is_null();
                if (!is_optional && !has_default) {
                    required[required.size()] = json_value(pname);
                }
            }
        }

        json_value schema;
        schema["type"] = std::string("object");
        schema["properties"] = std::move(properties);
        if (required.size() > 0) schema["required"] = std::move(required);

        json_value entry;
        if (call_word["name"].is_string())
            entry["name"] = call_word["name"].as_string();
        else
            entry["name"] = fallback_name;

        if (call_word["description"].is_string())
            entry["description"] = call_word["description"].as_string();
        else
            entry["description"] = std::string("");

        entry["inputSchema"] = std::move(schema);
        return entry;
    }

    // tools/list：ToolList → MCP tools 数组（call_word 缺失/非对象的工具跳过并 _war）
    // 说明：ToolExecutor 未公开 tool_list 访问器，列表经同一 init_tool_list 扫描函数获取
    // （计划书 0 节决策 1：复用 AI::tool 扫描，ToolExecutor / init_tool_list 均为权威入口）。
    json_value handle_tools_list(const std::vector<AI::tool::ToolList>& list) {
        json_value tools;

        size_t index = 0;
        for (const auto& tool : list) {
            if (!tool.call_word || !tool.call_word->is_object()) {
                print(MES::_war, "<MCP> 工具 " + tool.name +
                    " 缺失或 call_word 非对象，不暴露给 MCP 客户端");
                continue;
            }
            tools[index++] = build_tool_entry(tool.name, *tool.call_word);
        }

        json_value result;
        result["tools"] = std::move(tools);
        return result;
    }

    // tools/call 参数错误标记（分发层据此回 -32602，与内部错误 -32603 区分）
    struct param_error : std::runtime_error {
        using std::runtime_error::runtime_error;
    };

    // tools/call：params.name + params.arguments → ToolExecutor::execute → MCP result
    json_value handle_tools_call(AI::tool::ToolExecutor& executor,
                                 const json_value& params) {
        const json_value& name = params["name"];
        if (!name.is_string() || name.as_string().empty()) {
            throw param_error("params.name 必须是非空字符串");
        }

        // arguments 可缺省（视为 {}）；存在则必须是对象
        json_value arguments;
        const json_value& args_ref = params["arguments"];
        if (!args_ref.is_null()) {
            if (!args_ref.is_object())
                throw param_error("params.arguments 必须是对象");
            arguments = args_ref;
        }

        // 组装 tool 模块模型输入规范：{"name":..,"args":..}
        json_value call;
        call["name"] = name.as_string();
        call["args"] = std::move(arguments);

        auto result = executor.execute(std::make_shared<json_value>(std::move(call)));

        std::string text;
        bool is_error = false;
        if (result.ok() && result.value()) {   // value(): shared_ptr，上下文转 bool
            const json_value& rv = *result.value();
            text = rv.serialize();
            // 工具自身报告 status=="error" → isError:true（计划书 3.2）
            if (rv.is_object() && rv["status"].is_string() &&
                rv["status"].as_string() == "error") {
                is_error = true;
            }
        } else {
            // 执行失败（未找到工具 / 输出非 JSON / 临时文件失败等）
            text = json_value(result.error_string()).serialize();
            is_error = true;
        }

        json_value content;
        json_value text_item;
        text_item["type"] = std::string("text");
        text_item["text"] = text;
        content[0] = std::move(text_item);

        json_value mcp_result;
        mcp_result["content"] = std::move(content);
        mcp_result["isError"] = is_error;
        return mcp_result;
    }

    // 分发一条已解析的请求，返回应答 JSON（无 id 的通知返回 null 表示不回）
    // tool_list 懒加载：首次 tools/list 才扫描（扫描较慢，客户端未必立刻调用）
    json_value dispatch(AI::tool::ToolExecutor& executor,
                        std::vector<AI::tool::ToolList>& tool_list,
                        bool& list_loaded,
                        const json_value& req) {
        if (!req.is_object())
            throw std::runtime_error("请求必须是 JSON 对象");

        // 无 id → 通知（notifications/initialized 等），忽略不回
        const json_value& id = req["id"];
        if (id.is_null()) return json_value();

        const json_value& method = req["method"];
        if (!method.is_string())
            return make_error(id, -32600, "Invalid Request: 缺少 method");
        const std::string m = method.as_string();

        // notifications/* 即便误带 id 也不回（MCP 客户端的取消类通知等）
        if (m.rfind("notifications/", 0) == 0) return json_value();

        if (m == "initialize") {
            const json_value& params = req["params"];
            std::string negotiated = k_protocol_version;
            if (params.is_object() && params["protocolVersion"].is_string())
                negotiated = params["protocolVersion"].as_string();

            json_value caps;
            caps["tools"] = json_value(json_value::object_type{});

            json_value info;
            info["name"] = std::string(k_server_name);
            info["version"] = std::string(k_server_version);

            json_value result;
            result["protocolVersion"] = negotiated;
            result["capabilities"] = std::move(caps);
            result["serverInfo"] = std::move(info);
            return make_result(id, std::move(result));
        }

        if (m == "ping") {
            return make_result(id, json_value(json_value::object_type{}));
        }

        if (m == "tools/list") {
            if (!list_loaded) {
                init_tool_list(tool_list);
                list_loaded = true;
            }
            return make_result(id, handle_tools_list(tool_list));
        }

        if (m == "tools/call") {
            const json_value& params = req["params"];
            if (!params.is_object())
                return make_error(id, -32602, "Invalid params: params 必须是对象");
            try {
                return make_result(id, handle_tools_call(executor, params));
            } catch (const param_error& e) {
                return make_error(id, -32602, std::string("Invalid params: ") + e.what());
            } catch (const std::exception& e) {
                return make_error(id, -32603, std::string("Internal error: ") + e.what());
            }
        }

        return make_error(id, -32601, "Method not found: " + m);
    }
} // namespace

int run_mcp_server() {
    // ===== 第一步：fd 级 stdout 改道（必须先于一切构造与输出）=====
#if defined(_WIN32)
    g_saved_stdout = _dup(_fileno(stdout));
    _dup2(_fileno(stderr), _fileno(stdout));
    _setmode(_fileno(stdout), _O_TEXT);  // 日志落 stderr 走文本模式
    _setmode(g_saved_stdout, _O_BINARY); // 协议流走二进制，避免 \n 被改写为 \r\n
#else
    g_saved_stdout = ::dup(1);
    ::dup2(2, 1);
#endif
    std::ios::sync_with_stdio(false);  // 后续 std::cout 与 fd 输出解耦（日志已全在 stderr）

    // ===== 第二步：构造 ToolExecutor（构造期日志现走 stderr，不污染协议流）=====
    AI::tool::ToolExecutor executor;

    // 工具列表（tools/list 用）：ToolExecutor 未公开其内部列表，首次 tools/list 时
    // 经同一 init_tool_list 扫描函数获取（懒加载，避免无谓的二次扫描开销）
    std::vector<AI::tool::ToolList> tool_list;
    bool list_loaded = false;

    // ===== 第三步：JSON-RPC 读循环（stdin 一行 → 分发 → saved fd 一行应答）=====
    std::string line;
    while (std::getline(std::cin, line)) {
        // Windows 行尾与尾部空白裁剪（解析器跳前导空白，尾部 \r 需自清）
        while (!line.empty() && (line.back() == '\r' || line.back() == '\n' ||
                                 line.back() == ' ' || line.back() == '\t')) {
            line.pop_back();
        }
        if (line.empty()) continue;

        // 解析（json_value::parse 失败会抛异常，需就地捕获转 -32700）
        json_value req;
        try {
            req = json_value::parse(line);
        } catch (const std::exception& e) {
            reply_line(make_error(json_value(), -32700,
                std::string("Parse error: ") + e.what()).serialize());
            continue;
        }

        // null 字面量 / 非对象消息：无法提取 id，回 id:null 的 Invalid Request
        if (req.is_null() || !req.is_object()) {
            reply_line(make_error(json_value(), -32600,
                "Invalid Request: 请求必须是 JSON 对象").serialize());
            continue;
        }

        try {
            json_value resp = dispatch(executor, tool_list, list_loaded, req);
            if (!resp.is_null()) reply_line(resp.serialize());
        } catch (const std::exception& e) {
            json_value id = req["id"];
            reply_line(make_error(id, -32603,
                std::string("Internal error: ") + e.what()).serialize());
        }
    }

    // EOF：不恢复 stdout 改道。
    // 原因：message 模块 console_manager 是静态对象，其析构会在 main 返回后经
    // std::cout 写 ansi::reset（console.cpp ~console_manager）。保持 fd1 指向 stderr，
    // 该静态析构输出即落 stderr，stdout 保持仅 7 条协议行的绝对纯净。
    // 进程随即退出，不恢复无副作用。
    return 0;
}
