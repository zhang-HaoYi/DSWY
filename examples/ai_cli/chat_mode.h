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

// 解析chat参数
inline chat_args parse_chat_args(int argc, char* argv[], int start_idx) {
    chat_args args;
    for (int i = start_idx; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "--backend" && i + 1 < argc)
            args.backend = argv[++i];
        else if (arg == "--model" && i + 1 < argc)
            args.model = argv[++i];
        else if (arg == "--stream")
            args.stream = true;
        else if (arg == "--system" && i + 1 < argc)
            args.system_prompt = argv[++i];
        else if (arg == "--temperature" && i + 1 < argc)
            args.temperature = std::stof(argv[++i]);
        else if (arg == "--max-tokens" && i + 1 < argc)
            args.max_tokens = std::stoi(argv[++i]);
        else if (arg == "--non-interactive")
            args.interactive = false;
    }
    return args;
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

        // 输出回复
        set_style(term_style::ST_CYAN);
        std::cout << response.content;
        reset_style();
        std::cout << std::endl;

        // 显示Token用量
        if (response.total_tokens > 0) {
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

        set_style(term_style::ST_CYAN);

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
                    set_style(term_style::ST_DIM);
                    std::cout << chunk.delta_reasoning_content;
                    reset_style();
                    set_style(term_style::ST_CYAN);
                }

                return true;
            },
            options
        );

        reset_style();
        std::cout << std::endl;

        if (!has_output) {
            print_warn("未收到回复内容");
        }
    } catch (const std::exception& e) {
        reset_style();
        print_error("流式请求失败: " + std::string(e.what()));
    }
}

// 显示聊天历史
inline void print_message(const AI::llm::llm_message& msg) {
    std::string role_str = AI::llm::to_string(msg.role);

    if (role_str == "user") {
        set_style(term_style::ST_GREEN);
        std::cout << "\n[用户] ";
    } else if (role_str == "assistant") {
        set_style(term_style::ST_CYAN);
        std::cout << "\n[助手] ";
    } else if (role_str == "system") {
        set_style(term_style::ST_YELLOW);
        std::cout << "\n[系统] ";
    } else {
        std::cout << "\n[" << role_str << "] ";
    }
    reset_style();
    std::cout << msg.content << std::endl;
}

// chat 子命令入口
inline int run_chat(chat_args args) {
    print_title("AI LLM 对话客户端");

    print_info("后端: " + args.backend);
    print_info("流式: " + std::string(args.stream ? "是" : "否"));

    // 从配置文件创建客户端
    std::unique_ptr<AI::llm::llm_client> client;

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
        set_style(term_style::ST_GREEN);
        std::cout << "\n> " << std::flush;
        reset_style();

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
            std::cout << "  /quit   退出对话" << std::endl;
            std::cout << "  /exit   退出对话" << std::endl;
            std::cout << "  /clear  清空对话历史" << std::endl;
            std::cout << "  /help   显示此帮助" << std::endl;
            std::cout << "  /stream 切换流式模式" << std::endl;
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