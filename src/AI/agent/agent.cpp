#include "AI/agent/agent.hpp"

#include "AI/agent/perception.hpp"
#include "AI/tool/tool_executor.hpp"
#include "message/print.hpp"

#include <algorithm>
#include <chrono>
#include <ctime>
#include <future>
#include <string>
#include <utility>
#include <vector>

// 轮转主循环实现。
//
// 结构约定（阅读本文件的三条主线）：
//   1. run() 的循环条件只有「停止标志 + 会话号」，循环体里没有 break、没有轮数比较、
//      没有完成判据；退出只有两条路——宿主 stop() 置位，或模型侧硬错故障停。
//   2. 故障停全部走 enter_fault_stop()，全文件恰好两处调用：主 LLM 退避重试耗尽、
//      摘要重试耗尽。工具失败、解析失败、外援失败都不经过它。
//   3. 两套 JSON 类型的互转在 tool_bridge.cpp，本文件只接触文本与 ToolDoc。

namespace AI::agent {

    namespace {

        using steady_clock = std::chrono::steady_clock;

        // 达到工具块配额后注入的强制收束指令：以 system 消息置于本轮消息序列首位
        constexpr const char* kForceCloseout =
            "【强制收束】本流转的工具调用已达上限，禁止再输出 [工具]，"
            "本轮只允许输出 [回答] 与 [摘要]，且 [摘要] 必须非空。";

        // 头部保留 + 截断标注；limit<=0 表示不截断
        std::string truncate_head(const std::string& text, std::size_t limit) {
            if (limit == 0 || text.size() <= limit) return text;
            std::string out = text.substr(0, limit);
            out += "\n…（超长已截断：原文 " + std::to_string(text.size()) + " 字符，仅保留头部）";
            return out;
        }

        // 本地时间（毫秒级精度不需要，秒级即可）；失败时返回空串
        std::string now_text() {
            const std::time_t now = std::time(nullptr);
            std::tm local{};
#if defined(_WIN32)
            localtime_s(&local, &now);
#else
            localtime_r(&now, &local);
#endif
            char buffer[32] = {};
            if (std::strftime(buffer, sizeof(buffer), "%Y-%m-%d %H:%M:%S", &local) == 0) {
                return std::string();
            }
            return buffer;
        }

        // task_list 内存态 → 文本（保持 add 顺序，空清单返回空串）
        std::string render_tasks(const std::vector<TaskEntry>& tasks) {
            std::string out;
            for (const TaskEntry& task : tasks) {
                if (!out.empty()) out += '\n';
                out += std::to_string(task.id);
                out += task.done ? ". [x] " : ". [ ] ";
                out += task.text;
            }
            return out;
        }

        // 「本轮有任何输出字段吗」：[工具]/[外援]/[回答]/[摘要] 任一非空即有
        bool has_any_output(const AgentOutput& output) {
            return !output.tool_calls.empty() || !output.helper_request.empty() ||
                   !output.answer.empty() || !output.summary.empty();
        }

        // 指数退避：base * 2^attempt，夹到上限
        long long backoff_ms(long long base, long long cap, int attempt) {
            long long delay = base;
            for (int i = 0; i < attempt && delay < cap; ++i) {
                delay *= 2;
            }
            return std::min(delay, cap);
        }

    }  // namespace

    // ---------------------------------------------------------------------
    // 构造 / 析构
    // ---------------------------------------------------------------------

    agent_loop::agent_loop(std::shared_ptr<AI::llm::llm_client> main_client,
                           std::shared_ptr<AI::llm::llm_client> helper_client,
                           Preset preset,
                           agent_config config,
                           EmbeddedToolOptions tool_options)
        : m_main_client(std::move(main_client)),
          m_helper_client(std::move(helper_client)),
          m_preset(std::move(preset)),
          m_config(std::move(config))
    {
        // 感知依赖：宿主注入则复用，留空则回落默认工厂；
        // 同一实例回填给内嵌工具，保证 focus_window 的一次性告警只属于一个实例。
        m_prober = tool_options.prober ? tool_options.prober : make_default_foreground_prober();
        m_grabber = tool_options.grabber ? tool_options.grabber : make_default_screen_grabber();
        tool_options.prober = m_prober;
        tool_options.grabber = m_grabber;
        if (tool_options.sleep_cap_ms <= 0) {
            tool_options.sleep_cap_ms = m_config.sleep_cap_ms;
        }

        // 工具通道：构造期唯一一次扫描，随后经 ToolExecutor 注入，之后不再扫描
        std::vector<AI::tool::ToolList> script_tools;
        AI::tool::init_tool_list(script_tools);
        m_executor = std::make_unique<AI::tool::ToolExecutor>(std::move(script_tools));
        m_tool_state = register_embedded_tools(*m_executor, tool_options);

        // 工具文档与 parallel_safe 标记：构造期固化，之后每轮只读
        m_tool_docs = bridge::tool_docs(*m_executor);
        for (const AI::tool::EmbeddedTool& tool : m_executor->list_embedded_tools()) {
            m_parallel_safe[tool.name] = tool.parallel_safe;
        }

        if (!m_main_client) {
            print(MES::_war, "<AI_Agent>主 llm_client 为空，首次调用将按模型侧硬错处理");
        }
    }

