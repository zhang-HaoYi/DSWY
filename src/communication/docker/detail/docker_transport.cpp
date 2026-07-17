/**
 * @file docker_transport.cpp
 * @brief Docker 命令传输层实现
 * @details Linux 下通过 popen / pclose 执行 Docker 命令；Windows 下为空桩。
 */

#include "communication/docker/detail/docker_transport.hpp"
#include "communication/docker/detail/docker_command_builder.hpp"
#include "communication/shell.hpp"
#include "message/print.hpp"

#include <nlohmann/json.hpp>

#include <array>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <memory>
#include <sstream>
#include <string_view>
#include <thread>
#include <vector>

#ifdef _WIN32
    #include <windows.h>
#else
    #include <unistd.h>
    #include <sys/types.h>
    #include <sys/wait.h>
    #include <fcntl.h>
    #include <cstdlib>
#endif

namespace docker_ipc::detail {

// ======================== 平台相关辅助函数 ========================

namespace {

#ifdef _WIN32

// Windows 平台：所有辅助函数返回空失败，保持 API 一致
bool check_docker_in_path() {
    return false;
}

bool check_daemon_running() {
    return false;
}

#else // Linux / Unix

/**
 * @brief 在 PATH 中查找 docker 可执行文件
 * @return 完整路径，未找到返回空字符串
 */
std::string find_docker_in_path() {
    const char* path_env = std::getenv("PATH");
    if (!path_env) return "";

    std::string path_str(path_env);
    std::istringstream iss(path_str);
    std::string path_dir;

    while (std::getline(iss, path_dir, ':')) {
        if (path_dir.empty()) continue;
        std::string candidate = path_dir + "/docker";
        if (access(candidate.c_str(), X_OK) == 0) {
            return candidate;
        }
    }
    return "";
}

bool check_docker_in_path() {
    return !find_docker_in_path().empty();
}

/**
 * @brief 检查 Docker daemon 是否运行
 * @return 是否运行中
 */
bool check_daemon_running() {
    FILE* pipe = popen("docker info > /dev/null 2>&1", "r");
    if (!pipe) return false;
    int status = pclose(pipe);
    return WIFEXITED(status) && WEXITSTATUS(status) == 0;
}

/**
 * @brief 使用 popen 执行命令并捕获输出
 * @param command 完整 shell 命令
 * @param response 输出响应结构体
 * @return 是否成功执行（exit_code == 0）
 */
bool execute_with_popen(const std::string& command, command_response& response) {
    std::array<char, 4096> buffer{};
    response.stdout_text.clear();
    response.stderr_text.clear();

    // 2>&1 合并 stderr 到 stdout，便于统一捕获
    std::string full_command = command + " 2>&1";

    FILE* pipe = popen(full_command.c_str(), "r");
    if (!pipe) {
        response.exit_code = -1;
        response.success = false;
        return false;
    }

    while (fgets(buffer.data(), static_cast<int>(buffer.size()), pipe) != nullptr) {
        response.stdout_text += buffer.data();
    }

    int status = pclose(pipe);
    if (WIFEXITED(status)) {
        response.exit_code = WEXITSTATUS(status);
    } else {
        response.exit_code = -1;
    }

    response.success = (response.exit_code == 0);
    return response.success;
}

#endif // _WIN32

} // anonymous namespace

// ======================== docker_transport::Impl ========================

class docker_transport::Impl {
public:
#ifdef _WIN32
    Impl() = default;
#else
    Impl() = default;
#endif
};

// ======================== 命令安全校验辅助函数 ========================

namespace {

/**
 * @brief 统计 whole word 在字符串中出现的次数
 * @param text 源字符串
 * @param word 要统计的单词
 * @return 出现次数
 */
int count_word_occurrences(const std::string& text, const std::string& word) {
    int count = 0;
    size_t pos = 0;
    while ((pos = text.find(word, pos)) != std::string::npos) {
        bool left_boundary = (pos == 0) || !std::isalnum(static_cast<unsigned char>(text[pos - 1]));
        bool right_boundary = (pos + word.length() >= text.length()) ||
                              !std::isalnum(static_cast<unsigned char>(text[pos + word.length()]));
        if (left_boundary && right_boundary) {
            ++count;
        }
        pos += word.length();
    }
    return count;
}

/**
 * @brief 检查命令中是否包含高破坏性 shell 模式
 * @param cmd 命令字符串
 * @return 是否包含危险模式
 */
bool contains_dangerous_pattern(const std::string& cmd) {
    // 将命令统一转小写后再匹配，避免大小写绕过
    std::string lower;
    lower.reserve(cmd.size());
    for (unsigned char c : cmd) {
        lower.push_back(static_cast<char>(std::tolower(c)));
    }

    // 危险模式列表
    static const std::vector<std::string> dangerous_patterns = {
        "rm -rf /",      // 删除根目录
        "rm -rf /*",     // 删除根目录下所有文件
        "rm -rf ~",      // 删除用户主目录
        "rm -rf /home",  // 删除用户数据
        "dd if=",        // 磁盘覆写
        "mkfs",          // 格式化文件系统
        "fdisk",         // 分区操作
        "parted",        // 分区操作
        "chmod -r 777 /",// 修改根目录权限
        "chmod -r 000 /",// 修改根目录权限
        "chown -r ",     // 递归修改属主（通常危险）
        ":(){ :|:& };:",  // fork 炸弹
        "shutdown",      // 关机
        "reboot",        // 重启
        "poweroff",      // 关机
        "mkfs.ext",      // 格式化
        "mkfs.xfs",      // 格式化
        "wipefs",        // 擦除文件系统签名
        "dd of=/dev"     // 直接写入块设备
    };

    for (const auto& pattern : dangerous_patterns) {
        if (lower.find(pattern) != std::string::npos) {
            return true;
        }
    }
    return false;
}

/**
 * @brief 提取并校验命令中的 Docker 子命令是否安全
 * @param cmd 原始命令字符串
 * @return 校验结果，失败时返回错误信息
 */
docker_result<void> validate_docker_command(const std::string& cmd) {
    // 1. 只允许存在一个 whole-word 的 "docker" 字段
    if (count_word_occurrences(cmd, "docker") != 1) {
        return docker_result<void>::failure(
            docker_error::invalid_command,
            "命令中必须且只能包含一个 docker 字段，禁止多命令拼接"
        );
    }

    // 2. 命令必须以 "docker " 或 "sudo docker " 开头
    bool has_sudo_prefix = false;
    std::string_view view(cmd);
    if (view.substr(0, 5) == "sudo ") {
        has_sudo_prefix = true;
        view.remove_prefix(5);
    }

    if (view.substr(0, 7) != "docker ") {
        return docker_result<void>::failure(
            docker_error::invalid_command,
            "仅允许执行以 docker 开头的命令"
        );
    }

    // 3. 危险模式过滤（针对 docker exec / run 中传入的 shell 命令）
    if (contains_dangerous_pattern(cmd)) {
        return docker_result<void>::failure(
            docker_error::invalid_command,
            "命令包含高破坏性操作（如 rm -rf /、dd、mkfs 等），已被拦截"
        );
    }

    // 4. sudo 提权场景额外限制：禁止在容器内执行已知破坏性系统命令
    if (has_sudo_prefix) {
        // 进一步限制 sudo 提权时可执行的 docker 子命令白名单
        // 允许：run, ps, images, pull, build, network, volume, inspect, logs, start, stop, restart, rm, rmi
        // 禁止在 sudo 下直接执行 exec（除非用户显式配置，默认关闭）
        std::string_view after_docker = view.substr(7);
        size_t space = after_docker.find(' ');
        std::string_view subcmd = (space == std::string_view::npos)
                                      ? after_docker
                                      : after_docker.substr(0, space);

        static const std::vector<std::string> sudo_allowed = {
            "run", "ps", "images", "pull", "build", "network", "volume",
            "inspect", "logs", "start", "stop", "restart", "rm", "rmi",
            "create", "cp", "diff", "events", "info", "version", "history"
        };

        std::string subcmd_str(subcmd.begin(), subcmd.end());
        std::string subcmd_lower;
        subcmd_lower.reserve(subcmd_str.size());
        for (unsigned char c : subcmd_str) {
            subcmd_lower.push_back(static_cast<char>(std::tolower(c)));
        }

        bool allowed = false;
        for (const auto& a : sudo_allowed) {
            if (a == subcmd_lower) {
                allowed = true;
                break;
            }
        }

        if (!allowed) {
            return docker_result<void>::failure(
                docker_error::invalid_command,
                "sudo 提权场景下不允许执行 docker " + subcmd_str + " 子命令"
            );
        }
    }

    return docker_result<void>::success();
}

} // anonymous namespace

// ======================== docker_transport 公共接口 ========================

docker_transport::docker_transport() : impl_(std::make_unique<Impl>()) {
}

docker_transport::~docker_transport() = default;

bool docker_transport::is_docker_available() {
#ifdef _WIN32
    return false;
#else
    return check_docker_in_path();
#endif
}

bool docker_transport::is_daemon_running() {
#ifdef _WIN32
    return false;
#else
    return check_daemon_running();
#endif
}

docker_result<command_response> docker_transport::execute(const std::string& command, int timeout_sec) {
#ifdef _WIN32
    (void)command;
    (void)timeout_sec;
    return docker_result<command_response>::failure(
        docker_error::unsupported_platform,
        "Windows 平台暂不支持 Docker IPC 命令执行"
    );
#else
    if (!check_docker_in_path()) {
        return docker_result<command_response>::failure(
            docker_error::not_available,
            "未在 PATH 中找到 docker 可执行文件"
        );
    }

    if (!check_daemon_running()) {
        return docker_result<command_response>::failure(
            docker_error::daemon_not_running,
            "Docker daemon 未运行"
        );
    }

    command_response response;
    // 注：timeout_sec 当前仅用于日志/语义，popen 方式暂不实现超时中断
    print(MES::_log, "[docker_ipc] 执行命令: " + command);

    bool ok = execute_with_popen(command, response);

    // 尝试解析 stdout 为 JSON（仅当输出非空时）
    if (!response.stdout_text.empty()) {
        try {
            response.parsed = nlohmann::json::parse(response.stdout_text, nullptr, false);
        } catch (...) {
            response.parsed = nlohmann::json::object();
        }
    }

    if (!ok) {
        return docker_result<command_response>::failure(
            docker_error::command_failed,
            "命令退出码: " + std::to_string(response.exit_code) +
            "，输出: " + response.stdout_text
        );
    }

    return docker_result<command_response>::success(std::move(response));
#endif
}

docker_result<command_response> docker_transport::execute_request(const command_request& req, int timeout_sec) {
#ifdef _WIN32
    (void)req;
    (void)timeout_sec;
    return docker_result<command_response>::failure(
        docker_error::unsupported_platform,
        "Windows 平台暂不支持 Docker IPC 命令执行"
    );
#else
    std::string command = command_builder::build(req);
    return execute(command, timeout_sec);
#endif
}

docker_result<command_response> docker_transport::execute_raw(const std::string& raw_command, int timeout_sec) {
#ifdef _WIN32
    (void)raw_command;
    (void)timeout_sec;
    return docker_result<command_response>::failure(
        docker_error::unsupported_platform,
        "Windows 平台暂不支持 Docker IPC 命令执行"
    );
#else
    if (raw_command.empty()) {
        return docker_result<command_response>::failure(
            docker_error::invalid_command,
            "传入的命令字符串为空"
        );
    }

    // 基本安全校验：禁止分号、管道、重定向、反引号、美元符、反斜杠等多命令拼接
    const std::string dangerous = ";|&<>$`\\";
    for (char c : dangerous) {
        if (raw_command.find(c) != std::string::npos) {
            return docker_result<command_response>::failure(
                docker_error::invalid_command,
                "命令字符串包含危险字符，禁止多命令拼接"
            );
        }
    }

    // 禁止换行符，防止多行注入
    if (raw_command.find('\n') != std::string::npos || raw_command.find('\r') != std::string::npos) {
        return docker_result<command_response>::failure(
            docker_error::invalid_command,
            "命令字符串包含换行符"
        );
    }

    // 综合安全校验：单一 docker 字段、sudo 白名单、危险模式过滤
    if (auto validation = validate_docker_command(raw_command); !validation.ok()) {
        return docker_result<command_response>::failure(
            docker_error::invalid_command,
            validation.message()
        );
    }

    return execute(raw_command, timeout_sec);
#endif
}

} // namespace docker_ipc::detail
