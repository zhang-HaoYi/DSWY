#include "AI/agent/agent.hpp"

#include "AI/tool/tool_executor.hpp"

#include <nlohmann/json.hpp>

#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

// 桥接实现：本文件是自研 parser::json::json_value 与 nlohmann::json 的唯一转换点。
//
// 三条边界约定：
//   1. 文档侧（tool_docs）：call_word.parameters / 内嵌工具 parameters 都是无序容器，
//      这里先把参数字典落进按键升序的有序映射再拼文本，输出因此与遍历序无关；
//      脚本工具与内嵌工具同名时以内嵌条目覆盖，【可用工具】里同名只出现一次。
//   2. 执行侧（run_tool）：调用方给的是参数 JSON 文本，这里先用 nlohmann 非抛解析，
//      再转成执行器需要的形状；参数不是对象时交给执行器按空参处理，
//      由工具自身回 status:error，不在桥接层判死。
//   3. 图像侧：screen_capture 结果里的 image（PNG + base64）在此从回灌文本中剥离，
//      文本只保留 note 一行说明，图像走多模态 part（由调用方附到下一轮消息）。
//      回灌文本用 nlohmann 序列化（键按字典序），同一结果两次序列化逐字节相同。

namespace AI::agent::bridge {

    namespace {

        using json = nlohmann::json;
        using parser::json::json_value;
        using parser::json::value_type;

        constexpr const char* k_no_parameters = "（无参数）";

        // 序列化兜底：非法 UTF-8 换成替换符，绝不因脏数据抛异常
        std::string dump_text(const json& value) {
            return value.dump(-1, ' ', false, json::error_handler_t::replace);
        }

        // 自研 JSON 值 → nlohmann（递归；类型已按 value_type 分派，取值不再抛）
        json to_nlohmann(const json_value& value) {
            switch (value.type()) {
                case value_type::null:    return json();
                case value_type::boolean: return json(value.as_bool());
                case value_type::number:  return json(value.as_number());
                case value_type::string:  return json(value.as_string());
                case value_type::array: {
                    json out = json::array();
                    for (const json_value& element : value.as_array()) {
                        out.push_back(to_nlohmann(element));
                    }
                    return out;
                }
                case value_type::object: {
                    json out = json::object();
                    for (const auto& [key, member] : value.as_object()) {
                        out[key] = to_nlohmann(member);
                    }
                    return out;
                }
                default:
                    return json();
            }
        }

        // nlohmann → 自研 JSON 值（递归；数字统一按 double 落进 number）
        json_value to_json_value(const json& value) {
            if (value.is_boolean()) return json_value(value.get<bool>());
            if (value.is_number())  return json_value(value.get<double>());
            if (value.is_string())  return json_value(value.get<std::string>());
            if (value.is_array()) {
                json_value::array_type out;
                out.reserve(value.size());
                for (const json& element : value) {
                    out.push_back(to_json_value(element));
                }
                return json_value(std::move(out));
            }
            if (value.is_object()) {
                json_value::object_type out;
                out.reserve(value.size());
                for (auto it = value.begin(); it != value.end(); ++it) {
                    out.emplace(it.key(), to_json_value(it.value()));
                }
                return json_value(std::move(out));
            }
            return json_value();   // null：执行器按空参处理
        }

        // 参数字典 → 纯文本：先落进按键升序的 std::map 再逐条拼行，
        // 输出顺序只由参数名决定，与无序容器的遍历序无关。
        std::string params_text(const json_value& params) {
            if (params.is_null()) return k_no_parameters;
            if (params.is_string()) {
                const std::string text = params.as_string();
                return text.empty() ? std::string(k_no_parameters) : text;
            }
            if (!params.is_object()) {
                return params.serialize();
            }

            std::map<std::string, std::string> sorted;
            for (const auto& [name, spec] : params.as_object()) {
                std::string line;
                if (spec.is_object()) {
                    const json_value& type = spec["type"];
                    const json_value& desc = spec["description"];
                    line = name;
                    line += " (";
                    line += type.is_string() ? type.as_string() : std::string("any");
                    line += ")";
                    if (desc.is_string() && !desc.as_string().empty()) {
                        line += ' ';
                        line += desc.as_string();
                    }
                } else if (spec.is_string()) {
                    line = name + ": " + spec.as_string();
                } else {
                    line = name + ": " + spec.serialize();
                }
                sorted[name] = std::move(line);
            }

            std::string out;
            for (const auto& [name, line] : sorted) {
                (void)name;
                if (!out.empty()) out += '\n';
                out += line;
            }
            return out.empty() ? std::string(k_no_parameters) : out;
        }

