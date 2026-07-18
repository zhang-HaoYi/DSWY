// chat_mode.h - ai_cli LLM客户端对话子命令
// 支持多后端（OpenAI/Anthropic/Ollama/MiMo）流式与非流式对话
//
// 用法: ai_cli chat [--backend ollama] [--model llama3] [--stream] [--system "提示词"] [--temperature 0.7]

#pragma once

#include "cli_utils.h"
#include "AI/client/client.h"
#include "AI/client/factory.h"

#include <iostream>
#include <vector>
#include <string>
#include <memory>
#include <algorithm>
#include <ctime>

namespace ai_cli {

// chat 子命令参数
struct chat_args {
    std::string backend = "ollama";
    std::string model;
    bool stream = false;
    std::string system_prompt = "你是一个有用的助手";
    float temperature = 0.7f;
    int max_tokens = 2048;
    bool interactive = true;
};

// 解析chat参数（使用 argparse）
inline chat_args parse_chat_args(const std::vector<std::string>& args_vec) {
    chat_args ca;
    argparse::ArgumentParser parser("ai_cli chat");
    parser.set_description("LLM 客户端对话 - 支持多后端流式与非流式对话");
    parser.add_argument("--backend", "-b").set_type<std::string>().set_default(std::string("ollama")).set_help("后端: openai, anthropic, ollama, mimo");
    parser.add_argument("--model", "-m").set_type<std::string>().set_default(std::string("")).set_help("模型名称 (如: gpt-4o, llama3)");
    parser.add_argument("--stream", "-s").set_boolean();
    parser.add_argument("--system").set_type<std::string>().set_default(std::string("你是一个有用的助手")).set_help("系统提示词");
    parser.add_argument("--temperature", "-t").set_type<double>().set_default(0.7).set_help("温度参数");
    parser.add_argument("--max-tokens").set_type<int>().set_default(2048).set_help("最大 token 数");
    parser.add_argument("--non-interactive").set_boolean();

    try {
        auto parsed = parser.parse_args(args_vec);
        ca.backend = parsed.get<std::string>("backend");
        ca.model = parsed.get<std::string>("model");
        ca.stream = parsed.has("stream");
        ca.system_prompt = parsed.get<std::string>("system");
        ca.temperature = static_cast<float>(parsed.get<double>("temperature"));
        ca.max_tokens = parsed.get<int>("max-tokens");
        ca.interactive = !parsed.has("non-interactive");
    } catch (const std::exception& e) {
        print_error(std::string("chat 参数解析错误: ") + e.what());
    }
    return ca;
}

// 非流式聊天
inline void chat_non_streaming(AI::llm::llm_client* client,
                               const std::vector<AI::llm::llm_message>& messages,
                               const AI::llm::llm_options& options) {
    try {
        auto response = client->chat(messages, options);

        if (response.content.empty() && !response.has_tool_calls()) {
            print_warn("收到空回复");
            return;
        }

        // 输出内容（去除传入时带的样式，由::print统一管理）
        ::print(MES::_inf, response.content);

        // 显示Token用量
        if (response.total_tokens > 0) {
            // 输出空行
    std::cout << "\n";
            print_info("Token: " + std::to_string(response.prompt_tokens) + "↑ + "
                       + std::to_string(response.completion_tokens) + "↓ = "
                       + std::to_string(response.total_tokens) + " 总计");
        }
    } catch (const std::exception& e) {
        print_error("请求失败: " + std::string(e.what()));
    }
}

// 流式聊天
inline void chat_streaming(AI::llm::llm_client* client,
                           const std::vector<AI::llm::llm_message>& messages,
                           const AI::llm::llm_options& options) {
    try {
        std::string full_content;
        bool has_output = false;

        // 开始流式输出前不需要手动设置样式
        client->chat_stream(messages,
            [&full_content, &has_output](const AI::llm::llm_stream_chunk& chunk) -> bool {
                if (chunk.done) {
                    return false;
                }

                // 输出增量内容
                if (!chunk.delta_content.empty()) {
                    std::cout << chunk.delta_content << std::flush;
                    full_content += chunk.delta_content;
                    has_output = true;
                }

                // 输出推理内容（如果支持）
                if (!chunk.delta_reasoning_content.empty()) {
                    std::cout << chunk.delta_reasoning_content << std::flush;
                }

                return true;
            },
            options
        );

        std::cout << std::endl;

        if (!has_output) {
            print_warn("未收到回复内容");
        }
    } catch (const std::exception& e) {
        print_error("流式请求失败: " + std::string(e.what()));
    }
}

// 显示聊天历史
inline void print_message(const AI::llm::llm_message& msg) {
    std::string role_str = AI::llm::to_string(msg.role);
    std::string prefix;

    if (role_str == "user") {
        prefix = "\n[用户] ";
    } else if (role_str == "assistant") {
        prefix = "\n[助手] ";
    } else if (role_str == "system") {
        prefix = "\n[系统] ";
    } else {
        prefix = "\n[" + role_str + "] ";
    }
    ::print(MES::_inf, prefix + msg.content);
}

// chat 子命令入口
inline int run_chat(chat_args args) {
    print_title("AI LLM 对话客户端");

    print_info("后端: " + args.backend);
    print_info("流式: " + std::string(args.stream ? "是" : "否"));

    // 从配置文件创建客户端
    std::shared_ptr<AI::llm::llm_client> client;

    try {
        auto config = AI::llm::llm_config::load(args.backend);
        if (!args.model.empty()) {
            config.default_model = args.model;
        }
        client = AI::llm::create_llm_client(config);

        if (!client) {
            print_error("创建客户端失败: 无效的后端类型 '" + args.backend + "'");
            return 1;
        }
        print_info("客户端创建成功");
        if (!config.default_model.empty()) {
            print_info("模型: " + config.default_model);
        }
    } catch (const std::exception& e) {
        print_error("创建客户端失败: " + std::string(e.what()));
        print_warn("提示: 请确保已配置 res/llm_config.json 或设置环境变量");
        return 1;
    }

    // 构造选项
    AI::llm::llm_options options;
    options.model = args.model;
    options.temperature = args.temperature;
    options.max_tokens = args.max_tokens;
    options.stream = args.stream;

    // 非交互模式：发送一条消息后退出
    if (!args.interactive) {
        print_info("非交互模式，输入消息后按 Ctrl+D 结束");

        std::string user_input;
        std::string line;
        while (std::getline(std::cin, line)) {
            if (!user_input.empty()) user_input += "\n";
            user_input += line;
        }

        if (user_input.empty()) {
            print_info("未收到输入");
            return 0;
        }

        std::vector<AI::llm::llm_message> messages;
        messages.push_back(AI::llm::llm_message::system(args.system_prompt));
        messages.push_back(AI::llm::llm_message::user(user_input));

        if (args.stream) {
            chat_streaming(client.get(), messages, options);
        } else {
            chat_non_streaming(client.get(), messages, options);
        }

        return 0;
    }

    // 交互模式
    print_info("进入交互模式 (输入 /quit 退出, /clear 清空历史, /help 帮助)\n");

    std::vector<AI::llm::llm_message> messages;
    messages.push_back(AI::llm::llm_message::system(args.system_prompt));

    std::string user_input;

    while (true) {
        // 显示提示符
        std::cout << ansi::green << "\n> " << ansi::reset << std::flush;

        // 读取用户输入
        if (!std::getline(std::cin, user_input)) {
            std::cout << std::endl;
            break;
        }

        // 处理命令
        if (user_input == "/quit" || user_input == "/exit") {
            print_info("再见！");
            break;
        }

        if (user_input == "/clear") {
            messages.clear();
            messages.push_back(AI::llm::llm_message::system(args.system_prompt));
            print_info("对话历史已清空");
            continue;
        }

        if (user_input == "/help") {
            print_title("帮助");
            ::print(MES::_inf, "  /quit   退出对话");
            ::print(MES::_inf, "  /exit   退出对话");
            ::print(MES::_inf, "  /clear  清空对话历史");
            ::print(MES::_inf, "  /help   显示此帮助");
            ::print(MES::_inf, "  /stream 切换流式模式");
            continue;
        }

        if (user_input == "/stream") {
            args.stream = !args.stream;
            options.stream = args.stream;
            print_info("流式模式: " + std::string(args.stream ? "开启" : "关闭"));
            continue;
        }

        if (user_input.empty()) {
            continue;
        }

        // 添加用户消息
        messages.push_back(AI::llm::llm_message::user(user_input));

        // 发送请求
        if (args.stream) {
            chat_streaming(client.get(), messages, options);
        } else {
            chat_non_streaming(client.get(), messages, options);
        }

        // 获取最后一条助手回复
        // 注意：由于流式回调直接输出，这里简单提示
        if (!args.stream) {
            try {
                auto response = client->chat(messages, options);
                messages.push_back(AI::llm::llm_message::assistant(response.content));
            } catch (...) {
                // 流式模式已经输出，不需要额外处理
            }
        }
    }

    return 0;
}

} // namespace ai_cli