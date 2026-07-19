/**
 * @file main.cpp
 * @brief ai-cli 主程序入口（Phase 1：单二进制、前后端分离）
 *
 * 启动模式：
 *   ./ai_cli                        # 前端模式（默认端口 8080）
 *   ./ai_cli --server               # 后端守护进程模式
 *   ./ai_cli --server --port 9090   # 指定端口
 *   ./ai_cli --help                 # 显示帮助
 *
 * 前端职责：
 *   - 使用 http_client 探测 GET /api/status 检查后端存活
 *   - 未存活则通过 comm::ProcessPipe 拉起后端子进程并 detach
 *   - 等待服务就绪后输出访问地址
 *
 * 后端职责：
 *   - 注册 MES::set_output_callback 将日志存入线程安全环形缓冲区
 *   - 启动 network::http_server，托管 res/main.html 与 RESTful API
 *   - 所有 AI 接口（vision/chat/tts）返回模拟数据，结构与真实模块对齐
 *
 * 依赖（全部为本库模块，无第三方）：
 *   mylib_network / mylib_message / mylib_communication
 *   mylib_file / mylib_parser / mylib_thread
 */

#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <iomanip>
#include <iostream>
#include <mutex>
#include <random>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

// 本库头文件
#include "communication/process_pipe.hpp"
#include "file/file.hpp"
#include "file/path.hpp"
#include "message/print.hpp"
#include "network/api/http_client.hpp"
#include "network/api/http_server.hpp"
#include "network/core/http_request.hpp"
#include "network/core/http_response.hpp"
#include "network/core/http_types.hpp"
#include "network/network.hpp"
#include "parser/argparse/argparse.hpp"
#include "parser/json/json_value.h"
#include "thread/pool.hpp"

namespace fs = std::filesystem;
using json = parser::json::json_value;

// ==================== 平台相关头文件 ====================

#ifdef _WIN32
#include <windows.h>
#else
#include <unistd.h>
#endif

// ==================== 全局状态 ====================

/// 后端运行标志，信号处理函数置为 false 触发优雅退出
static std::atomic<bool> g_running{true};

/// 后端启动时间点（用于计算 uptime 与 started_at）
static std::chrono::system_clock::time_point g_start_time;

// ==================== 信号处理 ====================

#ifdef _WIN32
static BOOL WINAPI console_handler(DWORD signal) {
    if (signal == CTRL_C_EVENT || signal == CTRL_CLOSE_EVENT) {
        g_running = false;
        return TRUE;
    }
    return FALSE;
}
#else
static void signal_handler(int /*sig*/) {
    g_running = false;
}

/// Linux 下使用 sigaction 注册信号处理（比 signal 更可靠）
static void setup_linux_signals() {
    struct sigaction sa;
    std::memset(&sa, 0, sizeof(sa));
    sa.sa_handler = signal_handler;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = 0;
    sigaction(SIGINT, &sa, nullptr);
    sigaction(SIGTERM, &sa, nullptr);
}
#endif

// ==================== 工具函数 ====================

/// 获取当前可执行文件所在目录
static fs::path get_exe_dir() {
    return file::get_executable_path().parent_path();
}

/// 拼接资源文件绝对路径
static fs::path get_resource_path(const std::string& relative) {
    return get_exe_dir() / "res" / relative;
}

/// 获取当前进程 PID
static int get_current_pid() {
#ifdef _WIN32
    return static_cast<int>(GetCurrentProcessId());
#else
    return static_cast<int>(getpid());
#endif
}

/// 将 time_point 格式化为 ISO 8601 字符串（UTC，带毫秒）
static std::string format_iso_time(std::chrono::system_clock::time_point tp) {
    auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                  tp.time_since_epoch()) %
              1000;
    auto tt = std::chrono::system_clock::to_time_t(tp);
    std::tm tm_utc{};
#ifdef _WIN32
    gmtime_s(&tm_utc, &tt);