        std::string params_text(const std::shared_ptr<json_value>& params) {
            if (!params) return k_no_parameters;   // 无参工具（parameters=nullptr）
            return params_text(*params);
        }

        // 从 call_word 取字符串字段（缺失或类型不符返回空串）
        std::string call_word_string(const json_value& call_word, const char* key) {
            const json_value& field = call_word[key];
            return field.is_string() ? field.as_string() : std::string();
        }

    }  // namespace

    std::vector<ToolDoc> tool_docs(const AI::tool::ToolExecutor& executor) {
        // 按工具名排序的映射：输出顺序确定，同名条目由后者覆盖（内嵌在后，优先）
        std::map<std::string, ToolDoc> docs;

        for (const AI::tool::ToolList& tool : executor.list_tools()) {
            ToolDoc doc;
            doc.name = tool.name;
            doc.parameters_text = k_no_parameters;
            if (tool.call_word) {
                const json_value& call_word = *tool.call_word;   // const 读，不触发键插入
                if (call_word.is_object()) {
                    doc.description = call_word_string(call_word, "description");
                    doc.parameters_text = params_text(call_word["parameters"]);
                } else if (call_word.is_string()) {
                    doc.description = call_word.as_string();
                }
            }
            docs[tool.name] = std::move(doc);
        }

        for (const AI::tool::EmbeddedTool& tool : executor.list_embedded_tools()) {
            ToolDoc doc;
            doc.name = tool.name;
            doc.description = tool.description;
            doc.parameters_text = params_text(tool.parameters);
            docs[tool.name] = std::move(doc);
        }

        std::vector<ToolDoc> out;
        out.reserve(docs.size());
        for (auto& [name, doc] : docs) {
            (void)name;
            out.push_back(std::move(doc));
        }
        return out;
    }

    tool_run_result run_tool(AI::tool::ToolExecutor& executor,
                             const std::string& name,
                             const std::string& args_json) {
        tool_run_result out;

        // 参数文本 → 自研 JSON 值：非抛解析；非对象按 null 交给执行器（其内部按空参处理）
        json parsed = json::parse(args_json, nullptr, false);
        json_value args = (parsed.is_discarded() || !parsed.is_object())
                              ? json_value()
                              : to_json_value(parsed);

        json_value::object_type request_dict;
        request_dict.emplace("name", json_value(name));
        request_dict.emplace("args", std::move(args));
        auto request = std::make_shared<json_value>(json_value(std::move(request_dict)));

        AI::tool::ToolResult<std::shared_ptr<json_value>> result = executor.execute(request);

        // 失败：统一落成 status:error 文本回灌，调用方按「工具失败不故障停」处理
        if (!result.ok()) {
            json error_text;
            error_text["status"] = "error";
            error_text["error"] = result.error_string();
            out.text = dump_text(error_text);
            out.ok = false;
            return out;
        }

        if (!result.value()) {
            json error_text;
            error_text["status"] = "error";
            error_text["error"] = "工具执行结果为空";
            out.text = dump_text(error_text);
            out.ok = false;
            return out;
        }

        json value = to_nlohmann(*result.value());

        // 图像与说明分离：note 留在回灌文本里，image 从文本中剥离，只走图像 part
        if (value.is_object()) {
            auto data_it = value.find("data");
            if (data_it != value.end() && data_it->is_object()) {
                auto note_it = data_it->find("note");
                if (note_it != data_it->end() && note_it->is_string()) {
                    out.note = note_it->get<std::string>();
                }
                auto image_it = data_it->find("image");
                if (image_it != data_it->end() && image_it->is_object()) {
                    auto raw_it = image_it->find("data");
                    if (raw_it != image_it->end() && raw_it->is_string()) {
                        out.has_image = true;
                        out.image_base64 = raw_it->get<std::string>();
                        auto mime_it = image_it->find("mime");
                        out.image_mime = (mime_it != image_it->end() && mime_it->is_string())
                                            ? mime_it->get<std::string>()
                                            : std::string("image/png");
                        data_it->erase("image");   // base64 绝不进回灌文本
                    }
                }
            }
        }

        out.ok = true;
        out.text = dump_text(value);
        return out;
    }

}
