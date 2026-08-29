/**
 * @file frontend.cpp
 * @brief ai-cli 前端（客户端）实现：只读 + 只发（从 main.cpp 上移）
 *
 * 监控页数据来源（本次修复问题 1）：
 *   网络名称/大小/两条进度条 ← 轮询 GET /api/train_models 响应中的 current{}
 *   系统资源面板          ← 轮询 /api/sysinfo（服务端定时采集缓存）
 *   实时日志区            ← 轮询响应中的 logs[]
 * 前端不再直接访问服务端进程内的 g_training，也不再自执行系统命令采集。
 */

#include "src/frontend/frontend.h"

#include <algorithm>
#include <chrono>
#include <fstream>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "src/common/common.h"

#include "communication/process_pipe.hpp"
#include "file/file.hpp"
#include "file/path.hpp"
#include "message/print.hpp"
#include "network/api/http_client.hpp"
#include "parser/argparse/argparse.hpp"
#include "thread/pool.hpp"

// 终端 UI（前端交互界面）
#include "UI/Terminal/terminal_ui.h"
#include "UI/Terminal/control/interactive_menu.h"
#include "UI/Terminal/control/text_input.h"
#include "UI/Terminal/control/widgets.h"
#include "UI/Terminal/control/container.h"
#include "UI/Terminal/control/console_output.h"
#include "UI/Terminal/control/popup_menu.h"

// 终端前端：vision 检测结果标注图经 OpenCV 显示
#ifdef USE_OPENCV
#include <opencv2/highgui.hpp>
#include <opencv2/imgcodecs.hpp>
#endif

