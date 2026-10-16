// examples/脚本管理器/ui_app.cpp
// 无参数启动的三区终端客户端（计划书 3.3）
//
//   ┌──────────────┬──────────────────────────────────────┐
//   │ 工具列表      │ --help 人读展示区（固定高度，可滚动）  │
//   │ list_view    │ call_word pretty 行 + 滚动偏移自绘     │
//   │              ├──────────────────────────────────────┤
//   │              │ 命令行交互区                           │
//   │              │ text_input + console_output 结果回显  │
//   └──────────────┴──────────────────────────────────────┘
//
// 关键设计：
// - 加载占位：启动先画 spinner（80ms 帧动画），ToolExecutor 在后台线程构造
//   （venv/依赖扫描耗时），完成前不进主界面，避免构造期无输出假死（3.3）。
// - stdout 纪律（UI 版）：print() 无条件写 std::cout，若直写终端会在差异渲染的
//   屏幕上打洞。启动即把 std::cout 换到 null 缓冲，并以 output_callback 收集日志，
//   统一经 console_output 呈现（环形缓冲承载历史）；退出前恢复 std::cout。
// - 所有对脚本的访问只经 ToolExecutor::execute / call_word（3.4 数据流）。

#include "ui_app.h"

#include "AI/tool/tool_executor.hpp"
#include "AI/tool/tool_list.hpp"
#include "parser/json/json_value.h"
#include "message/print.hpp"
#include "message/ansi.hpp"

#include <UI/Terminal/terminal_ui.h>
#include <UI/Terminal/control/list_view.h>
#include <UI/Terminal/control/text_input.h>
#include <UI/Terminal/control/console_output.h>
#include <UI/Terminal/control/widgets.h>          // key:: 命名空间
#include <UI/Terminal/control/spinner.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <deque>
#include <memory>
#include <mutex>
#include <optional>
#include <sstream>
#include <streambuf>
#include <string>
#include <thread>
#include <vector>

namespace {

    using namespace ui::terminal;   // colors/primitives 为子命名空间，using 声明不适用

    using ui::terminal::canvas;
    using ui::terminal::rect;
    using ui::terminal::list_view;
    using ui::terminal::list_view_item;
    using ui::terminal::text_input;
    using ui::terminal::text_input_config;
    using ui::terminal::terminal_console_output;
    using ui::terminal::spinner;
    using ui::terminal::spinner_config;
    using ui::terminal::terminal_ui_manager;
    using ui::terminal::input_event;
    using ui::terminal::border_style;
    using ui::terminal::log_level;
    using parser::json::json_value;

    // ===== 日志收集（print → callback，不直写终端） =====
    std::mutex g_log_mutex;
    std::deque<std::string> g_pending_logs;  // 尚未送达 console_output 的日志行
    std::optional<std::exception_ptr> g_worker_exception;  // 后台构造异常（跨线程传递）

    // null 流缓冲：让 std::cout（print 的出口）静音，保护差异渲染画面
    struct null_streambuf : std::streambuf {
        int_type overflow(int_type ch) override { return ch; }
        std::streamsize xsputn(const char*, std::streamsize n) override { return n; }
    };

    // ===== 焦点区（三区间循环切换） =====
    enum class focus_zone { left_list = 0, right_top = 1, right_bottom = 2 };

    // ===== 工具格式徽标 =====
    std::string format_badge(AI::tool::tool_format fmt) {
        switch (fmt) {
            case AI::tool::tool_format::py:   return "py";
            case AI::tool::tool_format::bat:  return "bat";
            case AI::tool::tool_format::ps1:  return "ps1";
            case AI::tool::tool_format::exe:  return "exe";
        }
        return "?";
    }

    // ===== key=value 易读格式 → JSON 值（类型推断） =====
    // 数字/布尔/null/带引号字符串/数组/对象按字面解析；解析失败视为字符串
    json_value infer_kv_value(const std::string& raw) {
        if (raw.empty()) return json_value(std::string(""));
        try {
            return json_value::parse(raw);
        } catch (...) {
            return json_value(raw);
        }
    }

