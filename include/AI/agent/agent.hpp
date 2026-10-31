#pragma once
// 自流转轮转引擎：agent_loop
//
// 把预设、输入字段、工具文档装配成上下文送给主 LLM，解析输出后执行工具或请求外援，
// 把原始事实与模型摘要回灌进下一轮，然后无条件进入下一轮。
//
// 设计要点：
//   1. 永不自停：主循环没有轮数比较、没有完成判据，唯一的退出条件是宿主 stop()
//      或模型侧硬错故障停（LLM 退避重试后仍失败 / 摘要重试耗尽仍为空）。
//   2. 停止语义：stop() 只置停止标志，在轮次边界生效，不打断进行中的 LLM 调用；
//      置位之后工作线程不会再发起任何新的 LLM 调用（含重试与摘要重试）。
//      stop() 之后允许 start() 重启，轮次计数与记忆槽保留。
//   3. 线程模型：单一工作线程 + 无界输入队列；submit() 入队即返；
//      on_turn / on_error 全部在工作线程发出，宿主不要在回调里做长耗时工作。
//   4. 错误分级：只有模型侧硬错会 on_error + 故障停；工具执行失败与输出解析失败
//      一律转成文本回灌给模型，轮转继续。
//   5. 工具通道：构造期恰好调用一次 init_tool_list 并经 ToolExecutor 注入，
//      构造之后不再扫描；两套 JSON 类型的互转集中在 tool_bridge.cpp。
//   6. 感知依赖：屏幕与焦点窗口适配器留空时回落 perception.hpp 的默认工厂，
//      且引擎与内嵌工具共用同一实例。

#include "AI/agent/context_builder.hpp"
#include "AI/agent/embedded_tools.hpp"
#include "AI/agent/output_parser.hpp"
#include "AI/agent/preset.hpp"
#include "AI/client/client_base.h"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace AI::tool {
    class ToolExecutor;
}

namespace AI::agent {

    /// 模型侧硬错的两个来源（除这两类外没有任何故障停路径）
    enum class agent_error_code {
        llm_failed,      ///< 主 LLM 按指数退避重试后仍然失败
        summary_empty,   ///< 有输出但摘要按 summary_retry 重试后仍为空
    };

    /// on_error 的载荷
    struct agent_error {
        agent_error_code code = agent_error_code::llm_failed;
        std::uint64_t round = 0;   ///< 出错时的轮次（轮次在轮开始时递增）
        std::string message;       ///< 人类可读原因，与日志内容一致
    };

    /// 单个工具调用在本轮的处置记录
    struct tool_call_report {
        std::string name;       ///< 工具名
        std::string args_json;  ///< 参数 JSON 文本（文本兜底路径下可能是非 JSON 原文）
        bool executed = false;  ///< false = 本流转配额已满，该调用被拒绝、未执行
        std::string result;     ///< 回灌文本：结果 JSON 文本，或拒绝 / 失败说明
    };

    /// 单轮报告（每轮结束发一次 on_turn；被 stop() 中断的轮也发，aborted=true）
    struct agent_turn {
        std::uint64_t round = 0;      ///< 轮次计数，跨 start()/stop() 保留
        bool silent = false;          ///< 静默轮：没有任何输出字段（含解析失败）
        bool parse_failed = false;    ///< 两套协议皆失败，按空输出继续轮转
        bool aborted = false;         ///< 轮次被 stop() 在 LLM 调用点中断
        bool summary_retried = false; ///< 本轮走过摘要重试
        int summary_retries = 0;      ///< 摘要重试实际次数（0..summary_retry）
        int llm_calls = 0;            ///< 本轮主 LLM 实际调用次数（含重试）
        std::string user_message;     ///< 本轮消费的用户输入；静默轮通常为空
        std::string answer;           ///< [回答]
        std::string summary;          ///< [摘要]（非空时覆盖记忆槽）
        std::string helper_request;   ///< [外援] 请求原文 '当前状态|所需帮助'
        std::string helper_reply;     ///< 本轮外援回复（未配置外援时为空）
        std::vector<tool_call_report> tools;   ///< 本轮 [工具] 段的全部调用
        bool tool_block_rejected = false;      ///< 第三块被拒（记入状态但不执行）
    };