    agent_loop::~agent_loop() {
        m_stop.store(true);
        retire_worker();
    }

    // ---------------------------------------------------------------------
    // 生命周期
    // ---------------------------------------------------------------------

    void agent_loop::retire_worker() {
        std::thread worker;
        {
            // 句柄在锁内移出、在锁外 join：回调里调用 stop() 时不会与本函数互相等锁
            std::lock_guard<std::mutex> lock(m_thread_mutex);
            worker = std::move(m_worker);
        }
        if (!worker.joinable()) return;
        if (worker.get_id() == std::this_thread::get_id()) {
            worker.detach();   // 工作线程自身发起的重启/析构：不能自 join
        } else {
            worker.join();
        }
    }

    void agent_loop::start() {
        // 会话号递增让旧工作线程在下一轮边界自行退出；m_stop 复位以支持重启
        const std::uint64_t session = ++m_session;
        m_stop.store(false);
        retire_worker();

        std::lock_guard<std::mutex> lock(m_thread_mutex);
        m_worker = std::thread(&agent_loop::run, this, session);
    }

    void agent_loop::stop() {
        // 只置标志：轮次边界生效，不打断进行中的 LLM 调用，也不会在置位后发起新调用
        m_stop.store(true);
    }

    bool agent_loop::running() const {
        return m_running.load();
    }

    // ---------------------------------------------------------------------
    // 提交与只读查询
    // ---------------------------------------------------------------------

    void agent_loop::submit(std::string text) {
        std::lock_guard<std::mutex> lock(m_input_mutex);
        m_input_queue.push_back(std::move(text));
    }

    std::string agent_loop::take_user_message() {
        std::lock_guard<std::mutex> lock(m_input_mutex);
        if (m_input_queue.empty()) return std::string();
        std::string text = std::move(m_input_queue.front());
        m_input_queue.pop_front();
        return text;
    }

    std::uint64_t agent_loop::round_count() const {
        return m_round.load();
    }

    std::string agent_loop::memory() const {
        std::lock_guard<std::mutex> lock(m_state_mutex);
        return m_memory;
    }

    std::shared_ptr<AgentToolState> agent_loop::tool_state() const {
        return m_tool_state;
    }

    const agent_config& agent_loop::config() const {
        return m_config;
    }

    void agent_loop::set_on_turn(on_turn_fn callback) {
        std::lock_guard<std::mutex> lock(m_callback_mutex);
        m_on_turn = std::move(callback);
    }

    void agent_loop::set_on_error(on_error_fn callback) {
        std::lock_guard<std::mutex> lock(m_callback_mutex);
        m_on_error = std::move(callback);
    }

    void agent_loop::emit_turn(const agent_turn& turn) {
        on_turn_fn callback;
        {
            std::lock_guard<std::mutex> lock(m_callback_mutex);
            callback = m_on_turn;
        }
        if (callback) callback(turn);
    }

    // ---------------------------------------------------------------------
    // 等待原语
    // ---------------------------------------------------------------------

