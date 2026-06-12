/**
 * @file aria2_rpc.cpp
 * @brief aria2 JSON-RPC 客户端外观模式实现
 * @details 委托给 detail::rpc_transport 和 detail::daemon_manager
 */

#include "communication/aria2/aria2_rpc.hpp"
#include "message/print.hpp"

#include <nlohmann/json.hpp>
#include <httplib.h>

#include <iostream>
#include <sstream>
#include <fstream>
#include <cstdlib>
#include <random>
#include <chrono>
#include <filesystem>
#include <thread>

namespace aria2_rpc {

// ======================== 自由函数 / 静态方法实现 ========================

bool aria2_client::is_aria2c_available() {
    return detail::daemon_manager::is_aria2c_available();
}

bool aria2_client::is_service_running(const std::string& url) {
    auto [host, port] = detail::rpc_transport::parse_url(url);

    try {
        httplib::Client client(host, port);
        client.set_connection_timeout(2);
        client.set_read_timeout(2);

        nlohmann::json req = {
            {"jsonrpc", "2.0"},
            {"method", "aria2.getVersion"},
            {"id", "test"},
            {"params", nlohmann::json::array()}
        };

        auto res = client.Post("/jsonrpc", req.dump(), "application/json");
        if (res && res->status == 200) {
            return true;
        }
    } catch (...) {
    }

    return false;
}

// ======================== task_status ========================

task_status task_status::parse_from_json(const nlohmann::json& json) {
    task_status s;

    try {
        if (json.contains("gid")) s.gid = json["gid"].get<std::string>();
        if (json.contains("status")) s.status = json["status"].get<std::string>();
        if (json.contains("totalLength")) {
            auto val = json["totalLength"];
            s.total_length = val.is_string() ? std::stoull(val.get<std::string>()) : val.get<uint64_t>();
        }
        if (json.contains("completedLength")) {
            auto val = json["completedLength"];
            s.completed_length = val.is_string() ? std::stoull(val.get<std::string>()) : val.get<uint64_t>();
        }
        if (json.contains("downloadSpeed")) {
            auto val = json["downloadSpeed"];
            s.download_speed = val.is_string() ? std::stoull(val.get<std::string>()) : val.get<uint64_t>();
        }
        if (json.contains("uploadSpeed")) {
            auto val = json["uploadSpeed"];
            s.upload_speed = val.is_string() ? std::stoull(val.get<std::string>()) : val.get<uint64_t>();
        }
        if (json.contains("connections")) {
            auto val = json["connections"];
            s.connections = val.is_string() ? std::stoi(val.get<std::string>()) : val.get<int>();
        }
        if (json.contains("errorCode")) s.error_code = json["errorCode"].get<std::string>();
        if (json.contains("errorMessage")) s.error_message = json["errorMessage"].get<std::string>();
        if (json.contains("dir")) s.dir = json["dir"].get<std::string>();
        if (json.contains("infoHash")) s.info_hash = json["infoHash"].get<std::string>();

        if (json.contains("files") && json["files"].is_array()) {
            for (const auto& file : json["files"]) {
                if (file.contains("path") && file["path"].is_string()) {
                    s.files.push_back(file["path"].get<std::string>());
                } else if (file.contains("uris") && file["uris"].is_array() && !file["uris"].empty()) {
                    if (file["uris"][0].contains("uri")) {
                        s.files.push_back(file["uris"][0]["uri"].get<std::string>());
                    }
                }
            }
        }
    } catch (const nlohmann::json::exception& e) {
        detail::throw_error("解析状态 JSON 失败: " + std::string(e.what()));
    } catch (const std::exception& e) {
        detail::throw_error("解析状态数据失败: " + std::string(e.what()));
    }

    return s;
}

// ======================== rpc_response ========================

rpc_response rpc_response::parse_from_json(const nlohmann::json& json) {
    rpc_response resp;

    try {
        if (json.contains("jsonrpc")) resp.jsonrpc = json["jsonrpc"].get<std::string>();
        if (json.contains("result")) resp.result = json["result"];
        if (json.contains("error")) resp.error = json["error"];
        if (json.contains("id")) {
            if (json["id"].is_string()) {
                resp.id = json["id"].get<std::string>();
            } else if (json["id"].is_number()) {
                resp.id = std::to_string(json["id"].get<int>());
            }
        }
    } catch (const nlohmann::json::exception& e) {
        detail::throw_error("解析 RPC 响应 JSON 失败: " + std::string(e.what()));
    }

    return resp;
}

bool rpc_response::has_error() const {
    return error.has_value();
}

std::string rpc_response::get_error_message() const {
    if (!error.has_value()) return "";

    try {
        const auto& err = error.value();
        std::string msg = "JSON-RPC 错误";

        if (err.is_object()) {
            if (err.contains("code")) {
                msg += " [代码: " + std::to_string(err["code"].get<int>()) + "]";
            }
            if (err.contains("message")) {
                msg += ": " + err["message"].get<std::string>();
            }
        } else {
            msg += ": " + err.dump();
        }

        return msg;
    } catch (const nlohmann::json::exception&) {
        return "JSON-RPC 错误（无法解析错误信息）";
    }
}

// ======================== aria2_client (facade) ========================

aria2_client::aria2_client(const std::string& rpc_url, bool auto_start)
    : rpc_url_(rpc_url) {
    auto [host, port] = detail::rpc_transport::parse_url(rpc_url);

    transport_ = std::make_unique<detail::rpc_transport>(host, port);
    daemon_ = std::make_unique<detail::daemon_manager>(rpc_url);

    print(MES::_log, "初始化 aria2_client，RPC URL: " + rpc_url);

    if (detail::daemon_manager::is_aria2c_available() && daemon_->is_service_running()) {
        print(MES::_inf, "aria2c RPC 服务已在运行，端口: " + std::to_string(port));
        return;
    }

    if (!auto_start) {
        detail::throw_error("RPC 服务未运行，且 auto_start 为 false。"
                          "请先启动 aria2c 服务或设置 auto_start 为 true。");
    }

    daemon_->detect_and_start();
}

aria2_client::~aria2_client() {
    // daemon_ 的析构函数会自动停止由库启动的 aria2c 进程
}

aria2_client::aria2_client(aria2_client&& other) noexcept
    : transport_(std::move(other.transport_))
    , daemon_(std::move(other.daemon_))
    , rpc_url_(std::move(other.rpc_url_)) {
}

aria2_client& aria2_client::operator=(aria2_client&& other) noexcept {
    if (this != &other) {
        transport_ = std::move(other.transport_);
        daemon_ = std::move(other.daemon_);
        rpc_url_ = std::move(other.rpc_url_);
    }
    return *this;
}

rpc_response aria2_client::send_request(const std::string& method,
                                         const nlohmann::json& params) {
    return transport_->send_request(method, params);
}

std::string aria2_client::add_uri(const std::vector<std::string>& uris,
                                  const std::map<std::string, std::string>& options) {
    if (uris.empty()) {
        detail::throw_error("add_uri: uris 参数不能为空");
    }

    print(MES::_log, "添加下载任务，URI 数量: " + std::to_string(uris.size()));

    nlohmann::json params = nlohmann::json::array();
    params.push_back(uris);

    if (!options.empty()) {
        params.push_back(options);
    }

    auto response = send_request("aria2.addUri", params);

    if (response.has_error()) {
        detail::throw_error(response.get_error_message());
    }

    if (response.result.has_value() && response.result->is_string()) {
        std::string gid = response.result->get<std::string>();
        print(MES::_inf, "下载任务已添加，GID: " + gid);
        return gid;
    }

    detail::throw_error("add_uri: 无法解析返回的 GID");
}

std::string aria2_client::add_torrent(const std::string& torrent_file_path,
                                      const std::map<std::string, std::string>& options) {
    print(MES::_log, "添加 BT 任务，文件: " + torrent_file_path);

    std::string torrent_content = detail::read_file_content(torrent_file_path);
    std::string torrent_base64 = detail::base64_encode(torrent_content);

    nlohmann::json params = nlohmann::json::array();
    params.push_back(torrent_base64);

    if (!options.empty()) {
        params.push_back(options);
    }

    auto response = send_request("aria2.addTorrent", params);

    if (response.has_error()) {
        detail::throw_error(response.get_error_message());
    }

    if (response.result.has_value() && response.result->is_string()) {
        std::string gid = response.result->get<std::string>();
        print(MES::_inf, "BT 任务已添加，GID: " + gid);
        return gid;
    }

    detail::throw_error("add_torrent: 无法解析返回的 GID");
}

void aria2_client::pause(const std::string& gid) {
    print(MES::_log, "暂停任务，GID: " + gid);

    nlohmann::json params = nlohmann::json::array();
    params.push_back(gid);

    auto response = send_request("aria2.pause", params);

    if (response.has_error()) {
        detail::throw_error(response.get_error_message());
    }

    print(MES::_inf, "任务已暂停，GID: " + gid);
}

void aria2_client::unpause(const std::string& gid) {
    print(MES::_log, "恢复任务，GID: " + gid);

    nlohmann::json params = nlohmann::json::array();
    params.push_back(gid);

    auto response = send_request("aria2.unpause", params);

    if (response.has_error()) {
        detail::throw_error(response.get_error_message());
    }

    print(MES::_inf, "任务已恢复，GID: " + gid);
}

void aria2_client::remove(const std::string& gid) {
    print(MES::_log, "移除任务，GID: " + gid);

    nlohmann::json params = nlohmann::json::array();
    params.push_back(gid);

    auto response = send_request("aria2.remove", params);

    if (response.has_error()) {
        detail::throw_error(response.get_error_message());
    }

    print(MES::_inf, "任务已移除，GID: " + gid);
}

void aria2_client::remove_download_result(const std::string& gid) {
    print(MES::_log, "移除任务记录，GID: " + gid);

    nlohmann::json params = nlohmann::json::array();
    params.push_back(gid);

    auto response = send_request("aria2.removeDownloadResult", params);

    if (response.has_error()) {
        detail::throw_error(response.get_error_message());
    }

    print(MES::_inf, "任务记录已移除，GID: " + gid);
}

task_status aria2_client::tell_status(const std::string& gid) {
    print(MES::_log, "查询任务状态，GID: " + gid);

    nlohmann::json params = nlohmann::json::array();
    params.push_back(gid);

    auto response = send_request("aria2.tellStatus", params);

    if (response.has_error()) {
        detail::throw_error(response.get_error_message());
    }

    if (response.result.has_value()) {
        return task_status::parse_from_json(*response.result);
    }

    detail::throw_error("tell_status: 无法解析返回的状态");
}

nlohmann::json aria2_client::get_global_stat() {
    print(MES::_log, "获取全局统计信息");

    nlohmann::json params = nlohmann::json::array();

    auto response = send_request("aria2.getGlobalStat", params);

    if (response.has_error()) {
        detail::throw_error(response.get_error_message());
    }

    if (response.result.has_value()) {
        return *response.result;
    }

    detail::throw_error("get_global_stat: 无法解析返回的统计信息");
}

std::vector<std::string> aria2_client::tell_active() {
    nlohmann::json params = nlohmann::json::array();

    auto response = send_request("aria2.tellActive", params);

    if (response.has_error()) {
        detail::throw_error(response.get_error_message());
    }

    std::vector<std::string> gids;
    if (response.result.has_value() && response.result->is_array()) {
        for (const auto& item : *response.result) {
            if (item.contains("gid")) {
                gids.push_back(item["gid"].get<std::string>());
            }
        }
    }

    return gids;
}

std::vector<std::string> aria2_client::tell_waiting(int offset, int num) {
    nlohmann::json params = nlohmann::json::array();
    params.push_back(offset);
    params.push_back(num);

    auto response = send_request("aria2.tellWaiting", params);

    if (response.has_error()) {
        detail::throw_error(response.get_error_message());
    }

    std::vector<std::string> gids;
    if (response.result.has_value() && response.result->is_array()) {
        for (const auto& item : *response.result) {
            if (item.contains("gid")) {
                gids.push_back(item["gid"].get<std::string>());
            }
        }
    }

    return gids;
}

std::vector<std::string> aria2_client::tell_stopped(int offset, int num) {
    nlohmann::json params = nlohmann::json::array();
    params.push_back(offset);
    params.push_back(num);

    auto response = send_request("aria2.tellStopped", params);

    if (response.has_error()) {
        detail::throw_error(response.get_error_message());
    }

    std::vector<std::string> gids;
    if (response.result.has_value() && response.result->is_array()) {
        for (const auto& item : *response.result) {
            if (item.contains("gid")) {
                gids.push_back(item["gid"].get<std::string>());
            }
        }
    }

    return gids;
}

} // namespace aria2_rpc