namespace app {

namespace {

using json = ::json;

// 前向声明：frontend_send_train 提交后跳转到监控页（定义于文件后方）
void frontend_view_logs(uint16_t port);
void frontend_view_backend_logs(uint16_t port);

// ==================== 监控页共享状态（前端进程本地） ====================

std::mutex g_mon_mtx;                    ///< 保护以下监控缓冲
json  g_mon_current;                     ///< 服务端 current{}（网络/进度）
json  g_mon_sysinfo;                     ///< 服务端 sysinfo（系统资源）
std::vector<std::string> g_mon_lines;    ///< 原始日志行（实时日志区）

constexpr size_t kMaxMonLines = 500;     ///< 日志行缓存上限

// ==================== 后台日志页共享状态（轮询 /api/logs） ====================

/// 单条后台日志展示行（文本 + 级别着色）
struct BackendLogLine {
    std::string text;
    ui::terminal::log_level level = ui::terminal::log_level::info;
    bool operator==(const BackendLogLine& o) const {
        return text == o.text && level == o.level;
    }
};

std::mutex g_backlog_mtx;                    ///< 保护后台日志缓存
std::vector<BackendLogLine> g_backlog_lines; ///< 已格式化的后台日志行

// ==================== 基础客户端工具 ====================

/// 探测后端是否存活：请求 /api/status，超时 1 秒
bool check_backend_alive(uint16_t port) {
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
void frontend_open_browser(uint16_t port) {
    std::string url = "http://127.0.0.1:" + std::to_string(port) + "/";
#ifdef _WIN32
    std::system(("start \"\" " + url).c_str());
#else
    std::system(("xdg-open " + url + " 2>/dev/null || open " + url + " 2>/dev/null").c_str());
#endif
}

/// 向后端发送关闭指令（退出前端时默认调用，常驻模式不调用）
void frontend_send_shutdown(uint16_t port) {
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

// ==================== 训练配置提交（前端只发送） ====================

/// 提交训练配置到 /api/train_models（列表式参数编辑）
void frontend_send_train(uint16_t port) {
    // 所有可配置参数（键 → 默认值）；num_classes 由模型 yaml/数据集决定，不需用户配置
    std::map<std::string, std::string> params = {
        {"model_name",       "mlp"},
        {"model_category",   "auto"},
        {"device",           "rhi-gl"},
        {"epochs",           "50"},
        {"batch_size",       "16"},
        {"learning_rate",    "0.01"},
        {"dataset_path",     "res/datasets/puss-anime.ndjson"},
        {"yaml_path",        "res/yaml/yolov8.yaml"},
        {"max_samples",      "0"},
        {"warmup_epochs",    "0"},
        {"cosine_annealing", "true"},
        {"grad_clip_norm",   "100"},
        {"conf_threshold",   "0.25"},
        {"iou_threshold",    "0.45"},
        {"max_detections",   "300"},
        {"validation_freq",  "5"},
        {"val_images",       "0"},
        {"model_format",     "auto"},
    };

    // 从持久化文件加载上次配置
    fs::path config_file = get_resource_path("train_models.config");
    if (fs::exists(config_file)) {
        auto read_result = file::read_text(config_file);
        if (read_result.ok()) {
            json saved = json::parse(read_result.value());
            if (saved.is_object()) {
                const auto& obj = saved.as_object();
                for (auto& [key, val] : params) {
                    auto it = obj.find(key);
                    // 仅用持久化的非空字符串覆盖默认值：历史配置中的空值不得顶掉当前默认
                    if (it != obj.end() && it->second.is_string() &&
                        !it->second.as_string().empty()) {
                        val = it->second.as_string();
                    }
                }
            }
        }
    }

    auto param_label = [](const std::string& key, const std::string& val) -> std::string {
        return val.empty() ? key + " = (空)" : key + " = " + val;
    };

    std::vector<std::string> keys;
    keys.reserve(params.size());
    for (const auto& [k, v] : params) keys.push_back(k);

    constexpr int ID_START = -1;  // 「开始训练」
    constexpr int ID_BACK  = -2;  // 「返回主菜单」

    auto edit_param = [&](int idx) {
        const std::string& key = keys[idx];
        if (key == "device") {
            const std::vector<std::string> options = {"cpu", "rhi-gl", "rhi-dx"};
            ui::interactive_menu dm;
            dm.set_title("选择训练设备");
            for (int oi = 0; oi < (int)options.size(); ++oi) dm.add_item({oi, options[oi]});
            int cur = 0;
            for (size_t oi = 0; oi < options.size(); ++oi)
                if (params[key] == options[oi]) { cur = (int)oi; break; }
            dm.set_selected_index(cur);
            auto dr = dm.run();
            if (dr.action == ui::menu_action::selected && dr.selected_id >= 0)
                params[key] = options[dr.selected_id];
        } else {
            std::string new_val = ui::terminal::input_text("编辑 " + key, params[key]);
            if (!new_val.empty()) params[key] = new_val;
        }
    };

    bool started = false;
    while (g_running) {
        ui::interactive_menu menu;
        menu.set_title("训练参数配置");
        menu.set_subtitle("↑/↓ 或鼠标选择，Enter 编辑参数或执行操作，Esc 返回");
        menu.set_footer("鼠标悬停即高亮选中；滚轮滚动更多参数");
        for (int i = 0; i < (int)keys.size(); ++i)
            menu.add_item({i, param_label(keys[i], params[keys[i]])});
        menu.add_item({ID_START, "开始训练"});
        menu.add_item({ID_BACK,  "返回主菜单"});

        auto res = menu.run();
        if (res.action == ui::menu_action::cancelled) break;
        if (res.selected_id == ID_BACK) break;
        if (res.selected_id == ID_START) { started = true; break; }
        if (res.selected_id >= 0 && res.selected_id < (int)keys.size())
            edit_param(res.selected_id);
    }
    if (!started) return;

    if (params["model_category"] == "yolo") params["model_category"] = "yolov8";

    // 保存当前配置到持久化文件
    json save_json(json::object_type{});
    for (const auto& [key, val] : params) save_json[key] = val;
    fs::path save_dir = get_exe_dir() / "res";
    file::mkdir(save_dir, true);
    file::write_text(save_dir / "train_models.config", save_json.serialize());

    // 构建 JSON body
    json body(json::object_type{});
    for (const auto& [key, val] : params) {
        if (val.empty()) continue;
        if (key == "epochs" || key == "batch_size" || key == "max_samples" ||
            key == "warmup_epochs" || key == "max_detections" ||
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
        auto resp = client.post("/api/train_models", body.serialize(), "application/json");
        LOG_INFO("POST /api/train_models 状态码: {}", resp.status_code);

        // 服务端回文作为实时日志首条（清空历史残留，确保本次回文置顶）
        {
            std::lock_guard<std::mutex> lk(g_mon_mtx);
            g_mon_lines.clear();
            g_mon_lines.push_back("[服务端响应 " + std::to_string(resp.status_code) + "]: " +
                                  resp.body);
            if (resp.status_code == 409) {
                g_mon_lines.push_back("[提示]: 已有训练任务在执行，请稍后再试。");
            }
        }
        frontend_view_logs(port);
    } catch (const std::exception& e) {
        LOG_ERROR("提交训练任务异常: {}", e.what());
    }
}

// ==================== 监控页轮询（前端只读取） ====================

/// 单次轮询 GET /api/train_models：拉新 raw_lines 与 current{}
void poll_train_once(uint16_t port, int& since) {
    try {
        network::api::http_client_config config;
        config.base_url = "http://127.0.0.1:" + std::to_string(port);
        config.connect_timeout_ms = 1500;
        config.read_timeout_ms = 1500;
        network::api::http_client client(config);
        std::string q = "/api/train_models?since=" + std::to_string(since);
        auto resp = client.get(q);
        if (resp.is_success()) {
            json r = json::parse(resp.body);
            if (!r.is_null()) {
                std::lock_guard<std::mutex> lk(g_mon_mtx);
                // current{}：网络/进度数据源（修复问题 1）
                g_mon_current = r["current"];
                // logs[]：原始行透传
                if (r["logs"].is_array()) {
                    const auto& arr = r["logs"].as_array();
                    for (const auto& lg : arr) {
                        g_mon_lines.push_back(lg.is_string() ? lg.as_string() : lg.serialize());
                    }
                    if (g_mon_lines.size() > kMaxMonLines) {
                        g_mon_lines.erase(g_mon_lines.begin(),
                                          g_mon_lines.begin() + (g_mon_lines.size() - kMaxMonLines));
                    }
                }
                int next = r["next_since"].is_number() ? r["next_since"].as_int() : since;
                since = (std::max)(since, next);
            }
        }
    } catch (...) {
        // 网络异常时忽略，下一轮继续
    }
}

/// 单次轮询 /api/sysinfo：刷新系统资源快照
void poll_sysinfo_once(uint16_t port) {
    try {
        network::api::http_client_config config;
        config.base_url = "http://127.0.0.1:" + std::to_string(port);
        config.connect_timeout_ms = 1500;
        config.read_timeout_ms = 1500;
        network::api::http_client client(config);
        auto resp = client.get("/api/sysinfo");
        if (resp.is_success()) {
            json r = json::parse(resp.body);
            if (!r.is_null()) {
                std::lock_guard<std::mutex> lk(g_mon_mtx);
                g_mon_sysinfo = r;
            }
        }
    } catch (...) {}
}

/// 将服务端日志级别字符串映射为终端着色级别
ui::terminal::log_level map_backend_level(const std::string& lv) {
    if (lv == "DEBUG") return ui::terminal::log_level::debug;
    if (lv == "WARN")  return ui::terminal::log_level::warning;
    if (lv == "ERROR" || lv == "FATAL") return ui::terminal::log_level::error;
    return ui::terminal::log_level::info;
}

/// 单次轮询 GET /api/logs：取回服务端全量日志并格式化为展示行
void poll_backend_logs_once(uint16_t port) {
    try {
        network::api::http_client_config config;
        config.base_url = "http://127.0.0.1:" + std::to_string(port);
        config.connect_timeout_ms = 1500;
        config.read_timeout_ms = 1500;
        network::api::http_client client(config);
        auto resp = client.get("/api/logs");
        if (!resp.is_success()) return;
        json r = json::parse(resp.body);
        if (r.is_null() || !r["logs"].is_array()) return;
        std::vector<BackendLogLine> lines;
        const auto& arr = r["logs"].as_array();
        lines.reserve(arr.size());
        for (const auto& lg : arr) {
            if (!lg.is_object()) continue;
            const auto& obj = lg.as_object();
            auto gs = [&](const char* k) -> std::string {
                auto it = obj.find(k);
                if (it == obj.end()) return "";
                return it->second.is_string() ? it->second.as_string() : "";
            };
            // 仅保留时间戳 + 原始正文（正文内已含 |LOG|/|INF| 等级别标记与 ANSI 颜色），
            // 不再额外加 [DEBUG][log] 冗余前缀
            std::string ts = gs("timestamp"), level = gs("level");
            std::string src = gs("source"), msg = gs("message");
            (void)src;
            if (msg.empty()) continue;
            std::string line = "[" + ts + "] " + msg;
            lines.push_back({std::move(line), map_backend_level(level)});
        }
        std::lock_guard<std::mutex> lk(g_backlog_mtx);
        g_backlog_lines.swap(lines);
    } catch (...) {
        // 网络/解析异常时忽略，下一轮继续
    }
}

/// 渲染全屏「后台日志」页：轮询 /api/logs 实时展示服务端日志
void frontend_view_backend_logs(uint16_t port) {
    auto& ui_man = ui::terminal::terminal_ui_manager::instance();
    ui_man.enable_raw_mode();

    auto& pool = thread::get_pool();
    std::atomic<bool> log_busy{false};
    auto last_log_at = std::chrono::steady_clock::now();

    int term_w = ui_man.get_terminal_width();
    int term_h = ui_man.get_terminal_height();
    ui::terminal::canvas cvs(term_w, term_h);

    // 全屏日志面板
    ui::terminal::terminal_panel panel;
    panel.set_title("后台日志");
    auto log_cv = std::make_shared<ui::terminal::terminal_console_output>();
    log_cv->set_max_lines(1000);
    log_cv->set_auto_scroll(true);
    log_cv->set_show_line_numbers(false);
    panel.add_child(log_cv);

    // 已展示行的最新快照（用于与下次轮询取回的全量做增量对比，仅追加新行以保持滚动）
    std::vector<BackendLogLine> shown;

    auto frame_start = std::chrono::steady_clock::now();
    bool exit = false;
    while (g_running && !exit) {
        // 终端尺寸变化检测：变化则重建画布
        if (ui_man.check_terminal_resize() ||
            term_w != ui_man.get_terminal_width() || term_h != ui_man.get_terminal_height()) {
            term_w = ui_man.get_terminal_width();
            term_h = ui_man.get_terminal_height();
            cvs = ui::terminal::canvas(term_w, term_h);
            std::cout << "\033[2J\033[H" << std::flush;
        }

        auto frame_end = std::chrono::steady_clock::now();
        int delta_ms = static_cast<int>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                            frame_end - frame_start).count());
        frame_start = frame_end;

        panel.set_bounds({0, 0, term_w, term_h});
        auto content = panel.content_rect();
        log_cv->set_bounds({content.x + 1, content.y + 1,
                           content.width - 2, content.height - 2});

        // 增量追加：新日志由服务端追加在末尾，且日志环满(1000)时会从头部淘汰最旧日志，
        // 故用「cur 前缀 == shown 尾缀」的最长匹配找出已展示的重叠块，新行 = cur 尾部剩余部分。
        //（单纯前缀/后缀匹配在环回覆盖后会失效导致全量重刷）
        std::vector<BackendLogLine> cur;
        {
            std::lock_guard<std::mutex> lk(g_backlog_mtx);
            cur = g_backlog_lines;
        }
        if (!cur.empty()) {
            size_t n = cur.size(), m = shown.size();
            size_t L = 0;
            for (size_t cand = (std::min)(n, m); cand > 0; --cand) {
                bool ok = true;
                for (size_t i = 0; i < cand; ++i) {
                    if (cur[i] != shown[m - cand + i]) { ok = false; break; }
                }
                if (ok) { L = cand; break; }
            }
            size_t newCount = n - L;
            if (newCount > 0) {
                for (size_t i = 0; i < newCount; ++i)
                    log_cv->append(cur[L + i].text, cur[L + i].level);
                shown = cur;   // 记录最新已展示全量，供下轮算增量
            }
        }

        panel.update(delta_ms);
        // 用实际主题背景清屏（palette().bg），避免硬编码 opencode 黑色与主题灰色不符，
        // 也避免未被控件覆盖的缝隙露出终端默认纯黑
        cvs.clear(panel.palette().bg);
        panel.render(cvs);
        int w = (std::max)(0, term_w - 20);
        cvs.draw_text((std::max)(0, term_w - w) / 2, 0,
                      "Esc 退出日志 | 后台日志（GET /api/logs）",
                      ui::terminal::colors::opencode::dim);
        cvs.render_at(0, 0);

        auto ev = ui_man.poll_event_nowait();
        if (ev.type == ui::terminal::input_event::kind::key) {
            if (ev.key == '\x1b' || ev.key == 'q' || ev.key == 'Q') exit = true;
        } else if (ev.type == ui::terminal::input_event::kind::mouse) {
            const auto& me = ev.mouse;
            bool left = (me.button & 1) != 0;
            if (me.type == ui::terminal::terminal_mouse_event::kind::wheel) {
                // 滚轮：向上翻旧日志 / 向下翻新日志
                if (me.wheel_delta > 0) log_cv->scroll_up();
                else                    log_cv->scroll_down();
            } else if (me.type == ui::terminal::terminal_mouse_event::kind::press ||
                       me.type == ui::terminal::terminal_mouse_event::kind::move) {
                // 点击或按住拖动滚动条定位
                log_cv->handle_mouse(me.x, me.y,
                                     left || me.type == ui::terminal::terminal_mouse_event::kind::press);
            }
        }

        // 日志轮询 500ms（busy 标志防重复堆积）
        auto now_c = std::chrono::steady_clock::now();
        if (now_c - last_log_at >= std::chrono::milliseconds(500) && !log_busy.exchange(true)) {
            last_log_at = now_c;
            pool.submit_lightweight([&log_busy, port]() {
                poll_backend_logs_once(port);
                log_busy = false;
            });
        }

        std::this_thread::sleep_for(std::chrono::milliseconds(30));
    }

    // 等待在途采集任务完成，再恢复终端模式
    while (log_busy.load())
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    ui_man.disable_raw_mode();
    ui_man.show_cursor();
}

/// 渲染全屏"训练状态与日志"页（四象限终端 UI）
void frontend_view_logs(uint16_t port) {
    auto& ui_man = ui::terminal::terminal_ui_manager::instance();
    ui_man.enable_raw_mode();

    auto& pool = thread::get_pool();
    std::atomic<bool> train_busy{false};
    std::atomic<bool> sys_busy{false};
    std::atomic<int> poll_since{0};
    auto last_train_at = std::chrono::steady_clock::now();
    auto last_sys_at = std::chrono::steady_clock::now();

    int term_w = ui_man.get_terminal_width();
    int term_h = ui_man.get_terminal_height();
    ui::terminal::canvas cvs(term_w, term_h);

    // 系统信息面板(左上)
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

    // 网络与进度面板(右上)——信息密度对齐 HTML「网络信息/训练卡片/状态」三块
    ui::terminal::terminal_panel net_panel;
    net_panel.set_title("网络与训练进度");
    auto net_name   = std::make_shared<ui::terminal::terminal_label>();
    auto net_size   = std::make_shared<ui::terminal::terminal_label>();
    auto net_info   = std::make_shared<ui::terminal::terminal_label>();
    auto bar_epoch  = std::make_shared<ui::terminal::terminal_progress_bar>();
    auto bar_batch  = std::make_shared<ui::terminal::terminal_progress_bar>();
    auto net_loss   = std::make_shared<ui::terminal::terminal_label>();
    auto net_metric = std::make_shared<ui::terminal::terminal_label>();
    auto net_format = std::make_shared<ui::terminal::terminal_label>();
    auto net_status = std::make_shared<ui::terminal::terminal_label>();
    auto net_config = std::make_shared<ui::terminal::terminal_label>();
    net_panel.add_child(net_name);
    net_panel.add_child(net_size);
    net_panel.add_child(net_info);
    net_panel.add_child(bar_epoch);
    net_panel.add_child(bar_batch);
    net_panel.add_child(net_loss);
    net_panel.add_child(net_metric);
    net_panel.add_child(net_format);
    net_panel.add_child(net_status);
    net_panel.add_child(net_config);

    // 实时日志面板(底部)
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
        // 终端尺寸检测：变化则重建画布
        if (ui_man.check_terminal_resize() ||
            term_w != ui_man.get_terminal_width() || term_h != ui_man.get_terminal_height()) {
            term_w = ui_man.get_terminal_width();
            term_h = ui_man.get_terminal_height();
            cvs = ui::terminal::canvas(term_w, term_h);
            std::cout << "\033[2J\033[H" << std::flush;
        }

        auto frame_end = std::chrono::steady_clock::now();
        int delta_ms = static_cast<int>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                            frame_end - frame_start).count());
        frame_start = frame_end;

