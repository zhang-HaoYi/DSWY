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
#include <fstream>
#include <iomanip>
#include <iostream>
#include <map>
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

// 终端 UI（前端交互界面重构）
#include "UI/Terminal/terminal_ui.h"
#include "UI/Terminal/control/interactive_menu.h"
#include "UI/Terminal/control/text_input.h"
#include "UI/Terminal/control/widgets.h"
#include "UI/Terminal/control/container.h"
#include "UI/Terminal/control/console_output.h"
#include "UI/Terminal/control/popup_menu.h"

// 通信模块：执行系统命令获取硬件占用信息（Windows PowerShell / Linux）
#include "communication/shell.hpp"

namespace fs = std::filesystem;
using json = parser::json::json_value;

// ==================== 平台相关头文件 ====================

#ifdef _WIN32
#include <windows.h>
#include <conio.h>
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

// ==================== 训练任务管理 ====================

/// 训练任务状态（线程安全），供 POST /tools/train_models 与 GET /tools/train_models_log 访问
struct TrainingState {
    std::mutex mtx;
    bool running = false;
    int task_id = 0;
    std::string model_name;
    std::vector<json> history;
    json current;
    json last_start;
    std::string config_path;             ///< 临时配置文件路径（训练结束后清理）
};

/// 全局训练状态
static TrainingState g_training;

/// 训练进程句柄（需在后台存活，故以共享指针保存在全局）
static std::shared_ptr<comm::ProcessPipe> g_train_pipe;

/// 平台可执行文件后缀
static std::string exe_suffix() {
#ifdef _WIN32
    return ".exe";
#else
    return "";
#endif
}

/// 定位 tools 目录下训练工具的可执行文件路径
static fs::path get_training_tool_path() {
    return get_exe_dir() / "tools" / ("train_models" + exe_suffix());
}

/// 去除首尾空白字符
static std::string trim_text(const std::string& s) {
    size_t b = s.find_first_not_of(" \t\r\n");
    if (b == std::string::npos) return "";
    size_t e = s.find_last_not_of(" \t\r\n");
    return s.substr(b, e - b + 1);
}

/// 解析服务端可解析的训练日志行：`[train][事件] {json}`
/// 返回 false 表示该行不是结构化训练日志（直接忽略）
static bool parse_train_line(const std::string& line, std::string& event, json& data) {
    const std::string tag = "[train][";
    size_t p = line.find(tag);
    if (p == std::string::npos) return false;

    size_t ev_start = p + tag.size();
    size_t ev_end = line.find(']', ev_start);
    if (ev_end == std::string::npos) return false;
    event = line.substr(ev_start, ev_end - ev_start);

    size_t brace = line.find('{', ev_end);
    if (brace == std::string::npos) return false;

    json parsed = json::parse(line.substr(brace));
    if (parsed.is_null() || !parsed.is_object()) return false;
    data = std::move(parsed);
    return true;
}

// ==================== 库内输出解析（[PID] |LEVEL| 格式） ====================
// 训练工具的绝大部分日志由库内 AI 模块(MES)直接输出到 stdout，
// 格式统一为 `[进程PID] |级别| 正文`，例如：
//   [46708] |INF|===== YOLOv8 网络结构 =====
//   [46708] |INF|Epoch 1/20 | batch 1/1 | Loss 24.23 (...) | 1.0s | lr 0.0005
// 服务端需逐行解析这些内容并写入 g_training，供前端 UI 实时消费。

/// 当前是否正在解析 YOLOv8 网络结构块（跨行状态）
static bool g_in_net_block = false;

/// 剥离库日志前缀 `[PID] |LEVEL| `；若匹配则返回正文并填充级别
static bool strip_lib_log_prefix(const std::string& line, std::string& level,
                                 std::string& body) {
    if (line.empty() || line[0] != '[') return false;
    size_t close = line.find(']');
    if (close == std::string::npos) return false;
    size_t bar1 = line.find('|', close);
    if (bar1 == std::string::npos) return false;
    size_t lv_start = bar1 + 1;
    size_t lv_end = line.find('|', lv_start);
    if (lv_end == std::string::npos) return false;
    level = trim_text(line.substr(lv_start, lv_end - lv_start));
    if (level.empty()) return false;
    // 仅处理库内 INF/LOG/WAR/ERR 级别；正文为 '| ' 之后的部分
    body = trim_text(line.substr(lv_end + 1));
    return true;
}

/// 解析网络结构块的单行：`输入:`/`类别数:`/`层数:`/`参数量:`/`[i] Conv (from: -1)`
static void parse_net_block_line(const std::string& t, json& net) {
    // 以冒号分隔的键值对
    size_t colon = t.find(':');
    if (colon != std::string::npos) {
        std::string key = trim_text(t.substr(0, colon));
        std::string val = trim_text(t.substr(colon + 1));
        if (key == "输入")       net["input"] = val;
        else if (key == "类别数") net["classes"] = std::atoi(val.c_str());
        else if (key == "层数")   net["layers_count"] = std::atoi(val.c_str());
        else if (key == "参数量") net["params"] = static_cast<double>(std::atoll(val.c_str()));
        return;
    }
    // 层级列表：[i] 名称 (from: 层)
    if (!t.empty() && t[0] == '[') {
        json& layers = net["layers"];
        layers[layers.size()] = t;   // 下标赋值自动扩容追加
    }
}

/// 解析训练起始信息的单行（"开始训练"块内的键值对）
static void parse_start_block_line(const std::string& t, json& cfg) {
    // 轮数/批次/学习率
    if (t.find("轮数") != std::string::npos && t.find("批次") != std::string::npos) {
        // 轮数: 20, 批次: 16, 学习率: 0.010000
        auto kv_of = [&](const std::string& key) -> std::string {
            size_t p = t.find(key);
            if (p == std::string::npos) return "";
            size_t v = t.find(':', p);
            if (v == std::string::npos) return "";
            size_t comma = t.find(',', v);
            return trim_text(t.substr(v + 1, comma == std::string::npos ? std::string::npos : comma - v - 1));
        };
        cfg["epochs"]  = std::atoi(kv_of("轮数").c_str());
        cfg["batch_size"] = std::atoi(kv_of("批次").c_str());
        std::string lr = kv_of("学习率");
        if (!lr.empty()) cfg["learning_rate"] = std::atof(lr.c_str());
        return;
    }
    // 其余单值键：`键: 值`
    size_t colon = t.find(':');
    if (colon == std::string::npos) return;
    std::string key = trim_text(t.substr(0, colon));
    std::string val = trim_text(t.substr(colon + 1));
    // 优先用语义化键名存储
    if (key == "LR方案")       cfg["lr_scheme"] = val;
    else if (key == "梯度裁剪")  cfg["grad_clip_norm"] = val;
    else if (key == "后处理")    cfg["postprocess"] = val;
    else if (key == "样本数")    cfg["max_samples"] = std::atoi(val.c_str());
    else if (key == "验证间隔")  cfg["validation_freq"] = val;
    else if (key == "输出目录")  cfg["output_dir"] = val;
    else if (key == "GEMM 后端") cfg["gemm_backend"] = val;
    else if (key == "并行度")    cfg["parallelism"] = val;
}