    // 易读格式 "key=value key=value ..."（空格分隔）→ JSON 对象
    // 成功返回 true；失败时 out_err 给出首个非法 token
    bool parse_readable_args(const std::string& text,
                             json_value& out_obj, std::string& out_err) {
        std::istringstream iss(text);
        std::string token;
        bool any = false;
        while (iss >> token) {
            auto eq = token.find('=');
            if (eq == std::string::npos || eq == 0) {
                out_err = "非法 token（应为 key=value）: " + token;
                return false;
            }
            std::string key = token.substr(0, eq);
            std::string val = token.substr(eq + 1);
            out_obj[key] = infer_kv_value(val);
            any = true;
        }
        if (!any) {
            out_err = "空命令";
            return false;
        }
        return true;
    }

    // ===== pretty JSON（2 空格缩进，逐行输出供 console_output 承载） =====
    void pretty_lines(const json_value& v, int indent, std::vector<std::string>& out) {
        const std::string pad(static_cast<size_t>(indent), ' ');
        switch (v.type()) {
            case parser::json::value_type::object: {
                const auto& obj = v.as_object();
                if (obj.empty()) { out.push_back(pad + "{}"); return; }
                out.push_back(pad + "{");
                size_t i = 0;
                for (const auto& [k, val] : obj) {
                    std::string line = pad + "  \"" + k + "\": ";
                    if (val.is_object() || val.is_array()) {
                        out.push_back(line);
                        pretty_lines(val, indent + 2, out);
                    } else {
                        line += val.serialize();
                    }
                    if (++i < obj.size()) line += ",";
                    if (!(val.is_object() || val.is_array())) out.push_back(line);
                    else out.back() += ",";
                }
                out.push_back(pad + "}");
                break;
            }
            case parser::json::value_type::array: {
                const auto& arr = v.as_array();
                if (arr.empty()) { out.push_back(pad + "[]"); return; }
                out.push_back(pad + "[");
                for (size_t i = 0; i < arr.size(); ++i) {
                    if (arr[i].is_object() || arr[i].is_array()) {
                        pretty_lines(arr[i], indent + 2, out);
                    } else {
                        out.push_back(pad + "  " + arr[i].serialize());
                    }
                    if (i + 1 < arr.size()) out.back() += ",";
                }
                out.push_back(pad + "]");
                break;
            }
            default:
                out.push_back(pad + v.serialize());
                break;
        }
    }

    // ===== UI 主状态 =====
    struct ui_state {
        // 数据（构造完成后可用）
        std::unique_ptr<AI::tool::ToolExecutor> executor;
        std::vector<AI::tool::ToolList> tools;

        // 三区控件
        list_view tool_list_view;
        terminal_console_output console{rect{0, 0, 1, 1}};
        std::optional<text_input> input;

        // 右上自绘滚动区（call_word pretty 行 + 滚动偏移）
        // 说明：不用 code_renderer——其实现的 scroll_y_ 不参与渲染（控件缺陷），
        // 滚动会失效；自绘行渲染保证"固定高度可滚动"验收点真实成立。
        std::vector<std::string> help_lines;
        int help_scroll = 0;

        // 焦点与选择
        focus_zone focus = focus_zone::left_list;
        int current_tool_index = -1;   // 右上当前展示的工具下标
        bool need_help_refresh = true; // 左区选择变化 → 刷新右上

        // 布局（resize 时重算）
        int left_w = 24;
        int rx = 25, rw = 55;      // 右区起点/宽
        int top_h = 12;            // 右上高度（含下边框行）
        int help_vis_h = 6;        // 右上可视行数（top_h-3，draw 前已知）

        // 帧计时（text_input 光标闪烁）
        std::chrono::steady_clock::time_point last_blink;
    };

