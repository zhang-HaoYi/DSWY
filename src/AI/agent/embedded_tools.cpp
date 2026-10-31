// 框架内置内嵌工具集实现：user_profile / task_list / focus_window / screen_capture / sleep
//
// 协议：入参为参数 JSON 文本，结果为与脚本工具 stdout 同形状的 JSON 文本
//   成功 {"status":"success","data":{...}}   失败 {"status":"error","error":"..."}
//
// 约定：
//   1. 参数 JSON 非法（不能整体解析 / 不是对象）、参数语义不合法、感知失败、内部异常
//      一律折叠成 status:error 的结果文本，handler 不向调用方抛异常（全路径 catch）。
//   2. 内存态（画像、任务列表）挂在宿主传入的 AgentToolState 上，回调以 shared_ptr
//      持有同一实例；本文件不加锁，串行性由内嵌表的 parallel_safe 声明约束。
//   3. 本文件不引用任何 CV / OpenCV 头：屏幕与焦点窗口只经 perception.hpp 的抽象指针，
//      默认适配器由 perception.hpp 的工厂函数给出。
//   4. 参数描述是 AI::tool 侧的静态元数据，类型从 EmbeddedTool::parameters 的字段声明
//      推导得到；agent 内部的 JSON 处理统一走 nlohmann::json，两个 JSON 库的值类型
//      互转只发生在 tool_bridge.cpp。
//   5. screen_capture 自带 PNG 编码与 base64（纯标准库实现，零第三方依赖），
//      把「一行说明」与「图像数据」分成两个字段返回，说明字段不含图像数据本体。

#include "AI/agent/embedded_tools.hpp"

