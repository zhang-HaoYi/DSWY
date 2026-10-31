// tests/ai/agent/test_ai_agent_loop.cpp
// 自流转轮转引擎（agent_loop）测试：FakeClient 注入，全程无网络、无本地 LLM。
//
// 对应 T9 覆盖清单第 3–7、9–13 条（方案 §6 T7 质量门的落地用例）：
//   工具块上限、摘要重试→故障停、双通道同渲染、记忆滚动、stop 边界与重启、
//   min_interval / sleep 上限夹取、外援一次性 _war 与回复槽、LLM 硬错故障停、
//   真实脚本工具（bat fixture）端到端、恒不自停（第 5 轮仍在推进）。
//
// 装置有效性（T2 假绿教训）：
//   - 路径一律不依赖 CWD：fixture 由 CMake 复制到 exe 目录，用例内用
//     file::get_executable_path() 显式确认前提存在，缺失即 FAIL 而不是跳过；
//   - 每个用例的所有等待都带超时，agent_loop 析构 stop + join 兜底，
//     任何断言失败路径都不会挂死测试进程。

#include "agent_test_common.hpp"

#include "AI/agent/agent.hpp"
#include "file/path.hpp"

#include <nlohmann/json.hpp>

#include <atomic>
#include <chrono>
#include <filesystem>
#include <memory>
#include <string>
#include <thread>

using namespace AI::agent;
using agent_test::clock_type;
using agent_test::contains;
using agent_test::FakeClient;
using agent_test::FakeGrabber;
using agent_test::FakeProber;
using agent_test::make_preset;
using agent_test::TurnRecorder;
using agent_test::wait_budget;

namespace {

    // 每个用例的感知注入包：假 prober + 假 grabber，构造期完全不碰 CV / 桌面
    struct FakePerception {
        std::shared_ptr<FakeProber> prober = std::make_shared<FakeProber>();
        std::shared_ptr<FakeGrabber> grabber = std::make_shared<FakeGrabber>();

        EmbeddedToolOptions options() const {
            EmbeddedToolOptions tool_options;
            tool_options.prober = prober;
            tool_options.grabber = grabber;
            return tool_options;
        }
    };

    // 快速配置：小退避，避免用例内长等待；其余默认
    agent_config fast_config() {
        agent_config config;
        config.llm_backoff_base_ms = 10;
        config.llm_backoff_max_ms = 50;
        return config;
    }

}  // namespace

// 测试 1：stop 边界——stop() 之后不再发起新的 chat 调用（FakeClient 计数断言）
DEBUG_TEST(ai_agent_loop, stop_boundary_no_new_chat) {
    auto main_client = std::make_shared<FakeClient>();
    main_client->push_text("[回答] 第一轮\n[摘要] s1");
    main_client->push_text("[回答] 第二轮\n[摘要] s2");
    main_client->push_text("[回答] 第三轮\n[摘要] s3");

    FakePerception perception;
    agent_loop loop(main_client, nullptr, make_preset(), fast_config(), perception.options());

    TurnRecorder recorder;
    recorder.attach(loop, 3);   // 第 3 回合回调内 stop()
    loop.start();

    DEBUG_ASSERT_TRUE(recorder.wait_turns(3, wait_budget()));
    loop.stop();
    DEBUG_ASSERT_TRUE(TurnRecorder::wait_not_running(loop, wait_budget()));

    // 恰好 3 次调用：stop 置位后（含重试路径）零新调用
    DEBUG_ASSERT_EQ(main_client->call_count(), std::size_t(3));
    const std::size_t frozen = main_client->call_count();
    std::this_thread::sleep_for(std::chrono::milliseconds(250));
    DEBUG_ASSERT_EQ(main_client->call_count(), frozen);

    for (std::size_t i = 0; i < 3; ++i) {
        const agent_turn turn = recorder.turn(i);   // 落成局部再断言，避免临时对象悬空
        DEBUG_ASSERT_EQ(turn.round, std::uint64_t(i + 1));
        DEBUG_ASSERT_FALSE(turn.aborted);
    }
    DEBUG_ASSERT_EQ(loop.round_count(), std::uint64_t(3));
}