    // ===== 布局计算 =====
    void compute_layout(ui_state& st, int W, int H) {
        st.left_w = W / 4;
        if (st.left_w < 18) st.left_w = 18;
        if (st.left_w > 34) st.left_w = 34;
        if (st.left_w > W / 2) st.left_w = W / 2;

        st.rx = st.left_w + 1;          // 1 列留给左右分隔线
        st.rw = W - st.rx;
        if (st.rw < 20) st.rw = 20;

        st.top_h = H * 55 / 100;        // 右上固定高度（面板不占最后一行）
        if (st.top_h < 6) st.top_h = 6;
        if (st.top_h > H - 8) st.top_h = H - 8;

        // 最后一行 y=H-1 为底部提示行（画在所有面板边框之外）
        int panel_bottom = H - 1;       // 面板区下界（不含提示行）
        int input_y = panel_bottom - 5; // 输入框 3 行：input_y..input_y+2，底边框在 panel_bottom-1
        int out_y = st.top_h + 1;
        int out_h = input_y - 1 - out_y;
        if (out_h < 1) out_h = 1;

        rect out_rect{st.rx + 1, out_y, st.rw - 2, out_h};
        st.console.set_bounds(out_rect);

        rect in_rect{st.rx + 2, input_y, st.rw - 4, 3};
        std::string keep = st.input ? st.input->get_text() : std::string();
        text_input_config cfg;
        cfg.placeholder = "key=value ... 或 {json}，回车执行，Tab 切换焦点，Esc 退出";
        cfg.max_length = 512;
        st.input.emplace(in_rect, cfg);
        if (!keep.empty()) st.input->set_text(keep);

        // 右上自绘内容区（上边框 1 行 + 下边框分隔线 1 行 + 空白 1 行）
        st.help_vis_h = st.top_h - 3;
        if (st.help_vis_h < 1) st.help_vis_h = 1;
    }

    // ===== 右上：按当前选中工具刷新 call_word 展示 =====
    void refresh_help(ui_state& st) {
        int sel = st.tool_list_view.get_highlight();
        st.help_lines.clear();
        st.help_scroll = 0;

        if (sel < 0 || sel >= static_cast<int>(st.tools.size())) {
            st.current_tool_index = -1;
            st.help_lines.push_back("(未选择工具)");
            return;
        }
        st.current_tool_index = sel;
        const auto& tool = st.tools[static_cast<size_t>(sel)];
        if (!tool.call_word || !tool.call_word->is_object()) {
            st.help_lines.push_back("# 工具 " + tool.name + " 缺失 --help (call_word)");
            return;
        }

        std::vector<std::string> lines;
        pretty_lines(*tool.call_word, 0, lines);
        st.help_lines = std::move(lines);
    }

    // 右上滚动钳制：最大偏移 = 内容行数 - 可视行数
    void clamp_help_scroll(ui_state& st) {
        int max_scroll = static_cast<int>(st.help_lines.size()) - st.help_vis_h;
        if (max_scroll < 0) max_scroll = 0;
        if (st.help_scroll > max_scroll) st.help_scroll = max_scroll;
        if (st.help_scroll < 0) st.help_scroll = 0;
    }

    // 右上滚动处理：↑↓ 行滚、PageUp/PageDown 页滚、Home/End 首尾
    void handle_help_key(ui_state& st, int key) {
        clamp_help_scroll(st);
        int page = std::max(1, st.help_vis_h - 1);
        int max_scroll = static_cast<int>(st.help_lines.size()) - st.help_vis_h;
        if (max_scroll < 0) max_scroll = 0;

        if (key == ui::terminal::key::up)            st.help_scroll -= 1;
        else if (key == ui::terminal::key::down)     st.help_scroll += 1;
        else if (key == ui::terminal::key::page_up)   st.help_scroll -= page;
        else if (key == ui::terminal::key::page_down) st.help_scroll += page;
        else if (key == ui::terminal::key::home)      st.help_scroll = 0;
        else if (key == ui::terminal::key::end_)      st.help_scroll = max_scroll;

        clamp_help_scroll(st);
    }

    // ===== 日志排干：把收集到的 print 日志送进 console_output =====
    void drain_logs(ui_state& st, bool limit_tail, size_t tail_n = 200) {
        std::deque<std::string> batch;
        {
            std::lock_guard<std::mutex> lk(g_log_mutex);
            batch.swap(g_pending_logs);
        }
        if (batch.empty()) return;
        if (limit_tail && batch.size() > tail_n) {
            batch.erase(batch.begin(),
                        batch.end() - static_cast<std::ptrdiff_t>(tail_n));
        }
        for (auto& line : batch) st.console.append(line, log_level::info);
    }