#include "AI/tool/tool_executor.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace AI::agent {

    namespace {

        using json = nlohmann::json;

        // ---- AI::tool 侧的参数描述（静态元数据）------------------------------
        // 类型推导自 EmbeddedTool::parameters 的字段声明：本翻译单元不书写该 JSON
        // 类型的名字，也不做两个 JSON 库之间的值转换（桥接只在 tool_bridge.cpp）。
        using params_ptr = decltype(AI::tool::EmbeddedTool::parameters);
        using params_value = params_ptr::element_type;

        // 参数描述文本（形状对齐脚本工具 call_word.parameters：
        // {参数名: {"type": ..., "description": ...}}）。文本恒合法，解析失败退回空描述。
        params_ptr params_of(const char* text) noexcept {
            try {
                return std::make_shared<params_value>(params_value::parse(text));
            } catch (...) {
                return nullptr;
            }
        }

        // ---- 结果封装 -------------------------------------------------------
        // dump 失败（内存耗尽等）时回落到硬编码的合法错误文本，绝不抛异常
        std::string safe_dump(const json& value) noexcept {
            try {
                return value.dump(-1, ' ', false, json::error_handler_t::replace);
            } catch (...) {
                return R"({"status":"error","error":"结果序列化失败"})";
            }
        }

        std::string ok_result(json data) noexcept {
            json out;
            out["status"] = "success";
            out["data"] = std::move(data);
            return safe_dump(out);
        }

        std::string error_result(std::string message) noexcept {
            json out;
            out["status"] = "error";
            out["error"] = std::move(message);
            return safe_dump(out);
        }

        // 参数文本的截断展示（放进错误信息里回灌给模型，避免超长参数撑爆错误串）
        std::string clip(std::string_view text, std::size_t limit = 160) {
            return text.size() <= limit ? std::string(text) : std::string(text.substr(0, limit)) + "...";
        }

        // 统一参数入口：不能整体解析、或顶层不是对象 → false（调用方回 status:error）
        bool parse_args(std::string_view args_json, json& out, std::string& message) {
            json parsed = json::parse(args_json, nullptr, false);   // 非抛解析
            if (parsed.is_discarded()) {
                message = "参数 JSON 非法，无法解析: " + clip(args_json);
                return false;
            }
            if (!parsed.is_object()) {
                message = "参数必须是 JSON 对象: " + clip(args_json);
                return false;
            }
            out = std::move(parsed);
            return true;
        }

        // ---- user_profile ----------------------------------------------------
        // 五个 handler 共同的失败约定：全路径 catch，业务失败与内部异常都收敛成
        // status:error 文本，正常不向调用方抛出（即便极端情况下有序列化/分配异常
        // 穿透，也会被 ToolExecutor 的兜底 catch 转成 error，不会让宿主崩溃）。
        std::string handle_user_profile(const std::shared_ptr<AgentToolState>& state,
                                        std::string_view args_json) {
            try {
                json args;
                std::string message;
                if (!parse_args(args_json, args, message)) return error_result(std::move(message));
                if (!state) return error_result("user_profile 内存态宿主为空");

                const auto action_it = args.find("action");
                if (action_it == args.end() || !action_it->is_string()) {
                    return error_result("缺少字符串参数 action（get 读取 / set 写入）");
                }
                const std::string action = action_it->get<std::string>();

                if (action == "get") {
                    json data;
                    data["action"] = "get";
                    data["value"] = state->user_profile;
                    data["length"] = state->user_profile.size();
                    return ok_result(std::move(data));
                }
                if (action == "set") {
                    const auto value_it = args.find("value");
                    if (value_it == args.end() || !value_it->is_string()) {
                        return error_result("action=set 需要字符串参数 value（写入的画像全文）");
                    }
                    state->user_profile = value_it->get<std::string>();
                    json data;
                    data["action"] = "set";
                    data["value"] = state->user_profile;
                    data["length"] = state->user_profile.size();
                    return ok_result(std::move(data));
                }
                return error_result("action 必须是 get 或 set，收到: " + clip(action, 64));
            } catch (const std::exception& e) {
                return error_result(std::string("user_profile 执行异常: ") + e.what());
            } catch (...) {
                return error_result("user_profile 执行异常: 未知异常");
            }
        }

        // ---- task_list -------------------------------------------------------
        json task_json(const TaskEntry& task) {
            json one;
            one["id"] = task.id;
            one["text"] = task.text;
            one["done"] = task.done;
            return one;
        }

        // 新 id：取当前最大值 +1（删除后不复用），空表从 1 开始
        int next_task_id(const std::vector<TaskEntry>& tasks) {
            int highest = 0;
            for (const TaskEntry& task : tasks) {
                highest = std::max(highest, task.id);
            }
            return highest + 1;
        }

        std::string handle_task_list(const std::shared_ptr<AgentToolState>& state,
                                     std::string_view args_json) {
            try {
                json args;
                std::string message;
                if (!parse_args(args_json, args, message)) return error_result(std::move(message));
                if (!state) return error_result("task_list 内存态宿主为空");

                const auto action_it = args.find("action");
                if (action_it == args.end() || !action_it->is_string()) {
                    return error_result("缺少字符串参数 action（add / list / update / remove）");
                }
                const std::string action = action_it->get<std::string>();

                if (action == "list") {
                    json items = json::array();
                    for (const TaskEntry& task : state->tasks) items.push_back(task_json(task));
                    json data;
                    data["action"] = "list";
                    data["count"] = state->tasks.size();
                    data["tasks"] = std::move(items);
                    return ok_result(std::move(data));
                }

                if (action == "add") {
                    const auto text_it = args.find("text");
                    if (text_it == args.end() || !text_it->is_string()) {
                        return error_result("action=add 需要字符串参数 text（任务文本）");
                    }
                    TaskEntry task;
                    task.id = next_task_id(state->tasks);
                    task.text = text_it->get<std::string>();
                    if (task.text.empty()) return error_result("action=add 的 text 不能为空");
                    const auto done_it = args.find("done");
                    if (done_it != args.end() && done_it->is_boolean()) task.done = done_it->get<bool>();
                    state->tasks.push_back(task);

                    json data;
                    data["action"] = "add";
                    data["id"] = task.id;
                    data["text"] = task.text;
                    data["done"] = task.done;
                    data["count"] = state->tasks.size();
                    return ok_result(std::move(data));
                }

                if (action == "update" || action == "remove") {
                    const auto id_it = args.find("id");
                    if (id_it == args.end() || !id_it->is_number_integer()) {
                        return error_result("action=" + action + " 需要整数参数 id（任务 id）");
                    }
                    const int id = static_cast<int>(id_it->get<long long>());
                    auto found = std::find_if(state->tasks.begin(), state->tasks.end(),
                                              [id](const TaskEntry& task) { return task.id == id; });
                    if (found == state->tasks.end()) {
                        return error_result("任务 id=" + std::to_string(id) + " 不存在");
                    }

                    if (action == "remove") {
                        const int removed_id = found->id;
                        state->tasks.erase(found);
                        json data;
                        data["action"] = "remove";
                        data["id"] = removed_id;
                        data["count"] = state->tasks.size();
                        return ok_result(std::move(data));
                    }

                    const auto text_it = args.find("text");
                    const auto done_it = args.find("done");
                    const bool has_text = text_it != args.end() && text_it->is_string();
                    const bool has_done = done_it != args.end() && done_it->is_boolean();
                    if (!has_text && !has_done) {
                        return error_result("action=update 至少给出 text 或 done 之一");
                    }
                    if (has_text) {
                        if (text_it->get<std::string>().empty()) {
                            return error_result("action=update 的 text 不能为空");
                        }
                        found->text = text_it->get<std::string>();
                    }
                    if (has_done) found->done = done_it->get<bool>();

                    json data;
                    data["action"] = "update";
                    data["id"] = found->id;
                    data["text"] = found->text;
                    data["done"] = found->done;
                    return ok_result(std::move(data));
                }

                return error_result("action 必须是 add / list / update / remove，收到: " + clip(action, 64));
            } catch (const std::exception& e) {
                return error_result(std::string("task_list 执行异常: ") + e.what());
            } catch (...) {
                return error_result("task_list 执行异常: 未知异常");
            }
        }

        // ---- focus_window ----------------------------------------------------
        std::string handle_focus_window(const std::shared_ptr<foreground_prober>& prober,
                                        std::string_view args_json) {
            try {
                json args;
                std::string message;
                if (!parse_args(args_json, args, message)) return error_result(std::move(message));
                if (!prober) return error_result("foreground_prober 为空，无法查询焦点窗口");

                // 默认适配器恒返回 ok=false + error（仓库内没有前台窗口 API）：
                // 查询本身执行成功，因此 status 仍是 success，能力缺口体现在 found=false + error
                const ForegroundWindow window = prober->probe();
                json rect;
                rect["left"] = window.rect.left;
                rect["top"] = window.rect.top;
                rect["right"] = window.rect.right;
                rect["bottom"] = window.rect.bottom;

                json data;
                data["found"] = window.ok;
                data["title"] = window.title;
                data["class_name"] = window.class_name;
                data["pid"] = window.pid;
                data["rect"] = std::move(rect);
                data["error"] = window.error;
                return ok_result(std::move(data));
            } catch (const std::exception& e) {
                return error_result(std::string("focus_window 执行异常: ") + e.what());
            } catch (...) {
                return error_result("focus_window 执行异常: 未知异常");
            }
        }

        // ---- screen_capture：PNG 编码 + base64（纯标准库） -------------------
        const std::array<std::uint32_t, 256>& crc_table() {
            static const std::array<std::uint32_t, 256> table = [] {
                std::array<std::uint32_t, 256> built{};
                for (std::uint32_t i = 0; i < 256; ++i) {
                    std::uint32_t crc = i;
                    for (int bit = 0; bit < 8; ++bit) {
                        crc = (crc & 1u) ? (0xEDB88320u ^ (crc >> 1)) : (crc >> 1);
                    }
                    built[i] = crc;
                }
                return built;
            }();
            return table;
        }

        // PNG 使用的 CRC-32（初值全 1，末位取反）
        std::uint32_t crc32(const std::uint8_t* data, std::size_t size) {
            std::uint32_t crc = 0xFFFFFFFFu;
            const auto& table = crc_table();
            for (std::size_t i = 0; i < size; ++i) {
                crc = table[(crc ^ data[i]) & 0xFFu] ^ (crc >> 8);
            }
            return crc ^ 0xFFFFFFFFu;
        }

        // zlib 的 Adler-32 校验（对原始扫描线字节求值）
        std::uint32_t adler32(const std::vector<std::uint8_t>& data) {
            std::uint32_t a = 1;
            std::uint32_t b = 0;
            for (const std::uint8_t byte : data) {
                a = (a + byte) % 65521u;
                b = (b + a) % 65521u;
            }
            return (b << 16) | a;
        }

        void append_be32(std::vector<std::uint8_t>& out, std::uint32_t value) {
            out.push_back(static_cast<std::uint8_t>((value >> 24) & 0xFFu));
            out.push_back(static_cast<std::uint8_t>((value >> 16) & 0xFFu));
            out.push_back(static_cast<std::uint8_t>((value >> 8) & 0xFFu));
            out.push_back(static_cast<std::uint8_t>(value & 0xFFu));
        }

        void append_png_chunk(std::vector<std::uint8_t>& png, std::string_view type,
                              const std::vector<std::uint8_t>& data) {
            append_be32(png, static_cast<std::uint32_t>(data.size()));
            const std::size_t crc_begin = png.size();
            png.insert(png.end(), type.begin(), type.end());
            png.insert(png.end(), data.begin(), data.end());
            append_be32(png, crc32(png.data() + crc_begin, png.size() - crc_begin));
        }

        // BGR888 帧 → PNG（8bit 真彩色 RGB，滤波类型 0）
        // deflate 走「存储块」路径（不压缩）：PNG 规范允许，解码器普遍支持，
        // 从而不引入任何压缩库；帧本身不参与压缩，字节数略大于原始帧。
        std::vector<std::uint8_t> encode_png(const ScreenImage& image) {
            const int width = image.width;
            const int height = image.height;
            if (width <= 0 || height <= 0 ||
                image.bgr.size() != static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 3u) {
                throw std::runtime_error("屏幕帧尺寸与字节数不匹配");
            }

            // 原始数据：每行 1 字节滤波类型（0 = None）+ width*3 字节 RGB
            const std::size_t row_size = static_cast<std::size_t>(width) * 3u + 1u;
            std::vector<std::uint8_t> raw;
            raw.reserve(row_size * static_cast<std::size_t>(height));
            for (int y = 0; y < height; ++y) {
                raw.push_back(0);
                const std::uint8_t* row = image.bgr.data() +
                                          static_cast<std::size_t>(y) * static_cast<std::size_t>(width) * 3u;
                for (int x = 0; x < width; ++x) {
                    raw.push_back(row[x * 3 + 2]);   // R
                    raw.push_back(row[x * 3 + 1]);   // G
                    raw.push_back(row[x * 3 + 0]);   // B
                }
            }

            // zlib 流：0x78 0x01 头 + 若干存储块 + Adler-32
            std::vector<std::uint8_t> idat;
            idat.reserve(raw.size() + (raw.size() / 65535u + 1u) * 5u + 6u);
            idat.push_back(0x78);
            idat.push_back(0x01);
            std::size_t offset = 0;
            while (offset < raw.size()) {
                const std::size_t block = std::min<std::size_t>(65535u, raw.size() - offset);
                const bool last = (offset + block == raw.size());
                idat.push_back(last ? 0x01 : 0x00);   // BFINAL + BTYPE=00（存储）
                const std::uint16_t length = static_cast<std::uint16_t>(block);
                const std::uint16_t inverted = static_cast<std::uint16_t>(~length);
                idat.push_back(static_cast<std::uint8_t>(length & 0xFFu));
                idat.push_back(static_cast<std::uint8_t>((length >> 8) & 0xFFu));
                idat.push_back(static_cast<std::uint8_t>(inverted & 0xFFu));
                idat.push_back(static_cast<std::uint8_t>((inverted >> 8) & 0xFFu));
                idat.insert(idat.end(), raw.begin() + static_cast<std::ptrdiff_t>(offset),
                            raw.begin() + static_cast<std::ptrdiff_t>(offset + block));
                offset += block;
            }
            append_be32(idat, adler32(raw));

            std::vector<std::uint8_t> ihdr;
            append_be32(ihdr, static_cast<std::uint32_t>(width));
            append_be32(ihdr, static_cast<std::uint32_t>(height));
            ihdr.push_back(8);    // 位深
            ihdr.push_back(2);    // 颜色类型 2 = 真彩色 RGB
            ihdr.push_back(0);    // 压缩方法 deflate
            ihdr.push_back(0);    // 滤波方法
            ihdr.push_back(0);    // 隔行方法

            std::vector<std::uint8_t> png{0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n'};
            append_png_chunk(png, "IHDR", ihdr);
            append_png_chunk(png, "IDAT", idat);
            const std::vector<std::uint8_t> empty;
            append_png_chunk(png, "IEND", empty);
            return png;
        }

        std::string to_base64(const std::vector<std::uint8_t>& bytes) {
            static constexpr char k_table[] =
                "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
            std::string out;
            out.reserve((bytes.size() + 2u) / 3u * 4u);
            std::size_t i = 0;
            for (; i + 3u <= bytes.size(); i += 3u) {
                const std::uint32_t triple =
                    (static_cast<std::uint32_t>(bytes[i]) << 16) |
                    (static_cast<std::uint32_t>(bytes[i + 1]) << 8) |
                    static_cast<std::uint32_t>(bytes[i + 2]);
                out.push_back(k_table[(triple >> 18) & 0x3Fu]);
                out.push_back(k_table[(triple >> 12) & 0x3Fu]);
                out.push_back(k_table[(triple >> 6) & 0x3Fu]);
                out.push_back(k_table[triple & 0x3Fu]);
            }
            const std::size_t rest = bytes.size() - i;
            if (rest == 1u) {
                const std::uint32_t triple = static_cast<std::uint32_t>(bytes[i]) << 16;
                out.push_back(k_table[(triple >> 18) & 0x3Fu]);
                out.push_back(k_table[(triple >> 12) & 0x3Fu]);
                out.push_back('=');
                out.push_back('=');
            } else if (rest == 2u) {
                const std::uint32_t triple =
                    (static_cast<std::uint32_t>(bytes[i]) << 16) |
                    (static_cast<std::uint32_t>(bytes[i + 1]) << 8);
                out.push_back(k_table[(triple >> 18) & 0x3Fu]);
                out.push_back(k_table[(triple >> 12) & 0x3Fu]);
                out.push_back(k_table[(triple >> 6) & 0x3Fu]);
                out.push_back('=');
            }
            return out;
        }

        std::string handle_screen_capture(const std::shared_ptr<screen_grabber>& grabber,
                                          std::string_view args_json) {
            try {
                json args;
                std::string message;
                if (!parse_args(args_json, args, message)) return error_result(std::move(message));
                if (!grabber) return error_result("screen_grabber 为空，无法截取屏幕");

                const ScreenImage image = grabber->grab();   // noexcept：失败折叠在返回值里
                if (!image.ok) {
                    return error_result("屏幕抓取失败: " + (image.error.empty() ? std::string("未取到画面")
                                                                                : image.error));
                }

                const std::vector<std::uint8_t> png = encode_png(image);

                json image_data;
                image_data["mime"] = "image/png";
                image_data["encoding"] = "base64";
                image_data["width"] = image.width;
                image_data["height"] = image.height;
                image_data["bytes"] = image.bgr.size();
                image_data["data"] = to_base64(png);

                json data;
                data["note"] = "已截取屏幕 " + std::to_string(image.width) + "x" +
                               std::to_string(image.height) +
                               "（PNG），图像数据在 image 字段；[屏幕内容] 只写本行说明，不带图像数据";
                data["width"] = image.width;
                data["height"] = image.height;
                data["mime"] = "image/png";
                data["image"] = std::move(image_data);
                return ok_result(std::move(data));
            } catch (const std::exception& e) {
                return error_result(std::string("screen_capture 执行异常: ") + e.what());
            } catch (...) {
                return error_result("screen_capture 执行异常: 未知异常");
            }
        }

        // ---- sleep -----------------------------------------------------------
        std::string handle_sleep(long long cap_ms, std::string_view args_json) {
            try {
                json args;
                std::string message;
                if (!parse_args(args_json, args, message)) return error_result(std::move(message));

                const auto ms_it = args.find("ms");
                if (ms_it == args.end() || !ms_it->is_number_integer()) {
                    return error_result("缺少整数参数 ms（休眠毫秒数）");
                }
                const double raw = ms_it->get<double>();   // JSON 整数按 double 取，避免溢出

                long long slept_ms;
                if (raw >= static_cast<double>(cap_ms))      slept_ms = cap_ms;
                else if (raw <= 0.0)                         slept_ms = 0;
                else                                         slept_ms = static_cast<long long>(raw);

                // 请求值：正常范围回写原始整数；超出 int64 表示范围的按已夹取值回写
                long long requested_ms = slept_ms;
                if (raw >= -9.0e18 && raw <= 9.0e18) {
                    requested_ms = static_cast<long long>(raw);
                }
                const bool clamped = (raw > static_cast<double>(slept_ms)) || (raw < 0.0);

                if (slept_ms > 0) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(slept_ms));
                }

                json data;
                data["action"] = "sleep";
                data["requested_ms"] = requested_ms;
                data["slept_ms"] = slept_ms;
                data["cap_ms"] = cap_ms;
                data["clamped"] = clamped;
                return ok_result(std::move(data));
            } catch (const std::exception& e) {
                return error_result(std::string("sleep 执行异常: ") + e.what());
            } catch (...) {
                return error_result("sleep 执行异常: 未知异常");
            }
        }

        // ---- 工具描述与注册 --------------------------------------------------
        AI::tool::EmbeddedTool make_tool(std::string name, std::string description,
                                         params_ptr parameters, AI::tool::embedded_tool_handler handler,
                                         bool parallel_safe) {
            AI::tool::EmbeddedTool tool;
            tool.name = std::move(name);
            tool.description = std::move(description);
            tool.parameters = std::move(parameters);
            tool.handler = std::move(handler);
            tool.parallel_safe = parallel_safe;
            return tool;
        }

    }  // namespace

    std::shared_ptr<AgentToolState> register_embedded_tools(AI::tool::ToolExecutor& executor,
                                                            const EmbeddedToolOptions& options) {
        std::shared_ptr<AgentToolState> state = options.state;
        if (!state) state = std::make_shared<AgentToolState>();

        // 感知依赖：未注入即回落到 perception.hpp 的默认工厂
        std::shared_ptr<foreground_prober> prober = options.prober;
        if (!prober) prober = make_default_foreground_prober();
        std::shared_ptr<screen_grabber> grabber = options.grabber;
        if (!grabber) grabber = make_default_screen_grabber();

        const long long sleep_cap =
            options.sleep_cap_ms > 0 ? options.sleep_cap_ms : k_default_sleep_cap_ms;

        // 1. user_profile：画像读写，串行（共享内存态无锁）
        executor.register_embedded_tool(make_tool(
            "user_profile",
            "读取或写入当前会话的用户画像（内存态，action=set 整体覆盖）",
            params_of(R"({"action":{"type":"string","description":"操作：get 读取画像，set 写入画像（整体覆盖）"},)"
                      R"("value":{"type":"string","description":"action=set 时必填：写入的画像全文"}})"),
            [state](std::string_view args_json) {
                return handle_user_profile(state, args_json);
            },
            false));

        // 2. task_list：任务增删改查，串行（共享内存态无锁）
        executor.register_embedded_tool(make_tool(
            "task_list",
            "维护任务清单（内存态）：add 新增、list 列出、update 改写、remove 删除",
            params_of(R"({"action":{"type":"string","description":"操作：add 新增、list 列出、update 改写、remove 删除"},)"
                      R"("id":{"type":"integer","description":"update 与 remove 必填：任务 id"},)"
                      R"("text":{"type":"string","description":"add 必填、update 可选：任务文本"},)"
                      R"("done":{"type":"boolean","description":"update 可选：是否已完成，缺省不改动"}})"),
            [state](std::string_view args_json) {
                return handle_task_list(state, args_json);
            },
            false));

        // 3. focus_window：只读感知，默认实现无共享可变状态，可并行
        executor.register_embedded_tool(make_tool(
            "focus_window",
            "查询当前前台（焦点）窗口的标题、类名、进程与矩形；默认适配器尚未实现查询时"
            "返回 found=false 与说明文本",
            nullptr,
            [prober](std::string_view args_json) {
                return handle_focus_window(prober, args_json);
            },
            true));

        // 4. screen_capture：截屏（阻塞 + 单例桌面捕获会话），不可并行
        executor.register_embedded_tool(make_tool(
            "screen_capture",
            "截取当前整屏画面，返回一行 note 说明与 image 字段（PNG + base64）；"
            "note 供文本回灌，image 供多模态图像附件",
            nullptr,
            [grabber](std::string_view args_json) {
                return handle_screen_capture(grabber, args_json);
            },
            false));

        // 5. sleep：纯等待，可并行
        executor.register_embedded_tool(make_tool(
            "sleep",
            "按毫秒休眠，用于自行控制轮转节奏；超过上限的请求被夹取并在结果中如实回报",
            params_of(R"({"ms":{"type":"integer","description":"休眠毫秒数；负值按 0 处理，超)"
                      R"(过上限（默认 60000）夹取为上限值，结果中如实回报"}})"),
            [sleep_cap](std::string_view args_json) {
                return handle_sleep(sleep_cap, args_json);
            },
            true));

        return state;
    }

}