// 测试 2：start() 可重启且轮次计数与记忆槽保留
DEBUG_TEST(ai_agent_loop, restart_keeps_rounds_and_memory) {
    auto main_client = std::make_shared<FakeClient>();
    main_client->push_text("[摘要] mem1");
    main_client->push_text("[摘要] mem2");

    FakePerception perception;
    agent_loop loop(main_client, nullptr, make_preset(), fast_config(), perception.options());

    TurnRecorder recorder;
    recorder.attach(loop, 2);
    loop.start();
    DEBUG_ASSERT_TRUE(recorder.wait_turns(2, wait_budget()));
    loop.stop();
    DEBUG_ASSERT_TRUE(TurnRecorder::wait_not_running(loop, wait_budget()));

    DEBUG_ASSERT_EQ(loop.round_count(), std::uint64_t(2));
    DEBUG_ASSERT_EQ(loop.memory(), std::string("mem2"));

    // 重启：轮次不归零、记忆槽不清空
    main_client->push_text("[摘要] mem3");
    recorder.set_stop_after(1);
    loop.start();
    DEBUG_ASSERT_TRUE(recorder.wait_turns(3, wait_budget()));
    loop.stop();
    DEBUG_ASSERT_TRUE(TurnRecorder::wait_not_running(loop, wait_budget()));

    const agent_turn third = recorder.turn(2);   // 局部化：DEBUG_ASSERT_EQ 绑引用防悬空
    DEBUG_ASSERT_EQ(third.round, std::uint64_t(3));
    DEBUG_ASSERT_EQ(third.summary, std::string("mem3"));
    DEBUG_ASSERT_EQ(loop.round_count(), std::uint64_t(3));
    DEBUG_ASSERT_EQ(loop.memory(), std::string("mem3"));
    DEBUG_ASSERT_EQ(main_client->call_count(), std::size_t(3));
}

// 测试 3：摘要重试——空摘要用同一渲染上下文重试，重试各次逐字节相同，绝不伪造
DEBUG_TEST(ai_agent_loop, summary_retry_same_render_then_ok) {
    auto main_client = std::make_shared<FakeClient>();
    main_client->push_text("[回答] 只有回答，缺摘要一");
    main_client->push_text("[回答] 只有回答，缺摘要二");
    main_client->push_text("[摘要] 终于有摘要");

    FakePerception perception;
    agent_config config = fast_config();   // summary_retry 默认 3
    agent_loop loop(main_client, nullptr, make_preset(), config, perception.options());

    TurnRecorder recorder;
    recorder.attach(loop, 1);
    loop.start();
    DEBUG_ASSERT_TRUE(recorder.wait_turns(1, wait_budget()));
    loop.stop();
    DEBUG_ASSERT_TRUE(TurnRecorder::wait_not_running(loop, wait_budget()));

    const agent_turn turn = recorder.turn(0);
    DEBUG_ASSERT_TRUE(turn.summary_retried);
    DEBUG_ASSERT_EQ(turn.summary_retries, 2);
    DEBUG_ASSERT_EQ(turn.llm_calls, 3);
    DEBUG_ASSERT_EQ(turn.summary, std::string("终于有摘要"));
    DEBUG_ASSERT_EQ(main_client->call_count(), std::size_t(3));

    // 三次调用（首次 + 两次重试）的入参 messages 逐字节相同
    const auto first = main_client->call(0);
    const auto second = main_client->call(1);
    const auto third = main_client->call(2);
    DEBUG_ASSERT_TRUE(agent_test::same_messages(first, second));
    DEBUG_ASSERT_TRUE(agent_test::same_messages(second, third));
    DEBUG_ASSERT_EQ(first.size(), std::size_t(1));
    // 渲染串确实是完整上下文（含输出字段占位与人设段）
    DEBUG_ASSERT_TRUE(contains(first[0].content, "[助手人设]"));
    DEBUG_ASSERT_TRUE(contains(first[0].content, "[摘要] <本轮摘要，必填>"));
}