    // ===== 执行选中工具（双格式命令解析 + 回显） =====
    void execute_command(ui_state& st) {
        if (!st.input) return;
        const std::string text = st.input->get_text();
        st.input->clear();
        if (text.empty()) return;

        // 执行目标与右上展示同源：均取高亮下标（↑↓ 即选择）
        int sel = st.tool_list_view.get_highlight();
        if (sel < 0 || sel >= static_cast<int>(st.tools.size())) {
            st.console.append("! 请先在左侧列表选择工具（↑↓ 移动，回车送焦命令行）",
                              log_level::warning);
            return;
        }
        const auto& tool = st.tools[static_cast<size_t>(sel)];

        // 双格式：'{' 开头纯 JSON 直作 args；否则 key=value 空格分隔转 JSON
        json_value tool_args;
        std::string arg_err;
        std::string t = text;
        while (!t.empty() && (t.front() == ' ' || t.front() == '\t')) t.erase(t.begin());
        if (!t.empty() && t.front() == '{') {
            try {
                tool_args = json_value::parse(t);
                if (!tool_args.is_object()) {
                    st.console.append("✕ 命令必须是 JSON 对象 {...}", log_level::error);
                    return;
                }
            } catch (const std::exception& e) {
                st.console.append(std::string("✕ JSON 解析失败: ") + e.what(),
                                  log_level::error);
                return;
            }
        } else {
            if (!parse_readable_args(t, tool_args, arg_err)) {
                st.console.append("✕ " + arg_err, log_level::error);
                return;
            }
        }

        // 输入回显
        st.console.append("> " + text, log_level::debug);

        // 组装 tool 模块模型输入规范并执行（唯一执行通道）
        json_value call;
        call["name"] = tool.name;
        call["args"] = std::move(tool_args);
        auto result = st.executor->execute(std::make_shared<json_value>(std::move(call)));

        if (result.ok() && result.value()) {   // value(): shared_ptr，上下文转 bool
            const json_value& rv = *result.value();
            bool tool_error = rv.is_object() && rv["status"].is_string() &&
                              rv["status"].as_string() == "error";
            std::vector<std::string> lines;
            pretty_lines(rv, 0, lines);
            log_level lvl = tool_error ? log_level::error : log_level::info;
            for (auto& ln : lines) st.console.append(ln, lvl);
        } else {
            st.console.append(std::string("✕ 执行失败: ") + result.error_string(),
                              log_level::error);
        }
    }

