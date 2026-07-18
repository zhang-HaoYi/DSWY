/**
 * @file docker_command_builder.cpp
 * @brief Docker CLI 命令构造器实现
 */

#include "communication/docker/detail/docker_command_builder.hpp"
#include "communication/shell.hpp"
#include <sstream>
#include <cctype>

namespace docker_ipc::detail {

std::string command_builder::escape_arg(const std::string& arg) {
    // 简单转义：包含空格或特殊字符时加双引号，内部双引号转义
    bool need_quote = false;
    for (char c : arg) {
        if (std::isspace(static_cast<unsigned char>(c)) || c == '"' || c == '\'' || c == '&' || c == '|' || c == ';' || c == '<' || c == '>' || c == '$' || c == '`' || c == '\\') {
            need_quote = true;
            break;
        }
    }
    if (!need_quote) {
        return arg;
    }

    std::string escaped = "\"";
    for (char c : arg) {
        if (c == '"' || c == '\\') {
            escaped += '\\';
        }
        escaped += c;
    }
    escaped += '"';
    return escaped;
}

std::string command_builder::build(const command_request& req) {
    std::ostringstream oss;
    oss << "docker";

    if (!req.method.empty()) {
        // method 形如 "container.run"，转换为 "container run"
        for (char c : req.method) {
            if (c == '.') {
                oss << ' ';
            } else {
                oss << c;
            }
        }
    }

    for (const auto& [key, value] : req.options) {
        if (key.length() == 1) {
            oss << " -" << key;
        } else {
            oss << " --" << key;
        }
        if (!value.empty()) {
            oss << ' ' << escape_arg(value);
        }
    }

    for (const auto& pos : req.positional) {
        oss << ' ' << escape_arg(pos);
    }

    return oss.str();
}

std::string command_builder::build_run(const std::string& image,
                                        const std::vector<std::string>& command,
                                        const run_options& opts) {
    std::ostringstream oss;
    oss << "docker run";

    if (opts.detach) oss << " -d";
    if (opts.remove) oss << " --rm";
    if (!opts.name.empty()) oss << " --name " << escape_arg(opts.name);
    if (!opts.network.empty()) oss << " --network " << escape_arg(opts.network);
    if (!opts.memory.empty()) oss << " --memory " << escape_arg(opts.memory);
    if (!opts.cpu.empty()) oss << " --cpus " << escape_arg(opts.cpu);

    for (const auto& p : opts.ports) oss << " -p " << escape_arg(p);
    for (const auto& v : opts.volumes) oss << " -v " << escape_arg(v);
    for (const auto& e : opts.env) oss << " -e " << escape_arg(e);
    for (const auto& l : opts.labels) oss << " -l " << escape_arg(l);

    oss << ' ' << escape_arg(image);

    for (const auto& c : command) {
        oss << ' ' << escape_arg(c);
    }

    return oss.str();
}

std::string command_builder::build_exec(const std::string& container,
                                         const std::vector<std::string>& command,
                                         const exec_options& opts) {
    std::ostringstream oss;
    oss << "docker exec";

    if (opts.interactive) oss << " -i";
    if (opts.tty) oss << " -t";
    if (opts.detach) oss << " -d";
    if (!opts.user.empty()) oss << " --user " << escape_arg(opts.user);
    if (!opts.workdir.empty()) oss << " --workdir " << escape_arg(opts.workdir);

    for (const auto& [key, value] : opts.env) {
        oss << " -e " << escape_arg(key + "=" + value);
    }

    oss << ' ' << escape_arg(container);

    for (const auto& c : command) {
        oss << ' ' << escape_arg(c);
    }

    return oss.str();
}

std::string command_builder::build_build(const std::string& path,
                                          const std::string& tag,
                                          const std::map<std::string, std::string>& options) {
    std::ostringstream oss;
    oss << "docker build";

    if (!tag.empty()) {
        oss << " -t " << escape_arg(tag);
    }

    for (const auto& [key, value] : options) {
        oss << " --" << key;
        if (!value.empty()) {
            oss << ' ' << escape_arg(value);
        }
    }

    oss << ' ' << escape_arg(path);
    return oss.str();
}

std::string command_builder::build_network_create(const std::string& name,
                                                   const std::string& driver,
                                                   const std::map<std::string, std::string>& options) {
    std::ostringstream oss;
    oss << "docker network create";

    if (!driver.empty()) {
        oss << " -d " << escape_arg(driver);
    }

    for (const auto& [key, value] : options) {
        oss << " --" << key;
        if (!value.empty()) {
            oss << ' ' << escape_arg(value);
        }
    }

    oss << ' ' << escape_arg(name);
    return oss.str();
}

} // namespace docker_ipc::detail