    bool agent_loop::sleep_ms(long long milliseconds) {
        if (milliseconds <= 0) return !m_stop.load();
        const steady_clock::time_point deadline =
            steady_clock::now() + std::chrono::milliseconds(milliseconds);
        while (steady_clock::now() < deadline) {
            if (m_stop.load()) return false;
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
        return !m_stop.load();
    }

    // ---------------------------------------------------------------------
    // 主循环
    // ---------------------------------------------------------------------

    void agent_loop::run(std::uint64_t session) {
        m_running.store(true);
        // 唯一退出条件：宿主 stop() 或模型侧硬错（enter_fault_stop 置位）；
        // 会话号不匹配表示 start() 已经换代，旧线程在轮次边界退位
        while (!m_stop.load() && m_session.load() == session) {
            step();
            if (m_config.min_interval_ms > 0) {
                sleep_ms(m_config.min_interval_ms);   // 默认 0：本分支不进入
            }
        }
        m_running.store(false);
    }

    // ---------------------------------------------------------------------
    // 单轮
    // ---------------------------------------------------------------------

    void agent_loop::step() {
        agent_turn turn;
        turn.round = ++m_round;              // 轮次在轮开始时递增，跨重启保留
        turn.user_message = take_user_message();

        const std::string rendered = render_context(m_preset, build_input(turn.user_message),
                                                    m_tool_docs);
        std::vector<AI::llm::llm_message> messages;
        messages.push_back(build_user_message(rendered));
        if (m_force_closeout) {
            messages.insert(messages.begin(), AI::llm::llm_message::system(kForceCloseout));
        }

        // 1) 主 LLM（指数退避重试；stop() 置位后不再发起任何新调用）
        std::string raw;
        const llm_status status = call_main(messages, raw, turn.llm_calls);
        if (status == llm_status::stopped) {
            turn.aborted = true;
            emit_turn(turn);
            return;
        }
        if (status == llm_status::fault) {
            return;                          // 已 on_error + 故障停
        }

        // 2) 解析：两套协议皆失败按空输出继续轮转，不重试不故障停
        AgentOutput output = parse_output(raw);
        turn.parse_failed = !output.ok;

        if (output.ok && has_any_output(output) && output.summary.empty()) {
            // 3) 摘要校验：有输出而 [摘要] 为空 → 用同一份渲染上下文重试；
            //    重试与就绪判定都写在循环条件里，循环体内部没有提前退出语句
            turn.summary_retried = true;
            while (turn.summary_retries < m_config.summary_retry &&
                   (!output.ok || output.summary.empty())) {
                ++turn.summary_retries;
                std::string retry_raw;
                const llm_status retry_status = call_main(messages, retry_raw, turn.llm_calls);
                if (retry_status == llm_status::stopped) {
                    turn.aborted = true;
                    emit_turn(turn);
                    return;
                }
                if (retry_status == llm_status::fault) {
                    return;
                }
                output = parse_output(retry_raw);
            }
            if (!output.ok || output.summary.empty()) {
                // 重试耗尽仍无摘要 → 模型侧硬错：on_error + 故障停（绝不伪造、不拿工具结果顶替）
                enter_fault_stop(agent_error_code::summary_empty,
                                 "第 " + std::to_string(turn.round) + " 轮 [摘要] 经 " +
                                     std::to_string(turn.summary_retries) + " 次重试仍为空");
                return;
            }
        }

        turn.answer = output.ok ? output.answer : std::string();
        turn.summary = output.ok ? output.summary : std::string();

        // 4) 静默轮：没有任何输出字段（含解析失败）→ 记状态后直接进入下一轮
        if (!output.ok || !has_any_output(output)) {
            turn.silent = true;
            turn.tools.clear();
            // 本轮没有工具调用：本流转收束，配额与强制收束指令一并复位
            m_tool_blocks = 0;
            m_force_closeout = false;
            emit_turn(turn);
            return;
        }

        // 5) 工具块：配额内执行，超配额只记状态不执行
        if (!output.tool_calls.empty()) {
            execute_block(output.tool_calls, turn);
        } else {
            m_tool_blocks = 0;               // 本轮无工具调用 → 本流转结束
            m_force_closeout = false;
        }

        // 6) 外援：独立第二个客户端；未配置时忽略并只打一次 _war；不占工具块配额
        if (!output.helper_request.empty()) {
            turn.helper_request = output.helper_request;
            if (m_helper_client) {
                turn.helper_reply = call_helper(output.helper_request);
                if (!turn.helper_reply.empty()) {
                    std::lock_guard<std::mutex> lock(m_state_mutex);
                    m_helper_reply = turn.helper_reply;
                }
            } else if (!m_helper_warned) {
                m_helper_warned = true;
                print(MES::_war, "<AI_Agent>未配置外援客户端，[外援] 请求被忽略");
            }
        }

        // 7) 非空摘要覆盖记忆槽；静默与解析失败轮不动记忆
        if (!output.summary.empty()) {
            std::lock_guard<std::mutex> lock(m_state_mutex);
            m_memory = output.summary;
        }

        emit_turn(turn);
        // 8) 无条件进入下一轮（循环体内无完成判据）
    }

    // ---------------------------------------------------------------------
    // 输入字段装配
    // ---------------------------------------------------------------------

    AgentInput agent_loop::build_input(const std::string& user_message) {
        AgentInput input;
        if (m_tool_state) {
            input.user_profile = m_tool_state->user_profile;
            input.task_list = render_tasks(m_tool_state->tasks);
        }

        // [用户意图]：当前时间 + 焦点窗口（默认适配器查不到前台窗口时该行留空）
        input.user_intent = "时间: " + now_text() + "\n焦点窗口: ";
        if (m_prober) {
            const ForegroundWindow window = m_prober->probe();   // noexcept
            if (window.ok && !window.title.empty()) {
                input.user_intent += window.title;
            }
        }

        input.screen_content = m_screen_note;
        input.user_message = user_message;
        {
            std::lock_guard<std::mutex> lock(m_state_mutex);
            input.memory = m_memory;
            input.tool_results = truncate_head(m_tool_results, m_config.tool_result_limit);
            input.helper_reply = truncate_head(m_helper_reply, m_config.helper_reply_limit);
        }
        return input;
    }

    AI::llm::llm_message agent_loop::build_user_message(const std::string& rendered) {
        AI::llm::llm_message message(AI::llm::llm_role::user, rendered);

        // 上一轮 screen_capture 留下的图像：以多模态 part 附加一次后即消费
        if (m_pending_images.empty()) {
            return message;                   // 无图：纯文本消息，content 即渲染串
        }
        message.parts.push_back(AI::llm::llm_content_part::make_text(rendered));
        for (const image_attachment& image : m_pending_images) {
            message.parts.push_back(
                AI::llm::llm_content_part::make_image_base64(image.base64, image.mime));
        }
        m_pending_images.clear();
        return message;
    }

    // ---------------------------------------------------------------------
    // 工具块执行
    // ---------------------------------------------------------------------

    void agent_loop::execute_block(const std::vector<ToolCall>& calls, agent_turn& turn) {
        // 配额判定：本流转已执行 max_tool_blocks 块 → 第三块记状态但不执行
        if (m_tool_blocks >= m_config.max_tool_blocks) {
            turn.tool_block_rejected = true;
            print(MES::_war, "<AI_Agent>第 {} 轮工具块超出本流转上限 {}，已拒绝执行",
                  turn.round, m_config.max_tool_blocks);
            for (const ToolCall& call : calls) {
                tool_call_report record;
                record.name = call.name;
                record.args_json = call.args_json;
                record.executed = false;
                record.result = "已拒绝：本流转工具块已达上限 " +
                                std::to_string(m_config.max_tool_blocks) + "，本块未执行";
                turn.tools.push_back(std::move(record));
            }
            return;
        }

        // 新流转的首个工具块：清掉上一次流转的结果，再累积本次
        if (m_tool_blocks == 0) {
            std::lock_guard<std::mutex> lock(m_state_mutex);
            m_tool_results.clear();
        }

        // 执行策略：全部调用都是内嵌且 parallel_safe → 整块并行；
        // 否则整块串行兜底（脚本工具走子进程，恒串行）
        std::vector<bool> parallel(calls.size(), false);
        bool all_parallel = calls.size() > 1;
        for (std::size_t i = 0; i < calls.size(); ++i) {
            const auto it = m_parallel_safe.find(calls[i].name);
            parallel[i] = (it != m_parallel_safe.end()) && it->second;
            if (!parallel[i]) all_parallel = false;
        }

        std::vector<bridge::tool_run_result> results(calls.size());
        if (all_parallel) {
            try {
                std::vector<std::future<bridge::tool_run_result>> futures;
                futures.reserve(calls.size());
                for (std::size_t i = 0; i < calls.size(); ++i) {
                    futures.push_back(std::async(std::launch::async, [this, &calls, i]() {
                        return bridge::run_tool(*m_executor, calls[i].name, calls[i].args_json);
                    }));
                }
                for (std::size_t i = 0; i < futures.size(); ++i) {
                    results[i] = futures[i].get();
                }
            } catch (...) {
                // 并行启动失败 → 整块串行兜底（只补跑未出结果的调用）
                for (std::size_t i = 0; i < calls.size(); ++i) {
                    if (results[i].text.empty()) {
                        results[i] = bridge::run_tool(*m_executor, calls[i].name,
                                                      calls[i].args_json);
                    }
                }
            }
        } else {
            for (std::size_t i = 0; i < calls.size(); ++i) {
                results[i] = bridge::run_tool(*m_executor, calls[i].name, calls[i].args_json);
            }
        }

        // 结果入内部状态（[工具结果] 通道）+ 图像入下一轮附件
        {
            std::lock_guard<std::mutex> lock(m_state_mutex);
            for (std::size_t i = 0; i < calls.size(); ++i) {
                if (!m_tool_results.empty()) m_tool_results += '\n';
                m_tool_results += "第" + std::to_string(turn.round) + "轮 " + calls[i].name +
                                  ": " + results[i].text;
            }
        }
        for (std::size_t i = 0; i < calls.size(); ++i) {
            if (calls[i].name == "screen_capture") {
                if (!results[i].note.empty()) {
                    m_screen_note = results[i].note;
                } else if (!results[i].ok) {
                    m_screen_note = "屏幕截图失败: " + truncate_head(results[i].text, 300);
                }
            }
            if (results[i].has_image) {
                image_attachment image;
                image.base64 = results[i].image_base64;
                image.mime = results[i].image_mime;
                m_pending_images.push_back(std::move(image));
            }

            tool_call_report record;
            record.name = calls[i].name;
            record.args_json = calls[i].args_json;
            record.executed = true;
            record.result = results[i].text;
            turn.tools.push_back(std::move(record));
        }

        // 配额计数与强制收束：达到上限后下一轮注入 kForceCloseout
        ++m_tool_blocks;
        if (m_tool_blocks >= m_config.max_tool_blocks) {
            m_force_closeout = true;
        }
    }

    // ---------------------------------------------------------------------
    // LLM 调用
    // ---------------------------------------------------------------------

    agent_loop::llm_status agent_loop::call_main(const std::vector<AI::llm::llm_message>& messages,
                                                 std::string& out_text, int& out_calls) {
        out_text.clear();
        std::string last_error;
        const int attempts = 1 + std::max(0, m_config.llm_retry);

        for (int attempt = 0; attempt < attempts; ++attempt) {
            if (m_stop.load()) {
                return llm_status::stopped;   // stop() 置位后不再发起新的 LLM 调用
            }
            ++out_calls;

            AI::llm::llm_response response;
            if (!m_main_client) {
                response.error = "主 llm_client 为空";
            } else {
                try {
                    response = m_main_client->chat(messages, m_config.llm_options);
                } catch (const std::exception& e) {
                    response.error = e.what();
                } catch (...) {
                    response.error = "LLM 调用抛出未知异常";
                }
            }

            if (response.error.empty()) {
                out_text = response.content;
                return llm_status::ok;
            }
            last_error = response.error;

            if (attempt + 1 < attempts) {
                const long long delay = backoff_ms(m_config.llm_backoff_base_ms,
                                                   m_config.llm_backoff_max_ms, attempt);
                if (!sleep_ms(delay)) {
                    return llm_status::stopped;   // 退避等待中收到停止：不再发起下一次调用
                }
            }
        }

        // 模型侧硬错之一：退避重试耗尽 → on_error + 故障停
        enter_fault_stop(agent_error_code::llm_failed,
                         "主 LLM 连续 " + std::to_string(out_calls) + " 次调用失败: " + last_error);
        return llm_status::fault;
    }

    std::string agent_loop::call_helper(const std::string& request) {
        // 外援是独立的第二个 llm_client：失败只回灌错误文本，不进故障停
        std::vector<AI::llm::llm_message> messages;
        messages.push_back(AI::llm::llm_message::system(
            "你是智能体的外援。收到的消息格式是「当前状态|所需帮助」，"
            "请直接给出可执行的帮助内容，不要复述输入。"));
        messages.push_back(AI::llm::llm_message::user(request));

        AI::llm::llm_response response;
        try {
            response = m_helper_client->chat(messages, m_config.helper_llm_options);
        } catch (const std::exception& e) {
            response.error = e.what();
        } catch (...) {
            response.error = "外援调用抛出未知异常";
        }
        if (!response.error.empty()) {
            return "外援调用失败: " + response.error;
        }
        return response.content;
    }

    // ---------------------------------------------------------------------
    // 故障停（全文件仅两处调用：call_main 的退避耗尽、step 的摘要耗尽）
    // ---------------------------------------------------------------------

    void agent_loop::enter_fault_stop(agent_error_code code, const std::string& message) {
        agent_error error;
        error.code = code;
        error.round = m_round.load();
        error.message = message;

        print(MES::_err, "<AI_Agent>模型侧硬错，故障停: {}", message);
        m_stop.store(true);                    // 轮次边界退出；start() 仍可重启

        on_error_fn callback;
        {
            std::lock_guard<std::mutex> lock(m_callback_mutex);
            callback = m_on_error;
        }
        if (callback) callback(error);
    }

}