    /// 引擎配置项（全部带默认值，默认值即「轮间无间隔、摘要重试 3 次、每流转 2 块」）
    struct agent_config {
        int summary_retry = 3;                    ///< 摘要空重试次数（总调用 1 + summary_retry）
        int max_tool_blocks = 2;                  ///< 一次流转内的工具块上限，超出即拒绝执行
        long long min_interval_ms = 0;            ///< 轮间最小间隔（毫秒），默认 0 = 无间隔
        long long sleep_cap_ms = k_default_sleep_cap_ms;  ///< sleep 内嵌工具的夹取上限
        int llm_retry = 3;                        ///< 主 LLM 首次之外的重试次数
        long long llm_backoff_base_ms = 200;      ///< 指数退避基数（第 n 次退避 base * 2^n）
        long long llm_backoff_max_ms = 5000;      ///< 单次退避上限
        std::size_t tool_result_limit = 8192;     ///< [工具结果] 通道截断上限（字符，<=0 不截断）
        std::size_t helper_reply_limit = 2048;    ///< [外援回复] 通道截断上限（字符，<=0 不截断）
        AI::llm::llm_options llm_options;         ///< 主 LLM 请求参数
        AI::llm::llm_options helper_llm_options;  ///< 外援 LLM 请求参数
    };

    /// 每轮回调（工作线程发出）
    using on_turn_fn = std::function<void(const agent_turn&)>;
    /// 模型侧硬错回调（工作线程发出，只在故障停前调用一次）
    using on_error_fn = std::function<void(const agent_error&)>;

    /// 自流转轮转引擎
    ///
    /// 构造期完成：工具清单扫描（唯一一次）→ ToolExecutor 注入 → 内嵌工具注册
    /// → 工具文档生成。start() 之后工作线程自行轮转，用户静默时 [用户输入] 留空。
    class agent_loop {
    public:
        /// main_client 必填（为空时首轮按硬错处理）；helper_client 可空（C12）
        agent_loop(std::shared_ptr<AI::llm::llm_client> main_client,
                   std::shared_ptr<AI::llm::llm_client> helper_client,
                   Preset preset,
                   agent_config config = {},
                   EmbeddedToolOptions tool_options = {});
        ~agent_loop();

        agent_loop(const agent_loop&) = delete;
        agent_loop& operator=(const agent_loop&) = delete;

        /// 设置每轮回调（可多次覆盖；建议在 start() 之前设置）
        void set_on_turn(on_turn_fn callback);
        /// 设置硬错回调（可多次覆盖；建议在 start() 之前设置）
        void set_on_error(on_error_fn callback);

        /// 启动（或在 stop() 之后重启）工作线程
        ///
        /// 重启不归零轮次计数、不清空记忆槽；若上一个工作线程尚未退出，
        /// 本调用会等它跨过轮次边界再启动新线程。
        void start();

        /// 请求停止：置停止标志后立即返回，工作线程在轮次边界退出；
        /// 从工作线程（回调）内调用同样安全。
        void stop();

        /// 工作线程是否仍在轮转（stop() 请求被跨过边界后为 false）
        bool running() const;

        /// 入队一条用户输入，立即返回；队列无界，工作线程在下一轮消费
        void submit(std::string text);

        /// 轮次计数（在每轮开始时递增，跨 start()/stop() 保留）
        std::uint64_t round_count() const;
        /// 记忆槽：最近一条非空 [摘要]（跨 start()/stop() 保留）
        std::string memory() const;
        /// 内存态宿主：user_profile 与 task_list 的读写入口
        std::shared_ptr<AgentToolState> tool_state() const;
        /// 当前生效的配置
        const agent_config& config() const;

    private:
        /// LLM 调用结果状态
        enum class llm_status {
            ok,       ///< 拿到可用回复
            stopped,  ///< stop() 已置位，未发起（或不再发起）调用
            fault,    ///< 退避重试耗尽，已 on_error + 故障停
        };