#else
    gmtime_r(&tt, &tm_utc);
#endif
    std::ostringstream oss;
    oss << std::put_time(&tm_utc, "%Y-%m-%dT%H:%M:%S");
    oss << '.' << std::setfill('0') << std::setw(3) << ms.count() << 'Z';
    return oss.str();
}

/// 将 time_point 格式化为本地可读字符串（日志展示用）
static std::string format_local_time(std::chrono::system_clock::time_point tp) {
    auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                  tp.time_since_epoch()) %
              1000;
    auto tt = std::chrono::system_clock::to_time_t(tp);
    std::tm tm_local{};
#ifdef _WIN32
    localtime_s(&tm_local, &tt);
#else
    localtime_r(&tt, &tm_local);
#endif
    std::ostringstream oss;
    oss << std::put_time(&tm_local, "%Y-%m-%d %H:%M:%S");
    oss << '.' << std::setfill('0') << std::setw(3) << ms.count();
    return oss.str();
}

// ==================== 内存日志环 ====================

/// 单条日志记录（字段与前端 main.html 期望对齐）
struct LogEntry {
    std::string timestamp;  ///< 可读时间字符串
    int64_t ts;             ///< 毫秒级时间戳
    std::string level;      ///< DEBUG / INFO / WARN / ERROR
    std::string source;     ///< 来源（文件:行号 或标签）
    std::string message;    ///< 日志正文
};

/// 线程安全环形日志缓冲区，最多保留 1000 条
/// 供 GET /api/logs 查询，前端轮询展示
class LogRing {
    static constexpr size_t MAX_ENTRIES = 1000;
    std::vector<LogEntry> entries_;
    mutable std::mutex mtx_;
    size_t next_ = 0;
    bool full_ = false;

public:
    /// 添加一条日志（自动填充时间戳）
    void add(const std::string& level, const std::string& source, const std::string& msg) {
        auto now = std::chrono::system_clock::now();
        LogEntry entry{
            format_local_time(now),
            std::chrono::duration_cast<std::chrono::milliseconds>(
                now.time_since_epoch())
                .count(),
            level,
            source,
            msg};
        std::lock_guard<std::mutex> lock(mtx_);
        if (entries_.size() < MAX_ENTRIES) {
            entries_.push_back(std::move(entry));
        } else {
            entries_[next_] = std::move(entry);
            next_ = (next_ + 1) % MAX_ENTRIES;
            full_ = true;
        }
    }

    /// 取出全部日志（按时间顺序）
    std::vector<LogEntry> all() const {
        std::lock_guard<std::mutex> lock(mtx_);
        if (!full_) return entries_;
        std::vector<LogEntry> result;
        result.reserve(MAX_ENTRIES);
        for (size_t i = next_; i < MAX_ENTRIES; ++i) result.push_back(entries_[i]);
        for (size_t i = 0; i < next_; ++i) result.push_back(entries_[i]);
        return result;
    }

    /// 按级别过滤日志（空列表表示不过滤）
    std::vector<LogEntry> filter(const std::vector<std::string>& levels) const {
        auto all_logs = all();
        if (levels.empty()) return all_logs;
        std::vector<LogEntry> filtered;
        filtered.reserve(all_logs.size());
        for (const auto& log : all_logs) {
            for (const auto& lv : levels) {
                // 大小写不敏感比较
                if (log.level.size() == lv.size()) {
                    bool match = true;
                    for (size_t i = 0; i < lv.size(); ++i) {
                        if (std::toupper(static_cast<unsigned char>(log.level[i])) !=
                            std::toupper(static_cast<unsigned char>(lv[i]))) {
                            match = false;
                            break;
                        }
                    }
                    if (match) {
                        filtered.push_back(log);
                        break;
                    }
                }
            }
        }
        return filtered;
    }