        // 布局
        int pW = term_w, pH = term_h;
        int leftW = pW / 2;
        int topH = (pH * 3) / 5;
        sys_panel.set_bounds({0, 0, leftW, topH});
        net_panel.set_bounds({leftW, 0, pW - leftW, topH});
        log_panel.set_bounds({0, topH, pW, pH - topH});

        auto sys_content = sys_panel.content_rect();
        int sy = sys_content.y + 1, sx = sys_content.x + 2;
        int lab_w = sys_content.width - 4;
        sys_cpu ->set_bounds({sx, sy,     lab_w, 1});
        sys_mem ->set_bounds({sx, sy + 1, lab_w, 1});
        sys_gpu ->set_bounds({sx, sy + 2, lab_w, 1});
        sys_vram->set_bounds({sx, sy + 3, lab_w, 1});

        auto net_content = net_panel.content_rect();
        int ny = net_content.y + 1, nx = net_content.x + 2;
        int lab_nw = net_content.width - 4;
        net_name  ->set_bounds({nx, ny,     lab_nw, 1});
        net_size  ->set_bounds({nx, ny + 1, lab_nw, 1});
        net_info  ->set_bounds({nx, ny + 2, lab_nw, 1});
        bar_epoch ->set_bounds({nx, ny + 3, lab_nw, 1});
        bar_batch ->set_bounds({nx, ny + 4, lab_nw, 1});
        net_loss  ->set_bounds({nx, ny + 5, lab_nw, 1});
        net_metric->set_bounds({nx, ny + 6, lab_nw, 1});
        net_format->set_bounds({nx, ny + 7, lab_nw, 1});
        net_status->set_bounds({nx, ny + 8, lab_nw, 1});
        net_config->set_bounds({nx, ny + 9, lab_nw, 1});