/// 解析单条 Epoch 行，返回是否成功；成功时写入 provided 快照 json
/// 格式：Epoch 1/20 | batch 1/1 | Loss 24.233665 (box=... x=... ) | 1.0s | lr 0.000500
static bool parse_epoch_line(const std::string& t, json& snap) {
    // Epoch X/Y
    size_t ep = t.find("Epoch ");
    if (ep == std::string::npos) return false;
    int epoch = 0, total = 0;
    if (std::sscanf(t.c_str() + ep, "Epoch %d/%d", &epoch, &total) != 2) return false;
    snap["epoch"] = epoch;               // 1 基
    snap["total_epochs"] = total;
    if (total > 0)
        snap["progress_percent"] = static_cast<int>((static_cast<double>(epoch) / total) * 100.0);

    // batch a/b
    size_t bm = t.find("batch ");
    if (bm != std::string::npos) {
        int b = 0, bt = 0;
        if (std::sscanf(t.c_str() + bm, "batch %d/%d", &b, &bt) == 2) {
            snap["batch"] = b;
            snap["total_batches"] = (bt > 0 ? bt : 1);
            if (bt > 0)
                snap["batch_progress_percent"] =
                    static_cast<int>((static_cast<double>(b) / bt) * 100.0);
        }
    }

    // Loss 数值
    size_t lm = t.find("Loss ");
    if (lm != std::string::npos) {
        double loss = 0.0;
        if (std::sscanf(t.c_str() + lm, "Loss %lf", &loss) == 1)
            snap["loss"] = loss;
        // 括号内的分项损失
        size_t lb = t.find('(', lm);
        size_t rb = t.rfind(')', lm);
        if (lb != std::string::npos && rb != std::string::npos && rb > lb) {
            json comp(json::object_type{});
            std::istringstream iss(t.substr(lb + 1, rb - lb - 1));
            std::string item;
            while (iss >> item) {
                size_t eq = item.find('=');
                if (eq != std::string::npos)
                    comp[item.substr(0, eq)] = std::atof(item.substr(eq + 1).c_str());
            }
            snap["loss_components"] = std::move(comp);
        }
    }

    // lr 数值
    size_t lr = t.find("lr ");
    if (lr != std::string::npos) {
        double v = 0.0;
        if (std::sscanf(t.c_str() + lr, "lr %lf", &v) == 1)
            snap["lr"] = v;
    }
    return true;
}

/// 解析验证行：[已完成 10/20 轮] val_loss: 13.788260  耗时: 0.23s
static bool parse_validation_line(const std::string& t, json& snap) {
    if (t.find("已完成") == std::string::npos) return false;
    int epoch = 0, total = 0;
    size_t p = t.find("已完成 ");
    if (p == std::string::npos) return false;
    if (std::sscanf(t.c_str() + p, "已完成 %d/%d", &epoch, &total) != 2) return false;
    snap["epoch"] = epoch;
    snap["total_epochs"] = total ? total : epoch;
    if (total > 0)
        snap["progress_percent"] = static_cast<int>((static_cast<double>(epoch) / total) * 100.0);

    size_t vl = t.find("val_loss:");
    if (vl != std::string::npos) {
        double val = 0.0;
        if (std::sscanf(t.c_str() + vl, "val_loss: %lf", &val) == 1)
            snap["val_loss"] = val;
    }
    size_t tm = t.find("耗时:");
    if (tm != std::string::npos) {
        double sec = 0.0;
        if (std::sscanf(t.c_str() + tm, "耗时: %lf", &sec) == 1)
            snap["val_time_s"] = sec;
    }
    return true;
}

/// 解析库内一行 `[PID] |LEVEL| 正文`，并入训练状态
static void handle_library_output_line(const std::string& line) {
    std::string level, body;
    if (!strip_lib_log_prefix(line, level, body)) return;
    if (body.empty()) return;

    std::lock_guard<std::mutex> lock(g_training.mtx);

    json& cur = g_training.current;
    if (!cur.is_object()) cur = json(json::object_type{});
    if (cur["status"].is_string() == false) cur["status"] = "running";

    // —— 网络结构块（跨行） ——
    if (body.find("YOLOv8 网络结构") != std::string::npos) {
        g_in_net_block = true;
        if (!cur["network"].is_object()) cur["network"] = json(json::object_type{});
        if (!cur["network"]["layers"].is_array()) cur["network"]["layers"] = json(json::array_type{});
        return;
    }
    if (g_in_net_block) {
        // 结束分隔线 ====... ====
        if (body.find("=====") != std::string::npos) { g_in_net_block = false; return; }
        if (cur["network"].is_object())
            parse_net_block_line(body, cur["network"]);
        return;
    }

    // —— 开始训练块：建立 config 子对象 ——
    if (body.find("开始训练") != std::string::npos) {
        if (!cur["config"].is_object()) cur["config"] = json(json::object_type{});
        // 模型网络名称（若结构化 start 未设置）
        if (!cur["model"].is_string() && g_training.model_name.empty() == false)
            cur["model"] = g_training.model_name;
        return;
    }
    if (cur["config"].is_object() && body.find("Epoch ") != std::string::npos) {
        // epoch 行可能在 config 设置后出现，交给下方统一解析，避免提前返回
    }

    // —— 单条关键点日志 ——
    if (body.find("缓存命中，直接加载已转换数据集") != std::string::npos) {
        cur["dataset_status"] = body;
        return;
    }
    if (body.find("COCO 加载完成") != std::string::npos) {
        cur["coco_status"] = body;
        return;
    }
    if (body.find("模型保存格式") != std::string::npos) {
        cur["save_format"] = body;
        return;
    }
    if (body.find("调度器已初始化") != std::string::npos) {
        cur["scheduler_status"] = body;
        return;
    }

    // —— epoch / 验证 行 ——
    json snap(json::object_type{});
    if (parse_epoch_line(body, snap)) {
        // 记录到历史，并更新 current 实时字段
        if (snap["loss"].is_number()) cur["loss"] = snap["loss"];
        if (snap["loss_components"].is_object()) cur["loss_components"] = snap["loss_components"];
        if (snap["lr"].is_number()) cur["lr"] = snap["lr"];
        for (const char* k : {"epoch", "total_epochs", "progress_percent",
                              "batch", "total_batches", "batch_progress_percent"}) {
            if (snap[k].is_number()) cur[k] = snap[k];
        }
        // 历史快照：附加当前损失分项供 UI 可选用
        if (!cur["model"].is_string() && !g_training.model_name.empty())
            snap["model"] = g_training.model_name;
        g_training.history.push_back(std::move(snap));
        return;
    }
    if (parse_validation_line(body, snap)) {
        for (const char* k : {"epoch", "total_epochs", "progress_percent",
                              "val_loss", "val_time_s"}) {
            if (snap[k].is_number()) cur[k] = snap[k];
        }
        cur["status"] = "validating";
        g_training.history.push_back(std::move(snap));
        return;
    }

    // —— "开始训练"块内的参数行（需在 epoch 解析之后，避免误判） ——
    if (cur["config"].is_object()) {
        parse_start_block_line(body, cur["config"]);
    }
}