    /// 将 MES 日志级别枚举映射为前端期望的字符串
    static const char* level_str(MES::print_type t) {
        switch (t) {
            case MES::_inf: return "INFO";
            case MES::_log: return "DEBUG";
            case MES::_war: return "WARN";
            case MES::_err: return "ERROR";
            default: return "INFO";
        }
    }
};

/// 全局日志环实例
static LogRing g_log_ring;

// ==================== HTTP 响应辅助 ====================

/// 构造 JSON 响应（统一设置 CORS、Content-Type）
static network::http::response json_response(int code, const json& value) {
    network::http::response resp;
    resp.status_code = code;
    resp.reason_phrase = (code == 200) ? "OK"
                       : (code == 400) ? "Bad Request"
                       : (code == 404) ? "Not Found"
                       : (code == 500) ? "Internal Server Error"
                       : "Error";
    resp.headers["Content-Type"] = network::http::mime::application_json;
    resp.headers["Access-Control-Allow-Origin"] = "*";
    resp.headers["Access-Control-Allow-Methods"] = "GET, POST, OPTIONS";
    resp.headers["Access-Control-Allow-Headers"] = "Content-Type";
    resp.body = value.serialize();
    return resp;
}

/// 构造错误响应（遵循设计文档统一错误格式）
static network::http::response error_response(int code,
                                              const std::string& error_code,
                                              const std::string& message) {
    json obj(json::object_type{});
    obj["error"] = true;
    obj["code"] = error_code;
    obj["message"] = message;
    return json_response(code, obj);
}

/// 构造静态文件响应（自动推断 Content-Type）
static network::http::response file_response(const fs::path& path,
                                             const std::string& content_type) {
    auto read_result = file::read_text(path);
    if (!read_result.ok()) {
        return error_response(404, "FILE_NOT_FOUND",
                              "资源文件不存在: " + path.string());
    }
    network::http::response resp;
    resp.status_code = 200;
    resp.reason_phrase = "OK";
    resp.headers["Content-Type"] = content_type;
    resp.headers["Cache-Control"] = "no-cache";
    resp.body = std::move(read_result.value());
    return resp;
}

