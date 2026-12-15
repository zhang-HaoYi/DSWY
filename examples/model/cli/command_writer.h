#pragma once

/**
 * @file command_writer.h
 * @brief 命令输出通道（双通道同一套解析器的输出接缝）
 *
 * 两个通道共用同一份解析与执行实现，仅输出落点不同：
 * - console：argv 一次性通道，TUI 未激活，文本直写控制台——这是 C4
 *   「TUI 活跃期间不得直出」的唯一例外出口（一次性 argv 模式允许直写控制台），
 *   本头的 console 分支即全部裸输出的集中地；
 * - ui：TUI 主菜单「命令行」项通道，文本一律经 LOG 宏进入日志承接层，
 *   由 UI 日志窗呈现，不绕过画布。
 */

#include <iostream>
#include <string>

#include "message/print.hpp"

namespace app {

/// 命令输出通道：argv 一次性（控制台直出）/ TUI（LOG 进日志承接层）
enum class CommandChannel {
    console,
    ui
};

/// 命令输出写入器：同一接口，按通道分流到控制台或 LOG
class CommandWriter {
public:
    explicit CommandWriter(CommandChannel channel) : channel_(channel) {}

    CommandWriter(const CommandWriter&) = delete;
    CommandWriter& operator=(const CommandWriter&) = delete;

    /// 普通输出行
    void line(const std::string& text) const {
        if (channel_ == CommandChannel::console) {
            std::cout << text << '\n';
        } else {
            LOG_INFO("{}", text);
        }
    }

    /// 错误输出行（argv 通道走 stderr，TUI 通道进日志窗错误行）
    void error(const std::string& text) const {
        if (channel_ == CommandChannel::console) {
            std::cerr << text << '\n';
        } else {
            LOG_ERROR("{}", text);
        }
    }

private:
    CommandChannel channel_;
};

}  // namespace app