/// 处理一条结构化训练输出：解析并入状态库（含字段依赖派生）
/// 字段依赖示例：
///   - progress_percent 依赖 epoch / total_epochs
///   - best_accuracy     依赖历史各轮 accuracy 的最大值
static void handle_train_output_line(const std::string& line) {
    std::string event;
    json data;
    // 优先解析结构化 `[train][事件] {json}`；否则回退解析库内 `[PID] |LEVEL|` 输出
    if (!parse_train_line(line, event, data)) {
        handle_library_output_line(line);
        return;
    }

    std::lock_guard<std::mutex> lock(g_training.mtx);

    if (event == "start") {
        // 记录开始信息，重置历史
        g_training.history.clear();
        g_training.model_name =
            (data["model"].is_string()) ? data["model"].as_string() : "";
        g_training.last_start = data;
        g_training.current = data;
        return;
    }

    if (event == "epoch") {
        // 派生字段：进度百分比（依赖 epoch/total_epochs）
        int epoch = data["epoch"].is_number() ? data["epoch"].as_int() : 0;
        int total = data["total_epochs"].is_number() ? data["total_epochs"].as_int() : 1;
        if (total > 0) {
            data["progress_percent"] =
                static_cast<int>((static_cast<double>(epoch + 1) / total) * 100.0);
        }
        data["epoch_index_1based"] = epoch + 1;

        // 派生字段：最佳准确率（依赖历史）
        int best = 0;
        if (g_training.current["best_accuracy"].is_number()) {
            best = g_training.current["best_accuracy"].as_int();
        }
        int acc = data["accuracy"].is_number() ? data["accuracy"].as_int() : 0;
        best = std::max(best, acc);
        data["best_accuracy"] = best;

        g_training.history.push_back(data);
        // 更新实时状态中与 epoch 相关的子段
        g_training.current["epoch"] = epoch;
        g_training.current["total_epochs"] = total;
        g_training.current["loss"] = data["loss"];
        g_training.current["accuracy"] = acc;
        g_training.current["best_accuracy"] = best;
        g_training.current["progress_percent"] = data["progress_percent"];
        g_training.current["lr"] = data["lr"];
        return;
    }

    if (event == "done") {
        // 训练成功结束（tools 进程自身保持运行，由退出回调统一收尾）
        if (data["best_accuracy"].is_number()) {
            g_training.current["best_accuracy"] = data["best_accuracy"].as_int();
        }
        g_training.current["status"] = data["status"].is_string() ? data["status"].as_string() : "done";
        g_training.history.push_back(data);
        return;
    }

    if (event == "error") {
        g_training.current["status"] = "error";
        g_training.current["message"] =
            data["message"].is_string() ? data["message"].as_string() : "未知错误";
        g_training.history.push_back(data);
        return;
    }
}

/// 训练进程输出回调（实时解析）
static void handle_train_output(const std::string& output) {
    // 输出可能为多行，逐行解析
    std::istringstream iss(output);
    std::string line;
    while (std::getline(iss, line)) {
        handle_train_output_line(line);
    }
}

/// 训练进程退出回调（释放互斥锁 + 清理临时配置文件）
static void on_train_exit(unsigned long /*exit_code*/) {
    {
        std::lock_guard<std::mutex> lock(g_training.mtx);
        g_training.running = false;
        if (g_training.current.is_object()) {
            g_training.current["status"] = "finished";
        }
        g_training.history.push_back(g_training.current);
        // 清理临时配置文件
        if (!g_training.config_path.empty()) {
            std::error_code ec;
            std::filesystem::remove(g_training.config_path, ec);
            g_training.config_path.clear();
        }
    }
    g_train_pipe.reset();
    g_log_ring.add("INFO", "train", "训练进程已退出");
}

/// 提交训练任务；互斥机制保证同一时间只有一个训练任务
/// 返回 true 表示成功启动，false 表示已有任务在运行或工具缺失
static bool start_training_task(const json& config) {
    std::lock_guard<std::mutex> lock(g_training.mtx);
    if (g_training.running) return false;

    fs::path tool_path = get_training_tool_path();
    if (!fs::exists(tool_path) || !fs::is_regular_file(tool_path)) {
        g_log_ring.add("ERROR", "train",
                       "训练工具不存在: " + tool_path.string());
        return false;
    }

    // 从配置构建命令行参数（全部使用默认值兜底）
    auto str_opt = [&](const char* key, const std::string& def) -> std::string {
        return (config.is_object() && config[key].is_string()) ? config[key].as_string() : def;
    };
    auto int_opt = [&](const char* key, int def) -> int {
        return (config.is_object() && config[key].is_number()) ? config[key].as_int() : def;
    };
    auto dbl_opt = [&](const char* key, double def) -> double {
        return (config.is_object() && config[key].is_number()) ? config[key].as_number() : def;
    };

    // 写临时配置文件到 tools 目录（用相对路径传参，绕过 Windows Unicode 传参问题）
    auto tools_dir = get_exe_dir() / "tools";
    auto config_path = tools_dir / ("train_config_" + std::to_string(g_training.task_id) + ".json");
    {
        std::ofstream ofs(config_path, std::ios::binary);
        ofs << config.serialize();
        ofs.close();
    }

    // 用相对路径传参（工作目录设为 tools/，train_models 从相对路径读取配置）
    std::string config_rel = "train_config_" + std::to_string(g_training.task_id) + ".json";
    std::vector<std::string> args;
    args.push_back("--config");
    args.push_back(config_rel);

    // 创建并启动进程（工作目录设为 tools/，使 train_models 的相对路径正确解析）
    auto pipe = std::make_shared<comm::ProcessPipe>();
    pipe->init(tool_path.string(), args, tools_dir.string());
    pipe->set_output_callback(handle_train_output);
    pipe->set_exit_callback(on_train_exit);

    auto res = pipe->start();
    if (!res.ok()) {
        g_train_pipe.reset();
        g_log_ring.add("ERROR", "train",
                       "启动训练进程失败: " + res.error_string());
        return false;
    }

    ++g_training.task_id;
    g_training.running = true;
    g_training.history.clear();
    g_training.current = json(json::object_type{});
    g_training.current["task_id"] = g_training.task_id;
    g_training.current["status"] = "running";
    g_training.config_path = config_path.string();
    g_train_pipe = pipe;

    g_log_ring.add("INFO", "train", "训练任务 #" + std::to_string(g_training.task_id) +
                   " 已启动: " + tool_path.string());
    return true;
}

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

/// POST /tools/train_models —— 提交训练任务，互斥保证同一时间仅一个任务
/// 请求体：{"model_name":"mlp","model_category":"mlp","epochs":20,"batch_size":8,"learning_rate":0.01,
///          "hidden_size":16,"samples":200}
static size_t log_count();
static network::http::response handle_train_models(const network::http::request& req) {
    json body = parse_request_body(req);

    // 互斥检查（双检：先快速判断，实际启动时再在锁内最终校验）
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
        resp["model_category"] = body["model_category"].is_string() ? body["model_category"].as_string() : "auto";
    }
    g_log_ring.add("INFO", "api:train",
                   "POST /tools/train_models — 训练任务 #" +
                       std::to_string(resp["task_id"].as_int()) + " 已提交");
    return json_response(200, resp);
}

/// GET /tools/train_models_log —— 实时获取训练结构化状态（前端轮询广播）
/// 查询参数：?since=N 可选，仅返回 since 之后的新纪录
static network::http::response handle_train_models_log(const network::http::request& req) {
    json logs(json::array_type{});
    json current(json::object_type{});
    int since = 0;
    for (const auto& kv : req.query_params) {
        if (kv.first == "since") {
            since = std::atoi(kv.second.c_str());
        }
    }

    {
        std::lock_guard<std::mutex> lock(g_training.mtx);
        size_t start = static_cast<size_t>(std::max(0, since));
        if (start < g_training.history.size()) {
            for (size_t i = start; i < g_training.history.size(); ++i) {
                logs[static_cast<size_t>(logs.size())] = g_training.history[i];
            }
        }
        if (g_training.current.is_object()) {
            current = g_training.current;
        }
    }

    json result(json::object_type{});
    result["running"] = g_training.running;
    result["task_id"] = g_training.task_id;
    result["logs"] = std::move(logs);
    result["current"] = std::move(current);
    result["next_since"] = static_cast<double>(log_count());
    return json_response(200, result);
}