        auto log_content = log_panel.content_rect();
        log_cv->set_bounds({log_content.x + 1, log_content.y + 1,
                           log_content.width - 2, log_content.height - 2});

        // —— 从共享缓存刷新文本（数据源均来自服务端回传） ——
        {
            std::lock_guard<std::mutex> lk(g_mon_mtx);
            const json& si = g_mon_sysinfo;
            if (si.is_object()) {
                char buf[160];
                float cpu = si["cpu"].is_number() ? si["cpu"].as_number() : 0.0f;
                float mu = si["mem_used_mb"].is_number() ? si["mem_used_mb"].as_number() : 0.0f;
                float mt = si["mem_total_mb"].is_number() ? si["mem_total_mb"].as_number() : 0.0f;
                float gu = si["gpu"].is_number() ? si["gpu"].as_number() : 0.0f;
                float gmu = si["gpu_mem_used_mb"].is_number() ? si["gpu_mem_used_mb"].as_number() : 0.0f;
                float gmt = si["gpu_mem_total_mb"].is_number() ? si["gpu_mem_total_mb"].as_number() : 0.0f;
                std::snprintf(buf, sizeof(buf), "CPU: %.0f%%", cpu);
                sys_cpu->set_text(buf);
                std::snprintf(buf, sizeof(buf), "内存: %.0f MB / %.0f MB (%.0f%%)",
                              mu, mt, mt > 0 ? mu / mt * 100.0f : 0.0f);
                sys_mem->set_text(buf);
                std::snprintf(buf, sizeof(buf), "显卡占用: %.0f%%", gu);
                sys_gpu->set_text(buf);
                std::snprintf(buf, sizeof(buf), "显存: %.0f MB / %.0f MB", gmu, gmt);
                sys_vram->set_text(buf);
            } else {
                sys_cpu ->set_text("CPU: -");
                sys_mem ->set_text("内存: -");
                sys_gpu ->set_text("显卡占用: -");
                sys_vram->set_text("显存: -");
            }

            // 网络信息 / 进度 / 训练指标 / 状态（来自 current{}，对齐 HTML 信息密度）
            float epoch_f = 0.0f, batch_f = 0.0f;
            net_name  ->set_text("网络名称: -");
            net_size  ->set_text("网络大小: -");
            net_info  ->set_text("网络信息: -");
            net_loss  ->set_text("Loss: -");
            net_metric->set_text("lr - · 单轮 -");
            net_format->set_text("保存格式: -");
            net_status->set_text("数据集: - | COCO: - | 调度: -");
            net_config->set_text("训练配置: -");
            const json& cur = g_mon_current;
            if (cur.is_object()) {
                if (cur["model"].is_string())
                    net_name->set_text("网络名称: " + cur["model"].as_string());

                if (cur["network"].is_object()) {
                    const json& net = cur["network"];
                    std::string sz = "网络大小: ";
                    if (net["params"].is_number()) {
                        long long p = static_cast<long long>(net["params"].as_number());
                        char b[64];
                        std::snprintf(b, sizeof(b), "参数量: %lld", p);
                        sz = b;
                    } else {
                        sz += "-";
                    }
                    if (net["layers_count"].is_number())
                        sz += "  层数: " + std::to_string(net["layers_count"].as_int());
                    net_size->set_text(sz);

                    std::string info = "网络信息: ";
                    info += "输入[" +
                            (net["input"].is_string() ? net["input"].as_string() : "-") + "]";
                    if (net["classes"].is_number())
                        info += "  类别: " + std::to_string(net["classes"].as_int());
                    if (net["params"].is_number())
                        info += "  参数量: " +
                                std::to_string(static_cast<long long>(net["params"].as_number()));
                    net_info->set_text(info);
                }

                // Loss + 各分量（对齐 HTML tf-losscomp）
                if (cur["loss"].is_number()) {
                    char lb[160];
                    std::snprintf(lb, sizeof(lb), "Loss: %.4f", cur["loss"].as_number());
                    std::string loss_txt = lb;
                    if (cur["loss_components"].is_object()) {
                        const auto& comp = cur["loss_components"].as_object();
                        std::string parts;
                        for (const auto& [key, val] : comp) {
                            if (!val.is_number()) continue;
                            char cb[64];
                            std::snprintf(cb, sizeof(cb), "%s=%.4g",
                                          key.c_str(), val.as_number());
                            if (!parts.empty()) parts += " ";
                            parts += cb;
                        }
                        if (!parts.empty()) loss_txt += " (" + parts + ")";
                    }
                    net_loss->set_text(loss_txt);
                }

                // lr / 单轮耗时 / 进度（对齐 HTML tf-lr/tf-dur/tf-progress）
                {
                    std::string m;
                    if (cur["lr"].is_number()) {
                        char b[64];
                        std::snprintf(b, sizeof(b), "lr %.4f", cur["lr"].as_number());
                        m = b;
                    } else {
                        m = "lr -";
                    }
                    if (cur["epoch_duration_s"].is_number()) {
                        char b[64];
                        std::snprintf(b, sizeof(b), " · 单轮 %.1fs",
                                      cur["epoch_duration_s"].as_number());
                        m += b;
                    }
                    if (cur["progress_percent"].is_number()) {
                        char b[64];
                        std::snprintf(b, sizeof(b), " · 进度 %d%%",
                                      cur["progress_percent"].as_int());
                        m += b;
                    }
                    net_metric->set_text(m);
                }

                if (cur["save_format"].is_string())
                    net_format->set_text("保存格式: " + cur["save_format"].as_string());

                // 状态：数据集 / COCO / 调度（对齐 HTML sk-*）
                {
                    std::string s = "数据集: " +
                            (cur["dataset_status"].is_string()
                                 ? cur["dataset_status"].as_string() : "-");
                    s += " | COCO: " +
                            (cur["coco_status"].is_string()
                                 ? cur["coco_status"].as_string() : "-");
                    if (cur["scheduler_status"].is_string())
                        s += " | 调度: " + cur["scheduler_status"].as_string();
                    net_status->set_text(s);
                }

                // 训练配置：epochs / batch / lr（对齐 HTML sk-config）
                {
                    std::string c = "训练配置: ";
                    if (cur["config"].is_object()) {
                        const json& cfg = cur["config"];
                        c += "轮数 " + (cfg["epochs"].is_number()
                                            ? std::to_string(cfg["epochs"].as_int()) : "-");
                        c += " / 批次 " + (cfg["batch_size"].is_number()
                                            ? std::to_string(cfg["batch_size"].as_int()) : "-");
                        if (cfg["learning_rate"].is_number()) {
                            char b[64];
                            std::snprintf(b, sizeof(b), " / lr %.4f",
                                          cfg["learning_rate"].as_number());
                            c += b;
                        }
                    } else {
                        c += "-";
                    }
                    net_config->set_text(c);
                }

                if (cur["progress_percent"].is_number())
                    epoch_f = (std::max)(0.0f, (std::min)(1.0f,
                                static_cast<float>(cur["progress_percent"].as_int()) / 100.0f));
                if (cur["batch_progress_percent"].is_number())
                    batch_f = (std::max)(0.0f, (std::min)(1.0f,
                                static_cast<float>(cur["batch_progress_percent"].as_int()) / 100.0f));
            }
            bar_epoch->set_progress(epoch_f);
            bar_batch->set_progress(batch_f);

            // 日志缓存 → 追加
            std::vector<std::string> pending;
            pending.swap(g_mon_lines);
            for (const auto& ln : pending) log_cv->append(ln);
        }