/// 从扩展名推断 MIME 类型（覆盖 ai_cli 用到的少量类型）
static std::string mime_from_ext(const std::string& ext) {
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

// ==================== 后端：模拟 AI 数据生成 ====================

/// 生成模拟检测结果（person + car 两个固定目标 + 随机扰动）
/// 与设计文档对齐：detections[]{id,class,confidence,bbox[4]} + inference_time
static json build_mock_vision_result(double confidence_threshold) {
    // 固定两个检测目标，置信度高于阈值，附加小幅随机扰动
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
        // 置信度保证不低于阈值，且加少量噪声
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

/// 生成模拟 LLM 对话响应
/// 规则：取最后一条 user 消息回显"你说了: {content}"，并附上估算的 token 用量
static json build_mock_chat_result(const json& messages) {
    std::string user_text;
    int prompt_tokens = 0;

    if (messages.is_array()) {
        const auto& arr = messages.as_array();
        for (const auto& msg : arr) {
            if (!msg.is_object()) continue;
            const auto& role = msg["role"];
            const auto& content = msg["content"];
            if (role.is_string() && content.is_string()) {
                // 粗略估算：每 4 字符约 1 token
                prompt_tokens += static_cast<int>(content.as_string().size() / 4) + 1;
                if (role.as_string() == "user") {
                    user_text = content.as_string();
                }
            }
        }
    }

    if (user_text.empty()) {
        user_text = "(空消息)";
    }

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

/// 生成模拟 TTS 合成结果
/// 在 ./res/audio/ 目录下生成一个空 MP3 占位文件，返回可下载链接
static json build_mock_tts_result(const std::string& text) {
    // 基于 hash 生成唯一文件名
    auto now_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                      std::chrono::system_clock::now().time_since_epoch())
                      .count();
    std::string filename = "output_" + std::to_string(now_ms) + ".mp3";

    fs::path audio_dir = get_exe_dir() / "res" / "audio";
    file::mkdir(audio_dir, true);

    fs::path audio_file = audio_dir / filename;
    // 写入最小合法 MP3 头（占位，不可播放）
    // 真实接入 AI/client TTS 后将替换为合成结果
    static const char MP3_HEADER[10] = {
        0x49, 0x44, 0x33, 0x03, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
    std::string placeholder(MP3_HEADER, sizeof(MP3_HEADER));
    // 追加文本字节长度作为伪时长信息（仅占位）
    placeholder.append(text.begin(), text.end());
    file::write_text(audio_file, placeholder);

    // 估算时长：每 5 字符约 1 秒
    double duration = std::max(1.0, text.size() / 5.0);

    json result(json::object_type{});
    result["audio_url"] = "/audio/" + filename;
    result["duration"] = static_cast<double>(static_cast<int>(duration * 10) / 10.0);
    return result;
}

// ==================== 后端：JSON 请求解析 ====================

/// 安全解析请求体为 JSON，失败返回空对象
static json parse_request_body(const network::http::request& req) {
    if (req.body.empty()) return json(json::object_type{});
    json parsed = json::parse(req.body);
    return parsed;
}

// ==================== 后端：路由处理函数 ====================

/// GET /api/status —— 返回后端运行状态与可用模块
static network::http::response handle_status(const network::http::request& /*req*/) {
    auto now = std::chrono::system_clock::now();
    int64_t uptime = std::chrono::duration_cast<std::chrono::seconds>(
                         now - g_start_time)
                         .count();

    json modules(json::array_type{});
    json m1(json::object_type{}); m1["name"] = "vision"; m1["available"] = true;
    json m2(json::object_type{}); m2["name"] = "chat";   m2["available"] = true;
    json m3(json::object_type{}); m3["name"] = "tts";    m3["available"] = true;
    modules[0] = std::move(m1);
    modules[1] = std::move(m2);
    modules[2] = std::move(m3);

    json obj(json::object_type{});
    obj["status"] = "running";
    obj["pid"] = get_current_pid();
    obj["uptime"] = static_cast<double>(uptime);
    obj["modules"] = std::move(modules);
    obj["version"] = "1.0.0";
    obj["started_at"] = format_iso_time(g_start_time);

    g_log_ring.add("INFO", "api:status", "GET /api/status — 返回后端状态");
    return json_response(200, obj);
}

/// POST /api/vision —— 本地图像目标检测（Phase 1 模拟）
/// 请求体：{"image":"base64...", "confidence":0.5}
/// 响应：{"detections":[...], "inference_time":45.2}
static network::http::response handle_vision(const network::http::request& req) {
    json body = parse_request_body(req);
    double confidence = 0.5;
    if (body.is_object()) {
        const auto& conf = body["confidence"];
        if (conf.is_number()) {
            confidence = conf.as_number();
        }
    }

    // Phase 1 模拟数据；Phase 2 将接入 AI/network YOLO
    json result = build_mock_vision_result(confidence);
    g_log_ring.add("INFO", "api:vision",
                   "POST /api/vision — 模拟检测返回 2 个目标 (confidence=" +
                       std::to_string(confidence) + ")");
    return json_response(200, result);
}

/// POST /api/chat —— 云端 LLM 对话（Phase 1 模拟）
/// 请求体：{"messages":[{"role":"user","content":"..."}]}
/// 响应：{"response":"...", "usage":{...}}
static network::http::response handle_chat(const network::http::request& req) {
    json body = parse_request_body(req);
    const auto& messages = body["messages"];
    if (!messages.is_array() || messages.size() == 0) {
        g_log_ring.add("WARN", "api:chat",
                       "POST /api/chat — 消息列表为空，拒绝请求");
        return error_response(400, "INVALID_REQUEST", "消息列表不能为空");
    }

    json result = build_mock_chat_result(messages);
    g_log_ring.add("INFO", "api:chat",
                   "POST /api/chat — 模拟对话返回回显响应");
    return json_response(200, result);
}

/// POST /api/tts —— 云端文本转语音（Phase 1 模拟）
/// 请求体：{"text":"你好", "voice":"...", "speed":1.0, "format":"mp3"}
/// 响应：{"audio_url":"/audio/output_xxx.mp3", "duration":2.3}
static network::http::response handle_tts(const network::http::request& req) {
    json body = parse_request_body(req);
    std::string text;
    if (body.is_object()) {
        const auto& t = body["text"];
        if (t.is_string()) text = t.as_string();
    }
    if (text.empty()) {
        g_log_ring.add("WARN", "api:tts",
                       "POST /api/tts — 文本为空，拒绝请求");
        return error_response(400, "INVALID_REQUEST", "合成文本不能为空");
    }

    json result = build_mock_tts_result(text);
    g_log_ring.add("INFO", "api:tts",
                   "POST /api/tts — 模拟合成生成占位音频: " +
                       result["audio_url"].as_string());
    return json_response(200, result);
}

/// GET /api/logs —— 获取后端日志记录
/// 查询参数：?level=INFO,WARN（可选，多级别用逗号分隔）
static network::http::response handle_logs(const network::http::request& req) {
    std::vector<std::string> levels;
    // query_params 是 map<string,string>
    for (const auto& kv : req.query_params) {
        if (kv.first == "level") {
            // 按逗号分割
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

    g_log_ring.add("DEBUG", "api:logs",
                   "GET /api/logs — 返回 " + std::to_string(logs.size()) + " 条日志");
    return json_response(200, result);
}

/// GET / 或 /index.html —— 返回主页 main.html
static network::http::response handle_index(const network::http::request& /*req*/) {
    fs::path html_path = get_resource_path("main.html");
    return file_response(html_path, "text/html; charset=utf-8");
}

/// GET /res/* —— 返回 res/ 目录下其他静态资源
static network::http::response handle_static(const network::http::request& req) {
    // req.url_ 形如 /res/foo.css，需剥离前导 /res/
    std::string rel;
    if (req.url_.size() > 5) {
        rel = req.url_.substr(5);  // 跳过 "/res/"
    }
    // 安全检查：禁止路径穿越
    if (rel.empty() || rel.find("..") != std::string::npos) {
        return error_response(404, "INVALID_PATH", "非法资源路径");
    }
    fs::path target = get_resource_path(rel);
    if (!fs::exists(target) || !fs::is_regular_file(target)) {
        return error_response(404, "FILE_NOT_FOUND", "资源不存在: " + rel);
    }
    return file_response(target, mime_from_ext(target.extension().string()));
}

/// GET /audio/* —— 返回 TTS 生成的占位音频文件
static network::http::response handle_audio(const network::http::request& req) {
    std::string rel;
    if (req.url_.size() > 7) {
        rel = req.url_.substr(7);  // 跳过 "/audio/"
    }
    if (rel.empty() || rel.find("..") != std::string::npos) {
        return error_response(404, "INVALID_PATH", "非法音频路径");
    }
    fs::path target = get_exe_dir() / "res" / "audio" / rel;
    if (!fs::exists(target) || !fs::is_regular_file(target)) {
        return error_response(404, "FILE_NOT_FOUND", "音频文件不存在: " + rel);
    }
    return file_response(target, mime_from_ext(target.extension().string()));
}

/// OPTIONS * —— 处理浏览器 CORS 预检请求
static network::http::response handle_options(const network::http::request& /*req*/) {
    network::http::response resp;
    resp.status_code = 204;
    resp.reason_phrase = "No Content";
    resp.headers["Access-Control-Allow-Origin"] = "*";
    resp.headers["Access-Control-Allow-Methods"] = "GET, POST, OPTIONS";
    resp.headers["Access-Control-Allow-Headers"] = "Content-Type";
    return resp;
}

// ==================== 后端主函数 ====================

static int run_server(uint16_t port) {
    g_start_time = std::chrono::system_clock::now();

    LOG_INFO("ai-cli 后端模式启动，监听端口: {}", port);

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

    // 配置 HTTP 服务器
    // 使用 0.0.0.0 而非 127.0.0.1，避免浏览器将 localhost 解析为 ::1 时连接失败
    network::api::http_server_config srv_config;
    srv_config.host = "0.0.0.0";
    srv_config.port = port;
    srv_config.server_name = "ai-cli/1.0";

    network::api::http_server server(srv_config);

    // ==================== 静态资源路由 ====================
    server.get("/", handle_index);
    server.get("/index.html", handle_index);
    server.get("/res/", handle_static, network::api::route_match_type::prefix);
    server.get("/audio/", handle_audio, network::api::route_match_type::prefix);

    // ==================== API 路由 ====================
    server.get("/api/status", handle_status);
    server.post("/api/vision", handle_vision);
    server.post("/api/chat", handle_chat);
    server.post("/api/tts", handle_tts);
    server.get("/api/logs", handle_logs);

    // ==================== CORS 预检 ====================
    server.route("*", network::http::method::options, handle_options,
                 network::api::route_match_type::prefix);

    // ==================== 关闭接口 ====================
    server.post("/shutdown", [&server](const network::http::request&) -> network::http::response {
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

    LOG_INFO("HTTP 服务器已启动: http://127.0.0.1:{}/", port);
    LOG_INFO("Web 界面: http://127.0.0.1:{}/", port);
    LOG_INFO("状态查询: GET http://127.0.0.1:{}/api/status", port);
    LOG_INFO("关闭接口: POST http://127.0.0.1:{}/shutdown", port);
    LOG_INFO("按 Ctrl+C 停止服务器");

    // 等待退出信号
    while (g_running) {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }

    LOG_INFO("正在关闭服务器...");
    server.stop();
    LOG_INFO("服务器已停止");
    return 0;
}

// ==================== 前端模式 ====================

/// 探测后端是否存活：请求 /api/status，超时 1 秒
static bool check_backend_alive(uint16_t port) {
    try {
        network::api::http_client_config config;
        config.base_url = "http://127.0.0.1:" + std::to_string(port);
        config.connect_timeout_ms = 1000;
        config.read_timeout_ms = 1000;
        network::api::http_client client(config);
        auto resp = client.get("/api/status");
        return resp.is_success();
    } catch (...) {
        return false;
    }
}

/// 前端主函数：检测后端 → 拉起后端 → 输出访问地址 → 简单控制台
static int run_frontend(uint16_t port) {
    LOG_INFO("ai-cli 前端模式启动");

    // 1. 检测后端是否已运行
    if (check_backend_alive(port)) {
        LOG_INFO("后端已在运行中");
    } else {
        // 2. 拉起后端子进程
        LOG_INFO("后端未运行，正在启动...");

        fs::path exe_path = file::get_executable_path();
        fs::path work_dir = get_exe_dir();

        comm::ProcessPipe pipe;
        pipe.init(exe_path.string(),
                  {"--server", "--port", std::to_string(port)},
                  work_dir.string());

        auto start_result = pipe.start();
        if (!start_result.ok()) {
            LOG_ERROR("启动后端进程失败: {}", start_result.error_string());
            return 1;
        }

        LOG_INFO("后端进程已启动，等待就绪...");

        // 3. 等待后端就绪（最多 5 秒，每 100ms 重试一次）
        bool backend_ready = false;
        for (int i = 0; i < 50 && g_running; ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
            if (check_backend_alive(port)) {
                LOG_INFO("后端启动成功");
                backend_ready = true;
                break;
            }
        }

        if (!backend_ready) {
            LOG_ERROR("后端启动超时");
            return 1;
        }

        // 4. 脱离后端进程，使其独立于前端运行
        pipe.detach();
        LOG_INFO("后端进程已脱离，可独立运行");
    }

    // 5. 输出访问地址与命令提示
    std::cout << "\n";
    std::cout << "==============================\n";
    std::cout << "  ai-cli 前端已就绪\n";
    std::cout << "==============================\n";
    std::cout << "\n";
    std::cout << "  浏览器访问:\n";
    std::cout << "  http://127.0.0.1:" << port << "/\n";
    std::cout << "\n";
    std::cout << "  可用命令:\n";
    std::cout << "    quit / exit / q  - 关闭后端并退出\n";
    std::cout << "    open             - 在浏览器中打开页面\n";
    std::cout << "    status           - 查看后端运行状态\n";
    std::cout << "    help             - 显示帮助\n";
    std::cout << "\n";
    std::cout << std::flush;

    // 6. 简单控制台交互
    while (g_running) {
        std::string cmd;
        std::cout << "> ";
        if (!std::getline(std::cin, cmd)) break;

        if (cmd == "quit" || cmd == "exit" || cmd == "q") {
            LOG_INFO("正在发送关闭指令...");
            try {
                network::api::http_client_config config;
                config.base_url = "http://127.0.0.1:" + std::to_string(port);
                config.connect_timeout_ms = 2000;
                network::api::http_client client(config);
                auto resp = client.post("/shutdown");
                if (resp.is_success()) {
                    LOG_INFO("关闭指令已发送");
                } else {
                    LOG_WARN("关闭指令发送失败，状态码: {}", resp.status_code);
                }
            } catch (const std::exception& e) {
                LOG_ERROR("发送关闭指令异常: {}", e.what());
            }
            break;
        } else if (cmd == "open") {
            std::string url = "http://127.0.0.1:" + std::to_string(port) + "/";
#ifdef _WIN32
            std::system(("start \"\" " + url).c_str());
#else
            std::system(("xdg-open " + url + " 2>/dev/null || open " + url + " 2>/dev/null").c_str());
#endif
        } else if (cmd == "status") {
            if (check_backend_alive(port)) {
                std::cout << "后端状态: 运行中\n";
            } else {
                std::cout << "后端状态: 未运行\n";
            }
        } else if (cmd == "help") {
            std::cout << "可用命令:\n";
            std::cout << "  quit/exit/q  - 关闭后端并退出\n";
            std::cout << "  open         - 在浏览器中打开页面\n";
            std::cout << "  status       - 查看后端状态\n";
            std::cout << "  help         - 显示帮助\n";
        } else if (!cmd.empty()) {
            std::cout << "未知命令: " << cmd << " (输入 'help' 查看帮助)\n";
        }
    }

    LOG_INFO("前端退出");
    return 0;
}

// ==================== 主函数 ====================

int main(int argc, char* argv[]) {
    // 注册信号处理
#ifdef _WIN32
    SetConsoleCtrlHandler(console_handler, TRUE);
#else
    setup_linux_signals();
#endif

    // 初始化线程池（HTTP 服务器依赖）
    thread::get_pool().init(4, false, 8);
    // 初始化网络子系统（Windows WSAStartup 等）
    network::init();

    // 解析命令行参数
    parser::argparse::ArgumentParser parser("ai_cli");
    parser.set_description("ai-cli - 统一 AI 命令行工具（前端+后端架构）");

    parser.add_argument("--server", "-s")
        .set_boolean()
        .set_help("以后端服务器模式启动");

    parser.add_argument("--port", "-p")
        .set_type<int>()
        .set_default(8080)
        .set_help("HTTP 服务端口（默认 8080）");

    parser::argparse::Args args;
    try {
        args = parser.parse_args(argc, argv);
    } catch (const std::exception& e) {
        // --help 等会抛异常退出
        std::cerr << e.what() << "\n";
        return 0;
    }

    uint16_t port = static_cast<uint16_t>(args.get_or<int>("--port", 8080));

    // 根据参数决定运行模式
    if (args.has("--server")) {
        return run_server(port);
    }
    return run_frontend(port);
}