/// 返回当前已解析训练日志条数（供 /tools/train_models_log 增量拉取）
static size_t log_count() {
    std::lock_guard<std::mutex> lock(g_training.mtx);
    return g_training.history.size();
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

    // ==================== 训练任务路由 ====================
    server.post("/tools/train_models", handle_train_models);
    server.get("/tools/train_models_log", handle_train_models_log);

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

/// 在浏览器中打开 ai-cli Web 界面
static void frontend_open_browser(uint16_t port) {
    std::string url = "http://127.0.0.1:" + std::to_string(port) + "/";
#ifdef _WIN32
    std::system(("start \"\" " + url).c_str());
#else
    std::system(("xdg-open " + url + " 2>/dev/null || open " + url + " 2>/dev/null").c_str());
#endif
}

/// 向后端发送关闭指令（退出前端时默认调用，常驻模式不调用）
static void frontend_send_shutdown(uint16_t port) {
    LOG_INFO("正在关闭后端...");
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
}

/// 终端是否有按键输入（用于监听训练日志时提前结束）
static bool terminal_key_pressed() {
#ifdef _WIN32
    return _kbhit() != 0;
#else
    return false;
#endif
}

/// 通过 /tools/train_models 提交训练配置（列表式参数编辑）
static void frontend_send_train(uint16_t port) {
    // 所有可配置参数（键 → 默认值）
    // 注意：num_classes 由模型 yaml / 数据集内涵决定，无需用户配置，故不在此列出
    std::map<std::string, std::string> params = {
        {"model_name",      "mlp"},
        {"model_category",  "auto"},
        {"device",          "rhi-gl"},
        {"epochs",          "50"},
        {"batch_size",      "16"},
        {"learning_rate",   "0.01"},
        {"dataset_path",    "res/datasets/puss-anime.ndjson"},
        {"yaml_path",       "res/yaml/yolov8.yaml"},
        {"max_samples",     "0"},
        {"warmup_epochs",   "0"},
        {"cosine_annealing","true"},
        {"grad_clip_norm",  "100"},
        {"conf_threshold",  "0.25"},
        {"iou_threshold",   "0.45"},
        {"max_detections",  "300"},
        {"validation_freq", "5"},
        {"val_images",      "0"},
        {"model_format",    "auto"},
    };

    // 从持久化文件加载上次配置
    fs::path config_file = get_exe_dir() / "res" / "train_models.config";
    if (fs::exists(config_file)) {
        auto read_result = file::read_text(config_file);
        if (read_result.ok()) {
            json saved = json::parse(read_result.value());
            if (saved.is_object()) {
                const auto& obj = saved.as_object();
                for (auto& [key, val] : params) {
                    auto it = obj.find(key);
                    // 仅用持久化的非空字符串覆盖默认值：历史配置中的空值
                    // （如旧版 dataset_path）不得顶掉当前版本新加入的默认值
                    if (it != obj.end() && it->second.is_string() &&
                        !it->second.as_string().empty()) {
                        val = it->second.as_string();
                    }
                }
            }
        }
    }

    // 参数显示标签
    auto param_label = [](const std::string& key, const std::string& val) -> std::string {
        if (val.empty()) return key + " = (空)";
        return key + " = " + val;
    };

    // ===== 原生控件参数编辑页（terminal_panel + label 行 + button + popup_menu） =====
    // 参数行用 terminal_label 渲染，支持鼠标悬停高亮、点击行直接编辑、滚轮滚动；
    // 底部两个 terminal_button 支持鼠标点击直接触发「开始训练 / 返回主菜单」；
    // device 等枚举参数用 terminal_popup_menu 弹出可选值，其余参数用 input_text 模态输入。

    // 参数有序键数组（保持 map 的字典序，用于上下导航）
    std::vector<std::string> keys;
    keys.reserve(params.size());
    for (const auto& [k, v] : params) keys.push_back(k);

    auto& ui_man = ui::terminal::terminal_ui_manager::instance();
    ui_man.enable_raw_mode();
    int term_w = ui_man.get_terminal_width();
    int term_h = ui_man.get_terminal_height();
    ui::terminal::canvas cvs(term_w, term_h);

    // ---- 原生控件构建 ----
    // 注意：子控件须用 shared_ptr 统一持有同一实例（panel 的 add_child 只存指针不复制），
    // 否则后续 set_bounds/set_text 只改局部副本，panel 渲染的是拷贝对象 → 空白
    std::vector<std::shared_ptr<ui::terminal::terminal_label>> rows;
    rows.reserve(keys.size());
    for (size_t i = 0; i < keys.size(); ++i)
        rows.push_back(std::make_shared<ui::terminal::terminal_label>());

    auto btn_start = std::make_shared<ui::terminal::terminal_button>();
    auto btn_back  = std::make_shared<ui::terminal::terminal_button>();

    ui::terminal::terminal_panel panel;
    panel.set_title("训练参数配置");
    for (auto& r : rows) panel.add_child(r);
    panel.add_child(btn_start);
    panel.add_child(btn_back);

    ui::terminal::terminal_popup_menu device_popup;    // device 参数弹窗

    // 编辑指定参数行（device 弹菜单，其余模态输入框）
    auto edit_param = [&](int idx) {
        const std::string& key = keys[idx];
        if (key == "device") {
            const std::vector<std::string> options = {"cpu", "rhi-gl", "rhi-dx"};
            device_popup.clear_items();
            for (const auto& opt : options) {
                device_popup.add_item(opt, [&, keyv = key, val = opt]() { params[keyv] = val; });
            }
            // 让弹窗选中项对齐当前值
            int cur = 0;
            for (size_t oi = 0; oi < options.size(); ++oi)
                if (params[key] == options[oi]) { cur = (int)oi; break; }
            device_popup.set_selected_index(cur);
            device_popup.show((std::max)(1, term_w / 2 - 8), (std::max)(2, term_h / 2 - 3));
        } else {
            std::string new_val = ui::terminal::input_text("编辑 " + key, params[key]);
            if (!new_val.empty()) params[key] = new_val;
        }
    };

    int focus = 0;         // 键盘选中行（keys.size() 表示底部「开始训练」虚拟项）
    int hover = -1;        // 鼠标悬停行（临时高亮，不改变选中）
    int top = 0;           // 可见窗口起点（滚轮滚动）
    bool start_training = false;
    bool back_requested = false;

    btn_start->set_on_click([&]() { start_training = true; });
    btn_back->set_on_click([&]() { back_requested = true; });

    // 帧间隔（驱动按钮/进度动画）
    auto frame_start = std::chrono::steady_clock::now();

    while (g_running && !start_training && !back_requested) {
        // 终端尺寸检测：变化则重建画布
        if (ui_man.check_terminal_resize() ||
            term_w != ui_man.get_terminal_width() || term_h != ui_man.get_terminal_height()) {
            term_w = ui_man.get_terminal_width();
            term_h = ui_man.get_terminal_height();
            cvs = ui::terminal::canvas(term_w, term_h);
            std::cout << "\033[2J\033[H" << std::flush;
        }

        auto frame_end = std::chrono::steady_clock::now();
        int delta_ms = (int)std::chrono::duration_cast<std::chrono::milliseconds>(
                                 frame_end - frame_start).count();
        frame_start = frame_end;

        cvs.clear();

        // ---- 布局：仿主页面风格，用 content_rect 定位，按钮固定在中下部（不贴底） ----
        // 面板铺满全屏（含边框）；参数列表位于上半区，两个操作按钮固定于 3/5 高度处，
        // 使其始终可见且不被终端底部裁剪遮挡
        panel.set_bounds({0, 0, term_w, term_h});
        const auto content = panel.content_rect();              // 扣除边框的内容区
        const int list_top = content.y + 1;                     // 首个参数行（标题下方）
        const int btn_y    = (std::max)(list_top + 2,
                                        content.y + (content.height * 3) / 5);
        const int vis      = (std::max)(1, btn_y - list_top - 1);  // 参数可见行数（按钮前留空一行）
        // 滚动窗口：保证 focus 可见
        if (focus < top) top = focus;
        if (focus >= top + vis) top = focus - vis + 1;
        top = (std::clamp)(top, 0, (std::max)(0, (int)keys.size() - vis));

        const int max_w = (std::max)(1, content.width - 2);
        for (int i = 0; i < (int)keys.size(); ++i) {
            auto& lbl = rows[i];
            if (i < top || i >= top + vis) { lbl->set_visible(false); continue; }
            lbl->set_visible(true);
            lbl->set_bounds({content.x + 1, list_top + (i - top), max_w, 1});
            std::string text = param_label(keys[i], params[keys[i]]);
            if ((int)text.size() > max_w) text.resize(max_w);
            lbl->set_text(text);
            // 高亮：键盘选中(focus)或鼠标悬停(hover)
            if (i == focus || i == hover) {
                lbl->set_background_color(ui::terminal::colors::opencode::accent);
                lbl->set_text_color(ui::terminal::colors::opencode::bg);
            } else {
                lbl->set_background_color(ui::terminal::terminal_color::default_color());
                lbl->set_text_color(ui::terminal::colors::opencode::fg);
            }
        }

        // 操作按钮：固定于中下部（btn_y / btn_y+1），始终可见
        // 注意：文字勿加 ▶/● 等双宽或 Emoji 字符——控制台字体下 draw_button
        // 按字符宽度裁剪会导致整行异常消失（此前 "▶ 开始训练" 那行不可见）
        btn_start->set_bounds({content.x + 1, btn_y,     max_w, 1});
        btn_back ->set_bounds({content.x + 1, btn_y + 1, max_w, 1});
        btn_start->set_text("[ 开始训练 ]");
        btn_back ->set_text("[ 返回主菜单 ]");

        // 更新动画（按钮按下补间）并渲染
        panel.update(delta_ms);
        panel.render(cvs);
        // 若 device 弹窗打开，叠加绘制在最上层
        if (device_popup.is_showing()) device_popup.render(cvs);

        cvs.render_at(0, 0);

        // ---- 非阻塞输入分发（键盘 + 鼠标悬停/点击/滚轮） ----
        auto ev = ui_man.poll_event_nowait();
        if (ev.type == ui::terminal::input_event::kind::key) {
            int k = ev.key;
            if (device_popup.is_showing()) {
                // 弹窗优先消费按键（上下选择 / 回车确认 / Esc 关闭）
                device_popup.handle_key(k);
            } else if (k == ui::terminal::key::up) {
                --focus; if (focus < 0) focus = (int)keys.size();
            } else if (k == ui::terminal::key::down) {
                ++focus; if (focus > (int)keys.size()) focus = 0;
            } else if (k == '\r' || k == '\n') {
                if (focus == (int)keys.size()) { btn_start->trigger(); break; }
                else edit_param(focus);
            } else if (k == '\x1b') {
                // Esc：返回主菜单（放弃改动）
                back_requested = true;
                break;
            }
        } else if (ev.type == ui::terminal::input_event::kind::mouse) {
            const auto& m = ev.mouse;
            if (device_popup.is_showing()) {
                // 弹窗优先消费鼠标（点击选中项 / 滚轮滚动）
                bool pressed = (m.type == ui::terminal::terminal_mouse_event::kind::press);
                device_popup.handle_mouse(m.x, m.y, pressed);
            } else if (m.type == ui::terminal::terminal_mouse_event::kind::move) {
                // 悬停：命中参数行 → 临时高亮（不改变选中）
                hover = -1;
                if (m.y >= list_top && m.y < list_top + vis) {
                    int idx = top + (m.y - list_top);
                    if (idx >= 0 && idx < (int)keys.size()) hover = idx;
                }
            } else if (m.type == ui::terminal::terminal_mouse_event::kind::press &&
                       m.button == 1) {
                // 左键点击：命中参数行 → 立即编辑；命中操作按钮 → 直接触发
                if (m.y >= list_top && m.y < list_top + vis) {
                    int idx = top + (m.y - list_top);
                    if (idx >= 0 && idx < (int)keys.size()) {
                        focus = idx;
                        edit_param(idx);       // 点击行直接编辑（不再先选后回车）
                    }
                } else if (m.y == btn_y) {
                    btn_start->trigger();  // 点击「开始训练」
                    break;
                } else if (m.y == btn_y + 1) {
                    btn_back->trigger();   // 点击「返回主菜单」
                    break;
                }
            } else if (m.type == ui::terminal::terminal_mouse_event::kind::wheel) {
                // 滚轮滚动：向上滚动窗口
                int dy = (m.wheel_delta > 0) ? -1 : 1;
                top = (std::clamp)(top + dy, 0, (std::max)(0, (int)keys.size() - vis));
                focus = (std::clamp)(focus, top, (std::min)(top + vis - 1, (int)keys.size()));
            }
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }

    ui_man.disable_raw_mode();
    ui_man.show_cursor();
    if (!start_training) return;

    // 映射特殊值
    if (params["model_category"] == "yolo") params["model_category"] = "yolov8";

    // 保存当前配置到持久化文件
    json save_json(json::object_type{});
    for (const auto& [key, val] : params) {
        save_json[key] = val;
    }
    fs::path save_dir = get_exe_dir() / "res";
    file::mkdir(save_dir, true);
    fs::path save_path = save_dir / "train_models.config";
    file::write_text(save_path, save_json.serialize());

    // 构建 JSON body
    json body(json::object_type{});
    for (const auto& [key, val] : params) {
        if (val.empty()) continue;
        // 数值类型字段
        if (key == "epochs" || key == "batch_size" ||
            key == "max_samples" || key == "warmup_epochs" || key == "max_detections" ||
            key == "validation_freq" || key == "val_images" || key == "img_size") {
            body[key] = std::atoi(val.c_str());
        } else if (key == "learning_rate" || key == "grad_clip_norm" ||
                   key == "conf_threshold" || key == "iou_threshold") {
            body[key] = std::atof(val.c_str());
        } else if (key == "cosine_annealing") {
            body[key] = (val == "true" || val == "1");
        } else {
            body[key] = val;
        }
    }

    try {
        network::api::http_client_config config;
        config.base_url = "http://127.0.0.1:" + std::to_string(port);
        config.connect_timeout_ms = 5000;
        network::api::http_client client(config);
        auto resp = client.post("/tools/train_models", body.serialize(), "application/json");
        LOG_INFO("POST /tools/train_models 状态码: {}", resp.status_code);
        std::cout << "服务端响应: " << resp.body << "\n";
        if (resp.status_code == 409) {
            std::cout << "提示: 已有训练任务在执行，请稍后再试。\n";
        }
    } catch (const std::exception& e) {
        LOG_ERROR("提交训练任务异常: {}", e.what());
    }

    std::cout << "按回车返回菜单..."; std::cout.flush();
    std::string dummy;
    std::getline(std::cin, dummy);
}

// ==================== 训练状态与日志页（四象限终端 UI） ====================
// 布局：
//   左上 —— 系统资源：CPU / 内存 / 显卡占用 / 显卡显存（comm::shell 执行系统命令获取）
//   右侧 —— 网络与进度：网络名称、网络大小、batch 与 epoch 两条进度条（来自 /tools/train_models_log）
//   底部 —— 实时日志：terminal_console_output 滚动展示解析后的训练日志

/// 系统硬件信息快照（后台采集线程写入，UI 线程读取）
struct SysInfo {
    std::atomic<bool> valid{false};
    std::atomic<float> cpu{0.0f};              // CPU 使用率 %
    std::atomic<float> mem_used_mb{0.0f};      // 内存已用 MB
    std::atomic<float> mem_total_mb{0.0f};     // 内存总量 MB
    std::atomic<float> gpu{0.0f};              // 显卡利用率 %
    std::atomic<float> gpu_mem_used_mb{0.0f};  // 显存已用 MB
    std::atomic<float> gpu_mem_total_mb{0.0f}; // 显存总量 MB
};
static SysInfo g_sys;

/// 后台采集到的训练日志文本缓存（线程安全，UI 帧读取后清空）
static std::mutex g_log_view_mtx;
static std::vector<std::string> g_log_view_lines;

/// 执行单次系统信息采集（Windows PowerShell / Linux 命令）
static void sysinfo_poll() {
#ifdef _WIN32
    try {
        // CPU 使用率：Win32_Processor.LoadPercentage（多核平均）
        std::string cpu = comm::shell(
            "powershell -NoProfile -Command \"(Get-CimInstance Win32_Processor).LoadPercentage\"");
        g_sys.cpu = static_cast<float>(std::atof(trim_text(cpu).c_str()));
    } catch (...) {}
    try {
        // 内存：TotalVisibleMemorySize / FreePhysicalMemory（单位 KB → MB）
        // 注意：comm::shell 外层已是 powershell.exe /c "..."，命令内不得再嵌套转义双引号，
        // 否则两层引号冲突致 PowerShell 语法错误、输出为空（曾导致 0/0）。
        // 用单引号包裹脚本避免 $ 变量被外层展开。
        std::string mem = comm::shell(
            "powershell -NoProfile -Command "
            "'(Get-CimInstance Win32_OperatingSystem) | ForEach-Object { "
            "[int]($_.TotalVisibleMemorySize/1024); "
            "[int](($_.TotalVisibleMemorySize-$_.FreePhysicalMemory)/1024) }'");
        std::istringstream iss(mem);
        std::string a, b;
        iss >> a >> b;
        g_sys.mem_total_mb = static_cast<float>(std::atof(a.c_str()));
        g_sys.mem_used_mb = static_cast<float>(std::atof(b.c_str()));
    } catch (...) {}
#else
    try {
        // Linux 内存：free -m（单位 MB），Mem: 行第 2/3 列为总量/已用
        std::string mem = comm::shell("free -m");
        std::istringstream iss(mem);
        std::string l;
        while (std::getline(iss, l)) {
            if (l.rfind("Mem:", 0) == 0) {
                std::istringstream ls(l.substr(4));
                std::string tag, t, u;
                ls >> tag >> t >> u;
                g_sys.mem_total_mb = static_cast<float>(std::atof(t.c_str()));
                g_sys.mem_used_mb = static_cast<float>(std::atof(u.c_str()));
                break;
            }
        }
    } catch (...) {}
#endif

    // 显卡信息：多卡加权汇总（NVIDIA / AMD / 虚拟适配器均适用）
    // 不再依赖 nvidia-smi 位于 PATH——其在 DriverStore 的哈希目录下，直接调用会失败。
    // 改为用 PowerShell 在常见位置定位 nvidia-smi.exe 完整路径后调用；找不到时回退到
    // Win32_VideoController 汇总物理显卡。多张物理卡时逐行累加利用率并求和显存。
    float gpu_u = 0.0f, gpu_mu = 0.0f, gpu_mt = 0.0f;
    int gpu_count = 0;
    try {
        // 注意：comm::shell 外层已是 powershell.exe /c "..."，命令内若出现双引号会与外壳
        // 引号冲突致 PowerShell 语法错误、输出为空。故 kSmi 与显存调用一律不含双引号，
        // 仅用单引号字符串 / 变量拼接构造带空格路径。探测优先级：NVSMI → System32，
        // 均找不到再在 DriverStore 哈希目录内按文件名递归搜索 nvidia-smi.exe。
        static const char* kSmi =
            "$cands=@("
            "'C:\\Program Files\\NVIDIA Corporation\\NVSMI\\nvidia-smi.exe',"
            "'C:\\Windows\\System32\\nvidia-smi.exe'"
            ");"
            "$found='';"
            "$cands | ForEach-Object { if (!$found -and (Test-Path $_)) { $found=$_ } };"
            "if (!$found) { "
            "$d=Get-ChildItem -Path 'C:\\Windows\\System32\\DriverStore\\FileRepository' "
            "-Filter 'nvidia-smi.exe' -Recurse -ErrorAction SilentlyContinue | "
            "Select-Object -First 1; if ($d) { $found=$d.FullName } };"
            "$found";
        std::string smi_path = trim_text(comm::shell(kSmi));
        std::string gpu;
        if (!smi_path.empty())
            // 用调用运算符 & 以单引号包裹含空格的完整路径再执行，避免被外层引号拆解
            gpu = comm::shell("& '" + smi_path + "' --query-gpu=utilization.gpu,memory.used,memory.total "
                "--format=csv,noheader,nounits");
        if (trim_text(gpu).empty()) {
            // 无可执行 nvidia-smi → 回退 CIM 探测物理显卡，仅汇总显存
            std::string cim = comm::shell(
                "Get-CimInstance Win32_VideoController | "
                "Where-Object { $_.Name -notmatch 'Virtual|Remote|Basic Display|Microsoft' } | "
                "ForEach-Object { [int]($_.AdapterRAM/1048576) }");
            std::istringstream ciss(cim);
            std::string n;
            while (std::getline(ciss, n)) {
                size_t v = std::strtoul(trim_text(n).c_str(), nullptr, 10);
                gpu_mt += static_cast<float>(v);
            }
            gpu_count = gpu_mt > 0 ? 1 : 0;
        } else {
            std::istringstream iss(gpu);
            std::string line;
            while (std::getline(iss, line)) {
                if (trim_text(line).empty()) continue;
                // 形如：65, 1536, 8192（每张卡一行）
                float u = 0, mu = 0, mt = 0;
                if (std::sscanf(line.c_str(), "%f, %f, %f", &u, &mu, &mt) == 3) {
                    gpu_u += u;
                    gpu_mu += mu;
                    gpu_mt += mt;
                    ++gpu_count;
                }
            }
        }
    } catch (...) {}
    // 多卡时取利用率均值，显存求和
    g_sys.gpu = gpu_count > 0 ? gpu_u / gpu_count : 0.0f;
    g_sys.gpu_mem_used_mb = gpu_mu;
    g_sys.gpu_mem_total_mb = gpu_mt;
    g_sys.valid = true;
}

/// 单次轮询 /tools/train_models_log 拉取日志文本并入缓存（线程池工作线程执行）
static void log_poll_once(uint16_t port, int& since) {
    try {
        network::api::http_client_config config;
        config.base_url = "http://127.0.0.1:" + std::to_string(port);
        config.connect_timeout_ms = 1500;
        config.read_timeout_ms = 1500;
        network::api::http_client client(config);
        std::string q = "/tools/train_models_log?since=" + std::to_string(since);
        auto resp = client.get(q);
        if (resp.is_success()) {
            json r = json::parse(resp.body);
            if (!r.is_null() && r["logs"].is_array()) {
                std::lock_guard<std::mutex> lk(g_log_view_mtx);
                const auto& arr = r["logs"].as_array();
                for (const auto& lg : arr) {
                    g_log_view_lines.push_back(lg.serialize());
                }
                // 限制缓存行数，避免无限增长
                if (g_log_view_lines.size() > 500) {
                    g_log_view_lines.erase(g_log_view_lines.begin(),
                                           g_log_view_lines.begin() +
                                               (g_log_view_lines.size() - 500));
                }
            }
            int next = r["next_since"].is_number() ? r["next_since"].as_int() : since;
            since = std::max(since, next);
        }
    } catch (...) {
        // 网络异常时忽略，下一轮继续
    }
}

/// 通过 GET /tools/train_models_log + 系统命令，渲染全屏"训练状态与日志"页
static void frontend_view_logs(uint16_t port) {
    auto& ui_man = ui::terminal::terminal_ui_manager::instance();
    ui_man.enable_raw_mode();

    // 后台采集改用库内线程池：系统信息采集与日志轮询均提交为工作线程，
    // 主渲染线程只负责实时渲染与输入分发，避免独立 std::thread 占用线程。
    // AI CLI 主线程已 thread::get_pool().init()（见 main），此处直接复用。
    auto& pool = thread::get_pool();
    std::atomic<bool> sys_info_busy{false};
    std::atomic<bool> log_poll_busy{false};
    std::atomic<int> poll_since{0};
    auto last_info_at = std::chrono::steady_clock::now();
    auto last_poll_at = std::chrono::steady_clock::now();

    // 画布与控件（跨帧差异渲染；终端 resize 时重建）
    int term_w = ui_man.get_terminal_width();
    int term_h = ui_man.get_terminal_height();
    ui::terminal::canvas cvs(term_w, term_h);

    // 系统信息面板（左上）
    // 注意：子控件须用 shared_ptr 统一持有同一实例（add_child 只持有指针不复制），
    // 否则后续 set_bounds/set_text 只改局部副本，panel 渲染的是拷贝对象 → 空白
    ui::terminal::terminal_panel sys_panel;
    sys_panel.set_title("系统资源");
    auto sys_cpu  = std::make_shared<ui::terminal::terminal_label>();
    auto sys_mem  = std::make_shared<ui::terminal::terminal_label>();
    auto sys_gpu  = std::make_shared<ui::terminal::terminal_label>();
    auto sys_vram = std::make_shared<ui::terminal::terminal_label>();
    sys_panel.add_child(sys_cpu);
    sys_panel.add_child(sys_mem);
    sys_panel.add_child(sys_gpu);
    sys_panel.add_child(sys_vram);

    // 网络与进度面板（右上）
    ui::terminal::terminal_panel net_panel;
    net_panel.set_title("网络与训练进度");
    auto net_name  = std::make_shared<ui::terminal::terminal_label>();
    auto net_size  = std::make_shared<ui::terminal::terminal_label>();
    auto bar_epoch = std::make_shared<ui::terminal::terminal_progress_bar>();
    auto bar_batch = std::make_shared<ui::terminal::terminal_progress_bar>();
    net_panel.add_child(net_name);
    net_panel.add_child(net_size);
    net_panel.add_child(bar_epoch);
    net_panel.add_child(bar_batch);

    // 实时日志面板（底部）
    ui::terminal::terminal_panel log_panel;
    log_panel.set_title("实时日志");
    auto log_cv = std::make_shared<ui::terminal::terminal_console_output>();
    log_cv->set_max_lines(800);
    log_cv->set_auto_scroll(true);
    log_cv->set_show_line_numbers(false);
    log_panel.add_child(log_cv);

    auto frame_start = std::chrono::steady_clock::now();
    bool exit = false;
    while (g_running && !exit) {
        // 终端尺寸检测：变化则重建画布并清屏
        if (ui_man.check_terminal_resize() ||
            term_w != ui_man.get_terminal_width() || term_h != ui_man.get_terminal_height()) {
            term_w = ui_man.get_terminal_width();
            term_h = ui_man.get_terminal_height();
            cvs = ui::terminal::canvas(term_w, term_h);
            std::cout << "\033[2J\033[H" << std::flush;
        }

        // 帧间隔
        auto frame_end = std::chrono::steady_clock::now();
        int delta_ms = static_cast<int>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                            frame_end - frame_start).count());
        frame_start = frame_end;

        // —— 布局：重设各面板及子控件 bounds ——
        int pW = term_w, pH = term_h;
        int leftW = pW / 2;
        int topH = (pH * 3) / 5;
        sys_panel.set_bounds({0, 0, leftW, topH});
        net_panel.set_bounds({leftW, 0, pW - leftW, topH});
        log_panel.set_bounds({0, topH, pW, pH - topH});

        // 系统面板子控件（标题 + 4 行信息）
        auto sys_content = sys_panel.content_rect();
        int sy = sys_content.y + 1, sx = sys_content.x + 2;
        int lab_w = sys_content.width - 4;
        sys_cpu ->set_bounds({sx, sy,     lab_w, 1});
        sys_mem ->set_bounds({sx, sy + 1, lab_w, 1});
        sys_gpu ->set_bounds({sx, sy + 2, lab_w, 1});
        sys_vram->set_bounds({sx, sy + 3, lab_w, 1});

        // 网络面板子控件（网络名称/大小 + 两条进度条）
        auto net_content = net_panel.content_rect();
        int ny = net_content.y + 1, nx = net_content.x + 2;
        int lab_nw = net_content.width - 4;
        net_name ->set_bounds({nx, ny,     lab_nw, 1});
        net_size ->set_bounds({nx, ny + 1, lab_nw, 1});
        bar_epoch->set_bounds({nx, ny + 2, lab_nw, 1});
        bar_batch->set_bounds({nx, ny + 3, lab_nw, 1});

        // 日志面板子控件
        auto log_content = log_panel.content_rect();
        log_cv->set_bounds({log_content.x + 1, log_content.y + 1,
                           log_content.width - 2, log_content.height - 2});

        // —— 从共享状态刷新文本 ——
        // 系统信息
        {
            char buf[160];
            std::snprintf(buf, sizeof(buf), "CPU: %.0f%%", g_sys.cpu.load());
            sys_cpu->set_text(buf);
            float mu = g_sys.mem_used_mb.load(), mt = g_sys.mem_total_mb.load();
            std::snprintf(buf, sizeof(buf), "内存: %.0f MB / %.0f MB (%.0f%%)",
                          mu, mt, mt > 0 ? mu / mt * 100.0f : 0.0f);
            sys_mem->set_text(buf);
            std::snprintf(buf, sizeof(buf), "显卡占用: %.0f%%", g_sys.gpu.load());
            sys_gpu->set_text(buf);
            float gu = g_sys.gpu_mem_used_mb.load(), gt = g_sys.gpu_mem_total_mb.load();
            std::snprintf(buf, sizeof(buf), "显存: %.0f MB / %.0f MB", gu, gt);
            sys_vram->set_text(buf);
        }
        // 网络名称 / 大小 / 进度条（读自 g_training）
        net_name->set_text("网络名称: -");
        net_size->set_text("网络大小: -");
        float epoch_f = 0.0f, batch_f = 0.0f;
        {
            std::lock_guard<std::mutex> lock(g_training.mtx);
            const json& cur = g_training.current;
            if (cur.is_object()) {
                if (cur["model"].is_string())
                    net_name->set_text("网络名称: " + cur["model"].as_string());
                if (cur["network"].is_object()) {
                    const json& net = cur["network"];
                    std::string sz = "网络大小: -";
                    if (net["params"].is_number()) {
                        long long p = static_cast<long long>(net["params"].as_number());
                        char b[64];
                        std::snprintf(b, sizeof(b), "网络大小: %lld 参数量", p);
                        sz = b;
                    }
                    if (net["layers_count"].is_number()) {
                        sz += "  层数: " + std::to_string(net["layers_count"].as_int());
                    }
                    net_size->set_text(sz);
                }
                if (cur["progress_percent"].is_number())
                    epoch_f = std::max(0.0f, std::min(1.0f,
                             static_cast<float>(cur["progress_percent"].as_int()) / 100.0f));
                if (cur["batch_progress_percent"].is_number())
                    batch_f = std::max(0.0f, std::min(1.0f,
                             static_cast<float>(cur["batch_progress_percent"].as_int()) / 100.0f));
            }
        }
        bar_epoch->set_progress(epoch_f);
        bar_batch->set_progress(batch_f);

        // 日志缓存 → 追加到 console
        {
            std::vector<std::string> pending;
            {
                std::lock_guard<std::mutex> lk(g_log_view_mtx);
                pending.swap(g_log_view_lines);
            }
            for (const auto& ln : pending)
                log_cv->append(ln);
        }

        // —— 更新动画并渲染 ——
        sys_panel.update(delta_ms);
        net_panel.update(delta_ms);
        log_panel.update(delta_ms);

        cvs.clear();
        sys_panel.render(cvs);
        net_panel.render(cvs);
        log_panel.render(cvs);
        // 顶部提示栏
        int w = (std::max)(0, term_w - 20);
        cvs.draw_text((std::max)(0, term_w - w) / 2, 0,
                      "Esc 退出监控", ui::terminal::colors::opencode::dim);
        cvs.render_at(0, 0);

        // —— 非阻塞处理输入 ——
        auto ev = ui_man.poll_event_nowait();
        if (ev.type == ui::terminal::input_event::kind::key) {
            if (ev.key == '\x1b' || ev.key == 'q' || ev.key == 'Q') exit = true;
        }

        // —— 实时提交采集任务到线程池（系统信息 1s / 日志轮询 500ms） ——
        // 用 busy 标志防止上一任务未完成时重复堆积；同一次采集未结束则顺延到下一帧
        auto now_c = std::chrono::steady_clock::now();
        if (now_c - last_info_at >= std::chrono::milliseconds(1000) && !sys_info_busy.exchange(true)) {
            last_info_at = now_c;
            pool.submit_lightweight([&sys_info_busy]() {
                sysinfo_poll();
                sys_info_busy = false;
            });
        }
        if (now_c - last_poll_at >= std::chrono::milliseconds(500) && !log_poll_busy.exchange(true)) {
            last_poll_at = now_c;
            pool.submit_lightweight([&log_poll_busy, &poll_since, port]() {
                int since = poll_since.load();
                log_poll_once(port, since);
                poll_since.store(since);
                log_poll_busy = false;
            });
        }

        std::this_thread::sleep_for(std::chrono::milliseconds(30));
    }

    // 收尾：等待在途采集任务完成，再恢复终端模式（避免后台线程写入已废弃buf）
    while (sys_info_busy.load() || log_poll_busy.load())
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    ui_man.disable_raw_mode();
    ui_man.show_cursor();
}