        sys_panel.update(delta_ms);
        net_panel.update(delta_ms);
        log_panel.update(delta_ms);

        cvs.clear();
        sys_panel.render(cvs);
        net_panel.render(cvs);
        log_panel.render(cvs);
        int w = (std::max)(0, term_w - 20);
        cvs.draw_text((std::max)(0, term_w - w) / 2, 0,
                      "Esc 退出监控", ui::terminal::colors::opencode::dim);
        cvs.render_at(0, 0);

        auto ev = ui_man.poll_event_nowait();
        if (ev.type == ui::terminal::input_event::kind::key) {
            if (ev.key == '\x1b' || ev.key == 'q' || ev.key == 'Q') exit = true;
        }

        // 采集任务：日志轮询 500ms / 系统信息轮询 1000ms（busy 标志防重复堆积）
        auto now_c = std::chrono::steady_clock::now();
        if (now_c - last_train_at >= std::chrono::milliseconds(500) && !train_busy.exchange(true)) {
            last_train_at = now_c;
            pool.submit_lightweight([&train_busy, &poll_since, port]() {
                int since = poll_since.load();
                poll_train_once(port, since);
                poll_since.store(since);
                train_busy = false;
            });
        }
        if (now_c - last_sys_at >= std::chrono::milliseconds(1000) && !sys_busy.exchange(true)) {
            last_sys_at = now_c;
            pool.submit_lightweight([&sys_busy, port]() {
                poll_sysinfo_once(port);
                sys_busy = false;
            });
        }