    // ===== 一帧绘制 =====
    void draw_frame(ui_state& st, canvas& cvs, int W, int H) {
        cvs.clear();

        const int panel_bottom = H - 1;  // 最后一行为全局提示行，不属任何面板

        // 焦点区边框配色
        auto zone_border = [&](focus_zone z) {
            return st.focus == z ? colors::opencode::accent
                                 : colors::opencode::border;
        };

        // ---- 左区：工具列表 ----
        rect left_rect{0, 0, st.left_w, panel_bottom};
        std::string left_title = " 工具列表 (" +
            std::to_string(st.tools.size()) + ") [Tab] ";
        primitives::draw_titled_border(cvs, left_rect, left_title,
                                       border_style::single,
                                       zone_border(focus_zone::left_list),
                                       colors::opencode::bg,
                                       colors::opencode::title);
        rect list_area{1, 1, st.left_w - 2, panel_bottom - 2};
        st.tool_list_view.render(cvs, list_area);

        // 左右分隔线
        cvs.draw_vertical_line(st.left_w, 0, panel_bottom, U'│',
                               colors::opencode::border);

        // ---- 右上：call_word 展示（固定高度） ----
        rect top_rect{st.rx, 0, st.rw, st.top_h};
        std::string top_title = " --help ";
        if (st.current_tool_index >= 0 &&
            st.current_tool_index < static_cast<int>(st.tools.size())) {
            const auto& tool = st.tools[static_cast<size_t>(st.current_tool_index)];
            top_title = " --help: " + tool.name + " [" +
                format_badge(tool.format) + "] ";
        }
        primitives::draw_titled_border(cvs, top_rect, top_title,
                                       border_style::single,
                                       zone_border(focus_zone::right_top),
                                       colors::opencode::bg,
                                       colors::opencode::title);
        // 右上内容：自绘滚动行渲染（help_scroll 起始，可视 help_vis_h 行）
        {
            clamp_help_scroll(st);
            const auto& pal_lines = st.help_lines;
            int w = st.rw - 3;                 // 左右内缩 1 列 + 右侧滚动条预留 1 列
            if (w < 1) w = 1;
            for (int i = 0; i < st.help_vis_h; ++i) {
                int li = st.help_scroll + i;
                if (li >= static_cast<int>(pal_lines.size())) break;
                cvs.draw_text_bounded(st.rx + 1, 1 + i, w, pal_lines[li],
                                      colors::opencode::fg, colors::opencode::bg);
            }
            // 内容超出可视高度时画右缘滚动条
            int total = static_cast<int>(pal_lines.size());
            if (total > st.help_vis_h) {
                int track_h = st.help_vis_h;
                int thumb_h = std::max(1, track_h * track_h / total);
                int max_scroll = total - st.help_vis_h;
                int thumb_y = max_scroll > 0
                    ? (st.help_scroll * (track_h - thumb_h)) / max_scroll : 0;
                for (int i = 0; i < track_h; ++i) {
                    bool thumb = i >= thumb_y && i < thumb_y + thumb_h;
                    cvs.set_cell(st.rx + st.rw - 2, 1 + i,
                                 cell{thumb ? U'█' : U'│',
                                      thumb ? colors::opencode::accent
                                            : colors::opencode::dim,
                                      colors::opencode::bg});
                }
            }
        }

        // ---- 右上/右下分隔线 ----
        cvs.draw_horizontal_line(st.rx, st.top_h - 1, st.rw, U'─',
                                 colors::opencode::border);

        // ---- 右下：命令行 + 结果回显 ----
        rect bottom_rect{st.rx, st.top_h, st.rw, panel_bottom - st.top_h};
        primitives::draw_titled_border(cvs, bottom_rect, " 命令交互 [Enter执行] ",
                                       border_style::single,
                                       zone_border(focus_zone::right_bottom),
                                       colors::opencode::bg,
                                       colors::opencode::title);
        st.console.render(cvs);
        if (st.input) st.input->render(cvs);

        // 底部提示行
        cvs.draw_text(1, H - 1,
                      " Tab 切换焦点 | 左区↑↓选择 回车刷右上并送焦命令行 | Esc 退出 ",
                      colors::opencode::dim);

        cvs.render();
    }

    // ===== 加载占位（spinner + 后台构造 ToolExecutor） =====
    // 返回 true=加载完成；false=后台线程异常（异常对象经 out_err 传出，避免卡死占位屏）
    bool run_loading(std::atomic<bool>& done, std::exception_ptr& out_ex) {
        auto& ui = terminal_ui_manager::instance();
        int W = ui.get_terminal_width();
        int H = ui.get_terminal_height();
        canvas cvs(W, H);

        spinner_config sp_cfg;
        sp_cfg.text = " 正在扫描 res/tools 并初始化工具（venv/依赖可能较慢）...";
        sp_cfg.frame_interval_ms = 80;
        spinner sp(sp_cfg);

        std::exception_ptr ex;
        while (!done.load(std::memory_order_acquire) && !ex) {
            cvs.clear();
            primitives::draw_titled_border(cvs, rect{0, 0, W, H},
                                           " 脚本管理器 script-manager ",
                                           border_style::rounded,
                                           colors::opencode::border,
                                           colors::opencode::bg,
                                           colors::opencode::title);
            cvs.draw_text(4, 2, "加载中", colors::opencode::fg);
            sp.next_frame();
            sp.render(cvs, 4, 3);
            cvs.render();
            // 异常传播带内联探测（worker 里 store 前若有未捕获异常会终止进程，
            // 故 worker 内已捕获写入本槽；此处轮询取走）
            {
                std::lock_guard<std::mutex> lk(g_log_mutex);
                if (g_worker_exception) {
                    ex = *g_worker_exception;
                    g_worker_exception.reset();
                }
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(80));
        }
        out_ex = ex;
        return ex == nullptr;
    }

} // namespace