// 测试 4：摘要重试耗尽 → on_error + 故障停（不伪造、不拿工具结果顶替）
DEBUG_TEST(ai_agent_loop, summary_retry_exhaust_fault_stop) {
    auto main_client = std::make_shared<FakeClient>();
    main_client->push_text("[回答] 缺摘要一");
    main_client->push_text("[回答] 缺摘要二");
    main_client->push_text("[回答] 缺摘要三");

    FakePerception perception;
    agent_config config = fast_config();
    config.summary_retry = 2;   // 总调用 1 + 2 = 3 次
    agent_loop loop(main_client, nullptr, make_preset(), config, perception.options());

    TurnRecorder recorder;
    recorder.attach(loop);
    loop.start();
    DEBUG_ASSERT_TRUE(recorder.wait_errors(1, wait_budget()));
    loop.stop();
    DEBUG_ASSERT_TRUE(TurnRecorder::wait_not_running(loop, wait_budget()));

    DEBUG_ASSERT_EQ(recorder.error_count(), std::size_t(1));
    const agent_error error = recorder.error(0);
    DEBUG_ASSERT_TRUE(error.code == agent_error_code::summary_empty);
    DEBUG_ASSERT_EQ(error.round, std::uint64_t(1));
    DEBUG_ASSERT_TRUE(contains(error.message, "经 2 次重试仍为空"));

    DEBUG_ASSERT_EQ(main_client->call_count(), std::size_t(3));
    DEBUG_ASSERT_EQ(loop.memory(), std::string());   // 绝不伪造摘要
    // 故障停后再无新调用
    const std::size_t frozen = main_client->call_count();
    std::this_thread::sleep_for(std::chrono::milliseconds(250));
    DEBUG_ASSERT_EQ(main_client->call_count(), frozen);
}

// 测试 5：工具块上限——第三块被拒且不执行，强制收束指令注入渲染，配额随后复位
DEBUG_TEST(ai_agent_loop, tool_block_quota_rejects_third) {
    auto main_client = std::make_shared<FakeClient>();
    main_client->push_text(
        "[工具]\n{\"name\":\"user_profile\",\"args\":{\"action\":\"set\",\"value\":\"画像A\"}}\n[摘要] q1");
    main_client->push_text(
        "[工具]\n{\"name\":\"task_list\",\"args\":{\"action\":\"add\",\"text\":\"任务一\"}}\n[摘要] q2");
    main_client->push_text(
        "[工具]\n{\"name\":\"task_list\",\"args\":{\"action\":\"add\",\"text\":\"任务二\"}}\n[摘要] q3");
    main_client->push_text("[回答] 收束轮\n[摘要] q4");
    main_client->push_text(
        "[工具]\n{\"name\":\"task_list\",\"args\":{\"action\":\"add\",\"text\":\"任务三\"}}\n[摘要] q5");

    FakePerception perception;
    agent_config config = fast_config();   // max_tool_blocks 默认 2
    agent_loop loop(main_client, nullptr, make_preset(), config, perception.options());

    TurnRecorder recorder;
    recorder.attach(loop, 5);
    loop.start();
    DEBUG_ASSERT_TRUE(recorder.wait_turns(5, wait_budget()));
    loop.stop();
    DEBUG_ASSERT_TRUE(TurnRecorder::wait_not_running(loop, wait_budget()));

    DEBUG_ASSERT_EQ(main_client->call_count(), std::size_t(5));

    // 先把各轮报告落成命名局部再断言：
    // DEBUG_ASSERT_EQ 会把实参绑定成引用，直接对 recorder.turn(i) 的
    // 容器元素子对象（tools[0].name）取引用会悬空（临时 turn 在语句末销毁）
    const agent_turn t0 = recorder.turn(0);
    const agent_turn t1 = recorder.turn(1);
    const agent_turn t2 = recorder.turn(2);
    const agent_turn t3 = recorder.turn(3);
    const agent_turn t4 = recorder.turn(4);

    // 第 1、2 块执行
    DEBUG_ASSERT_EQ(t0.tools.size(), std::size_t(1));
    DEBUG_ASSERT_TRUE(t0.tools[0].executed);
    DEBUG_ASSERT_EQ(t0.tools[0].name, std::string("user_profile"));
    DEBUG_ASSERT_TRUE(contains(t0.tools[0].result, "\"status\":\"success\""));

    DEBUG_ASSERT_EQ(t1.tools.size(), std::size_t(1));
    DEBUG_ASSERT_TRUE(t1.tools[0].executed);
    DEBUG_ASSERT_EQ(t1.tools[0].name, std::string("task_list"));

    // 第 3 块被拒：记状态但不执行
    DEBUG_ASSERT_TRUE(t2.tool_block_rejected);
    DEBUG_ASSERT_EQ(t2.tools.size(), std::size_t(1));
    DEBUG_ASSERT_FALSE(t2.tools[0].executed);
    DEBUG_ASSERT_TRUE(contains(t2.tools[0].result, "已拒绝"));

    // 第 3 轮的调用消息：首位是 system 强制收束指令
    const auto third_call = main_client->call(2);
    DEBUG_ASSERT_EQ(third_call.size(), std::size_t(2));
    DEBUG_ASSERT_TRUE(third_call[0].role == AI::llm::llm_role::system);
    DEBUG_ASSERT_TRUE(contains(third_call[0].content, "【强制收束】"));

    // 第 4 轮无工具调用 → 配额复位；第 5 轮工具块恢复执行
    DEBUG_ASSERT_TRUE(t3.tools.empty());
    DEBUG_ASSERT_EQ(t4.tools.size(), std::size_t(1));
    DEBUG_ASSERT_TRUE(t4.tools[0].executed);

    // 被拒的「任务二」确实没有落到内存态宿主
    const auto state = loop.tool_state();
    DEBUG_ASSERT_TRUE(state != nullptr);
    if (state) {
        DEBUG_ASSERT_EQ(state->tasks.size(), std::size_t(2));
        if (state->tasks.size() == 2) {
            DEBUG_ASSERT_EQ(state->tasks[0].text, std::string("任务一"));
            DEBUG_ASSERT_EQ(state->tasks[1].text, std::string("任务三"));
        }
    }
    DEBUG_ASSERT_EQ(loop.memory(), std::string("q5"));
}

