#pragma once
// tests/ai/agent/agent_test_common.hpp
// T9 智能体测试的公共装置：FakeClient（脚本化 LLM）/ FakeProber / FakeGrabber /
// TurnRecorder（回合收集 + 超时守护）/ 预设与消息文本工具。
//
// 设计要点：
//   1. 全程 FakeClient 注入，不依赖网络、不依赖本地 LLM、不做 LM Studio 联调；
//      chat() 按脚本序列返回响应，同时记录调用次数与每次入参 messages（供
//      「重试渲染逐字节相同」「stop 后零新调用」断言）。
//   2. 感知适配器一律注入 fake：agent_loop 构造期不会去碰 CV / 桌面捕获，
//      屏幕与焦点窗口行为在用例内完全确定。
//   3. TurnRecorder 的所有等待都带超时（wait_for / 轮询上限），
//      任何路径都不会挂死测试进程；agent_loop 析构本身也会 stop + join 兜底。
//   4. agent_loop 构造会调 init_tool_list 扫描 <exe>/res/tools（C3：每实例一次）。
//      本测试的 CMake 只复制 bat 格式 fixture（非 py：不建 venv、不装依赖），
//      因此扫描开销是每构造两次 cmd 子进程，秒级可控。

#include "debug/test.hpp"

#include "AI/agent/agent.hpp"
#include "AI/client/client_base.h"