        std::this_thread::sleep_for(std::chrono::milliseconds(30));
    }

    // 等待在途采集任务完成，再恢复终端模式
    while (train_busy.load() || sys_busy.load())
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    ui_man.disable_raw_mode();
    ui_man.show_cursor();
}

/// 主界面新增功能（视觉检测 / LLM 对话 / TTS 合成）的占位入口
void frontend_mock_placeholder(const std::string& name) {
    std::cout << "\n===== " << name << " =====\n";
    std::cout << "该功能为规划入口，子界面将在后续迭代实现。\n";
    std::cout << "按回车返回菜单..." << std::flush;
    std::string dummy;
    std::getline(std::cin, dummy);
}

// ==================== Vision 视觉检测子界面（终端前端） ====================

/// base64 编码（字符串按字节处理）
static std::string fe_base64_encode(const std::string& data) {
    static const char* T =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve(((data.size() + 2) / 3) * 4);
    for (size_t i = 0; i < data.size(); i += 3) {
        unsigned b0 = static_cast<unsigned char>(data[i]);
        unsigned b1 = i + 1 < data.size() ? static_cast<unsigned char>(data[i + 1]) : 0;
        unsigned b2 = i + 2 < data.size() ? static_cast<unsigned char>(data[i + 2]) : 0;
        out.push_back(T[b0 >> 2]);
        out.push_back(T[((b0 & 3) << 4) | (b1 >> 4)]);
        out.push_back(i + 1 < data.size() ? T[((b1 & 15) << 2) | (b2 >> 6)] : '=');
        out.push_back(i + 2 < data.size() ? T[b2 & 63] : '=');
    }
    return out;
}