// 测试 6：记忆滚动——非空摘要覆盖记忆槽；静默轮（解析失败）不覆盖
DEBUG_TEST(ai_agent_loop, memory_rolling) {
    auto main_client = std::make_shared<FakeClient>();
    main_client->push_text("[摘要] 摘要一");
    main_client->push_text("   ");   // 空白输出 → 两协议皆失败 → 静默轮
    main_client->push_text("[摘要] 摘要三");

    FakePerception perception;
    agent_loop loop(main_client, nullptr, make_preset(), fast_config(), perception.options());

    TurnRecorder recorder;
    recorder.attach(loop, 3);
    loop.start();
    DEBUG_ASSERT_TRUE(recorder.wait_turns(3, wait_budget()));
    loop.stop();
    DEBUG_ASSERT_TRUE(TurnRecorder::wait_not_running(loop, wait_budget()));

    const agent_turn mem_first = recorder.turn(0);    // 局部化防悬空
    const agent_turn mem_silent = recorder.turn(1);
    const agent_turn mem_third = recorder.turn(2);
    DEBUG_ASSERT_EQ(mem_first.summary, std::string("摘要一"));
    DEBUG_ASSERT_TRUE(mem_silent.silent);
    DEBUG_ASSERT_TRUE(mem_silent.parse_failed);
    DEBUG_ASSERT_EQ(mem_third.summary, std::string("摘要三"));

    // 静默轮不覆盖记忆：第 2、3 轮渲染里 [记忆] 仍是「摘要一」
    DEBUG_ASSERT_TRUE(contains(agent_test::message_text(main_client->call(1)[0]),
                               "[记忆] 摘要一"));
    DEBUG_ASSERT_TRUE(contains(agent_test::message_text(main_client->call(2)[0]),
                               "[记忆] 摘要一"));

    // 非空摘要覆盖：终态记忆 = 摘要三
    DEBUG_ASSERT_EQ(loop.memory(), std::string("摘要三"));
}