        /// 工作线程主循环：唯一退出条件是停止标志（无轮数比较、无完成判据）
        void run(std::uint64_t session);
        /// 单轮：装配 → 主 LLM → 解析 → 摘要校验 → 工具 → 外援 → 回灌 → 下一轮
        void step();
        /// 主 LLM 调用（指数退避重试；耗尽时 enter_fault_stop）
        llm_status call_main(const std::vector<AI::llm::llm_message>& messages,
                             std::string& out_text, int& out_calls);
        /// 外援调用（独立第二个客户端；失败只回灌错误文本，不故障停）
        std::string call_helper(const std::string& request);
        /// 执行一个工具块：配额判定 → 并行 / 串行执行 → 结果入内部状态
        void execute_block(const std::vector<ToolCall>& calls, agent_turn& turn);
        /// 模型侧硬错：on_error + 置停止标志（全文件仅两处调用）
        void enter_fault_stop(agent_error_code code, const std::string& message);
        /// 可被 stop() 打断的等待；返回 false 表示停止标志已置位
        bool sleep_ms(long long milliseconds);
        /// 出队一条用户输入（队列空则返回空串，本轮 [用户输入] 留空）
        std::string take_user_message();
        /// 生成本轮输入字段（读画像 / 任务 / 记忆 / 工具结果 / 外援回复 / 感知）
        AgentInput build_input(const std::string& user_message);
        /// 组装本轮消息（文本 part + 上一轮留下的图像 part）
        AI::llm::llm_message build_user_message(const std::string& rendered);
        /// 发出一轮回调
        void emit_turn(const agent_turn& turn);
        /// 收拢上一个工作线程（锁内移出句柄，锁外 join，避免回调内调用死锁）
        void retire_worker();

        // ---- 客户端与预设 ----
        std::shared_ptr<AI::llm::llm_client> m_main_client;    ///< 主 LLM（必填）
        std::shared_ptr<AI::llm::llm_client> m_helper_client;  ///< 外援 LLM（可空）
        Preset m_preset;
        agent_config m_config;

        // ---- 工具通道与感知 ----
        std::unique_ptr<AI::tool::ToolExecutor> m_executor;
        std::shared_ptr<AgentToolState> m_tool_state;
        std::shared_ptr<foreground_prober> m_prober;
        std::shared_ptr<screen_grabber> m_grabber;
        std::vector<ToolDoc> m_tool_docs;                      ///< 构造期生成，之后只读
        std::unordered_map<std::string, bool> m_parallel_safe;  ///< 内嵌工具名 → parallel_safe

        // ---- 线程与生命周期 ----
        std::thread m_worker;
        mutable std::mutex m_thread_mutex;
        std::atomic<bool> m_stop{true};
        std::atomic<bool> m_running{false};
        std::atomic<std::uint64_t> m_session{0};

        // ---- 无界输入队列 ----
        std::deque<std::string> m_input_queue;
        mutable std::mutex m_input_mutex;

        // ---- 回调 ----
        on_turn_fn m_on_turn;
        on_error_fn m_on_error;
        mutable std::mutex m_callback_mutex;

        // ---- 轮转内部状态（工作线程写，getter 加锁读）----
        mutable std::mutex m_state_mutex;
        std::atomic<std::uint64_t> m_round{0};
        std::string m_memory;        ///< [记忆]：最近一条非空摘要
        std::string m_tool_results;  ///< [工具结果]：最近一次流转的全部工具块结果
        std::string m_helper_reply;  ///< [外援回复]：最近一次外援回复
        std::string m_screen_note;   ///< [屏幕内容]：最近一次截图的一行说明
        int m_tool_blocks = 0;       ///< 本流转已执行的工具块数
        bool m_force_closeout = false;   ///< 达到配额，下一轮注入强制收束指令
        bool m_helper_warned = false;    ///< 未配置外援的一次性告警
        struct image_attachment {
            std::string base64;
            std::string mime;
        };
        std::deque<image_attachment> m_pending_images;   ///< 下一轮消息附加的图像 part
    };

    /// tool_bridge.cpp 提供的桥接接口（框架内部使用）：
    /// 脚本工具清单与内嵌工具描述 → 中立 ToolDoc；工具调用 → 执行 → 回灌文本。
    /// 两套 JSON 类型的互转只发生在 tool_bridge.cpp，调用方只接触纯文本。
    namespace bridge {
        struct tool_run_result {
            bool ok = false;         ///< execute 是否成功
            std::string text;        ///< 回灌文本（成功为结果 JSON 文本，失败为 status:error 文本）
            std::string note;        ///< 结果里的 note 字段（screen_capture 的一行说明），无则空
            bool has_image = false;  ///< 是否从结果里剥离出图像
            std::string image_base64;
            std::string image_mime;
        };

        /// 生成【可用工具】文档：脚本工具与内嵌工具合并，同名以内嵌覆盖，按名升序
        std::vector<ToolDoc> tool_docs(const AI::tool::ToolExecutor& executor);

        /// 执行一次工具调用并给出回灌文本；args_json 非法对象时按空参交给执行器处理
        tool_run_result run_tool(AI::tool::ToolExecutor& executor,
                                 const std::string& name,
                                 const std::string& args_json);
    }

}
