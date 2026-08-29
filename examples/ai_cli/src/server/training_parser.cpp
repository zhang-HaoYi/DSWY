/**
 * @file training_parser.cpp
 * @brief 表驱动训练输出解析实现（从 main.cpp 上移）
 *
 * 解析流程：
 *   1. handle_train_output(chunk)  [ProcessPipe 回调]：
 *        - 残尾跨块缓冲，按 '\n' 切出完整行
 *        - 原始行存入 g_training.raw_lines（供前端实时日志透传）
 *   2. handle_train_output_line(line)：
 *        - 优先解析结构化 `[train][事件] {json}`（start/epoch/done/error）
 *        - 否则剥离库前缀 `[PID] |LEVEL| 正文`，用当前工具的解析 map 查表路由
 */

#include "src/server/training_parser.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <mutex>
#include <sstream>

#include "src/common/log_ring.h"

namespace app {

// 全局训练状态（解析器是主要消费者，这里定义；training_ipc/server_http 经 extern 访问）
TrainingState g_training;

namespace {

// ==================== 状态与工具上下文 ====================

/// 当前活动工具名（服务端启动训练任务时设置）
std::string g_active_tool = "train_models";

/// 网络结构块跨行状态
bool g_in_net_block = false;

/// 残尾缓冲（跨 ProcessPipe 输出块积累未完成行）
std::string g_pending;

/// 保护 g_active_tool / g_pending 的互斥（ProcessPipe 读线程与 HTTP 线程并发）
std::mutex g_ctx_mtx;

// ==================== 基础工具 ====================

/// 剥离库日志前缀 `[PID] |LEVEL| `；成功返回 true，并填充级别与正文
bool strip_lib_log_prefix(const std::string& line, std::string& level,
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
    body = trim_text(line.substr(lv_end + 1));
    return true;
}

/// 解析结构化行 `[train][事件] {json}`；成功返回 true
bool parse_train_line(const std::string& line, std::string& event, json& data) {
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

/// 解析网络结构块单行：`输入:`/`类别数:`/`层数:`/`参数量:`/`[i] Conv (from: -1)`
void parse_net_block_line(const std::string& t, json& net) {
    size_t colon = t.find(':');
    if (colon != std::string::npos) {
        std::string key = trim_text(t.substr(0, colon));
        std::string val = trim_text(t.substr(colon + 1));
        if (key == "输入")            net["input"] = val;
        else if (key == "类别数")      net["classes"] = std::atoi(val.c_str());
        else if (key == "层数")        net["layers_count"] = std::atoi(val.c_str());
        else if (key == "参数量")      net["params"] = static_cast<double>(std::atoll(val.c_str()));
        return;
    }
    if (!t.empty() && t[0] == '[') {
        json& layers = net["layers"];
        layers[layers.size()] = t;  // 下标赋值自动扩容追加
    }
}

/// 解析"开始训练"块单行键值对（轮数/批次/学习率等）
void parse_start_block_line(const std::string& t, json& cfg) {
    if (t.find("轮数") != std::string::npos && t.find("批次") != std::string::npos) {
        auto kv_of = [&](const std::string& key) -> std::string {
            size_t p = t.find(key);
            if (p == std::string::npos) return "";
            size_t v = t.find(':', p);
            if (v == std::string::npos) return "";
            size_t comma = t.find(',', v);
            return trim_text(t.substr(v + 1, comma == std::string::npos ? std::string::npos
                                                                        : comma - v - 1));
        };
        cfg["epochs"]       = std::atoi(kv_of("轮数").c_str());
        cfg["batch_size"]   = std::atoi(kv_of("批次").c_str());
        std::string lr = kv_of("学习率");
        if (!lr.empty()) cfg["learning_rate"] = std::atof(lr.c_str());
        return;
    }
    size_t colon = t.find(':');
    if (colon == std::string::npos) return;
    std::string key = trim_text(t.substr(0, colon));
    std::string val = trim_text(t.substr(colon + 1));
    if (key == "LR方案")        cfg["lr_scheme"] = val;
    else if (key == "梯度裁剪")   cfg["grad_clip_norm"] = val;
    else if (key == "后处理")     cfg["postprocess"] = val;
    else if (key == "样本数")     cfg["max_samples"] = std::atoi(val.c_str());
    else if (key == "验证间隔")   cfg["validation_freq"] = val;
    else if (key == "输出目录")   cfg["output_dir"] = val;
    else if (key == "GEMM 后端") cfg["gemm_backend"] = val;
    else if (key == "并行度")     cfg["parallelism"] = val;
}

/// 从"| X.XXs |"片段提取秒数（取行内最后一个数字后跟 's' 的 token）
bool extract_duration_seconds(const std::string& t, double& out) {
    double best = -1.0;
    size_t best_pos = 0;
    for (size_t i = 0; i + 1 < t.size(); ++i) {
        if (t[i] != 's') continue;
        char next = t[i + 1];
        if (next != ' ' && next != '|' && next != '\0' && next != '\r') continue;
        if (i == 0 || !std::isdigit(static_cast<unsigned char>(t[i - 1]))) continue;
        size_t e = i;
        size_t j = e;
        while (j > 0 && (std::isdigit(static_cast<unsigned char>(t[j - 1])) || t[j - 1] == '.')) --j;
        double v = std::atof(t.substr(j, e - j).c_str());
        if (j >= best_pos) { best_pos = j; best = v; }
    }
    if (best < 0.0) return false;
    out = best;
    return true;
}

/// 解析单条 Epoch 行，写入快照 json（含规范化耗时字段 epoch_duration_s）
/// 格式：Epoch 1/20 | batch 1/1 | Loss 24.23 (box=..) | 1.0s | lr 0.000500
bool parse_epoch_line(const std::string& t, json& snap) {
    size_t ep = t.find("Epoch ");
    if (ep == std::string::npos) return false;
    int epoch = 0, total = 0;
    if (std::sscanf(t.c_str() + ep, "Epoch %d/%d", &epoch, &total) != 2) return false;
    snap["epoch"] = epoch;
    snap["total_epochs"] = total;
    if (total > 0)
        snap["progress_percent"] =
            static_cast<int>((static_cast<double>(epoch) / total) * 100.0);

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

    size_t lm = t.find("Loss ");
    if (lm != std::string::npos) {
        double loss = 0.0;
        if (std::sscanf(t.c_str() + lm, "Loss %lf", &loss) == 1) snap["loss"] = loss;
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

    size_t lr = t.find("lr ");
    if (lr != std::string::npos) {
        double v = 0.0;
        if (std::sscanf(t.c_str() + lr, "lr %lf", &v) == 1) snap["lr"] = v;
    }

    // 规范化耗时字段：epoch 单轮耗时（秒）
    double dur = 0.0;
    if (extract_duration_seconds(t, dur)) snap["epoch_duration_s"] = dur;

    // 解析行尾内存池统计：pool[created=.. reused=.. pending=.. free=.. bytes=..]
    // （瞬时内存池日志仅做透传保存，供客户端展示/诊断，不纳入 loss/进度）
    size_t pm = t.find("pool[");
    if (pm != std::string::npos) {
        size_t pend = t.find(']', pm);
        snap["mem_pool"] = t.substr(pm, pend == std::string::npos ? std::string::npos
                                                                  : pend - pm + 1);
    }
    return true;
}

/// 解析 COCO 加载行，提取 train/val/test 张数到结构化字段。
/// 格式：`COCO 加载完成: 192 张图像，192张train，0张val，0张test`
void parse_coco_counts(const std::string& body, json& cur) {
    json c(json::object_type{});
    bool any = false;
    auto dump = [&](const char* needle, const char* key) {
        size_t p = body.find(needle);
        if (p == std::string::npos) return;
        size_t s = p;
        while (s > 0 && (std::isdigit(static_cast<unsigned char>(body[s - 1])))) --s;
        if (s < p) { c[key] = std::atoi(body.c_str() + s); any = true; }
    };
    dump("张train", "train");
    dump("张val",   "val");
    dump("张test",  "test");
    if (any) cur["coco"] = std::move(c);
}

/// 解析验证行：[已完成 10/20 轮] val_loss: 13.788 耗时: 0.23s
bool parse_validation_line(const std::string& t, json& snap) {
    if (t.find("已完成") == std::string::npos) return false;
    int epoch = 0, total = 0;
    size_t p = t.find("已完成 ");
    if (p == std::string::npos) return false;
    if (std::sscanf(t.c_str() + p, "已完成 %d/%d", &epoch, &total) != 2) return false;
    snap["epoch"] = epoch;
    snap["total_epochs"] = total ? total : epoch;
    if (total > 0)
        snap["progress_percent"] =
            static_cast<int>((static_cast<double>(epoch) / total) * 100.0);

    size_t vl = t.find("val_loss:");
    if (vl != std::string::npos) {
        double val = 0.0;
        if (std::sscanf(t.c_str() + vl, "val_loss: %lf", &val) == 1) snap["val_loss"] = val;
    }
    size_t tm = t.find("耗时:");
    if (tm != std::string::npos) {
        double sec = 0.0;
        if (std::sscanf(t.c_str() + tm, "耗时: %lf", &sec) == 1) snap["val_time_s"] = sec;
    }
    return true;
}

// ==================== 状态库写入（假定已持 g_training.mtx） ====================

/// 提交一条 Epoch 快照到 current 与 history
void commit_epoch(json& cur, json& snap) {
    if (snap["loss"].is_number())            cur["loss"] = snap["loss"];
    if (snap["loss_components"].is_object()) cur["loss_components"] = snap["loss_components"];
    if (snap["lr"].is_number())              cur["lr"] = snap["lr"];
    if (snap["mem_pool"].is_string())        cur["mem_pool"] = snap["mem_pool"];
    for (const char* k : {"epoch", "total_epochs", "progress_percent",
                          "batch", "total_batches", "batch_progress_percent",
                          "epoch_duration_s"}) {
        if (snap[k].is_number()) cur[k] = snap[k];
    }
    if (!cur["model"].is_string() && !g_training.model_name.empty())
        snap["model"] = g_training.model_name;
    g_training.history.push_back(std::move(snap));
}

/// 提交一条验证快照到 current 与 history
void commit_validation(json& cur, json& snap) {
    for (const char* k : {"epoch", "total_epochs", "progress_percent",
                          "val_loss", "val_time_s"}) {
        if (snap[k].is_number()) cur[k] = snap[k];
    }
    cur["status"] = "validating";
    g_training.history.push_back(std::move(snap));
}

// ==================== 库内输出：表驱动路由 ====================

/// 处理一条库内 `[PID] |LEVEL| 正文` 输出，写入训练状态（调用方须持有 g_training.mtx）
void handle_library_output_line(const std::string& line) {
    std::string level, body;
    if (!strip_lib_log_prefix(line, level, body)) return;
    if (body.empty()) return;

    json& cur = g_training.current;
    if (!cur.is_object()) cur = json(json::object_type{});
    if (!cur["status"].is_string()) cur["status"] = "running";

    // —— 表驱动：用活动工具解析表对正文做特征子串路由 ——
    TraceToken tok = TraceToken::None;
    {
        const ToolParser* tp = ParserRegistry::instance().find(g_active_tool.c_str());
        if (tp) {
            for (const auto& r : tp->rules) {
                if (body.find(r.needle) != std::string::npos) { tok = r.token; break; }
            }
        }
    }

    switch (tok) {
        case TraceToken::NetBegin: {
            g_in_net_block = true;
            if (!cur["network"].is_object()) cur["network"] = json(json::object_type{});
            if (!cur["network"]["layers"].is_array())
                cur["network"]["layers"] = json(json::array_type{});
            return;
        }
        case TraceToken::CfgBegin: {
            if (!cur["config"].is_object()) cur["config"] = json(json::object_type{});
            if (!cur["model"].is_string() && !g_training.model_name.empty())
                cur["model"] = g_training.model_name;
            return;
        }
        case TraceToken::DatasetCache: cur["dataset_status"] = body; return;
        case TraceToken::CocoLoaded: {
            cur["coco_status"] = body;
            parse_coco_counts(body, cur);  // 提取 train/val/test 张数到 cur["coco"]
            return;
        }
        case TraceToken::SaveFormat:   cur["save_format"] = body;   return;
        case TraceToken::SchedulerInit:cur["scheduler_status"] = body; return;
        case TraceToken::EpochLine: {
            json snap(json::object_type{});
            if (parse_epoch_line(body, snap)) commit_epoch(cur, snap);
            return;
        }
        case TraceToken::ValLine: {
            json snap(json::object_type{});
            if (parse_validation_line(body, snap)) commit_validation(cur, snap);
            return;
        }
        default: break;
    }

    // —— 网络结构块内部行（需在事件令牌判定后处理，避免与表驱动冲突） ——
    if (g_in_net_block) {
        if (body.find("=====") != std::string::npos) { g_in_net_block = false; return; }
        if (cur["network"].is_object()) parse_net_block_line(body, cur["network"]);
        return;
    }

    // —— "开始训练"块内参数行（config 已建立但该行无 Epoch 特征时的兜底） ——
    if (cur["config"].is_object()) parse_start_block_line(body, cur["config"]);
}

}  // namespace

// ==================== 对外接口 ====================

void set_active_tool(const std::string& tool) {
    std::lock_guard<std::mutex> lock(g_ctx_mtx);
    g_active_tool = tool;
}

void handle_train_output(const std::string& chunk) {
    std::string pending;
    {
        std::lock_guard<std::mutex> lock(g_ctx_mtx);
        g_pending += chunk;
        pending = std::move(g_pending);
    }

    size_t start = 0;
    size_t pos;
    while ((pos = pending.find('\n', start)) != std::string::npos) {
        std::string line = pending.substr(start, pos - start);
        start = pos + 1;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (trim_text(line).empty()) continue;
        // 原始行透传（供前端"实时日志"区展示，而非仅结构化日志）
        {
            std::lock_guard<std::mutex> lock(g_training.mtx);
            g_training.raw_lines.push_back(line);
            if (g_training.raw_lines.size() > 1000) {
                g_training.raw_lines.erase(g_training.raw_lines.begin(),
                                           g_training.raw_lines.begin() +
                                               (g_training.raw_lines.size() - 1000));
            }
        }
        handle_train_output_line(line);
    }

    {
        std::lock_guard<std::mutex> lock(g_ctx_mtx);
        g_pending = pending.substr(start);
        if (g_pending.size() > 64 * 1024) g_pending.clear();  // 防无换行超长缓冲失控
    }
}

void handle_train_output_line(const std::string& line) {
    std::string event;
    json data;
    // 优先结构化 `[train][事件] {json}`；否则回退库内 `[PID] |LEVEL|` 输出（表驱动）
    if (!parse_train_line(line, event, data)) {
        std::lock_guard<std::mutex> lock(g_training.mtx);
        handle_library_output_line(line);
        return;
    }

    std::lock_guard<std::mutex> lock(g_training.mtx);

    if (event == "start") {
        g_training.history.clear();
        g_training.model_name = (data["model"].is_string()) ? data["model"].as_string() : "";
        g_training.last_start = data;
        g_training.current = data;
        return;
    }

    if (event == "epoch") {
        int epoch = data["epoch"].is_number() ? data["epoch"].as_int() : 0;
        int total = data["total_epochs"].is_number() ? data["total_epochs"].as_int() : 1;
        if (total > 0) {
            data["progress_percent"] =
                static_cast<int>((static_cast<double>(epoch + 1) / total) * 100.0);
        }
        data["epoch_index_1based"] = epoch + 1;
        int best = 0;
        if (g_training.current["best_accuracy"].is_number())
            best = g_training.current["best_accuracy"].as_int();
        int acc = data["accuracy"].is_number() ? data["accuracy"].as_int() : 0;
        best = (std::max)(best, acc);
        data["best_accuracy"] = best;

        g_training.history.push_back(data);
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
        if (data["best_accuracy"].is_number())
            g_training.current["best_accuracy"] = data["best_accuracy"].as_int();
        g_training.current["status"] =
            data["status"].is_string() ? data["status"].as_string() : "done";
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

void reset_training_state() {
    std::lock_guard<std::mutex> lock(g_ctx_mtx);
    g_in_net_block = false;
    g_pending.clear();
    {
        std::lock_guard<std::mutex> lock2(g_training.mtx);
        g_training.current = json(json::object_type{});
        g_training.history.clear();
        g_training.raw_lines.clear();
        g_training.running = false;
    }
}

// ==================== ParserRegistry ====================

namespace {

/// 各工具的解析 map（每个工具一张表）。库输出几乎不变，故表可视为静态。
/// 新增工具：在此追加 ToolParser 即可，无需改动主解析逻辑。
const ToolParser kToolParsers[] = {
    {
        "train_models",
        {
            {"YOLOv8 网络结构", TraceToken::NetBegin},
            {"开始训练",         TraceToken::CfgBegin},
            {"Epoch ",           TraceToken::EpochLine},
            {"已完成",           TraceToken::ValLine},
            {"缓存命中，直接加载已转换数据集", TraceToken::DatasetCache},
            {"COCO 加载完成",    TraceToken::CocoLoaded},
            {"模型保存格式",     TraceToken::SaveFormat},
            {"调度器已初始化",   TraceToken::SchedulerInit},
        },
    },
};

}  // namespace

ParserRegistry::ParserRegistry() {
    const size_t n = sizeof(kToolParsers) / sizeof(kToolParsers[0]);
    for (size_t i = 0; i < n; ++i) {
        parsers_.push_back(kToolParsers[i]);
    }
}

const ParserRegistry& ParserRegistry::instance() {
    static ParserRegistry reg;
    return reg;
}

const ToolParser* ParserRegistry::find(const char* tool) const {
    if (!tool) return parsers_.empty() ? nullptr : &parsers_[0];
    for (const auto& p : parsers_) {
        if (std::string(p.tool_name) == tool) return &p;
    }
    return parsers_.empty() ? nullptr : &parsers_[0];
}

}  // namespace app