// 测试 7：双通道同渲染——[工具结果] 与 [外援回复] 与【记忆】出现在同一渲染串、互不覆盖
DEBUG_TEST(ai_agent_loop, dual_channel_same_render) {
    auto main_client = std::make_shared<FakeClient>();
    auto helper_client = std::make_shared<FakeClient>();
    helper_client->push_text("外援回复内容XYZ");

    main_client->push_text(
        "[工具]\n{\"name\":\"user_profile\",\"args\":{\"action\":\"set\",\"value\":\"画像卡\"}}\n"
        "[外援] 状态甲|求助乙\n"
        "[摘要] 摘要甲");
    main_client->push_text("[回答] 收到\n[摘要] 摘要乙");

    FakePerception perception;
    perception.prober->set_window(true, "测试焦点窗口T");
    agent_loop loop(main_client, helper_client, make_preset(), fast_config(),
                    perception.options());

    TurnRecorder recorder;
    recorder.attach(loop, 2);
    loop.start();
    DEBUG_ASSERT_TRUE(recorder.wait_turns(2, wait_budget()));
    loop.stop();
    DEBUG_ASSERT_TRUE(TurnRecorder::wait_not_running(loop, wait_budget()));

    // 第 1 轮：工具执行 + 外援调用
    const agent_turn first = recorder.turn(0);
    DEBUG_ASSERT_EQ(first.tools.size(), std::size_t(1));
    DEBUG_ASSERT_TRUE(first.tools[0].executed);
    DEBUG_ASSERT_TRUE(contains(first.tools[0].result, "画像卡"));
    DEBUG_ASSERT_EQ(first.helper_request, std::string("状态甲|求助乙"));
    DEBUG_ASSERT_EQ(first.helper_reply, std::string("外援回复内容XYZ"));
    DEBUG_ASSERT_EQ(helper_client->call_count(), std::size_t(1));

    // 第 2 轮渲染：三个通道同时在场、互不顶替（同一字符串内共存）
    const std::string rendered = agent_test::message_text(main_client->call(1)[0]);
    DEBUG_ASSERT_TRUE(contains(rendered, "[用户画像] 画像卡"));
    DEBUG_ASSERT_TRUE(contains(rendered, "[记忆] 摘要甲"));
    DEBUG_ASSERT_TRUE(contains(rendered, "[工具结果] 第1轮 user_profile: "));
    DEBUG_ASSERT_TRUE(contains(rendered, "\"status\":\"success\""));
    DEBUG_ASSERT_TRUE(contains(rendered, "[外援回复] 外援回复内容XYZ"));
    DEBUG_ASSERT_TRUE(contains(rendered, "焦点窗口: 测试焦点窗口T"));

    DEBUG_ASSERT_EQ(loop.memory(), std::string("摘要乙"));
}

// 测试 8：外援未配置——[外援] 被忽略且只打一次 _war，轮转不中断
DEBUG_TEST(ai_agent_loop, helper_unconfigured_single_war) {
    auto main_client = std::make_shared<FakeClient>();
    main_client->push_text("[外援] 状态1|求助1\n[摘要] h1");
    main_client->push_text("[外援] 状态2|求助2\n[摘要] h2");

    // 日志拦截：只统计「未配置外援客户端」这一条 _war
    std::atomic<int> warn_count{0};
    const auto previous_callback = MES::get_output_callback();
    MES::set_output_callback([&warn_count](MES::print_type type, const std::string& text) {
        if (type == MES::_war && text.find("未配置外援客户端") != std::string::npos) {
            warn_count.fetch_add(1);
        }
    });

    FakePerception perception;
    agent_loop loop(main_client, nullptr, make_preset(), fast_config(), perception.options());

    TurnRecorder recorder;
    recorder.attach(loop, 2);
    loop.start();
    const bool got_turns = recorder.wait_turns(2, wait_budget());
    loop.stop();
    const bool stopped = TurnRecorder::wait_not_running(loop, wait_budget());
    MES::set_output_callback(previous_callback);   // 恢复全局回调

    DEBUG_ASSERT_TRUE(got_turns);
    DEBUG_ASSERT_TRUE(stopped);
    DEBUG_ASSERT_EQ(warn_count.load(), 1);   // 两轮 [外援] 只打一次

    const agent_turn warn_first = recorder.turn(0);   // 局部化防悬空
    const agent_turn warn_second = recorder.turn(1);
    DEBUG_ASSERT_EQ(warn_first.helper_request, std::string("状态1|求助1"));
    DEBUG_ASSERT_TRUE(warn_first.helper_reply.empty());
    DEBUG_ASSERT_EQ(warn_second.helper_request, std::string("状态2|求助2"));
    DEBUG_ASSERT_TRUE(warn_second.helper_reply.empty());
}

