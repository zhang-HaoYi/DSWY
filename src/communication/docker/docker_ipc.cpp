/**
 * @file docker_ipc.cpp
 * @brief Docker IPC 客户端外观类实现
 */

#include "communication/docker/docker_ipc.hpp"
#include "message/print.hpp"

#include <algorithm>
#include <cctype>
#include <nlohmann/json.hpp>
#include <sstream>

namespace docker_ipc {

namespace {

/**
 * @brief 去除字符串首尾空白
 */
std::string trim(const std::string& s) {
    auto start = s.begin();
    auto end = s.end();
    while (start != end && std::isspace(static_cast<unsigned char>(*start))) ++start;
    while (end != start && std::isspace(static_cast<unsigned char>(*(end - 1)))) --end;
    return std::string(start, end);
}

/**
 * @brief 将多行 JSON 输出按行解析为对象列表
 * @param text docker --format json 的多行输出
 * @return JSON 对象数组
 */
std::vector<nlohmann::json> parse_json_lines(const std::string& text) {
    std::vector<nlohmann::json> result;
    std::istringstream iss(text);
    std::string line;
    while (std::getline(iss, line)) {
        line = trim(line);
        if (line.empty()) continue;
        try {
            auto j = nlohmann::json::parse(line, nullptr, false);
            if (!j.is_discarded()) {
                result.push_back(std::move(j));
            }
        } catch (...) {
            // 忽略无法解析的行
        }
    }
    return result;
}

} // anonymous namespace

// ======================== docker_client 生命周期 ========================

docker_client::docker_client()
    : transport_(std::make_unique<detail::docker_transport>()) {
}

docker_client::~docker_client() = default;

docker_client::docker_client(docker_client&& other) noexcept
    : transport_(std::move(other.transport_)) {
}

docker_client& docker_client::operator=(docker_client&& other) noexcept {
    if (this != &other) {
        transport_ = std::move(other.transport_);
    }
    return *this;
}

// ======================== 通用查询 ========================

bool docker_client::is_docker_available() {
    return detail::docker_transport::is_docker_available();
}

bool docker_client::is_daemon_running() {
    return detail::docker_transport::is_daemon_running();
}

std::string docker_client::version() {
    return "1.0.0";
}

// ======================== 原始命令透传 ========================

docker_result<command_response> docker_client::execute_raw(const std::string& raw_command, int timeout_sec) {
    return transport_->execute_raw(raw_command, timeout_sec);
}

docker_result<command_response> docker_client::execute_request(const command_request& req, int timeout_sec) {
    return transport_->execute_request(req, timeout_sec);
}

// ======================== 容器管理 ========================

docker_result<std::string> docker_client::container_run(const std::string& image,
                                                         const std::vector<std::string>& command,
                                                         const run_options& opts) {
    std::string cmd = detail::command_builder::build_run(image, command, opts);
    auto result = transport_->execute(cmd, 300); // 拉取镜像可能耗时较长
    if (!result.ok()) {
        return docker_result<std::string>::failure(result.error(), result.message());
    }

    std::string container_id = trim(result.value().stdout_text);
    print(MES::_inf, "[docker_ipc] 容器已启动: " + container_id);
    return docker_result<std::string>::success(std::move(container_id));
}

docker_result<std::vector<container_info>> docker_client::container_ps(bool all) {
    command_request req;
    req.method = "container.ls";
    if (all) {
        req.options["all"] = "";
    }
    req.options["format"] = "json";

    auto result = transport_->execute_request(req, 30);
    if (!result.ok()) {
        return docker_result<std::vector<container_info>>::failure(result.error(), result.message());
    }

    std::vector<container_info> list;
    auto lines = parse_json_lines(result.value().stdout_text);
    list.reserve(lines.size());
    for (const auto& line : lines) {
        list.push_back(container_info::parse_from_json(line));
    }

    return docker_result<std::vector<container_info>>::success(std::move(list));
}

docker_result<void> docker_client::container_start(const std::string& id) {
    if (id.empty()) {
        return docker_result<void>::failure(docker_error::invalid_command, "容器 ID 不能为空");
    }
    command_request req;
    req.method = "container.start";
    req.positional.push_back(id);
    auto result = transport_->execute_request(req, 30);
    if (!result.ok()) {
        return docker_result<void>::failure(result.error(), result.message());
    }
    return docker_result<void>::success();
}

docker_result<void> docker_client::container_stop(const std::string& id, int timeout) {
    if (id.empty()) {
        return docker_result<void>::failure(docker_error::invalid_command, "容器 ID 不能为空");
    }
    command_request req;
    req.method = "container.stop";
    req.options["time"] = std::to_string(timeout);
    req.positional.push_back(id);
    auto result = transport_->execute_request(req, timeout + 30);
    if (!result.ok()) {
        return docker_result<void>::failure(result.error(), result.message());
    }
    return docker_result<void>::success();
}

docker_result<void> docker_client::container_rm(const std::string& id, bool force) {
    if (id.empty()) {
        return docker_result<void>::failure(docker_error::invalid_command, "容器 ID 不能为空");
    }
    command_request req;
    req.method = "container.rm";
    if (force) {
        req.options["force"] = "";
    }
    req.positional.push_back(id);
    auto result = transport_->execute_request(req, 30);
    if (!result.ok()) {
        return docker_result<void>::failure(result.error(), result.message());
    }
    return docker_result<void>::success();
}

docker_result<std::string> docker_client::container_exec(const std::string& id,
                                                          const std::vector<std::string>& command,
                                                          const exec_options& opts) {
    if (id.empty() || command.empty()) {
        return docker_result<std::string>::failure(docker_error::invalid_command,
                                                    "容器 ID 与执行命令均不能为空");
    }

    std::string cmd = detail::command_builder::build_exec(id, command, opts);
    auto result = transport_->execute(cmd, 60);
    if (!result.ok()) {
        return docker_result<std::string>::failure(result.error(), result.message());
    }

    return docker_result<std::string>::success(std::move(result.value().stdout_text));
}

docker_result<std::string> docker_client::container_logs(const std::string& id, int tail) {
    if (id.empty()) {
        return docker_result<std::string>::failure(docker_error::invalid_command, "容器 ID 不能为空");
    }
    command_request req;
    req.method = "container.logs";
    req.options["tail"] = std::to_string(tail);
    req.positional.push_back(id);
    auto result = transport_->execute_request(req, 30);
    if (!result.ok()) {
        return docker_result<std::string>::failure(result.error(), result.message());
    }
    return docker_result<std::string>::success(std::move(result.value().stdout_text));
}

docker_result<nlohmann::json> docker_client::container_inspect(const std::string& id) {
    if (id.empty()) {
        return docker_result<nlohmann::json>::failure(docker_error::invalid_command, "容器 ID 不能为空");
    }
    command_request req;
    req.method = "container.inspect";
    req.positional.push_back(id);
    auto result = transport_->execute_request(req, 30);
    if (!result.ok()) {
        return docker_result<nlohmann::json>::failure(result.error(), result.message());
    }

    auto& parsed = result.value().parsed;
    if (parsed.is_null() || parsed.empty()) {
        return docker_result<nlohmann::json>::failure(docker_error::parse_failed, "无法解析容器详情");
    }
    return docker_result<nlohmann::json>::success(std::move(parsed));
}

// ======================== 镜像操作 ========================

docker_result<std::vector<image_info>> docker_client::image_list() {
    command_request req;
    req.method = "image.ls";
    req.options["format"] = "json";

    auto result = transport_->execute_request(req, 30);
    if (!result.ok()) {
        return docker_result<std::vector<image_info>>::failure(result.error(), result.message());
    }

    std::vector<image_info> list;
    auto lines = parse_json_lines(result.value().stdout_text);
    list.reserve(lines.size());
    for (const auto& line : lines) {
        list.push_back(image_info::parse_from_json(line));
    }

    return docker_result<std::vector<image_info>>::success(std::move(list));
}

docker_result<void> docker_client::image_pull(const std::string& name, const std::string& tag) {
    if (name.empty()) {
        return docker_result<void>::failure(docker_error::invalid_command, "镜像名不能为空");
    }
    command_request req;
    req.method = "image.pull";
    req.positional.push_back(name + ":" + tag);
    auto result = transport_->execute_request(req, 300);
    if (!result.ok()) {
        return docker_result<void>::failure(result.error(), result.message());
    }
    return docker_result<void>::success();
}

docker_result<void> docker_client::image_rm(const std::string& id, bool force) {
    if (id.empty()) {
        return docker_result<void>::failure(docker_error::invalid_command, "镜像 ID 不能为空");
    }
    command_request req;
    req.method = "image.rm";
    if (force) {
        req.options["force"] = "";
    }
    req.positional.push_back(id);
    auto result = transport_->execute_request(req, 30);
    if (!result.ok()) {
        return docker_result<void>::failure(result.error(), result.message());
    }
    return docker_result<void>::success();
}

docker_result<std::string> docker_client::image_build(const std::string& path,
                                                       const std::string& tag,
                                                       const std::map<std::string, std::string>& options) {
    if (path.empty()) {
        return docker_result<std::string>::failure(docker_error::invalid_command, "构建上下文路径不能为空");
    }
    std::string cmd = detail::command_builder::build_build(path, tag, options);
    auto result = transport_->execute(cmd, 300);
    if (!result.ok()) {
        return docker_result<std::string>::failure(result.error(), result.message());
    }
    return docker_result<std::string>::success(std::move(result.value().stdout_text));
}

// ======================== 网络配置 ========================

docker_result<std::vector<network_info>> docker_client::network_list() {
    command_request req;
    req.method = "network.ls";
    req.options["format"] = "json";

    auto result = transport_->execute_request(req, 30);
    if (!result.ok()) {
        return docker_result<std::vector<network_info>>::failure(result.error(), result.message());
    }

    std::vector<network_info> list;
    auto lines = parse_json_lines(result.value().stdout_text);
    list.reserve(lines.size());
    for (const auto& line : lines) {
        list.push_back(network_info::parse_from_json(line));
    }

    return docker_result<std::vector<network_info>>::success(std::move(list));
}

docker_result<void> docker_client::network_create(const std::string& name,
                                                   const std::string& driver,
                                                   const std::map<std::string, std::string>& options) {
    if (name.empty()) {
        return docker_result<void>::failure(docker_error::invalid_command, "网络名称不能为空");
    }
    std::string cmd = detail::command_builder::build_network_create(name, driver, options);
    auto result = transport_->execute(cmd, 30);
    if (!result.ok()) {
        return docker_result<void>::failure(result.error(), result.message());
    }
    return docker_result<void>::success();
}

docker_result<void> docker_client::network_rm(const std::string& id) {
    if (id.empty()) {
        return docker_result<void>::failure(docker_error::invalid_command, "网络 ID 不能为空");
    }
    command_request req;
    req.method = "network.rm";
    req.positional.push_back(id);
    auto result = transport_->execute_request(req, 30);
    if (!result.ok()) {
        return docker_result<void>::failure(result.error(), result.message());
    }
    return docker_result<void>::success();
}

docker_result<nlohmann::json> docker_client::network_inspect(const std::string& id) {
    if (id.empty()) {
        return docker_result<nlohmann::json>::failure(docker_error::invalid_command, "网络 ID 不能为空");
    }
    command_request req;
    req.method = "network.inspect";
    req.positional.push_back(id);
    auto result = transport_->execute_request(req, 30);
    if (!result.ok()) {
        return docker_result<nlohmann::json>::failure(result.error(), result.message());
    }

    auto& parsed = result.value().parsed;
    if (parsed.is_null() || parsed.empty()) {
        return docker_result<nlohmann::json>::failure(docker_error::parse_failed, "无法解析网络详情");
    }
    return docker_result<nlohmann::json>::success(std::move(parsed));
}

// ======================== 类型解析实现 ========================

command_request& command_request::add_positional(std::initializer_list<std::string> args) {
    for (const auto& arg : args) {
        positional.push_back(arg);
    }
    return *this;
}

command_request& command_request::set_option(const std::string& key, const std::string& value) {
    options[key] = value;
    return *this;
}

container_info container_info::parse_from_json(const nlohmann::json& json) {
    container_info info;
    auto get_string = [&](const char* key, std::string& out) {
        if (json.contains(key) && json[key].is_string()) {
            out = json[key].get<std::string>();
        }
    };
    get_string("ID", info.id);
    get_string("Id", info.id);
    get_string("Image", info.image);
    get_string("Command", info.command);
    get_string("CreatedAt", info.created);
    get_string("Status", info.status);
    get_string("Ports", info.ports);
    get_string("Names", info.names);
    return info;
}

image_info image_info::parse_from_json(const nlohmann::json& json) {
    image_info info;
    auto get_string = [&](const char* key, std::string& out) {
        if (json.contains(key) && json[key].is_string()) {
            out = json[key].get<std::string>();
        }
    };
    get_string("ID", info.id);
    get_string("Id", info.id);
    get_string("Repository", info.repository);
    get_string("Tag", info.tag);
    get_string("CreatedAt", info.created);
    get_string("Size", info.size);
    return info;
}

network_info network_info::parse_from_json(const nlohmann::json& json) {
    network_info info;
    auto get_string = [&](const char* key, std::string& out) {
        if (json.contains(key) && json[key].is_string()) {
            out = json[key].get<std::string>();
        }
    };
    get_string("ID", info.id);
    get_string("Id", info.id);
    get_string("Name", info.name);
    get_string("Driver", info.driver);
    get_string("Scope", info.scope);
    return info;
}

} // namespace docker_ipc