/// base64 解码（返回二进制字节字符串）
static std::string fe_base64_decode(const std::string& in) {
    static const char* T =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    static int lut[256];
    static bool init = false;
    if (!init) {
        std::fill(lut, lut + 256, -1);
        for (int i = 0; i < 64; ++i) lut[static_cast<unsigned char>(T[i])] = i;
        init = true;
    }
    std::string out;
    int val = 0, bits = -8;
    for (unsigned char c : in) {
        if (c == '=') break;
        if (c == '\r' || c == '\n' || c == ' ') continue;
        int d = lut[c];
        if (d < 0) continue;
        val = (val << 6) | d;
        bits += 6;
        if (bits >= 0) {
            out.push_back(static_cast<char>((val >> bits) & 0xFF));
            bits -= 8;
        }
    }
    return out;
}

/// 读取二进制文件内容
static std::string read_file_binary(const std::string& path) {
    std::ifstream ifs(path, std::ios::binary);
    if (!ifs.is_open()) return "";
    return std::string((std::istreambuf_iterator<char>(ifs)),
                       std::istreambuf_iterator<char>());
}

/// 视觉检测子界面：选择模型 → 输入图片 → 检测 → 控制台打印 + OpenCV 显示标注图
static void run_vision_page(uint16_t port) {
    network::api::http_client_config cfg;
    cfg.base_url = "http://127.0.0.1:" + std::to_string(port);
    network::api::http_client client(cfg);

    std::cout << "\n========== 视觉检测 ==========\n";

    // 1. 选择模型并加载（默认 yolov8）
    std::string model = "yolov8";
    std::cout << "  模型名（默认 yolov8，回车使用默认）: " << std::flush;
    std::string input;
    std::getline(std::cin, input);
    if (!input.empty()) model = input;

    json load(json::object_type{});
    load["model_path"] = "models/" + model + ".pt";
    load["device"] = "cpu";
    auto resp = client.post("/api/vision/model", load.serialize(), "application/json");
    json load_resp = json::parse(resp.body);
    if (resp.status_code != 200 || !load_resp.is_object() ||
        load_resp["status"].as_string() != "loaded") {
        std::cout << "  模型加载失败: "
                  << (load_resp.is_object() && load_resp["message"].is_string()
                          ? load_resp["message"].as_string() : "未知错误")
                  << "\n";
        std::cout << "  按回车返回菜单..." << std::flush;
        std::getline(std::cin, input);
        return;
    }
    std::cout << "  模型已加载: " << model << " (device=cpu)\n";

    // 2. 循环检测
    while (true) {
        std::cout << "  图片文件路径（输入 q 返回菜单）: " << std::flush;
        std::string img_path;
        std::getline(std::cin, img_path);
        if (img_path.empty() || img_path == "q") break;

        std::string file_bin = read_file_binary(img_path);
        if (file_bin.empty()) {
            std::cout << "  无法读取图片: " << img_path << "\n";
            continue;
        }

        json body(json::object_type{});
        body["image"] = fe_base64_encode(file_bin);
        body["confidence"] = 0.5;
        auto dr = client.post("/api/vision/detect", body.serialize(), "application/json");
        json dj = json::parse(dr.body);
        if (dr.status_code != 200 || !dj.is_object()) {
            std::cout << "  检测失败: "
                      << (dj.is_object() && dj["message"].is_string()
                              ? dj["message"].as_string()
                              : std::string("HTTP ") + std::to_string(dr.status_code))
                      << "\n";
            continue;
        }

        // detections
        std::cout << "  ── 检测结果 ──\n";
        const auto& dets = dj["detections"];
        if (dets.is_array()) {
            const auto& arr = dets.as_array();
            if (arr.empty()) std::cout << "    （未检测到目标）\n";
            for (size_t i = 0; i < arr.size(); ++i) {
                const auto& d = arr[i];
                std::string cls = d["class"].is_string() ? d["class"].as_string() : "";
                double conf = d["confidence"].is_number() ? d["confidence"].as_number() : 0.0;
                std::cout << "    #" << (i + 1) << " " << cls
                          << " conf=" << conf << "\n";
            }
        }
        if (dj["inference_time_ms"].is_number()) {
            std::cout << "    耗时: " << dj["inference_time_ms"].as_number() << " ms\n";
        }

        // 标注图 OpenCV 显示
        std::string ann = dj["annotated_image"].is_string()
            ? dj["annotated_image"].as_string() : std::string();
        if (!ann.empty()) {
#ifdef USE_OPENCV
            std::string bytes = fe_base64_decode(ann);
            std::vector<unsigned char> buf(bytes.begin(), bytes.end());
            cv::Mat out_img = cv::imdecode(buf, cv::IMREAD_COLOR);
            if (!out_img.empty()) {
                cv::imshow("vision detection", out_img);
                cv::waitKey(1);
                std::cout << "    已用 OpenCV 显示标注图（可拖动窗口查看）\n";
            } else {
                std::cout << "    标注图解码失败\n";
            }
#else
            std::cout << "    本构建未启用 OpenCV，跳过标注图显示\n";
#endif
        }
    }
}

}  // namespace