// 测试 9：轮间最小间隔 min_interval>0 生效（注入 150ms 小值，实测两次调用间隔）
DEBUG_TEST(ai_agent_loop, min_interval_gap_effective) {
    auto main_client = std::make_shared<FakeClient>();
    main_client->push_text("[摘要] i1");
    main_client->push_text("[摘要] i2");

    FakePerception perception;
    agent_config config = fast_config();
    config.min_interval_ms = 150;
    agent_loop loop(main_client, nullptr, make_preset(), config, perception.options());

    TurnRecorder recorder;
    recorder.attach(loop, 2);
    loop.start();
    DEBUG_ASSERT_TRUE(recorder.wait_turns(2, wait_budget()));
    loop.stop();
    DEBUG_ASSERT_TRUE(TurnRecorder::wait_not_running(loop, wait_budget()));

    const auto gap = std::chrono::duration_cast<std::chrono::milliseconds>(
        main_client->call_time(1) - main_client->call_time(0));
    // 150ms 间隔生效（留 20ms 容差）；用布尔断言避免字符串比较的位数陷阱
    DEBUG_ASSERT_TRUE(gap.count() >= 130);
}

// 测试 10：sleep 上限夹取——注入 cap=100 后请求 150ms，回报被夹到 100（不跑 60 秒用例）
DEBUG_TEST(ai_agent_loop, sleep_cap_injected_clamp) {
    auto main_client = std::make_shared<FakeClient>();
    main_client->push_text("[工具]\n{\"name\":\"sleep\",\"args\":{\"ms\":150}}\n[摘要] 睡一");

    FakePerception perception;
    EmbeddedToolOptions tool_options = perception.options();
    tool_options.sleep_cap_ms = 100;   // 注入小上限：夹取语义可实测，无长 sleep
    agent_loop loop(main_client, nullptr, make_preset(), fast_config(), tool_options);

    TurnRecorder recorder;
    recorder.attach(loop, 1);
    const clock_type::time_point begin = clock_type::now();
    loop.start();
    const bool got_turn = recorder.wait_turns(1, wait_budget());
    loop.stop();
    const bool stopped = TurnRecorder::wait_not_running(loop, wait_budget());
    const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
        clock_type::now() - begin);

    DEBUG_ASSERT_TRUE(got_turn);
    DEBUG_ASSERT_TRUE(stopped);
    DEBUG_ASSERT_TRUE(elapsed.count() < 5000);   // 绝无 60 秒级 sleep

    const agent_turn turn = recorder.turn(0);
    DEBUG_ASSERT_EQ(turn.tools.size(), std::size_t(1));
    DEBUG_ASSERT_TRUE(turn.tools[0].executed);

    const nlohmann::json result = nlohmann::json::parse(turn.tools[0].result, nullptr, false);
    DEBUG_ASSERT_FALSE(result.is_discarded());
    if (!result.is_discarded()) {
        DEBUG_ASSERT_EQ(result.at("status").get<std::string>(), std::string("success"));
        const nlohmann::json& data = result.at("data");
        DEBUG_ASSERT_EQ(data.at("slept_ms").get<long long>(), 100);
        DEBUG_ASSERT_EQ(data.at("requested_ms").get<long long>(), 150);
        DEBUG_ASSERT_EQ(data.at("cap_ms").get<long long>(), 100);
        DEBUG_ASSERT_TRUE(data.at("clamped").get<bool>());
    }
}

// 测试 11：LLM 退避重试耗尽 → on_error(llm_failed) + 故障停
DEBUG_TEST(ai_agent_loop, llm_failure_fault_stop) {
    auto main_client = std::make_shared<FakeClient>();
    main_client->push_error("模拟连接失败一");
    main_client->push_error("模拟连接失败二");
    main_client->push_error("模拟连接失败三");

    FakePerception perception;
    agent_config config = fast_config();
    config.llm_retry = 2;   // 总尝试 1 + 2 = 3 次
    agent_loop loop(main_client, nullptr, make_preset(), config, perception.options());

    TurnRecorder recorder;
    recorder.attach(loop);
    loop.start();
    DEBUG_ASSERT_TRUE(recorder.wait_errors(1, wait_budget()));
    loop.stop();
    DEBUG_ASSERT_TRUE(TurnRecorder::wait_not_running(loop, wait_budget()));

    DEBUG_ASSERT_EQ(recorder.error_count(), std::size_t(1));
    const agent_error error = recorder.error(0);
    DEBUG_ASSERT_TRUE(error.code == agent_error_code::llm_failed);
    DEBUG_ASSERT_TRUE(contains(error.message, "连续 3 次调用失败"));
    DEBUG_ASSERT_TRUE(contains(error.message, "模拟连接失败三"));

    DEBUG_ASSERT_EQ(main_client->call_count(), std::size_t(3));
    DEBUG_ASSERT_EQ(recorder.turn_count(), std::size_t(0));   // 硬错轮不发 on_turn
    DEBUG_ASSERT_EQ(loop.memory(), std::string());
}

