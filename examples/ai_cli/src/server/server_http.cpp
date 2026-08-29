/**
 * @file server_http.cpp
 * @brief 服务端 HTTP 路由、AI 模拟接口与服务器生命周期（从 main.cpp 上移）
 */

#include "src/server/server_http.h"

#include <algorithm>
#include <chrono>
#include <fstream>
#include <random>
#include <sstream>
#include <string>
#include <vector>

#include "src/common/common.h"
#include "src/common/log_ring.h"
#include "src/server/sysinfo.h"
#include "src/server/training_ipc.h"
#include "src/server/training_parser.h"
#include "src/server/vision_ipc.h"

#include "file/file.hpp"
#include "file/path.hpp"
#include "message/print.hpp"
#include "network/api/http_server.hpp"
#include "network/core/http_request.hpp"
#include "network/core/http_response.hpp"
#include "network/core/http_types.hpp"
#include "network/network.hpp"

namespace app {

namespace {

/// 后端启动时间点（用于计算 uptime 与 started_at）
std::chrono::system_clock::time_point g_start_time;

/// 前向声明：从工具结果 JSON 构造 API detect 响应体（定义于 Vision 端点节）
json build_vision_detect_response(int task_id, const json& tool_result);

// ==================== HTTP 响应辅助 ====================

/// 构造 JSON 响应（统一设置 CORS、Content-Type）
network::http::response json_response(int code, const json& value) {
    network::http::response resp;
    resp.status_code = code;
    resp.reason_phrase = (code == 200) ? "OK"
                       : (code == 400) ? "Bad Request"
                       : (code == 404) ? "Not Found"
                       : (code == 409) ? "Conflict"
                       : (code == 500) ? "Internal Server Error"
                       : "Error";
    resp.headers["Content-Type"] = network::http::mime::application_json;
    resp.headers["Access-Control-Allow-Origin"] = "*";
    resp.headers["Access-Control-Allow-Methods"] = "GET, POST, OPTIONS";
    resp.headers["Access-Control-Allow-Headers"] = "Content-Type";
    resp.body = value.serialize();
    return resp;
}

/// 构造错误响应（统一错误格式）
network::http::response error_response(int code, const std::string& error_code,
                                       const std::string& message) {
    json obj(json::object_type{});
    obj["error"] = true;
    obj["code"] = error_code;
    obj["message"] = message;
    return json_response(code, obj);
}

/// 构造静态文件响应（自动推断 Content-Type）
network::http::response file_response(const fs::path& path,
                                      const std::string& content_type) {
    auto read_result = file::read_text(path);
    if (!read_result.ok()) {
        return error_response(404, "FILE_NOT_FOUND", "资源文件不存在: " + path.string());
    }
    network::http::response resp;
    resp.status_code = 200;
    resp.reason_phrase = "OK";
    resp.headers["Content-Type"] = content_type;
    resp.headers["Cache-Control"] = "no-cache";
    resp.body = std::move(read_result.value());
    return resp;
}

/// 从扩展名推断 MIME 类型
std::string mime_from_ext(const std::string& ext) {
    if (ext == ".html" || ext == ".htm") return "text/html; charset=utf-8";
    if (ext == ".css") return "text/css; charset=utf-8";
    if (ext == ".js") return "application/javascript; charset=utf-8";
    if (ext == ".json") return "application/json; charset=utf-8";
    if (ext == ".png") return "image/png";
    if (ext == ".jpg" || ext == ".jpeg") return "image/jpeg";
    if (ext == ".svg") return "image/svg+xml";
    if (ext == ".mp3") return "audio/mpeg";
    if (ext == ".wav") return "audio/wav";
    return "application/octet-stream";
}

// ==================== 模拟 AI 数据生成（Phase 1） ====================

/// 生成模拟检测结果（person + car 两个固定目标 + 随机扰动）
json build_mock_vision_result(double confidence_threshold) {
    std::mt19937 rng(static_cast<unsigned>(std::chrono::steady_clock::now()
                                               .time_since_epoch()
                                               .count()));
    std::uniform_real_distribution<double> noise(0.0, 0.05);
    std::uniform_real_distribution<double> jitter(0.0, 10.0);
    std::uniform_real_distribution<double> time_dist(35.0, 55.0);
    auto make_det = [&](int id, const std::string& cls, double conf,
                        int x1, int y1, int x2, int y2) {
        json d(json::object_type{});
        d["id"] = id;
        d["class"] = cls;
        double c = std::min(0.99, std::max(confidence_threshold + 0.1, conf) + noise(rng));
        d["confidence"] = static_cast<double>(static_cast<int>(c * 100) / 100.0);
        json bbox(json::array_type{});
        bbox[0] = static_cast<int>(x1 + jitter(rng));
        bbox[1] = static_cast<int>(y1 + jitter(rng));
        bbox[2] = static_cast<int>(x2 + jitter(rng));
        bbox[3] = static_cast<int>(y2 + jitter(rng));
        d["bbox"] = std::move(bbox);
        return d;
    };
    json dets(json::array_type{});
    dets[0] = make_det(1, "person", 0.92, 100, 80, 220, 320);
    dets[1] = make_det(2, "car", 0.88, 280, 180, 520, 360);
    json result(json::object_type{});
    result["detections"] = std::move(dets);
    result["inference_time"] = static_cast<double>(
        static_cast<int>(time_dist(rng) * 10) / 10.0);
    return result;
}

/// 生成模拟 LLM 对话响应（回显最后一条 user 消息 + 估算 token）
json build_mock_chat_result(const json& messages) {
    std::string user_text;
    int prompt_tokens = 0;
    if (messages.is_array()) {
        const auto& arr = messages.as_array();
        for (const auto& msg : arr) {
            if (!msg.is_object()) continue;
            const auto& role = msg["role"];
            const auto& content = msg["content"];
            if (role.is_string() && content.is_string()) {
                prompt_tokens += static_cast<int>(content.as_string().size() / 4) + 1;
                if (role.as_string() == "user") user_text = content.as_string();
            }
        }
    }
    if (user_text.empty()) user_text = "(空消息)";
    json result(json::object_type{});
    result["response"] = "你说了: " + user_text;
    int completion_tokens = static_cast<int>(user_text.size() / 4) + 8;
    json usage(json::object_type{});
    usage["prompt_tokens"] = prompt_tokens;
    usage["completion_tokens"] = completion_tokens;
    usage["total_tokens"] = prompt_tokens + completion_tokens;
    result["usage"] = std::move(usage);
    return result;
}

/// 生成模拟 TTS 合成结果（占位 MP3 + 可下载链接）
json build_mock_tts_result(const std::string& text) {
    auto now_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                      std::chrono::system_clock::now().time_since_epoch())
                      .count();
    std::string filename = "output_" + std::to_string(now_ms) + ".mp3";
    fs::path audio_dir = get_exe_dir() / "res" / "audio";
    file::mkdir(audio_dir, true);
    fs::path audio_file = audio_dir / filename;
    static const char MP3_HEADER[10] = {
        0x49, 0x44, 0x33, 0x03, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
    std::string placeholder(MP3_HEADER, sizeof(MP3_HEADER));
    placeholder.append(text.begin(), text.end());
    file::write_text(audio_file, placeholder);
    double duration = std::max(1.0, text.size() / 5.0);
    json result(json::object_type{});
    result["audio_url"] = "/audio/" + filename;
    result["duration"] = static_cast<double>(static_cast<int>(duration * 10) / 10.0);
    return result;
}

// ==================== JSON 请求解析 ====================

/// 安全解析请求体为 JSON，失败返回空对象
json parse_request_body(const network::http::request& req) {
    if (req.body.empty()) return json(json::object_type{});
    return json::parse(req.body);
}

// ==================== 路由处理函数 ====================

/// GET /api/status —— 后端运行状态与可用模块
network::http::response handle_status(const network::http::request& /*req*/) {
    auto now = std::chrono::system_clock::now();
    int64_t uptime = std::chrono::duration_cast<std::chrono::seconds>(now - g_start_time)
                         .count();
    json modules(json::array_type{});
    modules[modules.size()] = [&] {
        json m(json::object_type{});
        m["name"] = std::string("vision");
        m["available"] = vision_tool_available();
        return m;
    }();
    {
        json m(json::object_type{});
        m["name"] = std::string("train");
        m["available"] = true;
        modules[modules.size()] = std::move(m);
    }
    json obj(json::object_type{});
    obj["status"] = "running";
    obj["pid"] = get_current_pid();
    obj["uptime"] = static_cast<double>(uptime);
    obj["modules"] = std::move(modules);
    obj["version"] = "1.1.0";
    obj["started_at"] = format_iso_time(g_start_time);
    g_log_ring.add("INFO", "api:status", "GET /api/status — 返回后端状态");
    return json_response(200, obj);
}

/// GET /api/sysinfo —— 系统性能信息（服务端定时采集缓存）
network::http::response handle_sysinfo(const network::http::request& /*req*/) {
    json obj = sysinfo_snapshot();
    g_log_ring.add("DEBUG", "api:sysinfo", "GET /api/sysinfo — 返回系统信息缓存");
    return json_response(200, obj);
}

/// POST /api/vision —— 目标检测（真实，默认/已加载模型快捷入口）
network::http::response handle_vision(const network::http::request& req) {
    json body = parse_request_body(req);
    std::string model_path = body["model_path"].is_string() ? body["model_path"].as_string() : "";
    std::string device = body["device"].is_string() ? body["device"].as_string() : "cpu";

    // 未加载则尝试用 body 提供的模型路径
    if (vision_current_model().empty()) {
        if (model_path.empty()) {
            return error_response(409, "MODEL_NOT_LOADED",
                                  "尚未加载模型，请先调用 POST /api/vision/model");
        }
        double conf = body["confidence"].is_number() ? body["confidence"].as_number() : 0.5;
        if (!start_vision(fs::path(model_path).stem().string(), device, conf)) {
            return error_response(500, "MODEL_LOAD_FAILED", "vision 模型加载失败");
        }
    }

    std::string image_b64 = body["image"].is_string() ? body["image"].as_string() : "";
    if (image_b64.empty()) {
        return error_response(400, "INVALID_IMAGE", "缺少图像 base64");
    }
    json result;
    std::vector<std::string> raw;
    std::string err;
    int tid = submit_vision_detect(image_b64, result, raw, err);
    if (tid < 0) {
        g_log_ring.add("WARN", "api:vision", "检测失败: " + err);
        return error_response(500, "INFERENCE_FAILED", err.empty() ? "检测失败" : err);
    }
    auto full = build_vision_detect_response(tid, result);
    // 旧格式兼容：detections + inference_time（无 task_id / 标注图）
    json legacy(json::object_type{});
    legacy["detections"] = full["detections"];
    legacy["inference_time"] = full["inference_time_ms"];
    g_log_ring.add("INFO", "api:vision", "POST /api/vision — 检测完成 (task #" +
                                             std::to_string(tid) + ")");
    return json_response(200, legacy);
}

/// POST /api/chat —— 云端 LLM 对话（Phase 1 模拟）
network::http::response handle_chat(const network::http::request& req) {
    json body = parse_request_body(req);
    const auto& messages = body["messages"];
    if (!messages.is_array() || messages.size() == 0) {
        g_log_ring.add("WARN", "api:chat", "POST /api/chat — 消息列表为空，拒绝请求");
        return error_response(400, "INVALID_REQUEST", "消息列表不能为空");
    }
    json result = build_mock_chat_result(messages);
    g_log_ring.add("INFO", "api:chat", "POST /api/chat — 模拟对话返回回显响应");
    return json_response(200, result);
}

/// POST /api/tts —— 文本转语音（Phase 1 模拟）
network::http::response handle_tts(const network::http::request& req) {
    json body = parse_request_body(req);
    std::string text;
    if (body.is_object()) {
        const auto& t = body["text"];
        if (t.is_string()) text = t.as_string();
    }
    if (text.empty()) {
        g_log_ring.add("WARN", "api:tts", "POST /api/tts — 文本为空，拒绝请求");
        return error_response(400, "INVALID_REQUEST", "合成文本不能为空");
    }
    json result = build_mock_tts_result(text);
    g_log_ring.add("INFO", "api:tts",
                   "POST /api/tts — 模拟合成生成占位音频: " +
                       result["audio_url"].as_string());
    return json_response(200, result);
}

/// GET /api/logs —— 获取后端日志记录
network::http::response handle_logs(const network::http::request& req) {
    std::vector<std::string> levels;
    for (const auto& kv : req.query_params) {
        if (kv.first == "level") {
            std::istringstream iss(kv.second);
            std::string item;
            while (std::getline(iss, item, ',')) {
                if (!item.empty()) levels.push_back(item);
            }
        }
    }
    auto logs = g_log_ring.filter(levels);
    json arr(json::array_type{});
    for (size_t i = 0; i < logs.size(); ++i) {
        json item(json::object_type{});
        item["timestamp"] = logs[i].timestamp;
        item["ts"] = static_cast<double>(logs[i].ts);
        item["level"] = logs[i].level;
        item["source"] = logs[i].source;
        item["message"] = logs[i].message;
        arr[i] = std::move(item);
    }
    json result(json::object_type{});
    result["logs"] = std::move(arr);
    result["total"] = static_cast<double>(logs.size());
    // 不在此记录“GET /api/logs”本身——否则每次轮询都会向日志环自加一条 DEBUG 噪音，污染实时日志
    return json_response(200, result);
}

/// 返回当前已累积的工具原始输出行数（供 GET /api/train_models 增量拉取）
size_t log_count() {
    std::lock_guard<std::mutex> lock(g_training.mtx);
    return g_training.raw_lines.size();
}

/// POST /api/train_models —— 提交训练任务（互斥，同一时间仅一个任务）
network::http::response handle_train_models(const network::http::request& req) {
    json body = parse_request_body(req);
    bool busy = false;
    {
        std::lock_guard<std::mutex> lock(g_training.mtx);
        busy = g_training.running;
    }
    if (busy) {
        json err(json::object_type{});
        err["error"] = true;
        err["code"] = "TRAIN_BUSY";
        err["message"] = "已有训练任务正在执行，请等待其完成";
        return json_response(409, err);
    }
    if (!start_training_task(body)) {
        return error_response(409, "TRAIN_UNAVAILABLE",
                              "训练工具不可用、损坏或已有任务在执行");
    }
    json resp(json::object_type{});
    {
        std::lock_guard<std::mutex> lock(g_training.mtx);
        resp["task_id"] = g_training.task_id;
        resp["status"] = "started";
        resp["model"] = body["model_name"].is_string() ? body["model_name"].as_string() : "mlp";
        resp["model_category"] =
            body["model_category"].is_string() ? body["model_category"].as_string() : "auto";
    }
    g_log_ring.add("INFO", "api:train",
                   "POST /api/train_models — 训练任务 #" +
                       std::to_string(resp["task_id"].as_int()) + " 已提交");
    return json_response(200, resp);
}

/// GET /api/train_models —— 实时获取训练原始输出 + 结构化当前状态
network::http::response handle_train_models_log(const network::http::request& req) {
    json logs(json::array_type{});
    json current(json::object_type{});
    bool running;
    int task_id;
    int since = 0;
    for (const auto& kv : req.query_params) {
        if (kv.first == "since") since = std::atoi(kv.second.c_str());
    }
    {
        std::lock_guard<std::mutex> lock(g_training.mtx);
        size_t start = static_cast<size_t>(std::max(0, since));
        if (start < g_training.raw_lines.size()) {
            for (size_t i = start; i < g_training.raw_lines.size(); ++i) {
                logs[static_cast<size_t>(logs.size())] = g_training.raw_lines[i];
            }
        }
        if (g_training.current.is_object()) current = g_training.current;
        running = g_training.running;
        task_id = g_training.task_id;
    }
    json result(json::object_type{});
    result["running"] = running;
    result["task_id"] = task_id;
    result["logs"] = std::move(logs);
    result["current"] = std::move(current);
    result["next_since"] = static_cast<double>(log_count());
    return json_response(200, result);
}

/// GET / 或 /index.html —— 返回主页 main.html
network::http::response handle_index(const network::http::request& /*req*/) {
    fs::path html_path = get_resource_path("main.html");
    return file_response(html_path, "text/html; charset=utf-8");
}

/// GET /res/* —— 返回 res/ 目录下其他静态资源
network::http::response handle_static(const network::http::request& req) {
    std::string rel;
    if (req.url_.size() > 5) rel = req.url_.substr(5);  // 跳过 "/res/"
    if (rel.empty() || rel.find("..") != std::string::npos)
        return error_response(404, "INVALID_PATH", "非法资源路径");
    fs::path target = get_resource_path(rel);
    if (!fs::exists(target) || !fs::is_regular_file(target))
        return error_response(404, "FILE_NOT_FOUND", "资源不存在: " + rel);
    return file_response(target, mime_from_ext(target.extension().string()));
}

/// GET /audio/* —— 返回 TTS 生成的占位音频文件
network::http::response handle_audio(const network::http::request& req) {
    std::string rel;
    if (req.url_.size() > 7) rel = req.url_.substr(7);  // 跳过 "/audio/"
    if (rel.empty() || rel.find("..") != std::string::npos)
        return error_response(404, "INVALID_PATH", "非法音频路径");
    fs::path target = get_exe_dir() / "res" / "audio" / rel;
    if (!fs::exists(target) || !fs::is_regular_file(target))
        return error_response(404, "FILE_NOT_FOUND", "音频文件不存在: " + rel);
    return file_response(target, mime_from_ext(target.extension().string()));
}

/// OPTIONS * —— 处理浏览器 CORS 预检请求
network::http::response handle_options(const network::http::request& /*req*/) {
    network::http::response resp;
    resp.status_code = 204;
    resp.reason_phrase = "No Content";
    resp.headers["Access-Control-Allow-Origin"] = "*";
    resp.headers["Access-Control-Allow-Methods"] = "GET, POST, OPTIONS";
    resp.headers["Access-Control-Allow-Headers"] = "Content-Type";
    return resp;
}

// ==================== Vision 真实检测端点 ====================

/// 从工具结果 JSON 构造 API detect 响应体
json build_vision_detect_response(int task_id, const json& tool_result) {
    json resp(json::object_type{});
    resp["task_id"] = std::to_string(task_id);

    json dets(json::array_type{});
    const auto& det_arr = tool_result["detections"];
    if (det_arr.is_array()) {
        const auto& arr = det_arr.as_array();
        for (size_t i = 0; i < arr.size(); ++i) {
            const auto& d = arr[i];
            json o(json::object_type{});
            o["id"] = static_cast<double>(i + 1);
            o["class"] = d["class"].is_string() ? d["class"].as_string() : "";
            o["confidence"] = d["confidence"].is_number() ? d["confidence"].as_number() : 0.0;
            json bbox(json::array_type{});
            const auto& b = d["bbox"];
            if (b.is_array()) {
                const auto& ba = b.as_array();
                for (size_t k = 0; k < ba.size() && k < 4; ++k)
                    bbox[static_cast<size_t>(bbox.size())] =
                        ba[k].is_number() ? ba[k].as_number() : 0.0;
            }
            o["bbox"] = std::move(bbox);
            dets[static_cast<size_t>(dets.size())] = std::move(o);
        }
    }
    resp["detections"] = std::move(dets);

    resp["inference_time_ms"] = tool_result["time_ms"].is_number()
        ? tool_result["time_ms"].as_number() : 0.0;
    // 标注图（工具未启用 OpenCV 时为空串，前端据此跳过显示）
    std::string annot = tool_result["image"].is_string()
        ? tool_result["image"].as_string() : std::string();
    resp["annotated_image"] = annot;
    resp["stdout_truncated"] = false;
    return resp;
}

/// POST /api/vision/model —— 加载模型（启动/切换常驻 vision 进程）
network::http::response handle_vision_model(const network::http::request& req) {
    json body = parse_request_body(req);
    std::string model_path = body["model_path"].is_string() ? body["model_path"].as_string() : "";
    if (model_path.empty()) {
        return error_response(400, "INVALID_MODEL_PATH", "模型路径为空");
    }
    std::string model_name = fs::path(model_path).stem().string();
    if (model_name.empty()) {
        return error_response(400, "INVALID_MODEL_PATH", "无法从模型路径解析模型名称: " + model_path);
    }
    // 校验模型目录存在：<ai_cli>/tools/res/models/<模型名>/
    fs::path models_dir = get_exe_dir() / "tools" / "res" / "models" / model_name;
    if (!fs::exists(models_dir) || !fs::is_directory(models_dir)) {
        return error_response(400, "INVALID_MODEL_PATH",
                              "模型目录不存在: " + models_dir.string());
    }
    std::string device = body["device"].is_string() ? body["device"].as_string() : "cpu";
    double conf = body["confidence"].is_number() ? body["confidence"].as_number() : 0.5;
    auto t0 = std::chrono::steady_clock::now();
    if (!start_vision(model_name, device, conf)) {
        g_log_ring.add("ERROR", "api:vision", "模型加载失败: " + model_name);
        return error_response(500, "MODEL_LOAD_FAILED", "vision 模型加载失败");
    }
    auto t1 = std::chrono::steady_clock::now();
    double load_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
    json ok(json::object_type{});
    ok["status"] = "loaded";
    ok["model_id"] = model_name;
    ok["device"] = device;
    ok["load_time_ms"] = load_ms;
    g_log_ring.add("INFO", "api:vision", "模型已加载: " + model_name + " device=" + device);
    return json_response(200, ok);
}

/// POST /api/vision/detect —— 提交图像检测（同步返回）
network::http::response handle_vision_detect(const network::http::request& req) {
    json body = parse_request_body(req);
    if (vision_current_model().empty()) {
        return error_response(409, "MODEL_NOT_LOADED",
                              "尚未加载模型，请先调用 POST /api/vision/model");
    }
    std::string image_b64 = body["image"].is_string() ? body["image"].as_string() : "";
    if (image_b64.empty()) {
        return error_response(400, "INVALID_IMAGE", "缺少图像 base64");
    }
    json result;
    std::vector<std::string> raw;
    std::string err;
    int tid = submit_vision_detect(image_b64, result, raw, err);
    if (tid < 0) {
        g_log_ring.add("WARN", "api:vision", "检测失败: " + err);
        return error_response(500, "INFERENCE_FAILED", err.empty() ? "检测失败" : err);
    }
    auto resp = build_vision_detect_response(tid, result);
    g_log_ring.add("INFO", "api:vision", "POST /api/vision/detect — 完成 (task #" +
                                             std::to_string(tid) + ")");
    return json_response(200, resp);
}

/// GET /api/vision/result/{task_id} —— 查询检测结果
network::http::response handle_vision_result(const network::http::request& req) {
    std::string rest;
    if (req.url_.size() > std::string("/api/vision/result/").size())
        rest = req.url_.substr(std::string("/api/vision/result/").size());
    int task_id = std::atoi(rest.c_str());
    json result;
    std::vector<std::string> raw;
    if (rest.empty() || task_id <= 0 || !get_vision_task(task_id, result, raw)) {
        return error_response(404, "TASK_NOT_FOUND", "任务不存在或已过期: " + rest);
    }
    auto resp = build_vision_detect_response(task_id, result);
    resp["status"] = "completed";
    resp["error"] = std::string("");
    return json_response(200, resp);
}

/// GET /api/vision/stdout/{task_id} —— 获取该次推理的原始 stdout
network::http::response handle_vision_stdout(const network::http::request& req) {
    std::string rest;
    if (req.url_.size() > std::string("/api/vision/stdout/").size())
        rest = req.url_.substr(std::string("/api/vision/stdout/").size());
    int task_id = std::atoi(rest.c_str());
    json result;
    std::vector<std::string> raw;
    if (rest.empty() || task_id <= 0 || !get_vision_task(task_id, result, raw)) {
        return error_response(404, "TASK_NOT_FOUND", "任务不存在或已过期: " + rest);
    }
    std::string text;
    for (const auto& line : raw) text += line + "\n";
    network::http::response resp;
    resp.status_code = 200;
    resp.reason_phrase = "OK";
    resp.headers["Content-Type"] = "text/plain; charset=utf-8";
    resp.headers["Access-Control-Allow-Origin"] = "*";
    resp.body = text;
    return resp;
}

}  // namespace

// ==================== 服务端入口 ====================

int run_server(uint16_t port) {
    g_start_time = std::chrono::system_clock::now();
    LOG_INFO("ai-cli 后端模式启动，监听端口: {}", port);

    // 关闭 MES 级别过滤：使 _log(DEBUG) 级别日志得以输出（默认被过滤），
    // 否则后台日志页看不到调试级别明细
    MES::set_log_enable(true);

    // 注册日志输出回调：所有 LOG_* 都会镜像写入环形缓冲区供 /api/logs 查询
    MES::set_output_callback([](MES::print_type type, const std::string& msg) {
        g_log_ring.add(LogRing::level_str(type), "log", msg);
    });
    g_log_ring.add("INFO", "server", "ai-cli 后端启动，日志系统就绪");

    // 检查资源文件
    fs::path html_path = get_resource_path("main.html");
    if (!fs::exists(html_path)) {
        LOG_ERROR("资源文件不存在: {}", html_path.string());
        return 1;
    }
    LOG_INFO("资源目录: {}", get_exe_dir().string());

    // 配置 HTTP 服务器（0.0.0.0 避免 localhost 解析为 ::1 失败）
    network::api::http_server_config srv_config;
    srv_config.host = "0.0.0.0";
    srv_config.port = port;
    srv_config.server_name = "ai-cli/1.0";

    network::api::http_server server(srv_config);

    // 静态资源路由
    server.get("/", handle_index);
    server.get("/index.html", handle_index);
    server.get("/res/", handle_static, network::api::route_match_type::prefix);
    server.get("/audio/", handle_audio, network::api::route_match_type::prefix);

    // API 路由
    server.get("/api/status", handle_status);
    server.get("/api/sysinfo", handle_sysinfo);
    server.post("/api/vision", handle_vision);
    // Vision 目标检测（Model 加载 + Detect + Result + Stdout 四个端点）
    server.post("/api/vision/model", handle_vision_model);
    server.post("/api/vision/detect", handle_vision_detect);
    server.get("/api/vision/result/", handle_vision_result, network::api::route_match_type::prefix);
    server.get("/api/vision/stdout/", handle_vision_stdout, network::api::route_match_type::prefix);
    server.post("/api/chat", handle_chat);
    server.post("/api/tts", handle_tts);
    server.get("/api/logs", handle_logs);

    // 训练任务路由（POST=提交，GET=取训练日志，同一路径）
    server.post("/api/train_models", handle_train_models);
    server.get("/api/train_models", handle_train_models_log);

    // CORS 预检
    server.route("*", network::http::method::options, handle_options,
                 network::api::route_match_type::prefix);

    // 关闭接口
    server.post("/shutdown",
                [&server](const network::http::request&) -> network::http::response {
                    LOG_INFO("收到关闭指令，正在停止服务器...");
                    g_running = false;
                    network::http::response resp;
                    resp.status_code = 200;
                    resp.reason_phrase = "OK";
                    resp.headers["Content-Type"] = "text/plain";
                    resp.body = "shutdown";
                    return resp;
                });

    // 启动服务器
    if (!server.start()) {
        LOG_ERROR("HTTP 服务器启动失败");
        return 1;
    }

    // 启动系统性能采集（服务端侧定时采集缓存，前端轮询取回）
    sysinfo_start_collector();

    LOG_INFO("HTTP 服务器已启动: http://127.0.0.1:{}/", port);
    LOG_INFO("状态查询: GET http://127.0.0.1:{}/api/status", port);
    LOG_INFO("系统信息: GET http://127.0.0.1:{}/api/sysinfo", port);
    LOG_INFO("关闭接口: POST http://127.0.0.1:{}/shutdown", port);
    LOG_INFO("按 Ctrl+C 停止服务器");

    while (g_running) {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }

    stop_vision();  // 关闭前优雅停止常驻 vision 进程

    LOG_INFO("正在关闭服务器...");
    server.stop();
    sysinfo_stop_collector();
    LOG_INFO("服务器已停止");
    return 0;
}

}  // namespace app