/// 主界面新增功能（视觉检测 / LLM 对话 / TTS 合成）的占位入口
/// 当前阶段仅提示尚未实现，后续迭代再接入真实子界面与后端 API
static void frontend_mock_placeholder(const std::string& name) {
    std::cout << "\n===== " << name << " =====\n";
    std::cout << "该功能为规划入口，子界面将在后续迭代实现。\n";
    std::cout << "按回车返回菜单..."; std::cout.flush();
    std::string dummy;
    std::getline(std::cin, dummy);
}

/// 前端主函数：检测后端 → 拉起后端 → 终端 UI 菜单交互
/// 退出策略：默认退出时自动关闭后端，persist 为 true 时保留后端常驻
static int run_frontend(uint16_t port, bool persist) {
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

    // 5. 初始化终端 UI 并进入菜单循环
    auto& ui_man = ui::terminal::terminal_ui_manager::instance();
    ui_man.initialize({});

    bool persist_backend = persist;
    bool show_hint = true;  // 仅在需要时打印提示，避免刷屏
    while (g_running) {
        if (show_hint) {
            std::cout << "\n[ai-cli] 后端已就绪: http://127.0.0.1:" << port << "/\n"
                      << "        退出策略: " << (persist_backend ? "常驻后端" : "退出自动关闭后端") << "\n"
                      << std::flush;
            show_hint = false;
        }

        ui::interactive_menu menu;
        menu.set_title("ai-cli 控制中心");
        std::string sub = "后端端口: " + std::to_string(port) +
                          "   |   退出策略: " + (persist_backend ? "常驻后端" : "退出自动关闭后端");
        menu.set_subtitle(sub);
        menu.add_item({1, "视觉检测", "目标检测推理（子界面规划中）"});
        menu.add_item({2, "LLM 对话", "大语言模型对话（子界面规划中）"});
        menu.add_item({3, "TTS 合成", "语音合成（子界面规划中）"});
        menu.add_item({4, "查看后端状态", "检测后端是否运行"});
        menu.add_item({5, "开始模型训练", "配置训练参数并提交训练任务"});
        menu.add_item({6, "训练状态与日志", "实时监听训练进度与结构化日志"});
        menu.add_item({7, persist_backend ? "切换为：退出时关闭后端" : "切换为：常驻后端",
                       "调整退出后端的去向"});
        menu.add_item({8, "在浏览器打开", "打开 Web 界面"});
        menu.add_item({9, "退出", persist_backend ? "退出（保留后端运行）" : "关闭后端并退出"});

        auto res = menu.run();
        // 按键取消（Esc/q）视为退出
        if (res.action != ui::menu_action::selected) {
            g_running = false;
            break;
        }

        std::string dummy;
        switch (res.selected_id) {
            case 1:
                frontend_mock_placeholder("视觉检测");
                break;
            case 2:
                frontend_mock_placeholder("LLM 对话");
                break;
            case 3:
                frontend_mock_placeholder("TTS 合成");
                break;
            case 4: {
                bool alive = check_backend_alive(port);
                std::cout << "后端状态: " << (alive ? "运行中" : "未运行") << "\n";
                std::cout << "按回车返回菜单..."; std::cout.flush();
                std::getline(std::cin, dummy);
                break;
            }
            case 5:
                frontend_send_train(port);
                break;
            case 6:
                frontend_view_logs(port);
                break;
            case 7:
                persist_backend = !persist_backend;
                show_hint = true;
                break;
            case 8:
                frontend_open_browser(port);
                break;
            case 9:
            default:
                g_running = false;
                break;
        }
    }

    // 6. 退出：默认关闭后端；常驻选项下保留后端
    if (g_running == false && !persist_backend) {
        frontend_send_shutdown(port);
    }
    ui_man.shutdown();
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

    parser.add_argument("--persist")
        .set_boolean()
        .set_help("常驻后端：前端退出时保留后端进程（默认退出自动关闭后端）");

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
    bool persist = args.has("--persist");
    return run_frontend(port, persist);
}