// 测试 12：静默轮合法——空输出继续轮转，下一轮照常推进
DEBUG_TEST(ai_agent_loop, silent_round_continues) {
    auto main_client = std::make_shared<FakeClient>();
    main_client->push_text("");   // 完全空输出 → 静默轮
    main_client->push_text("[摘要] 静默之后");

    FakePerception perception;
    agent_loop loop(main_client, nullptr, make_preset(), fast_config(), perception.options());

    TurnRecorder recorder;
    recorder.attach(loop, 2);
    loop.start();
    DEBUG_ASSERT_TRUE(recorder.wait_turns(2, wait_budget()));
    loop.stop();
    DEBUG_ASSERT_TRUE(TurnRecorder::wait_not_running(loop, wait_budget()));

    const agent_turn silent_first = recorder.turn(0);   // 局部化防悬空
    const agent_turn silent_second = recorder.turn(1);
    DEBUG_ASSERT_TRUE(silent_first.silent);
    DEBUG_ASSERT_TRUE(silent_first.parse_failed);
    DEBUG_ASSERT_EQ(silent_first.llm_calls, 1);   // 静默轮不触发摘要重试
    DEBUG_ASSERT_EQ(silent_second.round, std::uint64_t(2));
    DEBUG_ASSERT_EQ(silent_second.summary, std::string("静默之后"));
}

// 测试 13：恒不自停——脚本耗尽仍持续推进（第 5 轮在跑），stop 后计数冻结
DEBUG_TEST(ai_agent_loop, never_self_stops_keeps_rounding) {
    auto main_client = std::make_shared<FakeClient>();
    main_client->push_text("[摘要] r1");
    main_client->push_text("[摘要] r2");
    main_client->push_text("[摘要] r3");

    FakePerception perception;
    agent_loop loop(main_client, nullptr, make_preset(), fast_config(), perception.options());

    TurnRecorder recorder;
    recorder.attach(loop);   // 不自动停：靠轮询轮次上限后手动 stop
    loop.start();

    // 轮询直到第 5 轮仍在推进（超时即失败，随后停机兜底）
    const clock_type::time_point deadline = clock_type::now() + wait_budget();
    while (clock_type::now() < deadline && loop.round_count() < 5) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    const bool reached_five = loop.round_count() >= 5;

    loop.stop();
    const bool stopped = TurnRecorder::wait_not_running(loop, wait_budget());
    DEBUG_ASSERT_TRUE(reached_five);
    DEBUG_ASSERT_TRUE(stopped);

    // 停机后轮次冻结；停机前脚本早已耗尽、兜底摘要被持续产出 = 无任何自停判据
    const std::uint64_t frozen_round = loop.round_count();
    DEBUG_ASSERT_TRUE(frozen_round >= 5);
    DEBUG_ASSERT_TRUE(main_client->overflow_count() > 0);
    std::this_thread::sleep_for(std::chrono::milliseconds(250));
    DEBUG_ASSERT_EQ(loop.round_count(), frozen_round);
    DEBUG_ASSERT_TRUE(recorder.turn_count() >= 5);
}