int run_ui_app() {
    // ===== 1. UI 模式 stdout 纪律：print 静音 + 日志收集（保护差异渲染画面）=====
    // print() 无条件写 std::cout（print.cpp make_print_string 仅受 TTY 门控着色）；
    // 把 cout 换到 null 缓冲使其不落终端，日志经 set_output_callback 收集，
    // 由 console_output 统一呈现（环形缓冲承载执行历史）。
    null_streambuf null_buf;
    std::streambuf* saved_cout_buf = std::cout.rdbuf(&null_buf);
    MES::set_output_callback([](MES::print_type, const std::string& s) {
        if (s.empty()) return;
        std::lock_guard<std::mutex> lk(g_log_mutex);
        g_pending_logs.push_back(s);
        while (g_pending_logs.size() > 500) g_pending_logs.pop_front();
    });

    // ===== 2. 初始化终端 + 加载占位（后台线程构造 ToolExecutor）=====
    auto& ui = terminal_ui_manager::instance();
    ui.initialize({});
    // 必须启用 raw 模式：poll_event_nowait 依赖 h_stdin_ 句柄有效（否则永远无事件）
    ui.enable_raw_mode();
    ui.hide_cursor();

    std::atomic<bool> loaded{false};
    ui_state st;
    std::thread worker([&] {
        try {
            st.executor = std::make_unique<AI::tool::ToolExecutor>();
        } catch (...) {
            // 异常跨线程传递，避免未捕获异常直接 terminate 或 spinner 永转
            std::lock_guard<std::mutex> lk(g_log_mutex);
            g_worker_exception = std::current_exception();
        }
        loaded.store(true, std::memory_order_release);
    });

    std::exception_ptr load_ex;
    bool load_ok = run_loading(loaded, load_ex);   // 主线程画 spinner，直到构造完成
    worker.join();
    if (!load_ok || !st.executor) {
        // 构造失败：退出占位屏，把异常打到恢复后的 stdout/stderr
        ui.clear_screen();
        ui.shutdown();
        std::cout.rdbuf(saved_cout_buf);
        MES::set_output_callback(nullptr);
        std::cerr << "脚本管理器初始化失败（ToolExecutor 构造异常）\n";
        if (load_ex) {
            try { std::rethrow_exception(load_ex); }
            catch (const std::exception& e) { std::cerr << "  原因: " << e.what() << "\n"; }
            catch (...) { std::cerr << "  原因: 未知异常\n"; }
        }
        return 1;
    }

    // 工具列表（ToolExecutor 未公开内部列表，经同一 init_tool_list 扫描函数获取；
    // venv 已就绪，本次扫描为纯探测，开销小——与 tools/list 的懒加载同策略）
    AI::tool::init_tool_list(st.tools);

    // ===== 3. 三区布局与控件填充 =====
    int W = ui.get_terminal_width();
    int H = ui.get_terminal_height();
    compute_layout(st, W, H);

    std::vector<list_view_item> items;
    for (size_t i = 0; i < st.tools.size(); ++i) {
        const auto& tool = st.tools[i];
        items.emplace_back(static_cast<int>(i),
                           "[" + format_badge(tool.format) + "] " + tool.name);
    }
    st.tool_list_view.add_items(items);
    if (!items.empty()) {
        st.tool_list_view.set_highlight(0);
        st.tool_list_view.select_item(0);
    }
    refresh_help(st);

    drain_logs(st, /*limit_tail=*/true);  // 构造期日志导入回显区（尾部 200 行）
    if (st.tools.empty())
        st.console.append("! 未扫描到任何工具（检查 exe 旁 res/tools/）",
                          log_level::warning);

    // ===== 4. 主循环 =====
    canvas cvs(W, H);
    st.last_blink = std::chrono::steady_clock::now();
    bool running = true;

    while (running) {
        // resize：重排布局并重建画布
        if (ui.check_terminal_resize()) {
            W = ui.get_terminal_width();
            H = ui.get_terminal_height();
            compute_layout(st, W, H);
            cvs.resize(W, H);
        }

        // 右上刷新（左区选择变化）
        if (st.need_help_refresh) {
            refresh_help(st);
            st.need_help_refresh = false;
        }

        // 排干日志 → console_output
        drain_logs(st, false);

        // 光标闪烁
        auto now = std::chrono::steady_clock::now();
        if (std::chrono::duration_cast<std::chrono::milliseconds>(
                now - st.last_blink).count() >= 500) {
            if (st.input) st.input->toggle_cursor();
            st.last_blink = now;
        }

        draw_frame(st, cvs, W, H);

        // ---- 事件分发 ----
        input_event ev = ui.poll_event_nowait();
        if (ev.type != input_event::kind::key) {
            std::this_thread::sleep_for(std::chrono::milliseconds(16));
            continue;
        }
        int key = ev.key;
        if (key == ui.KEY_NONE || key == 0) {
            std::this_thread::sleep_for(std::chrono::milliseconds(16));
            continue;
        }

        // Esc：全局退出（不进控件）
        if (key == '\x1b') { running = false; break; }

        // Tab：三区间焦点循环（Windows 键盘翻译层不区分 Shift-Tab 与 Tab，
        // 后者为同码，三区单向循环即可到达任一区）
        if (key == '\t') {
            switch (st.focus) {
                case focus_zone::left_list:
                    st.focus = focus_zone::right_top; break;
                case focus_zone::right_top:
                    st.focus = focus_zone::right_bottom; break;
                case focus_zone::right_bottom:
                    st.focus = focus_zone::left_list; break;
            }
            continue;
        }

        switch (st.focus) {
            case focus_zone::left_list: {
                // ↑↓ 移动；回车：选中 + 刷右上 + 送焦右下；PageUp/PageDown 翻页
                if (key == ui::terminal::key::up || key == ui::terminal::key::down ||
                    key == ui::terminal::key::page_up ||
                    key == ui::terminal::key::page_down ||
                    key == ui::terminal::key::home || key == ui::terminal::key::end_) {
                    st.tool_list_view.handle_key(key);
                    st.need_help_refresh = true;
                } else if (key == '\r') {
                    int hl = st.tool_list_view.get_highlight();
                    const auto* item = st.tool_list_view.get_item(hl);  // 空列表返回 nullptr
                    if (item) {
                        st.tool_list_view.select_item(item->id);
                        st.need_help_refresh = true;
                        st.focus = focus_zone::right_bottom;  // 送焦命令行
                    }
                }
                break;
            }
            case focus_zone::right_top: {
                // ↑↓/Page/Home/End 滚动 call_word 展示（自绘滚动偏移）
                if (key == ui::terminal::key::up || key == ui::terminal::key::down ||
                    key == ui::terminal::key::page_up ||
                    key == ui::terminal::key::page_down ||
                    key == ui::terminal::key::home || key == ui::terminal::key::end_) {
                    handle_help_key(st, key);
                }
                break;
            }
            case focus_zone::right_bottom: {
                // ↑↓/Page：滚动结果回显（console_output 环形历史）
                if (key == ui::terminal::key::up || key == ui::terminal::key::down ||
                    key == ui::terminal::key::page_up ||
                    key == ui::terminal::key::page_down) {
                    st.console.handle_key(key);
                    break;
                }
                // 其余交 text_input：回车执行，可打印字符编辑
                if (st.input && st.input->handle_key(key)) {
                    if (key == '\r') execute_command(st);
                }
                break;
            }
        }
    }

    // ===== 5. 退出：先恢复 std::cout（清屏/关帧要落到真终端），再收尾 =====
    std::cout.rdbuf(saved_cout_buf);
    MES::set_output_callback(nullptr);
    ui.clear_screen();
    ui.shutdown();
    std::cout << ansi::reset << ansi::cursor_show;
    std::cout.flush();
    return 0;
}