#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace agent_test {

    using clock_type = std::chrono::steady_clock;

    // 统一等待时长上限：超过即判失败并继续（析构兜底停机），不无限等
    inline std::chrono::milliseconds wait_budget() {
        return std::chrono::milliseconds(10000);
    }

    // ---- llm_response 构造 ----------------------------------------------------

    inline AI::llm::llm_response ok_response(std::string content) {
        AI::llm::llm_response response;
        response.content = std::move(content);
        response.done = true;
        return response;
    }

    inline AI::llm::llm_response err_response(std::string error) {
        AI::llm::llm_response response;
        response.error = std::move(error);
        return response;
    }

    // ---- FakeClient -----------------------------------------------------------
    // 子类化 AI::llm::llm_client 覆盖 chat()：按脚本序列返回响应。
    // 脚本耗尽时返回一条固定兜底摘要（并计数），保证轮转不因缺脚本而故障停——
    // 用例据此可断言「脚本耗尽仍在推进」（恒不自停），多余的轮次也会因
    // TurnRecorder 的 stop_after 提前停机而不失控。
    class FakeClient final : public AI::llm::llm_client {
    public:
        using responder =
            std::function<AI::llm::llm_response(const std::vector<AI::llm::llm_message>&)>;

        // ---- llm_client 覆盖 ----
        std::uint64_t capabilities() const override { return CHAT; }
        std::string name() const override { return "fake"; }
        bool is_available() const override { return true; }

        AI::llm::llm_response chat(const std::vector<AI::llm::llm_message>& messages,
                                   const AI::llm::llm_options& options) override {
            (void)options;
            std::lock_guard<std::mutex> lock(m_mutex);
            m_calls.push_back(messages);
            m_call_times.push_back(clock_type::now());
            if (!m_script.empty()) {
                responder fn = std::move(m_script.front());
                m_script.pop_front();
                return fn(messages);
            }
            ++m_overflow;
            return ok_response("[摘要] 脚本耗尽兜底摘要");
        }

        // ---- 脚本注入 ----
        void push_text(std::string content) {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_script.push_back([c = std::move(content)](const std::vector<AI::llm::llm_message>&) {
                return ok_response(c);
            });
        }

        void push_error(std::string error) {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_script.push_back([e = std::move(error)](const std::vector<AI::llm::llm_message>&) {
                return err_response(e);
            });
        }

        void push_fn(responder fn) {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_script.push_back(std::move(fn));
        }

        // ---- 断言用只读访问（全部加锁拷贝，回调线程与测试主线程安全交接）----
        std::size_t call_count() const {
            std::lock_guard<std::mutex> lock(m_mutex);
            return m_calls.size();
        }

        std::size_t overflow_count() const {
            std::lock_guard<std::mutex> lock(m_mutex);
            return m_overflow;
        }

        std::vector<AI::llm::llm_message> call(std::size_t index) const {
            std::lock_guard<std::mutex> lock(m_mutex);
            return index < m_calls.size() ? m_calls[index]
                                          : std::vector<AI::llm::llm_message>{};
        }

        std::size_t call_message_count(std::size_t index) const {
            std::lock_guard<std::mutex> lock(m_mutex);
            return index < m_calls.size() ? m_calls[index].size() : 0;
        }

        clock_type::time_point call_time(std::size_t index) const {
            std::lock_guard<std::mutex> lock(m_mutex);
            return index < m_call_times.size() ? m_call_times[index] : clock_type::time_point{};
        }

    private:
        mutable std::mutex m_mutex;
        std::deque<responder> m_script;
        std::vector<std::vector<AI::llm::llm_message>> m_calls;
        std::vector<clock_type::time_point> m_call_times;
        std::size_t m_overflow = 0;
    };

    // ---- Fake 感知适配器 ------------------------------------------------------

    /// 焦点窗口假适配器：默认恒 ok=false（与默认适配器同语义），可注入标题
    class FakeProber final : public AI::agent::foreground_prober {
    public:
        AI::agent::ForegroundWindow probe() noexcept override {
            AI::agent::ForegroundWindow window;
            window.ok = m_ok;
            window.title = m_title;
            window.class_name = m_ok ? "FakeClass" : "";
            window.pid = m_ok ? 4242 : 0;
            window.error = m_ok ? std::string() : std::string("测试假适配器：无前台窗口");
            return window;
        }

        void set_window(bool ok, std::string title) {
            m_ok = ok;
            m_title = std::move(title);
        }

    private:
        bool m_ok = false;
        std::string m_title;
    };

    /// 屏幕抓取假适配器：默认失败；set_image 后返回一帧 2x2 BGR
    class FakeGrabber final : public AI::agent::screen_grabber {
    public:
        AI::agent::ScreenImage grab() noexcept override {
            AI::agent::ScreenImage image;
            if (!m_ok) {
                image.error = "测试假适配器：未取到画面";
                return image;
            }
            image.ok = true;
            image.width = 2;
            image.height = 2;
            image.bgr.assign(12, 0x40);
            return image;
        }

        void set_image(bool ok) { m_ok = ok; }

    private:
        bool m_ok = false;
    };

    // ---- TurnRecorder ---------------------------------------------------------
    // 收集 on_turn / on_error 回调；可配置「收满 N 回合即在回调内 stop()」，
    // 所有等待均带超时，任何情况下不会无限等待。
    class TurnRecorder {
    public:
        void attach(AI::agent::agent_loop& loop, std::size_t stop_after_turns = 0) {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_loop = &loop;
            m_stop_after = stop_after_turns;
            loop.set_on_turn([this](const AI::agent::agent_turn& turn) {
                std::lock_guard<std::mutex> inner(m_mutex);
                m_turns.push_back(turn);
                if (m_stop_after > 0 && m_turns.size() >= m_stop_after && m_loop != nullptr) {
                    m_loop->stop();   // 回调内 stop：接口明确允许，轮次边界生效
                }
                m_cv.notify_all();
            });
            loop.set_on_error([this](const AI::agent::agent_error& error) {
                std::lock_guard<std::mutex> inner(m_mutex);
                m_errors.push_back(error);
                m_cv.notify_all();
            });
        }

        /// 会话间调整自动停机阈值（stop() 之后、start() 之前调用）
        void set_stop_after(std::size_t stop_after_turns) {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_stop_after = stop_after_turns;
        }

        /// 等到累计 n 个回合（超时返回 false，调用方据此判失败并走停机路径）
        bool wait_turns(std::size_t n, std::chrono::milliseconds timeout) {
            std::unique_lock<std::mutex> lock(m_mutex);
            return m_cv.wait_for(lock, timeout, [this, n] { return m_turns.size() >= n; });
        }

        /// 等到累计 n 次硬错回调
        bool wait_errors(std::size_t n, std::chrono::milliseconds timeout) {
            std::unique_lock<std::mutex> lock(m_mutex);
            return m_cv.wait_for(lock, timeout, [this, n] { return m_errors.size() >= n; });
        }

        /// 轮询直到工作线程退出（超时返回 false）
        static bool wait_not_running(const AI::agent::agent_loop& loop,
                                     std::chrono::milliseconds timeout) {
            const clock_type::time_point deadline = clock_type::now() + timeout;
            while (clock_type::now() < deadline) {
                if (!loop.running()) return true;
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
            }
            return !loop.running();
        }

        std::size_t turn_count() const {
            std::lock_guard<std::mutex> lock(m_mutex);
            return m_turns.size();
        }

        AI::agent::agent_turn turn(std::size_t index) const {
            std::lock_guard<std::mutex> lock(m_mutex);
            return index < m_turns.size() ? m_turns[index] : AI::agent::agent_turn{};
        }

        std::vector<AI::agent::agent_turn> turns() const {
            std::lock_guard<std::mutex> lock(m_mutex);
            return m_turns;
        }

        std::size_t error_count() const {
            std::lock_guard<std::mutex> lock(m_mutex);
            return m_errors.size();
        }

        AI::agent::agent_error error(std::size_t index) const {
            std::lock_guard<std::mutex> lock(m_mutex);
            return index < m_errors.size() ? m_errors[index] : AI::agent::agent_error{};
        }

    private:
        mutable std::mutex m_mutex;
        std::condition_variable m_cv;
        AI::agent::agent_loop* m_loop = nullptr;
        std::size_t m_stop_after = 0;
        std::vector<AI::agent::agent_turn> m_turns;
        std::vector<AI::agent::agent_error> m_errors;
    };

    // ---- 预设与文本小工具 -----------------------------------------------------

    /// 固定内容预设：直接构造结构体（不读盘），保证渲染内容与时间/文件系统无关
    inline AI::agent::Preset make_preset() {
        AI::agent::Preset preset;
        preset.character_setting = "测试助手人设：只说中文，先工具后摘要。";
        preset.rule = "测试核心规则：每轮 [摘要] 必填。";
        preset.example = "示例：先输出 [工具]，再输出 [摘要]。";
        preset.used_builtin_fallback = false;
        return preset;
    }

    /// 消息文本视图：user 消息的 content（渲染串）；无则空
    inline std::string message_text(const AI::llm::llm_message& message) {
        return message.content;
    }

    /// 子串包含（测试内统一入口，便于失败定位）
    inline bool contains(const std::string& haystack, const std::string& needle) {
        return haystack.find(needle) != std::string::npos;
    }

    /// 两次消息序列逐字节相等（role + content + parts 全比；供「重试渲染一致」断言）
    inline bool same_messages(const std::vector<AI::llm::llm_message>& lhs,
                              const std::vector<AI::llm::llm_message>& rhs) {
        if (lhs.size() != rhs.size()) return false;
        for (std::size_t i = 0; i < lhs.size(); ++i) {
            if (lhs[i].role != rhs[i].role) return false;
            if (lhs[i].content != rhs[i].content) return false;
            if (lhs[i].parts.size() != rhs[i].parts.size()) return false;
            for (std::size_t p = 0; p < lhs[i].parts.size(); ++p) {
                if (lhs[i].parts[p].type != rhs[i].parts[p].type) return false;
                if (lhs[i].parts[p].text != rhs[i].parts[p].text) return false;
                if (lhs[i].parts[p].image_base64 != rhs[i].parts[p].image_base64) return false;
                if (lhs[i].parts[p].media_type != rhs[i].parts[p].media_type) return false;
            }
        }
        return true;
    }

}  // namespace agent_test