// 测试 14：真实脚本工具端到端——agent 引擎经 exe 目录 res/tools fixture 走
// init_tool_list + 脚本工具执行（bat 格式：不建 venv、不装依赖，秒级完成）
DEBUG_TEST(ai_agent_loop, script_tool_e2e_bat) {
    // 前提显式确认：fixture 由 CMake 复制到 exe 目录，与 CWD 无关
    const std::filesystem::path exe_dir = file::get_executable_path().parent_path();
    const std::filesystem::path fixture = exe_dir / "res" / "tools" / "test_tool_bat" / "main.bat";
    DEBUG_ASSERT_TRUE(std::filesystem::exists(fixture));

    auto main_client = std::make_shared<FakeClient>();
    main_client->push_text(
        "[工具]\n{\"name\":\"test_tool_bat\",\"args\":{\"query\":\"hello-e2e\"}}\n[摘要] e2e一");
    main_client->push_text("[回答] 完成\n[摘要] e2e二");

    FakePerception perception;
    agent_loop loop(main_client, nullptr, make_preset(), fast_config(), perception.options());

    TurnRecorder recorder;
    recorder.attach(loop, 2);
    loop.start();
    DEBUG_ASSERT_TRUE(recorder.wait_turns(2, wait_budget()));
    loop.stop();
    DEBUG_ASSERT_TRUE(TurnRecorder::wait_not_running(loop, wait_budget()));

    // 脚本工具被 init_tool_list 扫到并出现在【可用工具】文档里
    const std::string rendered = agent_test::message_text(main_client->call(1)[0]);
    DEBUG_ASSERT_TRUE(contains(rendered, "工具名: test_tool_bat"));

    // 真实子进程执行：回灌 status:success 且原样带回入参
    const agent_turn first = recorder.turn(0);
    DEBUG_ASSERT_EQ(first.tools.size(), std::size_t(1));
    DEBUG_ASSERT_TRUE(first.tools[0].executed);
    DEBUG_ASSERT_EQ(first.tools[0].name, std::string("test_tool_bat"));
    DEBUG_ASSERT_TRUE(contains(first.tools[0].result, "\"status\":\"success\""));
    DEBUG_ASSERT_TRUE(contains(first.tools[0].result, "hello-e2e"));

    // 下一轮渲染的 [工具结果] 通道里带着这次脚本结果
    DEBUG_ASSERT_TRUE(contains(rendered, "[工具结果] 第1轮 test_tool_bat: "));
}

// 测试 15：图像通道——screen_capture 的图像走多模态 part，base64 绝不进文本字段
DEBUG_TEST(ai_agent_loop, screen_capture_image_part) {
    auto main_client = std::make_shared<FakeClient>();
    main_client->push_text("[工具]\n{\"name\":\"screen_capture\",\"args\":{}}\n[摘要] 截一");
    main_client->push_text("[回答] 看到了\n[摘要] 截二");

    FakePerception perception;
    perception.grabber->set_image(true);
    agent_loop loop(main_client, nullptr, make_preset(), fast_config(), perception.options());

    TurnRecorder recorder;
    recorder.attach(loop, 2);
    loop.start();
    DEBUG_ASSERT_TRUE(recorder.wait_turns(2, wait_budget()));
    loop.stop();
    DEBUG_ASSERT_TRUE(TurnRecorder::wait_not_running(loop, wait_budget()));

    // 第 1 轮：回灌文本只有 note 一行说明，图像字段被剥离
    const agent_turn first = recorder.turn(0);
    DEBUG_ASSERT_EQ(first.tools.size(), std::size_t(1));
    DEBUG_ASSERT_TRUE(first.tools[0].executed);
    DEBUG_ASSERT_TRUE(contains(first.tools[0].result, "已截取屏幕 2x2"));
    DEBUG_ASSERT_TRUE(first.tools[0].result.find("\"image\"") == std::string::npos);

    // 第 2 轮消息：text part + image_base64 part；文本里没有 base64 本体
    const auto second_call = main_client->call(1);
    DEBUG_ASSERT_EQ(second_call.size(), std::size_t(1));
    const AI::llm::llm_message& message = second_call[0];
    DEBUG_ASSERT_EQ(message.parts.size(), std::size_t(2));
    if (message.parts.size() == 2) {
        DEBUG_ASSERT_TRUE(message.parts[0].type == AI::llm::llm_content_part::type_t::text);
        DEBUG_ASSERT_TRUE(message.parts[1].type ==
                          AI::llm::llm_content_part::type_t::image_base64);
        DEBUG_ASSERT_FALSE(message.parts[1].image_base64.empty());
        DEBUG_ASSERT_EQ(message.parts[1].media_type, std::string("image/png"));
        DEBUG_ASSERT_TRUE(contains(message.content, "已截取屏幕 2x2"));
        DEBUG_ASSERT_TRUE(message.content.find(message.parts[1].image_base64) ==
                          std::string::npos);
    }
}

// 测试入口见 test_ai_agent_main.cpp（多翻译单元共用一个 main）