// ==================== 前端主入口 ====================

int run_frontend(uint16_t port, bool persist) {
    LOG_INFO("ai-cli 前端模式启动");

    // 1. 检测后端是否已运行；未运行则拉起后端子进程并脱离
    if (check_backend_alive(port)) {
        LOG_INFO("后端已在运行中");
    } else {
        LOG_INFO("后端未运行，正在启动...");
        fs::path exe_path = file::get_executable_path();
        fs::path work_dir = get_exe_dir();

        comm::ProcessPipe pipe;
        pipe.init(exe_path.string(), {"--server", "--port", std::to_string(port)},
                  work_dir.string());
        auto start_result = pipe.start();
        if (!start_result.ok()) {
            LOG_ERROR("启动后端进程失败: {}", start_result.error_string());
            return 1;
        }
        LOG_INFO("后端进程已启动，等待就绪...");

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
        pipe.detach();
        LOG_INFO("后端进程已脱离，可独立运行");
    }

    // 2. 初始化终端 UI 并进入菜单循环
    auto& ui_man = ui::terminal::terminal_ui_manager::instance();
    ui_man.initialize({});

    bool persist_backend = persist;
    bool show_hint = true;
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
        menu.add_item({7, "后台日志", "实时查看后端日志（GET /api/logs）"});
        menu.add_item({8, persist_backend ? "切换为：退出时关闭后端" : "切换为：常驻后端",
                       "调整退出后端的去向"});
        menu.add_item({9, "在浏览器打开", "打开 Web 界面"});
        menu.add_item({10, "退出", persist_backend ? "退出（保留后端运行）" : "关闭后端并退出"});

        auto res = menu.run();
        if (res.action != ui::menu_action::selected) {
            g_running = false;
            break;
        }

        std::string dummy;
        switch (res.selected_id) {
            case 1: run_vision_page(port); break;
            case 2: frontend_mock_placeholder("LLM 对话"); break;
            case 3: frontend_mock_placeholder("TTS 合成"); break;
            case 4: {
                bool alive = check_backend_alive(port);
                std::cout << "后端状态: " << (alive ? "运行中" : "未运行") << "\n";
                std::cout << "按回车返回菜单..." << std::flush;
                std::getline(std::cin, dummy);
                break;
            }
            case 5: frontend_send_train(port); break;
            case 6: frontend_view_logs(port); break;
            case 7: frontend_view_backend_logs(port); break;
            case 8: persist_backend = !persist_backend; show_hint = true; break;
            case 9: frontend_open_browser(port); break;
            case 10:
            default: g_running = false; break;
        }
    }

    // 3. 退出：默认关闭后端；常驻选项下保留后端
    if (g_running == false && !persist_backend) {
        frontend_send_shutdown(port);
    }
    ui_man.shutdown();
    LOG_INFO("前端退出");
    return 0;
}

}  // namespace app